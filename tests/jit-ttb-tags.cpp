// SL-C3000 Fast's TTB tags (cpuSetJitTtbTags): user code at the same VA in many processes, each with its own
// translation table, as Linux maps them. A kernel stub switches the way Linux's XScale switch_mm does (I-cache
// invalidate, TTB write, TLB flush) and drops to user code at VA 0x8000, which adds its process's number 64
// times. With more processes than tags the least recently run tag is taken back. Then a TTB is reused with its
// code page moved, while another process runs and while it runs itself: the next run of that TTB runs the new
// code. Last a second code page is unmapped while its process runs without it, then mapped back: at a switch, where
// it was (its code is kept behind the page guard and runs again) or somewhere else (dropped), and by the process's
// own store to its table with no flush, running in from the page before, where it was (the guard's exit takes it
// back) or somewhere else (a new block from the page before notes it as stale, and its blocks go). That part runs
// again with the compile thread on. Each result is checked against what the code adds, in Fast and in Exact.

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "CPU.h"
#include "RAM.h"
#include "mem.h"
#include "memory_buffer.h"
#include "pace_patch.h"
#include "patch_dispatch.h"
#include "system_state.h"
#include "xscale_cost.h"

namespace {
constexpr uint32_t ramSize = 4u << 20;
constexpr unsigned processes = 34;  // more than the JIT's 31 guarded tags
constexpr uint32_t l1Base = 0x100000, l2Base = 0x190000, codeBase = 0x200000, moved = 0x300000, moved2 = 0x301000;
constexpr uint32_t side = 0x9000, sidePa = 0x302000, sidePa2 = 0x303000, branchPa = 0x304000, tableVa = 0xa000;
constexpr uint32_t stub = 0xc0001000, park = 0xc0000200, user = 0x8000, userEnd = 0x8010;
constexpr uint32_t usrCpsr = 0xd0, svcCpsr = 0xd3;

constexpr uint32_t mcr(unsigned crn, unsigned rd, unsigned crm = 0, unsigned op2 = 0) {
    return 0xee000f10u | crn << 16 | rd << 12 | op2 << 5 | crm;
}
constexpr uint32_t movPc(unsigned rm) { return 0xe1a0f000u | rm; }
constexpr uint32_t l1(unsigned i) { return l1Base + i * 0x4000; }
constexpr uint32_t l2(unsigned i) { return l2Base + i * 0x400; }
// The user code page entry: a small page, uncached, read/write for all.
constexpr uint32_t page(uint32_t pa) { return pa | 0xff0 | 2; }

struct Machine {
    ArmCpu* cpu;
    uint8_t* bytes;
    explicit Machine(bool fast) {
        assert(cpuSetFastEngine(fast));
        auto* mem = memInit();
        MemoryBuffer buffer{};
        assert(memoryBufferAllocate(&buffer, ramSize));
        bytes = buffer.buffer;
        std::memset(bytes, 0, ramSize);
        ramSetNoFramebuffer(ramInit(mem, nullptr, 0, ramSize, &buffer, true));
        auto* patches = initPatchDispatch();
        static PacePatch pace{};
        cpu = cpuInit(0x100, mem, ARM_MEMORY_SYSTEM_MMU, true, false, -1, 0x69054114, 0x0b16a16a, patches, &pace,
                      createSystemState());
        patchDispatchSetCpu(patches, cpu);
        cpuSetCostModel(cpu, true, uint8_t(cost::Core::pxa27x), false);
        if (fast) cpuSetJitTtbTags(cpu, true);
        setup();
    }
    void word(uint32_t pa, uint32_t value) { std::memcpy(bytes + pa, &value, 4); }
    uint32_t reg(unsigned r) const { return cpuGetRegisters(cpu)[r]; }
    // The code a process runs at VA 0x8000, at pa: r0 += add, 64 times, then B .
    void code(uint32_t pa, uint32_t add) {
        word(pa, 0xe3a01040);        // mov r1, #64
        word(pa + 4, 0xe2800000 | add);  // add r0, r0, #add
        word(pa + 8, 0xe2511001);    // subs r1, r1, #1
        word(pa + 12, 0x1afffffc);   // bne pa + 4
        word(pa + 16, 0xeafffffe);   // b .
    }
    void setup() {
        for (unsigned i = 0; i < processes; ++i) {
            // Every table maps the kernel at 0xc0000000 (PA 0, a section) and VA 0x8000 through its own coarse table.
            word(l1(i) + (0xc0000000 >> 20) * 4, 0x000000 | 0xc12);
            word(l1(i), l2(i) | 0x11);
            word(l2(i) + (user >> 12) * 4, page(codeBase + i * 0x1000));
            if (!i) word(l2(i) + (tableVa >> 12) * 4, page(l2Base));
            code(codeBase + i * 0x1000, i + 1);
        }
        code(moved, 200);
        code(moved2, 77);
        // With r2 set, the code at 0x8000 runs into the page at 0x9000 from 0x8ff8 for its result. With r3 set
        // too, it first stores r3 as 0x9000's table entry (through process 0's table page at 0xa000) and runs in
        // from r6 instead.
        word(branchPa, 0xe3520000);         // cmp r2, #0
        word(branchPa + 4, 0x1a000002);     // bne 0x8014
        word(branchPa + 8, 0xe3a00005);     // mov r0, #5
        word(branchPa + 12, 0xe1a00000);    // nop
        word(branchPa + 16, 0xeafffffe);    // b .
        word(branchPa + 0x14, 0xe3530000);  // cmp r3, #0
        word(branchPa + 0x18, 0x0a000002);  // beq 0x8028
        word(branchPa + 0x1c, 0xe3a05a0a);  // mov r5, #0xa000
        word(branchPa + 0x20, 0xe5853024);  // str r3, [r5, #0x24]
        word(branchPa + 0x24, 0xe1a0f006);  // mov pc, r6
        word(branchPa + 0x28, 0xea0003f2);  // b 0x8ff8
        for (uint32_t a = 0xff0; a < 0x1000; a += 4) word(branchPa + a, 0xe1a00000);  // nop
        for (const auto &[pa, value] : {std::pair{sidePa, 33u}, std::pair{sidePa2, 44u}}) {
            word(pa, 0xe3a00000 | value);  // mov r0, #value
            word(pa + 4, 0xeafffc01);      // b 0x8010
        }
        // Bootstrap with the MMU off: TTB, domain 0 client, MMU on, then the kernel's park loop.
        word(0x100, mcr(2, 4));
        word(0x104, mcr(3, 5));
        word(0x108, mcr(1, 6));
        word(0x10c, movPc(7));
        word(0x200, 0xeafffffe);
        // The switch: user mode in SPSR, I-cache and BTB invalidate, TTB, TLB flush, then user code at lr.
        word(0x1000, 0xe36ff000 | usrCpsr);  // msr spsr_fsxc, #usrCpsr
        word(0x1004, mcr(7, 0, 5, 0));
        word(0x1008, mcr(2, 4));
        word(0x100c, mcr(8, 0, 7, 0));
        word(0x1010, 0xe1b0f00e);  // movs pc, lr
        cpuReset(cpu, 0x100);
        cpuSetReg(cpu, ARM_REG_NUM_CPSR, svcCpsr);
        for (unsigned i = 0; i < 15; ++i) cpuSetReg(cpu, i, 0);
        cpuSetReg(cpu, 4, l1(0));
        cpuSetReg(cpu, 5, 1);
        cpuSetReg(cpu, 6, 0x78 | 1);
        cpuSetReg(cpu, 7, park);
        cpuSetReg(cpu, 15, 0x100);
        for (unsigned i = 0; i < 16 && reg(15) != park; ++i) cpuCycleAnyKind(cpu, 1);
        assert(reg(15) == park);
    }
    // Switches to process i's table and runs its code from the kernel stub; returns what it added.
    uint32_t run(unsigned i, uint32_t r2 = 0, uint32_t r3 = 0, uint32_t r6 = 0) {
        cpuSetReg(cpu, ARM_REG_NUM_CPSR, svcCpsr);
        cpuSetReg(cpu, 0, 0);
        cpuSetReg(cpu, 2, r2);
        cpuSetReg(cpu, 3, r3);
        cpuSetReg(cpu, 6, r6);
        cpuSetReg(cpu, 4, l1(i));
        cpuSetReg(cpu, 14, user);
        cpuSetReg(cpu, 15, stub);
        for (unsigned n = 0; n < 10000 && reg(15) != userEnd; ++n) cpuCycleAnyKind(cpu, 37);
        assert(reg(15) == userEnd);
        return reg(0);
    }
};

void check(Machine& exact, Machine& fast, unsigned i, uint32_t want, const char* what, uint32_t r2 = 0,
           uint32_t r3 = 0, uint32_t r6 = 0) {
    const uint32_t e = exact.run(i, r2, r3, r6), f = fast.run(i, r2, r3, r6);
    if (e != want || f != want) {
        std::printf("FAIL %s: process %u added %u in Exact, %u in Fast, want %u\n", what, i, e, f, want);
        std::exit(1);
    }
}

void fail(const char* what, uint64_t drops, uint64_t resumes) {
    std::printf("FAIL %s: %llu pages dropped, %llu resumed\n", what, (unsigned long long)drops,
                (unsigned long long)resumes);
    std::exit(1);
}

// Process 0 with its second code page at 0x9000 unmapped and mapped again, at switches and by its own store.
// With counted set (sync compiles), each step's drops and resumes are checked too.
void secondPage(Machine& exact, Machine& fast, bool counted) {
    const auto map = [&](uint32_t entry) {
        for (Machine* m : {&exact, &fast}) m->word(l2(0) + (side >> 12) * 4, entry);
    };
    uint64_t drops = 0, resumes = 0;
    const auto mark = [&] {
        drops = cpuJitMapDrops();
        resumes = cpuJitPageResumes();
    };
    const auto expect = [&](const char* what, bool dropped, bool resumed) {
        const uint64_t d = cpuJitMapDrops() - drops, r = cpuJitPageResumes() - resumes;
        if (counted && (bool(d) != dropped || bool(r) != resumed)) fail(what, d, r);
    };
    for (Machine* m : {&exact, &fast}) m->word(l2(0) + (user >> 12) * 4, page(branchPa));
    map(page(sidePa));
    check(exact, fast, 0, 33, "through the second page", 1);
    check(exact, fast, 0, 33, "through the second page", 1);

    // At a switch, back where it was: the check resumes it.
    map(0);
    check(exact, fast, 0, 5, "second page unmapped");
    map(page(sidePa));
    mark();
    check(exact, fast, 0, 33, "second page mapped back", 1);
    expect("mapped back", false, true);

    // By its own store, back where it was, from the page before: the block's guard exit resumes it.
    map(0);
    check(exact, fast, 0, 5, "second page unmapped");
    mark();
    check(exact, fast, 0, 33, "second page stored back", 1, page(sidePa), 0x8ff4);
    expect("stored back", false, true);

    // By its own store, somewhere else, through a block new from the page before: the page is noted stale
    // and dropped, and the next switch's check doesn't take it back.
    map(0);
    check(exact, fast, 0, 5, "second page unmapped");
    mark();
    check(exact, fast, 0, 44, "second page stored elsewhere", 1, page(sidePa2), 0x8ff0);
    expect("stored elsewhere", true, false);
    check(exact, fast, 0, 44, "second page stored elsewhere, then a switch", 1);

    // At a switch, somewhere else: the old blocks go.
    map(0);
    check(exact, fast, 0, 5, "second page unmapped again");
    map(page(sidePa));
    mark();
    check(exact, fast, 0, 33, "second page mapped elsewhere", 1);
    expect("mapped elsewhere", true, false);
}
}  // namespace

int main() {
    if (!cpuSetFastEngine(true)) {
        std::printf("PASS: TTB tags (no Fast engine)\n");
        return 0;
    }
    // Code compiles after one visit.
    setenv("FROND_JIT_HOT", "1", 1);
    cpuSetJitSync(true);
    Machine exact(false), fast(true);

    // More processes than tags, twice round, then the two most recent again (their tags kept).
    const uint64_t evicts = cpuJitTtbEvicts();
    for (unsigned round = 0; round < 2; ++round)
        for (unsigned i = 0; i < processes; ++i) check(exact, fast, i, 64 * (i + 1), "tag eviction");
    check(exact, fast, processes - 1, 64 * processes, "kept tag");
    check(exact, fast, processes - 2, 64 * (processes - 1), "kept tag");
    if (cpuJitTtbEvicts() - evicts < 2 * (processes - 32)) {
        std::printf("FAIL tag eviction: %llu tags taken back\n", (unsigned long long)(cpuJitTtbEvicts() - evicts));
        return 1;
    }

    // Process 0's TTB reused with its code page moved while process 1 runs: its next run checks its pages.
    check(exact, fast, 0, 64, "before move");
    check(exact, fast, 0, 64, "before move");
    check(exact, fast, 1, 128, "other process");
    uint64_t drops = cpuJitMapDrops();
    for (Machine* m : {&exact, &fast}) m->word(l2(0) + (user >> 12) * 4, page(moved));
    check(exact, fast, 1, 128, "other process after the edit");
    check(exact, fast, 0, 64 * 200, "moved under another process");
    if (cpuJitMapDrops() == drops) {
        std::printf("FAIL moved under another process: no page dropped as moved\n");
        return 1;
    }

    // Moved again while it runs itself: the switch's flush is its next check.
    drops = cpuJitMapDrops();
    for (Machine* m : {&exact, &fast}) m->word(l2(0) + (user >> 12) * 4, page(moved2));
    check(exact, fast, 0, 64 * 77, "moved under its own tag");
    if (cpuJitMapDrops() == drops) {
        std::printf("FAIL moved under its own tag: no page dropped as moved\n");
        return 1;
    }

    secondPage(exact, fast, true);

    // Again with the compile thread on: results only, as when compiles land varies.
    cpuSetJitSync(false);
    {
        Machine exactAsync(false), fastAsync(true);
        for (unsigned round = 0; round < 4; ++round) secondPage(exactAsync, fastAsync, false);
    }
    std::printf("PASS: TTB tags, %llu tags taken back\n", (unsigned long long)(cpuJitTtbEvicts() - evicts));
    return 0;
}
