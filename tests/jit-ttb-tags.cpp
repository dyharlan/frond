// SL-C3000 Fast's TTB tags (cpuSetJitTtbTags): user code at the same VA in many processes, each with its own
// translation table, as Linux maps them. A kernel stub switches the way Linux's XScale switch_mm does (I-cache
// invalidate, TTB write, TLB flush) and drops to user code at VA 0x8000, which adds its process's number 64
// times. With more processes than tags the least recently run tag is taken back. Then a TTB is reused with its
// code page moved, while another process runs and while it runs itself: the next run of that TTB runs the new
// code. Last a page is unmapped while its process runs elsewhere, then mapped back where it was (its code is kept
// behind the page guard and runs again) and then mapped somewhere else (dropped). Each result is checked against
// what the code adds, in Fast and in Exact.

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
constexpr uint32_t side = 0x9000, sidePa = 0x302000, sidePa2 = 0x303000, branchPa = 0x304000;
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
            code(codeBase + i * 0x1000, i + 1);
        }
        code(moved, 200);
        code(moved2, 77);
        // With r2 set, the code at 0x8000 goes through the page at 0x9000 for its result.
        word(branchPa, 0xe3520000);      // cmp r2, #0
        word(branchPa + 4, 0x1a0003fd);  // bne 0x9000
        word(branchPa + 8, 0xe3a00005);  // mov r0, #5
        word(branchPa + 12, 0xe1a00000); // nop
        word(branchPa + 16, 0xeafffffe); // b .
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
    uint32_t run(unsigned i, uint32_t r2 = 0) {
        cpuSetReg(cpu, ARM_REG_NUM_CPSR, svcCpsr);
        cpuSetReg(cpu, 0, 0);
        cpuSetReg(cpu, 2, r2);
        cpuSetReg(cpu, 4, l1(i));
        cpuSetReg(cpu, 14, user);
        cpuSetReg(cpu, 15, stub);
        for (unsigned n = 0; n < 10000 && reg(15) != userEnd; ++n) cpuCycleAnyKind(cpu, 37);
        assert(reg(15) == userEnd);
        return reg(0);
    }
};

void check(Machine& exact, Machine& fast, unsigned i, uint32_t want, const char* what, uint32_t r2 = 0) {
    const uint32_t e = exact.run(i, r2), f = fast.run(i, r2);
    if (e != want || f != want) {
        std::printf("FAIL %s: process %u added %u in Exact, %u in Fast, want %u\n", what, i, e, f, want);
        std::exit(1);
    }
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

    // Process 0 again, at 0x8000 with a second code page at 0x9000. That page is unmapped while process 0 runs
    // without it, then mapped back at the same physical page: its blocks run again, nothing dropped.
    const auto map = [&](uint32_t entry) {
        for (Machine* m : {&exact, &fast}) m->word(l2(0) + (side >> 12) * 4, entry);
    };
    for (Machine* m : {&exact, &fast}) m->word(l2(0) + (user >> 12) * 4, page(branchPa));
    map(page(sidePa));
    check(exact, fast, 0, 33, "through the second page", 1);
    check(exact, fast, 0, 33, "through the second page", 1);
    map(0);
    check(exact, fast, 0, 5, "second page unmapped");
    map(page(sidePa));
    drops = cpuJitMapDrops();
    const uint64_t resumes = cpuJitPageResumes();
    check(exact, fast, 0, 33, "second page mapped back", 1);
    if (cpuJitMapDrops() != drops || cpuJitPageResumes() == resumes) {
        std::printf("FAIL mapped back: %llu pages dropped, %llu resumed\n", (unsigned long long)(cpuJitMapDrops() - drops),
                    (unsigned long long)(cpuJitPageResumes() - resumes));
        return 1;
    }
    // Unmapped again, then mapped to another physical page: the old blocks go.
    map(0);
    check(exact, fast, 0, 5, "second page unmapped again");
    map(page(sidePa2));
    drops = cpuJitMapDrops();
    check(exact, fast, 0, 44, "second page mapped elsewhere", 1);
    if (cpuJitMapDrops() == drops) {
        std::printf("FAIL mapped elsewhere: no page dropped as moved\n");
        return 1;
    }
    std::printf("PASS: TTB tags, %llu tags taken back\n", (unsigned long long)(cpuJitTtbEvicts() - evicts));
    return 0;
}
