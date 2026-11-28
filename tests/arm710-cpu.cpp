// The ARM710T on the interpreter (Exact): ARMv4T decode, its CP15 registers, the MMU's page walk, domain and
// AP checks, alignment faults, FSR and FAR, the base-updated data abort model, the two instructions fetched
// with the old mapping after an MMU switch, the unified cache and write buffer charges, and Fast running
// the interpreter. Hand-built instruction streams only.

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "CPU.h"
#include "RAM.h"
#include "mem.h"
#include "memory_buffer.h"
#include "patch_dispatch.h"
#include "system_state.h"
#include "arm710_cost.h"
#include "xscale_cost.h"
#include "jit_dynarmic.h"

namespace {
constexpr uint32_t ramSize = 4u << 20, ttb = 0x300000, l2 = 0x304000, code = 0x1000;
constexpr uint32_t cpuid = 0x41807100;

// MCR/MRC p15, 0, Rd, CRn, c0, 0
constexpr uint32_t mcr(unsigned crn, unsigned rd) { return 0xee000f10u | crn << 16 | rd << 12; }
constexpr uint32_t mrc(unsigned crn, unsigned rd) { return 0xee100f10u | crn << 16 | rd << 12; }
constexpr uint32_t movPc(unsigned rm) { return 0xe1a0f000u | rm; }
constexpr uint32_t movImm(unsigned rd, uint32_t imm) { return 0xe3a00000u | rd << 12 | imm; }
constexpr uint32_t ldr(unsigned rd, unsigned rn) { return 0xe5900000u | rn << 16 | rd << 12; }
constexpr uint32_t str(unsigned rd, unsigned rn) { return 0xe5800000u | rn << 16 | rd << 12; }
constexpr uint32_t loop = 0xeafffffe;
constexpr uint32_t handler = 0x80, handlerEnd = 0x88;

// Sections and coarse table descriptors: AP 3, domain dom.
constexpr uint32_t section(uint32_t pa, unsigned dom, unsigned ap = 3, bool c = true, bool b = true) {
    return pa | ap << 10 | dom << 5 | 0x10 | (c ? 8 : 0) | (b ? 4 : 0) | 2;
}

struct Machine {
    ArmCpu* cpu;
    uint8_t* bytes;
    explicit Machine(bool fast) {
        assert(cpuSetFastEngine(fast));
        auto* mem = memInit();
        MemoryBuffer buffer{};
        assert(memoryBufferAllocate(&buffer, ramSize));
        bytes = buffer.buffer;
        ramSetNoFramebuffer(ramInit(mem, nullptr, 0, ramSize, &buffer, true));
        auto* patches = initPatchDispatch();
        cpu = cpuInit(0, mem, ARM_MEMORY_SYSTEM_MMU, false, false, -1, cpuid, 0, patches, new PacePatch{},
                      createSystemState(), ArmCpuModel::arm710t, true);
        assert(cpu);
        patchDispatchSetCpu(patches, cpu);
    }
    void word(uint32_t pa, uint32_t value) { std::memcpy(bytes + pa, &value, 4); }
    uint32_t at(uint32_t pa) const {
        uint32_t v;
        std::memcpy(&v, bytes + pa, 4);
        return v;
    }
    uint32_t reg(unsigned r) const { return cpuGetRegisters(cpu)[r]; }
    uint32_t cpsr() const { return cpuGetRegExternal(cpu, ARM_REG_NUM_CPSR); }
    uint32_t mode() const { return cpsr() & 31; }
    void step() { assert(cpuCycleAnyKind(cpu, 1) >= 1); }
    void runTo(uint32_t pc, unsigned limit = 100) {
        for (unsigned i = 0; i < limit && reg(15) != pc; ++i) step();
        assert(reg(15) == pc);
    }
    // Vectors at 0: data and prefetch aborts go to a handler that reads FAR into r11 and FSR into r12 and
    // stops at handlerEnd; the rest loop. pc at 0x100, SVC.
    void reset() {
        std::memset(bytes, 0, ramSize);
        for (uint32_t v = 0; v < 0x20; v += 4) word(v, loop);
        word(0x0c, 0xea00001b);  // b handler
        word(0x10, 0xea00001a);  // b handler
        word(handler, mrc(6, 11));
        word(handler + 4, mrc(5, 12));
        word(handlerEnd, loop);
        cpuReset(cpu, 0);
        cpuSetReg(cpu, ARM_REG_NUM_CPSR, 0xd3);
        for (unsigned i = 0; i < 15; ++i) cpuSetReg(cpu, i, 0);
        cpuSetReg(cpu, 15, 0x100);
    }
    // Runs one word at 0x100 with the MMU off.
    void one(uint32_t instr) {
        reset();
        word(0x100, instr);
        word(0x104, loop);
    }
    // The page tables below, MMU on (control | M), then pc at code. Callers put the test's code at code.
    //   0-3 MB      identity sections, domain 0 (manager); 3 MB is uncached and unbuffered
    //   0x10000000  coarse table, domain 1 (client):
    //                 page 0  small, PA 0x200000
    //                 page 1  small, PA 0x201000, subpage 1 AP 0
    //                 page 2  reserved (tiny page) descriptor
    //                 page 3  missing
    //                 page 4  small, PA 0x204000, page 5 missing
    //                 16-31   large, PA 0x210000
    //   0x20000000  reserved (fine table) descriptor
    //   0x30000000  section, domain 2 (no access)
    //   0x40000000  section AP 0, domain 3 (client)
    //   0x50000000  section AP 0, domain 0 (manager)
    void mmu(uint32_t control = 0) {
        reset();
        auto l1 = [&](uint32_t va, uint32_t d) { word(ttb + (va >> 20) * 4, d); };
        for (uint32_t mb = 0; mb < 3; ++mb) l1(mb << 20, section(mb << 20, 0));
        l1(0x300000, section(0x300000, 0, 3, false, false));
        l1(0x10000000, l2 | 1 << 5 | 0x10 | 1);
        auto small = [&](unsigned page, uint32_t pa, uint32_t aps) { word(l2 + page * 4, pa | aps << 4 | 0xc | 2); };
        small(0, 0x200000, 0xff);
        small(1, 0x201000, 0xf3);
        word(l2 + 2 * 4, 0x202000 | 0xff0 | 3);
        small(4, 0x204000, 0xff);
        for (unsigned page = 16; page < 32; ++page) word(l2 + page * 4, 0x210000 | 0xff0 | 0xc | 1);
        l1(0x20000000, 0x308000 | 0x10 | 3);
        l1(0x30000000, section(0x200000, 2));
        l1(0x40000000, section(0x200000, 3, 0));
        l1(0x50000000, section(0x200000, 0, 0));
        cpuSetReg(cpu, 4, ttb);
        cpuSetReg(cpu, 5, 3 | 1 << 2 | 0 << 4 | 1 << 6);
        cpuSetReg(cpu, 6, control | 1);
        cpuSetReg(cpu, 7, code);
        word(0x100, mcr(2, 4));
        word(0x104, mcr(3, 5));
        word(0x108, mcr(1, 6));
        word(0x10c, movPc(7));
    }
    void start() { runTo(code); }
    // An instruction at code that should take a data abort: FAR, FSR (low 8 bits) and lr_abt.
    void dataAbort(uint32_t far, uint32_t fsr) {
        step();
        assert(mode() == ARM_SR_MODE_ABT && reg(15) == 0x10);
        assert(reg(14) == code + 8);
        runTo(handlerEnd);
        if (reg(11) != far || (reg(12) & 0xff) != fsr)
            std::fprintf(stderr, "abort: FAR %08x FSR %02x, wanted %08x %02x\n", reg(11), reg(12) & 0xff, far, fsr);
        assert(reg(11) == far && (reg(12) & 0xff) == fsr);
    }
    // One load or store at code, after the MMU is on, that should complete.
    void access(uint32_t instr, uint32_t va) {
        word(code, instr);
        word(code + 4, loop);
        start();
        cpuSetReg(cpu, 0, va);
        step();
        assert(mode() != ARM_SR_MODE_ABT && reg(15) == code + 4);
    }
};

void undefined(Machine& m, uint32_t instr) {
    m.one(instr);
    m.step();
    if (m.mode() != ARM_SR_MODE_UND) std::fprintf(stderr, "%08x is not undefined\n", instr);
    assert(m.mode() == ARM_SR_MODE_UND && m.reg(15) == 4);
}

void decode(Machine& m) {
    // The main ID register, from any CRm and op2.
    m.one(mrc(0, 1));
    m.step();
    assert(m.reg(1) == cpuid);
    m.one(0xee101f31);  // mrc p15, 0, r1, c0, c1, 1
    m.step();
    assert(m.reg(1) == cpuid);

    // Control: P, D and L read as one, ignored bits read as zero.
    m.one(mrc(1, 1));
    m.step();
    assert(m.reg(1) == 0x70);
    m.reset();
    m.word(0x100, mcr(1, 2));
    m.word(0x104, mrc(1, 1));
    cpuSetReg(m.cpu, 2, 0xfffff37e);
    m.step();
    m.step();
    assert(m.reg(1) == 0x37e);

    // ARMv5 and DSP encodings, the other coprocessors and the ARM920T's registers are undefined.
    for (uint32_t instr : {0xe12fff30u,  // blx r0
                           0xe16f0f11u,  // clz r0, r1
                           0xe1010050u,  // qadd r0, r0, r1
                           0xe1000080u,  // smlabb r0, r0, r0, r0
                           0xe1c000d0u,  // ldrd r0, [r0]
                           0xe1c000f0u,  // strd r0, [r0]
                           0xe1200070u,  // bkpt
                           0xec400f00u,  // mcrr p15, 0, r0, r0, c0
                           0xee100e10u,  // mrc p14, 0, r0, c0, c0, 0
                           mcr(13, 0),   // the FCSE PID
                           mcr(4, 0), mrc(1, 15), 0xee070f15u /* c7, c5, 0 */, 0xee080f15u /* c8, c5, 0 */,
                           mrc(7, 0)})
        undefined(m, instr);
    // A control write with the big-endian bit.
    m.one(mcr(1, 2));
    cpuSetReg(m.cpu, 2, 0x80);
    m.step();
    assert(m.mode() == ARM_SR_MODE_UND);
    // The flushes ARMv4 has.
    for (uint32_t instr : {0xee070f17u, 0xee080f17u, 0xee080f37u}) {
        m.one(instr);
        m.step();
        assert(m.mode() == ARM_SR_MODE_SVC && m.reg(15) == 0x104);
    }

    // NV words do nothing (BLX immediate, PLD).
    for (uint32_t instr : {0xfa000000u, 0xf5d0f000u}) {
        m.one(instr);
        m.step();
        assert(m.mode() == ARM_SR_MODE_SVC && m.reg(15) == 0x104 && !(m.cpsr() & ARM_SR_T));
    }

    // Thumb BLX (register, and the BL suffix's BLX form) is undefined.
    m.one(0);
    m.word(0x100, 0x4780 | 0xe800u << 16);  // blx r0, then a lone BLX suffix
    m.word(0x104, 0xf000 | 0xe800u << 16);  // BL prefix, BLX suffix
    cpuSetReg(m.cpu, ARM_REG_NUM_CPSR, 0xd3 | ARM_SR_T);
    cpuSetReg(m.cpu, 15, 0x100);
    cpuSetReg(m.cpu, 0, 0x201);
    m.step();
    assert(m.mode() == ARM_SR_MODE_UND && m.reg(15) == 4 && !(m.cpsr() & ARM_SR_T));
    m.one(0);
    m.word(0x104, 0xf000 | 0xe800u << 16);
    cpuSetReg(m.cpu, ARM_REG_NUM_CPSR, 0xd3 | ARM_SR_T);
    cpuSetReg(m.cpu, 15, 0x104);
    m.step();
    assert(m.mode() == ARM_SR_MODE_SVC && m.reg(15) == 0x106);
    m.step();
    assert(m.mode() == ARM_SR_MODE_UND && m.reg(15) == 4);

    // LDR and LDM to PC stay in ARM state, with bits 1:0 dropped.
    for (uint32_t instr : {ldr(15, 0), 0xe8908000u /* ldmia r0, {pc} */}) {
        m.one(instr);
        m.word(0x2000, 0x201);
        cpuSetReg(m.cpu, 0, 0x2000);
        m.step();
        assert(!(m.cpsr() & ARM_SR_T) && m.reg(15) == 0x200);
    }

    // STR and STM of PC store the instruction's address + 12.
    for (uint32_t instr : {str(15, 0), 0xe8808000u /* stmia r0, {pc} */}) {
        m.one(instr);
        cpuSetReg(m.cpu, 0, 0x2000);
        m.step();
        assert(m.at(0x2000) == 0x10c);
    }

    // No Q flag.
    m.one(0xe328f4f8);  // msr cpsr_f, #0xf8000000
    m.step();
    assert((m.cpsr() & 0xf8000000u) == 0xf0000000u);
}

void mmu(Machine& m) {
    // A section, a small page, a large page.
    m.mmu();
    m.word(0x2000, 0x11111111);
    m.access(ldr(1, 0), 0x2000);
    assert(m.reg(1) == 0x11111111);
    m.mmu();
    m.word(0x200010, 0x22222222);
    m.access(ldr(1, 0), 0x10000010);
    assert(m.reg(1) == 0x22222222);
    m.mmu();
    m.word(0x21a020, 0x33333333);
    m.access(ldr(1, 0), 0x1001a020);
    assert(m.reg(1) == 0x33333333);
    // Subpage 0 of page 1 can be read, subpage 1 (AP 0) can't: a page permission fault in domain 1.
    m.mmu();
    m.word(0x201004, 0x44444444);
    m.access(ldr(1, 0), 0x10001004);
    assert(m.reg(1) == 0x44444444);
    m.mmu();
    m.word(code, ldr(1, 0));
    m.start();
    cpuSetReg(m.cpu, 0, 0x10001404);
    m.dataAbort(0x10001404, 0x1f);

    // A missing page, a tiny page and a fine table are translation faults.
    m.mmu();
    m.word(code, ldr(1, 0));
    m.start();
    cpuSetReg(m.cpu, 0, 0x10003000);
    m.dataAbort(0x10003000, 0x17);
    m.mmu();
    m.word(code, ldr(1, 0));
    m.start();
    cpuSetReg(m.cpu, 0, 0x10002000);
    m.dataAbort(0x10002000, 0x17);
    m.mmu();
    m.word(code, ldr(1, 0));
    m.start();
    cpuSetReg(m.cpu, 0, 0x20000000);
    m.step();
    m.runTo(handlerEnd);
    assert(m.reg(11) == 0x20000000 && (m.reg(12) & 0xf) == 5);
    // An unmapped section.
    m.mmu();
    m.word(code, ldr(1, 0));
    m.start();
    cpuSetReg(m.cpu, 0, 0x60000000);
    m.step();
    m.runTo(handlerEnd);
    assert(m.reg(11) == 0x60000000 && (m.reg(12) & 0xf) == 5);

    // Domain 2 is no access: a section domain fault.
    m.mmu();
    m.word(code, ldr(1, 0));
    m.start();
    cpuSetReg(m.cpu, 0, 0x30000000);
    m.dataAbort(0x30000000, 0x29);

    // Manager domains ignore AP.
    m.mmu();
    m.access(str(1, 0), 0x50000000);

    // AP 0 in a client domain: S and R give privileged reads (S) or all reads (R); never writes.
    struct ApCase {
        uint32_t sr;
        bool user, write, ok;
    };
    for (const ApCase c : {ApCase{0, false, false, false}, ApCase{0x100, false, false, true},
                           ApCase{0x100, true, false, false}, ApCase{0x100, false, true, false},
                           ApCase{0x200, false, false, true}, ApCase{0x200, true, false, true},
                           ApCase{0x200, true, true, false}}) {
        m.mmu(c.sr);
        m.word(code, 0xe321f010);  // msr cpsr_c, #0x10 (or a nop below)
        if (!c.user) m.word(code, 0xe1a00000);
        m.word(code + 4, c.write ? str(1, 0) : ldr(1, 0));
        m.word(code + 8, loop);
        m.start();
        cpuSetReg(m.cpu, 0, 0x40000100);
        m.step();
        assert(m.mode() == (c.user ? ARM_SR_MODE_USR : ARM_SR_MODE_SVC));
        m.step();
        if (c.ok) {
            assert(m.reg(15) == code + 8 && m.mode() != ARM_SR_MODE_ABT);
        } else {
            assert(m.mode() == ARM_SR_MODE_ABT);
            m.runTo(handlerEnd);
            assert(m.reg(11) == 0x40000100 && (m.reg(12) & 0xff) == 0x3d);
        }
    }

    // Alignment faults (FSR 1) with A set; with it clear a word load rotates.
    m.mmu(2);
    m.word(code, ldr(1, 0));
    m.start();
    cpuSetReg(m.cpu, 0, 0x2002);
    m.dataAbort(0x2002, 0x01);
    m.mmu();
    m.word(0x2000, 0x11223344);
    m.access(ldr(1, 0), 0x2002);
    assert(m.reg(1) == 0x33441122);

    // A prefetch abort leaves FSR and FAR as they were.
    m.mmu();
    m.word(code, mcr(5, 2));
    m.word(code + 4, mcr(6, 3));
    m.word(code + 8, movPc(0));
    m.start();
    cpuSetReg(m.cpu, 2, 0x55);
    cpuSetReg(m.cpu, 3, 0x1234);
    cpuSetReg(m.cpu, 0, 0x10003000);
    m.step();
    m.step();
    m.step();
    m.step();
    assert(m.mode() == ARM_SR_MODE_ABT && m.reg(15) == 0x0c && m.reg(14) == 0x10003004);
    m.runTo(handlerEnd);
    assert(m.reg(11) == 0x1234 && m.reg(12) == 0x55);

    // The two instructions after the MMU switch come from the old mapping: VA 0 maps to PA 1 MB here.
    m.reset();
    m.word(ttb, section(0x100000, 0));
    m.word(0x100, mcr(2, 4));
    m.word(0x104, mcr(3, 5));
    m.word(0x108, mcr(1, 6));
    m.word(0x10c, movImm(2, 1));
    m.word(0x110, movImm(3, 1));
    m.word(0x114, movImm(8, 1));
    m.word(0x100110, movImm(3, 2));
    m.word(0x100114, movImm(8, 2));
    m.word(0x100118, loop);
    cpuSetReg(m.cpu, 4, ttb);
    cpuSetReg(m.cpu, 5, 3);
    cpuSetReg(m.cpu, 6, 1);
    for (unsigned i = 0; i < 6; ++i) m.step();
    assert(m.reg(2) == 1 && m.reg(3) == 1 && m.reg(8) == 2 && m.reg(15) == 0x118);
}

// Data aborts leave the base as the ARM7TDMI's base-updated model has it.
void aborts(Machine& m) {
    struct Case {
        uint32_t instr, base, wantBase;
    };
    const uint32_t bad = 0x10003000;
    for (const Case c : {Case{0xe4901004, bad, bad + 4},   // ldr r1, [r0], #4
                         Case{0xe5b01004, bad, bad + 4},   // ldr r1, [r0, #4]!
                         Case{0xe5901004, bad, bad},       // ldr r1, [r0, #4]
                         Case{0xe0d010b2, bad, bad + 2},   // ldrh r1, [r0], #2
                         Case{0xe4801004, bad, bad + 4},   // str r1, [r0], #4
                         Case{0xe5201004, bad + 4, bad}})  // str r1, [r0, #-4]!
    {
        m.mmu();
        m.word(code, c.instr);
        m.start();
        cpuSetReg(m.cpu, 0, c.base);
        cpuSetReg(m.cpu, 1, 0x99);
        m.step();
        assert(m.mode() == ARM_SR_MODE_ABT);
        if (m.reg(0) != c.wantBase) std::fprintf(stderr, "%08x: base %08x, wanted %08x\n", c.instr, m.reg(0), c.wantBase);
        assert(m.reg(0) == c.wantBase && m.reg(1) == 0x99);
    }

    // LDM and STM across into page 5 (missing): the first two words go through, the third aborts.
    const uint32_t edge = 0x10004ff8;
    struct Multiple {
        uint32_t instr, wantBase;
        bool load;
    };
    for (const Multiple c : {Multiple{0xe8b0001e, edge + 16, true},   // ldmia r0!, {r1-r4}
                             Multiple{0xe890001e, edge, true},        // ldmia r0, {r1-r4}
                             Multiple{0xe8a0001e, edge + 16, false},  // stmia r0!, {r1-r4}
                             Multiple{0xe880001e, edge, false}}) {   // stmia r0, {r1-r4}
        m.mmu();
        m.word(code, c.instr);
        m.word(0x204ff8, 0xaaaa);
        m.word(0x204ffc, 0xbbbb);
        m.start();
        cpuSetReg(m.cpu, 0, edge);
        for (unsigned r = 1; r <= 4; ++r) cpuSetReg(m.cpu, r, r);
        m.step();
        assert(m.mode() == ARM_SR_MODE_ABT && m.reg(0) == c.wantBase);
        if (c.load) {
            assert(m.reg(1) == 0xaaaa && m.reg(2) == 0xbbbb && m.reg(3) == 3 && m.reg(4) == 4);
        } else {
            assert(m.at(0x204ff8) == 1 && m.at(0x204ffc) == 2);
        }
        m.runTo(handlerEnd);
        assert(m.reg(11) == 0x10005000 && (m.reg(12) & 0xff) == 0x17);
    }
    // The base in an LDM's list without writeback ends as it was.
    m.mmu();
    m.word(code, 0xe892001e);  // ldmia r2, {r1-r4}
    m.word(0x204ff8, 0xaaaa);
    m.word(0x204ffc, 0xbbbb);
    m.start();
    cpuSetReg(m.cpu, 2, edge);
    m.step();
    assert(m.mode() == ARM_SR_MODE_ABT && m.reg(1) == 0xaaaa && m.reg(2) == edge);
}

// The unified cache and write buffer charges: kArm710 per instruction plus kArm710Charges.
void costs(Machine& m) {
    cpuSetCostModel(m.cpu, true, uint8_t(cost::Core::arm710t), true);
    m.mmu(0xc);  // cache and write buffer on
    // One 16-byte line of code, so after its first fetch every fetch hits.
    m.word(code, 0xe1a00000);       // nop: the line fill
    m.word(code + 4, ldr(1, 9));    // a miss on 0x2000's line
    m.word(code + 8, ldr(1, 9));    // a hit
    m.word(code + 12, ldr(1, 10));  // uncached
    m.word(code + 16, str(1, 10));  // the next line's fill, unbuffered store
    m.word(code + 20, str(1, 9));   // buffered stores
    m.word(code + 24, str(1, 9));
    m.word(code + 28, loop);
    m.start();
    cpuSetReg(m.cpu, 9, 0x2000);
    cpuSetReg(m.cpu, 10, 0x300000);
    uint32_t c[7];
    for (auto& v : c) {
        const uint64_t before = cpuCoreCycles(m.cpu);
        m.step();
        v = uint32_t(cpuCoreCycles(m.cpu) - before);
    }
    std::fprintf(stderr, "costs:");
    for (uint32_t v : c) std::fprintf(stderr, " %u", v);
    std::fprintf(stderr, "\n");
    const auto& k = cost::kArm710Charges;
    assert(c[0] == 1 + k.fill);
    assert(c[2] == 3);
    assert(c[1] == c[2] + k.fill);
    assert(c[3] == c[2] + k.uncachedLoad);
    assert(c[4] == 2 + k.fill + k.store);
    assert(c[5] == 2 && c[6] == 2);

    // An uncached load right after buffered stores waits for them to drain.
    m.mmu(0xc);
    m.word(code, str(1, 9));
    m.word(code + 4, str(1, 9));
    m.word(code + 8, ldr(1, 10));
    m.word(code + 12, loop);
    m.start();
    cpuSetReg(m.cpu, 9, 0x2000);
    cpuSetReg(m.cpu, 10, 0x300000);
    m.step();
    m.step();
    const uint64_t before = cpuCoreCycles(m.cpu);
    m.step();
    assert(cpuCoreCycles(m.cpu) - before > 3u + k.uncachedLoad);

    // A c7 flush empties the tags: the line misses again.
    m.mmu(0xc);
    m.word(code, ldr(1, 9));
    m.word(code + 4, 0xee070f17);
    m.word(code + 8, ldr(1, 9));
    m.word(code + 12, loop);
    m.start();
    cpuSetReg(m.cpu, 9, 0x2000);
    m.step();
    m.step();
    const uint64_t flushed = cpuCoreCycles(m.cpu);
    m.step();
    assert(cpuCoreCycles(m.cpu) - flushed == 3u + 2 * k.fill);

    // An NV word fails its condition on the ARM710T: 1, not the exception class's charge.
    m.mmu(0xc);
    m.word(code, 0xe1a00000);      // nop: the line fill
    m.word(code + 4, 0xfa000000);  // NV
    m.word(code + 8, 0xf5d0f000);  // NV (PLD form)
    m.word(code + 12, loop);
    m.start();
    m.step();
    for (int i = 0; i < 2; ++i) {
        const uint64_t nv = cpuCoreCycles(m.cpu);
        m.step();
        assert(cpuCoreCycles(m.cpu) - nv == 1);
    }
    cpuSetCostModel(m.cpu, false, 0, false);
}

// R15 as an operand reads PC+12 when the shift is by a register, PC+8 otherwise.
void pcOperand(Machine& m) {
    m.one(0xe1a0100f);  // mov r1, pc
    m.step();
    assert(m.reg(1) == 0x108);
    m.one(0xe1a0131f);  // mov r1, pc, lsl r3
    m.step();
    assert(m.reg(1) == 0x10c);
    m.one(0xe08f1312);  // add r1, pc, r2, lsl r3
    m.step();
    assert(m.reg(1) == 0x10c);
    m.one(0xe08f1102);  // add r1, pc, r2, lsl #2
    m.step();
    assert(m.reg(1) == 0x108);
}
// Fast blocks' p15 slot: the words the ARM710T's handler refuses but the slot's own callbacks would run go
// to the interpreter, which raises undefined; the rest stay in the slot.
void jitSlot(Machine& m) {
    const uint32_t dropped[] = {0xee030f11, 0xee030f30, 0xee130f11, 0xee130f70, 0xee070f35};
    for (uint32_t w : dropped) {
        assert(jitCp15SlotWord920(w) && !jitCp15SlotWord710(w));
        undefined(m, w);
    }
    const uint32_t kept[] = {mcr(3, 0), mrc(3, 0), mrc(0, 0), mrc(1, 0), mrc(2, 0), mrc(5, 0), mrc(6, 0)};
    for (uint32_t w : kept) assert(jitCp15SlotWord710(w));
}
}

int main() {
    {
        Machine m(false);
        decode(m);
        mmu(m);
        aborts(m);
        costs(m);
        pcOperand(m);
        jitSlot(m);
    }
    // Fast has no JIT for the ARM710T and runs the interpreter.
    {
        Machine m(true);
        uint64_t clears;
        assert(!cpuJitCacheClears(m.cpu, &clears));
        decode(m);
        mmu(m);
    }
    std::printf("arm710-cpu: ok\n");
    return 0;
}
