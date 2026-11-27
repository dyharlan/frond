#include "windermere_machine.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

#include "CPCrc.h"
#include "CPU.h"
#include "arm710_cost.h"
#include "arm920_state.h"
#include "machine_state_archive.h"
#include "RAM.h"
#include "ROM.h"
#include "mem.h"
#include "pace_patch.h"
#include "patch_dispatch.h"
#include "system_state.h"
#include "xscale_cost.h"

namespace {
    constexpr uint32_t cs1Base = 0x10000000, csSize = 0x10000000;
    // Most clocks one interpreter call runs, so timers and interrupts are seen this often.
    constexpr uint32_t batch = 256;
    constexpr uint32_t hz512k = 512000, hz2k = 2000, hz32k = 32768;

    uint64_t mulDiv(uint64_t a, uint64_t b, uint64_t c, uint64_t& rest) {
        const __uint128_t total = __uint128_t(a) * b + rest;
        rest = uint64_t(total % c);
        return uint64_t(total / c);
    }
}

std::unique_ptr<WindermereMachine> WindermereMachine::create(const WindermereOptions& options, std::vector<uint8_t> rom,
                                                             bool fast, std::string& error) {
    const uint32_t chip = options.romChipBytes;
    if (!chip || (chip & (chip - 1)) || chip > csSize || rom.size() > 2 * uint64_t(chip) || rom.size() % 4 || rom.empty()) {
        error = "the ROM must fit two chip selects of a power of two each";
        return nullptr;
    }
    if (!options.ramBytes || (options.ramBytes & (options.ramBytes - 1)) || options.ramBytes > bankSize ||
        options.ramBytes % MEMORY_BUFFER_GRANULARITY) {
        error = "DRAM must be a power of two up to 256 MiB";
        return nullptr;
    }
    if (!cpuSetFastEngine(fast)) {
        error = "the engine could not be picked";
        return nullptr;
    }
    std::unique_ptr<WindermereMachine> m(new WindermereMachine(options));
    // Each chip select holds romChipBytes; a short image reads as 0xff past its end.
    m->romImage.assign(2 * size_t(chip), 0xff);
    std::memcpy(m->romImage.data(), rom.data(), rom.size());
    m->romCrc = crc::CRC32(m->romImage.data(), m->romImage.size());
    m->mem = memInit();
    // uARM has no teardown for the bus or CPU, which live as long as the process, as with the other machines.
    // The bus has one ROM slot, so CS0 (the bootstrap and EKern) gets it and CS1 goes through access().
    // A write to the first copy stops the run like one to the others.
    romSetWriteHook(romInit(m->mem, 0, m->romImage.data(), chip),
                    [](void* context, uint32_t pa, uint_fast8_t size, const void* data) {
                        uint32_t value = 0;
                        if (size <= 4) std::memcpy(&value, data, size);
                        return static_cast<WindermereMachine*>(context)->refuse(pa, size, true, value, "write to ROM");
                    },
                    m.get());
    if (!memoryBufferAllocate(&m->ramMemory, options.ramBytes)) {
        error = "DRAM could not be allocated";
        return nullptr;
    }
    m->ramBuffer = m->ramMemory.buffer;
    ramSetNoFramebuffer(ramInit(m->mem, nullptr, dramBase, options.ramBytes, &m->ramMemory, true));
    // CS1, the copies past the first in CS0 and the DRAM bank, everything between and the empty banks go
    // through access(), which folds the copies and refuses the rest.
    bool mapped = true;
    if (chip < csSize) {
        mapped &= memRegionAdd(m->mem, chip, csSize - chip, access, m.get());
    }
    mapped &= memRegionAdd(m->mem, cs1Base, csSize, access, m.get());
    mapped &= memRegionAdd(m->mem, 2 * csSize, dramBase - 2 * csSize, access, m.get());
    if (options.ramBytes < bankSize)
        mapped &= memRegionAdd(m->mem, dramBase + options.ramBytes, bankSize - options.ramBytes, access, m.get());
    // The bus's regions end below 4 GiB, so the last byte stays unmapped.
    mapped &= memRegionAdd(m->mem, dramBase + bankSize, 0xffffffffu - (dramBase + bankSize), access, m.get());
    if (!mapped) {
        error = "the bus could not be mapped";
        return nullptr;
    }
    auto* patches = initPatchDispatch();
    m->cpuCore = cpuInit(0, m->mem, ARM_MEMORY_SYSTEM_MMU, false, false, -1, cpuid, 0, patches, new PacePatch{},
                         createSystemState(), ArmCpuModel::arm710t);
    if (!m->cpuCore) {
        error = "the ARM710T could not be made";
        return nullptr;
    }
    patchDispatchSetCpu(patches, m->cpuCore);
    cpuSetCostModel(m->cpuCore, true, uint8_t(cost::Core::arm710t), true);
    cpuSetUndefinedHook(m->cpuCore, undefinedTaken, m.get());
    m->start();
    return m;
}

WindermereMachine::WindermereMachine(const WindermereOptions& options) : options(options) {
    for (unsigned n = 0; n < 2; ++n)
        soc.uarts[n].sink = [this, n](uint8_t byte) { if (uartSink) uartSink(n, byte); };
    for (unsigned c = 0; c < 8; ++c) soc.ssp.channel[c] = options.adc[c];
    soc.pinsChanged = [this] { pins(); };
    soc.keyboardRows = [this](uint8_t kscan) { return keyboardRows(kscan); };
    eeprom.load(options.eeprom);
}

WindermereMachine::~WindermereMachine() {
    cpuDropJit(cpuCore);
    if (ramMemory.buffer) memoryBufferRelease(&ramMemory);
}

// Guest time and the clock counts carry on through a reset; they start at 0 with the machine.
void WindermereMachine::boot(bool cold) {
    soc.reset(options.rtcStart);
    if (cold) {
        soc.power.flags |= WinPower::coldStart;
        soc.rtc.keepNextSet = options.keepClockOnColdStart;
    }
    for (unsigned p = 0; p < WinGpio::count; ++p) soc.gpio.input[p] = options.pinLevels[p];
    for (unsigned c = 0; c < 8; ++c) soc.ssp.channel[c] = options.adc[c];
    eeprom.resetPins();
    pins();
    cpuReset(cpuCore, 0);
    if (irqLine) cpuIrq(cpuCore, false, false);
    if (fiqLine) cpuIrq(cpuCore, true, false);
    irqLine = fiqLine = halt = standby = false;
    // Keys held and the pen stay where they are across a reset. On held through it is only the pin's level:
    // no press was seen, so WUON and EINT2 stay clear.
    soc.power.wakeLevel = keyDown(revoBoard::onColumn, revoBoard::onRow);
    if (pen) {
        soc.ssp.channel[revoBoard::touchXChannel] = touchRaw[0];
        soc.ssp.channel[revoBoard::touchYChannel] = touchRaw[1];
        soc.intc.raise(winIrq::eint3);
    }
    stopped = {};
    undefinedPending = false;
}

void WindermereMachine::softReset() {
    const uint32_t seconds = soc.rtc.seconds, sub = soc.rtc.sub;
    boot(false);
    soc.rtc.seconds = seconds;
    soc.rtc.sub = sub;
}

void WindermereMachine::hardReset(uint32_t rtcSeconds) {
    std::memset(ramBuffer, 0, options.ramBytes);
    options.rtcStart = rtcSeconds;
    start();
}

void WindermereMachine::forwardClock(uint64_t seconds) {
    soc.rtc.seconds = uint32_t(soc.rtc.seconds + seconds);
}

uint32_t WindermereMachine::pc() const { return cpuGetRegisters(cpuCore)[15]; }

std::vector<uint32_t> WindermereMachine::recentPcs() const {
    std::vector<uint32_t> out;
    for (size_t i = 0; i < history.size(); ++i) out.push_back(history[(historyNext + i) % history.size()]);
    return out;
}

bool WindermereMachine::readDram(uint32_t address, void* data, size_t n) const {
    if (address < dramBase || address - dramBase >= bankSize || n > options.ramBytes) return false;
    auto* out = static_cast<uint8_t*>(data);
    for (size_t i = 0; i < n; ++i) out[i] = ramBuffer[(address - dramBase + i) & (options.ramBytes - 1)];
    return true;
}

bool WindermereMachine::writeDram(uint32_t address, const void* data, size_t n) {
    if (address < dramBase || address - dramBase >= bankSize || n > options.ramBytes) return false;
    auto* in = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < n; ++i) ramBuffer[(address - dramBase + i) & (options.ramBytes - 1)] = in[i];
    return true;
}

bool WindermereMachine::screenGrey(std::vector<uint8_t>& grey, unsigned& width, unsigned& height) const {
    WinFrame frame;
    if (!screen(frame)) return false;
    const unsigned c = contrast();
    width = frame.width;
    height = frame.height;
    grey.resize(frame.level.size());
    for (size_t i = 0; i < grey.size(); ++i) grey[i] = revoBoard::shade(frame.level[i], c);
    return true;
}

unsigned WindermereMachine::contrast() const {
    const int c = int(revoBoard::contrast(soc.gpio.data[WinGpio::b], soc.gpio.data[WinGpio::d])) + userContrast;
    return unsigned(c < 0 ? 0 : c > 31 ? 31 : c);
}

void WindermereMachine::setKey(unsigned column, unsigned row, bool down) {
    if (column >= 8 || row >= 7) return;
    if (down) matrix[column] |= uint8_t(1u << row);
    else matrix[column] &= uint8_t(~(1u << row));
    if (column == revoBoard::onColumn && row == revoBoard::onRow) {
        soc.wakePin(down);
        updateLines();
    }
}

// Port A while KSCAN drives the columns: 0 all high, 8 + n column n alone; 1 (all low) and 2 (none) give
// no rows.
uint8_t WindermereMachine::keyboardRows(uint8_t kscan) const {
    uint8_t rows = 0;
    if (kscan == 0)
        for (uint8_t m : matrix) rows |= m;
    else if (kscan >= 8)
        rows = matrix[kscan - 8];
    return rows & 0x7f;
}

void WindermereMachine::setPen(bool down, int x, int y) {
    pen = down;
    if (down) {
        revoBoard::touchReading(x, y, touchRaw[0], touchRaw[1]);
        soc.ssp.channel[revoBoard::touchXChannel] = touchRaw[0];
        soc.ssp.channel[revoBoard::touchYChannel] = touchRaw[1];
        soc.intc.raise(winIrq::eint3);
    } else {
        soc.intc.clear(winIrq::eint3);
    }
    updateLines();
}

bool WindermereMachine::screen(WinFrame& out) const {
    return winLcdDecode(soc.lcd, [this](uint32_t pa, void* d, size_t n) { return readDram(pa, d, n); }, out);
}

// An undefined instruction stops the run: EPOC's boot isn't known to use any on purpose.
void WindermereMachine::undefinedTaken(void* context, uint32_t pc, uint32_t instr) {
    auto& m = *static_cast<WindermereMachine*>(context);
    if (m.undefinedPending) return;
    m.undefinedPending = true;
    m.undefinedPc = pc;
    m.undefinedInstr = instr;
}

bool WindermereMachine::refuse(uint32_t address, unsigned size, bool write, uint32_t value, const std::string& text) {
    if (stopped.stop == WinStop::running || stopped.stop == WinStop::budget) {
        stopped.stop = WinStop::refused;
        stopped.pc = cpuGetCurInstrPC(cpuCore);
        stopped.address = address;
        stopped.size = uint8_t(size);
        stopped.write = write;
        stopped.value = value;
        stopped.text = text;
    }
    cpuSetSlowPath(cpuCore, SLOW_PATH_REASON_RESCHEDULE);
    return false;
}

std::string WindermereMachine::stopText() const {
    char line[256];
    switch (stopped.stop) {
        case WinStop::running: return "running";
        case WinStop::budget: return "clock budget reached";
        case WinStop::refused:
            if (stopped.write)
                std::snprintf(line, sizeof line, "refused %u-byte write of %08x at %08x, pc %08x: ", stopped.size,
                              stopped.value, stopped.address, stopped.pc);
            else
                std::snprintf(line, sizeof line, "refused %u-byte read at %08x, pc %08x: ", stopped.size,
                              stopped.address, stopped.pc);
            return line + stopped.text;
        case WinStop::idleNoWake: return "halted with no interrupt that can come";
        case WinStop::undefined:
            std::snprintf(line, sizeof line, "undefined instruction %08x at %08x (or a form the CPU doesn't model)",
                          stopped.value, stopped.pc);
            return line;
    }
    return "?";
}

bool WindermereMachine::access(void* context, uint32_t address, uint_fast8_t size, bool write, void* data) {
    auto& m = *static_cast<WindermereMachine*>(context);
    const uint32_t chip = m.options.romChipBytes;
    // ROM copies: each chip select repeats its chip.
    if (address < 2 * csSize) {
        const uint32_t at = (address >= cs1Base ? chip : 0) + (address & (chip - 1));
        if (write) return m.refuse(address, size, write, 0, "write to ROM");
        if ((address & (chip - 1)) + size > chip) return m.refuse(address, size, write, 0, "ROM access across a copy");
        std::memcpy(data, m.romImage.data() + at, size);
        return true;
    }
    // DRAM copies through the first bank.
    if (address >= dramBase && address < dramBase + bankSize) {
        const uint32_t at = address & (m.options.ramBytes - 1);
        if (at + size > m.options.ramBytes) return m.refuse(address, size, write, 0, "DRAM access across a copy");
        if (write) std::memcpy(m.ramBuffer + at, data, size);
        else std::memcpy(data, m.ramBuffer + at, size);
        return true;
    }
    // The empty banks: writes go nowhere, reads give 0. ASSUMPTION "Windermere empty DRAM bank": an empty
    // bank reads 0, which fails the bootstrap's pattern test as any value but the written one would.
    if (address >= dramBase + bankSize) {
        ++m.emptyBankAccesses;
        if (!write) std::memset(data, 0, size);
        return true;
    }
    if (address >= Windermere::base && address < Windermere::base + Windermere::size) {
        if (size != 1 && size != 2 && size != 4) return m.refuse(address, size, write, 0, "register access wider than a word");
        if (address & (size - 1)) return m.refuse(address, size, write, 0, "unaligned register access");
        uint32_t value = 0;
        if (write) std::memcpy(&value, data, size);
        if (!m.mmio(address - Windermere::base, size, write, value)) return false;
        if (!write) std::memcpy(data, &value, size);
        return true;
    }
    uint32_t value = 0;
    if (write && size <= 4) std::memcpy(&value, data, size);
    return m.refuse(address, size, write, value, "nothing is mapped here");
}

bool WindermereMachine::mmio(uint32_t offset, unsigned size, bool write, uint32_t& value) {
    // The registers see the time at the instruction doing the access, and the batch ends after it, as the
    // access may have moved the next event.
    catchUp();
    cpuSetSlowPath(cpuCore, SLOW_PATH_REASON_RESCHEDULE);
    const uint32_t written = value;
    if (soc.access(offset, size, write, value) != WinAccess::ok) {
        char text[64];
        std::snprintf(text, sizeof text, "Windermere register %03x isn't modelled", offset);
        return refuse(Windermere::base + offset, size, write, written, text);
    }
    if (mmioTrace) mmioTrace(cpuGetCurInstrPC(cpuCore), Windermere::base + offset, size, write, value);
    updateLines();
    return true;
}

// The board's pins after a GPIO change: the EEPROM on PB0 (CS), PB1 (clock), PE2 (data in), PE3 (data out).
void WindermereMachine::pins() {
    revoEepromPins(soc, eeprom);
}

void WindermereMachine::updateLines() {
    const bool irq = soc.intc.irq(), fiq = soc.intc.fiq();
    if (irq != irqLine) { cpuIrq(cpuCore, false, irq); irqLine = irq; }
    if (fiq != fiqLine) { cpuIrq(cpuCore, true, fiq); fiqLine = fiq; }
}

void WindermereMachine::catchUp() {
    const uint64_t done = cpuCyclesInProgress(cpuCore);
    if (done > batchAdvanced) {
        advance(done - batchAdvanced);
        batchAdvanced = done;
    }
}

// Moves every clock domain on by clocks at the CPU clock as it is now.
void WindermereMachine::advance(uint64_t clocks) {
    const uint64_t hz = soc.cpuHz();
    if (!clocks) return;
    cycleCount += clocks;
    const uint64_t ns = mulDiv(clocks, 1000000000, hz, nsRest);
    elapsedNs += ns;
    const uint64_t t512k = mulDiv(clocks, hz512k, hz, rest512k);
    const uint64_t t2k = mulDiv(clocks, hz2k, hz, rest2k);
    const uint64_t t32k = mulDiv(clocks, hz32k, hz, rest32k);
    soc.advance(t512k, t2k, t32k);
    eeprom.advance(ns);
    revoEepromSample(soc, eeprom);
    updateLines();
}

// CPU clocks to the next timer underflow, tick or second, UINT64_MAX with none due.
uint64_t WindermereMachine::cyclesToEvent() const {
    const uint64_t hz = soc.cpuHz();
    uint64_t best = UINT64_MAX;
    auto consider = [&](uint64_t ticks, uint64_t domainHz, uint64_t rest) {
        if (ticks == UINT64_MAX) return;
        // Clocks c with (c * domainHz + rest) / hz >= ticks.
        const __uint128_t need = __uint128_t(ticks) * hz;
        const uint64_t c = need <= rest ? 1 : uint64_t((need - rest + domainHz - 1) / domainHz);
        best = std::min(best, std::max<uint64_t>(c, 1));
    };
    for (const WinTimer& t : soc.timers) {
        if (!t.enabled()) continue;
        if (t.fastClock()) consider(t.ticksToEvent(), hz512k, rest512k);
        else consider(t.ticksToEvent(), hz2k, rest2k);
    }
    consider(soc.rtc.ticksToEvent(), hz32k, rest32k);
    return best;
}

void WindermereMachine::step(uint64_t clocks) {
    batchAdvanced = 0;
    const uint32_t ran = cpuCycleAnyKind(cpuCore, uint32_t(std::max<uint64_t>(clocks, 1)));
    const uint64_t total = ran ? ran : 1;
    advance(total - std::min(total, batchAdvanced));
    batchAdvanced = 0;
    if (undefinedPending && stopped.stop == WinStop::running) {
        stopped.stop = WinStop::undefined;
        stopped.pc = undefinedPc;
        stopped.value = undefinedInstr;
    }
    undefinedPending = false;
    if (soc.haltRequested) {
        soc.haltRequested = false;
        halt = true;
    }
    if (soc.standbyRequested) {
        soc.standbyRequested = false;
        standby = true;
    }
}

WinStop WindermereMachine::run(uint64_t clocks) {
    if (stopped.stop == WinStop::budget) stopped.stop = WinStop::running;
    if (stopped.stop != WinStop::running) return stopped.stop;
    const uint64_t target = cycleCount + clocks;
    while (stopped.stop == WinStop::running) {
        if (cycleCount >= target) {
            stopped.stop = WinStop::budget;
            break;
        }
        // HALT and standby: time goes on to the next event; any interrupt INTENS lets through ends them.
        // ASSUMPTION "Windermere standby": every clock domain runs on in standby as in HALT (EKern stops
        // TC1 and TC2 first), and the same interrupts end it.
        if (halt || standby) {
            if (soc.intc.status()) {
                halt = standby = false;
                continue;
            }
            uint64_t skip = cyclesToEvent();
            if (skip == UINT64_MAX) {
                stopped.stop = WinStop::idleNoWake;
                stopped.pc = pc();
                break;
            }
            skip = std::min(skip, target - cycleCount);
            idleCount += skip;
            advance(skip);
            continue;
        }
        const uint64_t n = history.empty() ? std::min<uint64_t>({batch, cyclesToEvent(), target - cycleCount}) : 1;
        const uint32_t stepPc = pc();
        if (!history.empty()) {
            history[historyNext] = stepPc;
            historyNext = (historyNext + 1) % history.size();
        }
        step(n);
        if (!history.empty() && stepHook) stepHook(stepPc);
    }
    return stopped.stop;
}

// Machine state in machine_state_archive.h's container. Sections: identity, the CPU as cpuArm920CaptureState
// keeps it (registers, CP15 and TLB, the instruction continuation after an MMU switch), the ARM710T cost
// model, DRAM, the Windermere blocks, the EEPROM and the machine's own inputs, counts and clock remainders.
namespace {
    constexpr uint32_t winStateRevision = 1;
    constexpr uint32_t secIdentity = stateFourcc("WINI"), secCpu = stateFourcc("CPU "), secIcache = stateFourcc("ICAC"),
                       secTlb = stateFourcc("TLB "), secCost = stateFourcc("C710"), secDram = stateFourcc("DRAM"),
                       secBlocks = stateFourcc("BLKS"), secEeprom = stateFourcc("EEPR"), secMachine = stateFourcc("MACH");
    constexpr uint64_t winLayout =
        stateLayoutMix(stateLayoutMix(0xcbf29ce484222325ull, 0x57494e44), WindermereMachine::stateVersion);

    struct MachineFields {
        uint64_t counts[9]{};
        bool flags[5]{};
        uint8_t matrix[8]{};
        uint16_t touch[2]{};
        uint32_t contrast = 0;
        template <class A> void state(A& a) {
            for (auto& c : counts) a.Do64(c);
            for (auto& f : flags) a.DoBool(f);
            a.DoBuffer(matrix, sizeof matrix).DoBuffer16(touch, 2).Do32(contrast);
            bool rows = true;
            for (uint8_t m : matrix) rows &= m < 0x80;
            a.Require(rows && touch[0] < 4096 && touch[1] < 4096, "inputs");
        }
    };
}

bool WindermereMachine::saveState(std::vector<uint8_t>& out, std::string& why) {
    if (stopped.stop != WinStop::running && stopped.stop != WinStop::budget) {
        why = "the machine has stopped";
        return false;
    }
    auto cpu = std::make_unique<Arm920SavedState>();
    Arm710CostState costState;
    if (!cpuArm920CaptureState(cpuCore, *cpu) || !cpuArm710CostCapture(cpuCore, costState)) {
        why = "the CPU isn't between instructions";
        return false;
    }
    cpuDropTranslatedCode(cpuCore);
    StateContainerWriter file(out, winStateRevision, winLayout, 0);
    {
        auto a = file.begin(secIdentity, stateVersion);
        uint32_t ram = options.ramBytes, chip = options.romChipBytes, rom = romCrc;
        a.Fixed32(ram).Fixed32(chip).Fixed32(rom);
        file.end();
    }
    { auto a = file.begin(secCpu, Arm920SavedState::stateVersion); cpu->stateCpu(a); file.end(); }
    { auto a = file.begin(secIcache, Arm920SavedState::stateVersion); cpu->stateIcache(a); file.end(); }
    { auto a = file.begin(secTlb, Arm920SavedState::stateVersion); cpu->stateTlb(a); file.end(); }
    { auto a = file.begin(secCost, Arm710CostState::stateVersion); costState.state(a); file.end(); }
    { auto a = file.begin(secDram, stateVersion); a.DoBuffer(ramBuffer, options.ramBytes); file.end(); }
    { auto a = file.begin(secBlocks, stateVersion); soc.state(a); file.end(); }
    {
        auto a = file.begin(secEeprom, stateVersion);
        Microwire64x16::State e = eeprom.saved();
        RevoEeprom::state(a, e);
        file.end();
    }
    {
        auto a = file.begin(secMachine, stateVersion);
        MachineFields f{{cycleCount, idleCount, elapsedNs, batchAdvanced, nsRest, rest512k, rest2k, rest32k,
                         emptyBankAccesses},
                        {irqLine, fiqLine, halt, standby, pen}};
        std::memcpy(f.matrix, matrix, sizeof matrix);
        f.touch[0] = touchRaw[0];
        f.touch[1] = touchRaw[1];
        f.contrast = uint32_t(userContrast);
        f.state(a);
        file.end();
    }
    file.finish();
    return true;
}

bool WindermereMachine::loadState(const uint8_t* data, size_t size, std::string& why) {
    StateContainerReader file;
    if (!data || file.open(data, size) != StateContainerError::ok) {
        why = "not a saved Windermere machine, or a damaged one";
        return false;
    }
    if (file.coreRevision != winStateRevision || file.layoutFingerprint != winLayout) {
        why = "saved by another version of Frond's Windermere machine";
        return false;
    }
    auto open = [&](uint32_t fourcc, uint32_t version, StateReader& reader) {
        const auto* section = file.find(fourcc);
        if (!section || section->version != version) return false;
        reader = file.reader(*section);
        return true;
    };
    auto done = [&](StateReader& a, const char* what) {
        if (a.complete()) return true;
        why = std::string("the saved ") + what + (a.fixedMismatch() ? " was made for another machine" : " doesn't fit");
        return false;
    };
    StateReader a(nullptr, 0);
    if (!open(secIdentity, stateVersion, a)) { why = "not a saved Windermere machine"; return false; }
    uint32_t ram = options.ramBytes, chip = options.romChipBytes, rom = romCrc;
    a.Fixed32(ram).Fixed32(chip).Fixed32(rom);
    if (!done(a, "machine")) return false;

    auto cpu = std::make_unique<Arm920SavedState>();
    Arm710CostState costState;
    if (!cpuArm920CaptureState(cpuCore, *cpu) || !cpuArm710CostCapture(cpuCore, costState)) {
        why = "the CPU isn't between instructions";
        return false;
    }
    struct Part { uint32_t fourcc; void (Arm920SavedState::*list)(StateReader&); const char* name; };
    const Part parts[] = {{secCpu, &Arm920SavedState::stateCpu<StateReader>, "CPU"},
                          {secIcache, &Arm920SavedState::stateIcache<StateReader>, "fetch continuation"},
                          {secTlb, &Arm920SavedState::stateTlb<StateReader>, "TLB"}};
    for (const auto& part : parts) {
        if (!open(part.fourcc, Arm920SavedState::stateVersion, a)) { why = std::string("no saved ") + part.name; return false; }
        ((*cpu).*part.list)(a);
        if (!done(a, part.name)) return false;
    }
    // The ARM710T has no I-cache or data cache of its own; a state with either on isn't this CPU's.
    if (cpu->icacheEnabled || cpu->waiting || !cpuArm920StateFits(cpuCore, *cpu)) {
        why = "the saved CPU doesn't fit this one";
        return false;
    }
    if (!open(secCost, Arm710CostState::stateVersion, a)) { why = "no saved cost model"; return false; }
    costState.state(a);
    if (!done(a, "cost model")) return false;

    if (!open(secDram, stateVersion, a)) { why = "no saved DRAM"; return false; }
    std::vector<uint8_t> dram(options.ramBytes);
    a.DoBuffer(dram.data(), dram.size());
    if (!done(a, "DRAM")) return false;

    Windermere blocks;
    if (!open(secBlocks, stateVersion, a)) { why = "no saved blocks"; return false; }
    blocks.state(a);
    if (!done(a, "blocks")) return false;

    Microwire64x16::State chipState{};
    if (!open(secEeprom, stateVersion, a)) { why = "no saved EEPROM"; return false; }
    RevoEeprom::state(a, chipState);
    if (!done(a, "EEPROM")) return false;

    MachineFields f;
    if (!open(secMachine, stateVersion, a)) { why = "no saved machine counts"; return false; }
    f.state(a);
    if (!done(a, "machine counts")) return false;
    const int contrastOffset = int32_t(f.contrast);
    if (contrastOffset < -31 || contrastOffset > 31) { why = "the saved contrast doesn't fit"; return false; }

    // Nothing from here on can fail. No cpuIrq call: the CPU's saved lines match irqLine and fiqLine.
    cpuArm920ApplyState(cpuCore, *cpu);
    cpuArm710CostApply(cpuCore, costState);
    std::memcpy(ramBuffer, dram.data(), dram.size());
    {
        // The registers only; the callbacks stay this machine's.
        std::vector<uint8_t> bytes;
        StateWriter w(bytes);
        blocks.state(w);
        StateReader r(bytes.data(), bytes.size());
        soc.state(r);
    }
    eeprom.restore(chipState);
    uint64_t* targets[] = {&cycleCount, &idleCount, &elapsedNs, &batchAdvanced, &nsRest, &rest512k, &rest2k,
                           &rest32k, &emptyBankAccesses};
    for (size_t i = 0; i < std::size(targets); ++i) *targets[i] = f.counts[i];
    irqLine = f.flags[0];
    fiqLine = f.flags[1];
    halt = f.flags[2];
    standby = f.flags[3];
    pen = f.flags[4];
    std::memcpy(matrix, f.matrix, sizeof matrix);
    touchRaw[0] = f.touch[0];
    touchRaw[1] = f.touch[1];
    userContrast = contrastOffset;
    stopped = {};
    undefinedPending = false;
    cpuDropTranslatedCode(cpuCore);
    return true;
}
