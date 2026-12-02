#include "s3c2442_machine.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "CPU.h"
#include "MMU.h"
#include "RAM.h"
#include "arm920_state.h"
#include "machine_state_archive.h"
#include "mem.h"
#include "memory_buffer.h"
#include "pace_patch.h"
#include "patch_dispatch.h"
#include "system_state.h"
#include "vSD.h"

namespace {
    constexpr uint32_t sdramBase = 0x30000000, bank6Size = 0x08000000, z22BootSram = 0xa0000000;
    // Most instructions one interpreter call runs, so timers and interrupts are seen this often.
    constexpr uint32_t batch = 64;
    // Most instructions one Fast span runs between looks at the clocks; events end spans before this.
    constexpr uint32_t fastSpan = 1u << 22;
    // ASSUMPTION "IRQ after an SFR write": an interrupt that an SFR write raises (an unmask with a request
    // pending) reaches the CPU at least this many instructions after the write, for the store through the
    // bus and the interrupt controller's synchronisers; Frond holds it to the end of the batch the write is
    // in. ser2410 unmasks TXD0 and sets its own transmit flag in the next instruction, and its interrupt
    // thread sees nothing to do if the IRQ comes in between.
    constexpr uint64_t irqWriteLatency = 2;
    // CLKCON's IIS clock enable.
    constexpr uint32_t iisClock = 1u << 17;

    // SFR blocks the machine doesn't model yet, by base, for the refusal text.
    struct Unmodelled { uint32_t base; const char* name; };
    constexpr Unmodelled unmodelled[] = {
        {0x49000000, "USB host"}, {0x4f000000, "camera interface"},
        {0x59000000, "SPI"}, {0x5b000000, "AC97"},
    };

    uint64_t mulDiv(uint64_t a, uint64_t b, uint64_t c, uint64_t& rest) {
        const __uint128_t total = __uint128_t(a) * b + rest;
        if (total <= UINT64_MAX) {
            const uint64_t narrow = uint64_t(total);
            rest = narrow % c;
            return narrow / c;
        }
        rest = uint64_t(total % c);
        return uint64_t(total / c);
    }
}

std::unique_ptr<S3c2442Machine> S3c2442Machine::create(const S3c2442Options& options, std::string& error) {
    if (options.ramBytes == 0 || bank6Size % options.ramBytes || options.ramBytes % MEMORY_BUFFER_GRANULARITY) {
        error = "SDRAM size must divide bank 6 (128 MB)";
        return nullptr;
    }
    if (!cpuSetFastEngine(false)) {
        error = "the interpreter could not be picked";
        return nullptr;
    }
    std::unique_ptr<S3c2442Machine> m(new S3c2442Machine(options));
    m->mem = memInit();
    // uARM has no teardown for the bus, RAM regions or CPU, which live as long as the process, as with the
    // other machines; the destructor gives back the SDRAM, the only large part.
    MemoryBuffer& buffer = m->ramMemory;
    if (!memoryBufferAllocate(&buffer, options.ramBytes)) {
        error = "SDRAM could not be allocated";
        return nullptr;
    }
    m->ramBuffer = buffer.buffer;
    // The SDRAM repeats through bank 6, as its upper address lines aren't wired.
    for (uint32_t i = 0; i < bank6Size / options.ramBytes && i < 4; ++i) {
        m->ram[i] = ramInit(m->mem, nullptr, sdramBase + i * options.ramBytes, options.ramBytes, &buffer, i == 0);
        ramSetNoFramebuffer(m->ram[i]);
    }
    const uint32_t ramEnd = sdramBase + std::min<uint32_t>(4, bank6Size / options.ramBytes) * options.ramBytes;
    if (!memRegionAdd(m->mem, 0, sdramBase, access, m.get()) ||
        !memRegionAdd(m->mem, ramEnd, 0xffffffff - ramEnd, access, m.get())) {
        error = "the SFR space could not be mapped";
        return nullptr;
    }
    auto* patches = initPatchDispatch();
    m->cpuCore = cpuInit(0, m->mem, ARM_MEMORY_SYSTEM_MMU, false, false, -1, 0, 0, patches, new PacePatch{},
                         createSystemState(), ArmCpuModel::arm920t);
    if (!m->cpuCore) {
        error = "the ARM920T could not be made";
        return nullptr;
    }
    patchDispatchSetCpu(patches, m->cpuCore);
    if (options.s3c2410) mmuSetArm920Z22BootCompatibility(cpuGetMMU(m->cpuCore), true);
    // Fast keys code and table watches by the first copy of the SDRAM (leanPage folds the copies onto one buffer).
    cpuArm920SetRamMirror(m->cpuCore, sdramBase, options.ramBytes, sdramBase + bank6Size);
    cpuArm920EnableWait(m->cpuCore);
    cpuArm920SetMemoryCheck(m->cpuCore, cacheCheck, m.get());
    cpuSetUndefinedHook(m->cpuCore, undefinedTaken, m.get());
    // Windows CE's demand paging takes data aborts all the time.
    cpuSetAbortLogLimit(m->cpuCore, true);
    return m;
}

S3c2442Machine::S3c2442Machine(const S3c2442Options& options)
    : clock(options.crystal, options.s3c2410), usbDevice(options.s3c2410), nand(options.s3c2410), options(options) {
    intc.reset();
    clock.reset();
    memory.reset();
    pwm.reset();
    watchdog.reset();
    rtc.binaryYear = options.rtcBinaryYear;
    rtc.reset(options.rtcStart);
    sdi.reset();
    usbDevice.reset();
    adc.reset();
    dma.reset();
    iis.reset();
    iic.reset();
    gpio.reset(options.chipId, options.resetCause);
    for (unsigned p = 0; p < S3cGpio::ports; ++p) gpio.input[p] = options.pinLevels[p] & S3cGpio::pinMask(S3cGpio::Port(p));
    for (auto& u : uarts) {
        u.reset();
        u.sink = [this](unsigned channel, uint8_t byte) { if (uartSink) uartSink(channel, byte); };
    }
    lcd.reset();
    nand.reset();
    std::memset(steppingstone, 0, sizeof steppingstone);
    iic.device = &codec;
    wifi.airSend = [this](const uint8_t* f, size_t n, unsigned ch, uint64_t now) {
        if (accessPointOn) accessPoint.stationFrame(f, n, ch, now);
    };
    wifi.airTuned = [this](unsigned ch, uint64_t now) { if (accessPointOn) accessPoint.tuned(ch, now); };
    accessPoint.toStation = [this](const uint8_t* f, size_t n, unsigned ch, uint64_t now) {
        return wifi.airReceive(f, n, ch, now);
    };
    accessPoint.ethernetOut = [this](const uint8_t* f, size_t n) { if (wifiEthernetOut) wifiEthernetOut(f, n); };
    if (const char* v = std::getenv("FROND_DELAY_SKIP")) delaySkip = std::strcmp(v, "0") != 0;
    // FROND_ACX_TRACE=1 traces the chip's firmware side, 2 every register access too.
    if (const char* t = std::getenv("FROND_ACX_TRACE")) {
        wifiBusTrace = std::atoi(t) >= 2;
        wifi.trace = [this](const std::string& line) {
            std::fprintf(stderr, "ACX %.6f %s\n", elapsedNs / 1e9, line.c_str());
        };
    }
    // DMA units: SDRAM (repeating through bank 6) and the IIS FIFO. ASSUMPTION "IIS word DMA": a word to or
    // from IISFIFO is two halfwords, the low one first.
    dma.bus = [this](uint32_t pa, unsigned size, bool write, uint32_t& value) {
        if (pa >= sdramBase && uint64_t(pa) + size <= uint64_t(sdramBase) + bank6Size) {
            const uint32_t at = (pa - sdramBase) % this->options.ramBytes;
            if (at + size > this->options.ramBytes) return false;
            if (write) {
                std::memcpy(ramBuffer + at, &value, size);
                // Fast: drops translated and decoded code the write lands on, as a CPU store does.
                if (fastOn) cpuArm920LeanStoredBytes(cpuCore, sdramBase + at, size);
            } else {
                value = 0;
                std::memcpy(&value, ramBuffer + at, size);
            }
            return true;
        }
        if ((pa & ~3u) == 0x5a000040) {
            if (write) sdi.fifoWrite(size, value);
            else value = sdi.fifoRead(size);
            return true;
        }
        if ((pa & ~3u) != 0x55000010 || size == 1) return false;
        if (write) {
            iis.push(uint16_t(value));
            if (size == 4) iis.push(uint16_t(value >> 16));
        } else {
            value = iis.pop();
            if (size == 4) value |= uint32_t(iis.pop()) << 16;
        }
        return true;
    };
}

S3c2442Machine::~S3c2442Machine() {
    cpuDropJit(cpuCore);
    // The CPU's RAM regions point into this buffer.
    if (ramMemory.buffer) memoryBufferRelease(&ramMemory);
}

bool S3c2442Machine::loadRam(uint32_t physical, const uint8_t* data, size_t size) {
    if (physical < sdramBase || uint64_t(physical) + size > uint64_t(sdramBase) + options.ramBytes) return false;
    std::memcpy(ramBuffer + (physical - sdramBase), data, size);
    return true;
}

void S3c2442Machine::start(uint32_t pc) {
    cpuReset(cpuCore, pc);
    stopped = {};
    undefinedPending = false;
}

// An undefined instruction stops the run, as the CPU also takes one for forms it doesn't model. Two are
// the guest's own and go to its handler, as on the real ARM920T: VFP (coprocessors 10 and 11), which the
// kernel probes for and the chip doesn't have, and Windows CE's breakpoint 0xe6000010 (DebugBreak), which
// the kernel takes as a breakpoint exception. The first other one in a batch is the one reported.
void S3c2442Machine::undefinedTaken(void* context, uint32_t pc, uint32_t instr) {
    auto& m = *static_cast<S3c2442Machine*>(context);
    const bool coprocessor = ((instr >> 24) & 0xf) == 0xe || ((instr >> 25) & 7) == 6;
    const bool vfpProbe = instr && coprocessor && ((instr >> 9) & 7) == 5;
    if (vfpProbe) { ++m.vfpProbes; return; }
    if (instr == 0xe6000010) { ++m.breakpoints; return; }
    if (m.undefinedPending) return;
    m.undefinedPending = true;
    m.undefinedStopPc = pc;
    m.undefinedStopInstr = instr;
}

uint32_t S3c2442Machine::pc() const { return cpuGetRegisters(cpuCore)[15]; }

bool S3c2442Machine::refuse(uint32_t address, unsigned size, bool write, uint32_t value, const std::string& text) {
    if (stopped.stop == S3c2442Stop::running || stopped.stop == S3c2442Stop::budget) {
        stopped.stop = S3c2442Stop::refused;
        stopped.pc = cpuGetCurInstrPC(cpuCore);
        stopped.address = address;
        stopped.size = uint8_t(size);
        stopped.write = write;
        stopped.value = value;
        stopped.text = text;
    }
    return false;
}

std::string S3c2442Machine::stopText() const {
    char line[256];
    switch (stopped.stop) {
        case S3c2442Stop::pcStop: return "host call stop";
        case S3c2442Stop::running: return "running";
        case S3c2442Stop::budget: return "instruction budget reached";
        case S3c2442Stop::refused:
            std::snprintf(line, sizeof line, "refused %u-byte %s at %08x%s, pc %08x: ", stopped.size,
                          stopped.write ? "write" : "read", stopped.address,
                          stopped.write ? (" of " + [&] { char v[16]; std::snprintf(v, sizeof v, "%08x", stopped.value); return std::string(v); }()).c_str() : "",
                          stopped.pc);
            return line + stopped.text;
        case S3c2442Stop::watchdogReset: return "the watchdog ran out with its reset on";
        case S3c2442Stop::powerOff: return "CLKCON POWER_OFF set";
        case S3c2442Stop::idleNoWake: return "idle with no interrupt that can come";
        case S3c2442Stop::undefined:
            std::snprintf(line, sizeof line, "undefined instruction %08x at %08x (or a form the CPU doesn't model)",
                          stopped.value, stopped.pc);
            return line;
        case S3c2442Stop::dataCache:
            std::snprintf(line, sizeof line, "cacheable access to %08x, which isn't memory, pc %08x", stopped.address, stopped.pc);
            return line;
    }
    return "?";
}

// What the ARM920T's data cache may fill from or write back to: SDRAM and the steppingstone (an SRAM),
// never an SFR.
bool S3c2442Machine::cacheCheck(void* context, uint32_t address, uint32_t size, bool write) {
    auto& m = *static_cast<S3c2442Machine*>(context);
    if (address < 0x08000000) return (address & (sizeof m.steppingstone - 1)) + size <= sizeof m.steppingstone;
    if (m.options.s3c2410 && address >= z22BootSram && address - z22BootSram < m.bootSram.size())
        return size <= m.bootSram.size() - (address - z22BootSram);
    return memIsBufferRange(m.mem, address, size, write);
}

bool S3c2442Machine::access(void* context, uint32_t address, uint_fast8_t size, bool write, void* data) {
    auto& m = *static_cast<S3c2442Machine*>(context);
    // The steppingstone, the 4 KB SRAM at 0 when booting from NAND. ASSUMPTION "steppingstone mirrored in
    // bank 0": it repeats through nGCS0's 128 MB, as the bank decodes only its low 12 address bits. A
    // driver in device.exe reads a pointer at 0x001ffffc.
    if (address < 0x08000000) {
        const uint32_t at = address & (sizeof m.steppingstone - 1);
        if (at + size > sizeof m.steppingstone) return m.refuse(address, size, write, 0, "steppingstone overrun");
        if (write) std::memcpy(m.steppingstone + at, data, size);
        else std::memcpy(data, m.steppingstone + at, size);
        return true;
    }
    // The Z22 boot stages use a separate 2 KiB SRAM at 0xa0000000.
    if (m.options.s3c2410 && address >= z22BootSram && address - z22BootSram < m.bootSram.size()) {
        const uint32_t at = address - z22BootSram;
        if (size > m.bootSram.size() - at) return m.refuse(address, size, write, 0, "boot SRAM overrun");
        if (write) std::memcpy(m.bootSram.data() + at, data, size);
        else std::memcpy(data, m.bootSram.data() + at, size);
        return true;
    }
    if (size != 1 && size != 2 && size != 4)
        return m.refuse(address, size, write, 0, "SFR access wider than a word");
    if (address & (size - 1)) return m.refuse(address, size, write, 0, "unaligned SFR access");
    uint32_t value = 0;
    if (write) std::memcpy(&value, data, size);
    if (!m.mmio(address, size, write, value)) return false;
    if (!write) std::memcpy(data, &value, size);
    if (m.mmioTrace) m.mmioTrace(cpuGetCurInstrPC(m.cpuCore), address, size, write, value);
    return true;
}

// One SFR access. A read of less than a word reads the word and takes its part, except where the
// register's own width matters (the NAND data port and the UART receive buffer). A write of less than a
// word only goes to the registers that are bytes: UART transmit, the RTC and the NAND ports.
bool S3c2442Machine::mmio(uint32_t address, unsigned size, bool write, uint32_t& value) {
    const uint32_t base = address & 0xff000000, offset = address & 0x00ffffff;
    const unsigned shift = (address & 3) * 8;
    const uint32_t word = offset & ~3u;
    S3cAccess result = S3cAccess::unknown;
    const char* name = nullptr;
    const char* detail = nullptr;
    bool byteRegister = false;
    uint32_t got = 0;

    auto readWord = [&](auto&& reader) {
        result = reader(word, got);
        value = size == 4 ? got : (got >> shift) & ((1u << (8 * size)) - 1);
    };
    // The SFRs see the time at the instruction doing the access, and the run goes on from the instruction
    // after it, as the access may have moved the next event. Both engines run the same way: Fast's
    // translated code never makes SFR accesses, the interpreter does them (S3c2442Machine::run).
    catchUp();
    cpuSetSlowPath(cpuCore, SLOW_PATH_REASON_RESCHEDULE);
    sfrAccessed = true;

    if ((address & 0xf8000000) == 0x28000000) {
        // nGCS5, the debug board on a development unit (LEDs at 0x28000000, a chip eboot probes at
        // 0x2a000e60). Nothing is there on a retail one. ASSUMPTION "nGCS5 empty bus": reads give 0xff,
        // which eboot's probe takes as no board.
        if (!options.debugBoardEmpty)
            return refuse(address, size, write, value, "nGCS5 debug board access");
        if (write) debugWriteSeen = true;
        else value = size == 4 ? ~0u : (1u << (8 * size)) - 1;
        return true;
    }
    if ((address & 0xf8000000) == 0x20000000) {
        // nGCS4, the TI ACX100 Wi-Fi MAC. ASSUMPTION "Wi-Fi empty bus": unpowered or in reset, reads give all
        // ones and writes are dropped (a powered chip sees byte accesses as byte lanes of its 16-bit bus), so tiacxwln finds no chip.
        ++wifiAccesses;
        if (wifiLive() && size <= 4) {
            if (write) wifi.write(address & 0xffff, size, value, elapsedNs);
            else value = wifi.read(address & 0xffff, size, elapsedNs);
            if (wifiBusTrace && (address & 0xfffc) != 0x18)
                std::fprintf(stderr, "ACX bus %c %04x/%u %08x pc %08x\n", write ? 'W' : 'R', address & 0xffff, size, value,
                             cpuGetCurInstrPC(cpuCore));
            wifiService();
            return true;
        }
        if (!options.wifiBusEmpty) return refuse(address, size, write, value, "nGCS4 Wi-Fi access");
        if (!write) value = size == 4 ? ~0u : (1u << (8 * size)) - 1;
        if (wifiBusTrace)
            std::fprintf(stderr, "ACX empty bus %c %08x/%u pc %08x GPCCON %08x GPCDAT %08x GPACON %08x GPADAT %08x\n",
                         write ? 'W' : 'R', address, size, cpuGetCurInstrPC(cpuCore), gpio.con[S3cGpio::c],
                         gpio.dat[S3cGpio::c], gpio.con[S3cGpio::a], gpio.dat[S3cGpio::a]);
        return true;
    }
    switch (base) {
        case 0x48000000:
            name = "memory controller";
            if (write) result = size == 4 ? memory.write(offset, value) : S3cAccess::unsupported;
            else readWord([&](uint32_t o, uint32_t& v) { return memory.read(o, v); });
            break;
        case 0x4a000000:
            name = "interrupt controller";
            if (write) result = size == 4 ? intc.write(offset, value) : S3cAccess::unsupported;
            else readWord([&](uint32_t o, uint32_t& v) { return intc.read(o, v); });
            break;
        case 0x4c000000:
            name = "clock and power";
            if (write) result = size == 4 ? clock.write(offset, value) : S3cAccess::unsupported;
            else readWord([&](uint32_t o, uint32_t& v) { return clock.read(o, v); });
            if (write && result == S3cAccess::ok) usbPins();
            if (write && result == S3cAccess::ok && clock.powerOff()) {
                // Sleep mode from the next instruction: the interpreter call ends here (RESCHEDULE above).
                sleeping = true;
                ++sleeps;
            }
            break;
        case 0x4d000000:
            name = "LCD controller";
            if (write) result = size == 4 ? lcd.write(offset, value, intc) : S3cAccess::unsupported;
            else if (options.s3c2410 && word == 0x68) {
                // The Z22 TPL tests this reserved LCD address before enabling the panel.
                value = 0;
                result = S3cAccess::ok;
            } else readWord([&](uint32_t o, uint32_t& v) { return lcd.read(o, v); });
            if (result == S3cAccess::unsupported && write && offset == 0x5c) detail = "LCD FIFO interrupt unmasked (not modelled)";
            break;
        case 0x4e000000:
            name = "NAND controller";
            byteRegister = true;
            if (write) {
                result = (address & 3) ? S3cAccess::unsupported : nand.write(offset, size, value, intc);
                if (options.s3c2410 && offset == 8) nandAddressed = true;
            } else if (word == nand.dataRegister()) result = nand.read(offset, size, value);
            else readWord([&](uint32_t o, uint32_t& v) { return nand.read(o, 4, v); });
            if (result == S3cAccess::unsupported) detail = nand.refusal;
            break;
        case 0x50000000: {
            if (offset >= 0xc000) break;
            auto& uart = uarts[offset >> 14];
            const uint32_t o = offset & 0x3fff, w = o & ~3u;
            name = "UART";
            if (write) {
                if (size == 4 || w == 0x20) result = uart.write(w, value, intc);
                else result = S3cAccess::unsupported;
            } else if (w == 0x24) {
                result = uart.read(w, got, intc);
                value = got & 0xff;
            } else {
                result = uart.read(w, got, intc);
                value = size == 4 ? got : (got >> shift) & ((1u << (8 * size)) - 1);
            }
            break;
        }
        case 0x51000000:
            name = "PWM timers";
            if (write) result = size == 4 ? pwm.write(offset, value) : S3cAccess::unsupported;
            else readWord([&](uint32_t o, uint32_t& v) { return pwm.read(o, v); });
            break;
        case 0x53000000:
            name = "watchdog";
            if (write) result = size == 4 ? watchdog.write(offset, value) : S3cAccess::unsupported;
            else readWord([&](uint32_t o, uint32_t& v) { return watchdog.read(o, v); });
            break;
        case 0x56000000:
            name = "GPIO";
            if (write) result = size == 4 ? gpio.write(offset, value, intc) : S3cAccess::unsupported;
            else readWord([&](uint32_t o, uint32_t& v) { return gpio.read(o, v); });
            if (write && result == S3cAccess::ok) {
                codecPins();
                sdPowerPins();
                wifiPins();
                usbPins();
            }
            break;
        case 0x52000000:
            name = "USB device";
            // The S3C2410 USB register byte is on the low lane. Palm OS writes bytes to the FIFO.
            byteRegister = options.s3c2410;
            if (write) result = size == 4 || (byteRegister && size == 1 && offset == word)
                                    ? usbDevice.write(offset, value) : S3cAccess::unsupported;
            else readWord([&](uint32_t o, uint32_t& v) { return usbDevice.read(o, v); });
            intc.level(s3cIrq::usbd, usbDevice.irq());
            if (usbDevice.hostVisible(write ? offset : word, write)) {
                if (usbPortNotify) usbPortNotify(usbPortNotifyContext);
                if (usbNotify) usbNotify();
            }
            break;
        case 0x58000000:
            name = "ADC and touch screen";
            if (write) result = size == 4 ? adc.write(offset, value, intc) : S3cAccess::unsupported;
            else readWord([&](uint32_t o, uint32_t& v) { return adc.read(o, v); });
            break;
        case 0x4b000000:
            name = "DMA";
            if (write) {
                result = size == 4 ? dma.write(offset, value) : S3cAccess::unsupported;
                if (result == S3cAccess::unsupported && size == 4) detail = "software-triggered DMA isn't modelled yet";
            } else readWord([&](uint32_t o, uint32_t& v) { return dma.read(o, v); });
            if (result == S3cAccess::ok && write) {
                pumpAudioDma();
                sdiService();
            }
            break;
        case 0x54000000:
            name = "IIC";
            if (write) result = size == 4 ? iic.write(offset, value) : S3cAccess::unsupported;
            else readWord([&](uint32_t o, uint32_t& v) { return iic.read(o, v); });
            break;
        case 0x55000000:
            name = "IIS";
            // IISFIFO is a halfword register; the others take words.
            if (write) result = size == 4 || (size == 2 && offset == 0x10) ? iis.write(offset, value) : S3cAccess::unsupported;
            else readWord([&](uint32_t o, uint32_t& v) { return iis.read(o, v); });
            if (result == S3cAccess::ok) pumpAudioDma();
            break;
        case 0x5a000000:
            name = "SD interface";
            // SDIDAT takes bytes, halfwords and words; the other registers words.
            if (word == 0x40) result = write ? sdi.write(offset, value, size) : sdi.read(offset, size, value);
            else if (write) result = sdi.write(offset, value, size);
            else readWord([&](uint32_t o, uint32_t& v) { return sdi.read(o, 4, v); });
            if (result == S3cAccess::ok) sdiService();
            break;
        case 0x57000000:
            name = "RTC";
            byteRegister = true;
            if (write) result = (address & 3) ? S3cAccess::unsupported : rtc.write(offset, value & (size == 4 ? ~0u : (1u << (8 * size)) - 1));
            else readWord([&](uint32_t o, uint32_t& v) { return rtc.read(o, v); });
            break;
    }
    if (result == S3cAccess::ok) {
        // Reads change levels too, such as URXH draining the receive FIFO.
        updateLines(write);
        return true;
    }
    std::string text;
    if (!name) {
        for (const auto& u : unmodelled)
            if (u.base == base) name = u.name;
        text = name ? std::string(name) + " isn't modelled yet" : "nothing is mapped there in the machine";
    } else if (result == S3cAccess::unsupported && !detail && write && size != 4 && !byteRegister) {
        text = std::string(name) + ": byte or halfword write to a word register";
    } else {
        text = std::string(name) + (result == S3cAccess::unknown ? ": unknown register" : ": ") + (detail ? detail : "");
        if (result == S3cAccess::unsupported && !detail) text += "value or mode not modelled";
    }
    return refuse(address, size, write, value, text);
}

void S3c2442Machine::setPin(S3cGpio::Port port, unsigned bit, bool level) {
    gpio.setInputs(port, 1u << bit, level ? 1u << bit : 0, intc);
    updateLines();
}

void S3c2442Machine::setUsbVbus(bool on, bool powerOnly) {
    const auto port = options.usbSensePort;
    const auto bit = options.usbSenseBit;
    const bool detected = ((gpio.input[port] >> bit) & 1) == options.usbSenseActiveHigh;
    const bool had = usbVbusOn || (!powerOnly && detected);
    usbVbusOn = on;
    setPin(port, bit, (on || powerOnly) == options.usbSenseActiveHigh);
    // ASSUMPTION "rx1950 suspend on cable out": with the cable out the bus goes quiet and the device controller
    // sees suspend. WM5's driver (sc2440usbfn.dll, the cable thread at 0x176a50c) turns the D+ pull-up off,
    // waits 500 ms and then reads USB_INT_REG for it; only SUSPEND_INT tells the USB function layer the host has
    // gone, so without it ActiveSync stays connected. Also after a load, when the state had the cable in.
    if (had && !on) {
        usbVbusOffNs = nanoseconds();
        usbDevice.busSuspend();
        usbHostChanged();
    }
    usbPins();
}

bool S3c2442Machine::usbListening() const {
    const bool pullup = gpio.dat[options.usbPullupPort] >> options.usbPullupBit & 1;
    return usbVbusOn && !sleeping && (clock.clkcon & 0x80) && pullup;
}

void S3c2442Machine::usbPins() {
    const bool on = usbListening();
    if (on && !usbListeningWas) ++usbEnables;
    usbListeningWas = on;
}

void S3c2442Machine::usbHostChanged() {
    intc.level(s3cIrq::usbd, usbDevice.irq());
    updateLines();
}

namespace {
    const bool usbTrace = std::getenv("FROND_RX1950_USB_TRACE");
    UsbPacketResult usbTraced(S3c2442Machine& m, const char* what, unsigned ep, UsbPacketResult r, unsigned size) {
        if (usbTrace)
            std::fprintf(stderr, "usbh %.6f %s ep%u size %u -> %d (csr0 %02x int %02x/%02x INTMSK %08x SRCPND %08x)\n",
                         m.nanoseconds() / 1e9, what, ep, size, int(r), m.usbDevice.ep0Csr, m.usbDevice.regs[2],
                         m.usbDevice.regs[(0x15c - 0x140) / 4], m.intc.intmsk, m.intc.srcpnd);
        return r;
    }
}

UsbDevicePort S3c2442Machine::usbPort() {
    using R = UsbPacketResult;
    static const UsbDevicePort::Operations ops{
        [](void* p) {
            auto& machine = *static_cast<S3c2442Machine*>(p);
            if (!machine.usbListening()) return false;
            machine.usbDevice.busReset();
            machine.usbHostChanged();
            usbTraced(machine, "reset", 0, UsbPacketResult::Ack, 0);
            return true;
        },
        [](void*) { return false; },  // no start-of-frame model
        [](void* p) { return static_cast<S3c2442Machine*>(p)->usbListening(); },
        [](void* p) { return static_cast<S3c2442Machine*>(p)->usbListening(); },
        [](void*) { return false; },
        [](void* p) { return static_cast<S3c2442Machine*>(p)->usbEnableCount(); },
        [](void* p) { return static_cast<S3c2442Machine*>(p)->usbDevice.address(); },
        [](void* p, void (*notify)(void*), void* context) {
            auto& machine = *static_cast<S3c2442Machine*>(p);
            machine.usbPortNotify = notify;
            machine.usbPortNotifyContext = context;
        },
        [](void* p, const uint8_t* data) {
            auto& machine = *static_cast<S3c2442Machine*>(p);
            const auto r = machine.usbDevice.setup(data);
            machine.usbHostChanged();
            return usbTraced(machine, "setup", 0, r, 8);
        },
        [](void* p, const uint8_t* data, unsigned size) {
            auto& machine = *static_cast<S3c2442Machine*>(p);
            const auto r = machine.usbDevice.out(0, data, size);
            machine.usbHostChanged();
            return usbTraced(machine, "out", 0, r, size);
        },
        [](void* p, uint8_t* data, unsigned* size) {
            auto& machine = *static_cast<S3c2442Machine*>(p);
            const auto r = machine.usbDevice.in(0, data, size, true);
            machine.usbHostChanged();
            return usbTraced(machine, "in", 0, r, size ? *size : 0);
        },
        [](void* p, uint8_t ep, const uint8_t* data, unsigned size) {
            ep &= 0x7f;
            if (!ep) return R::Unsupported;
            auto& machine = *static_cast<S3c2442Machine*>(p);
            const auto r = machine.usbDevice.out(ep, data, size);
            machine.usbHostChanged();
            return r;
        },
        [](void* p, uint8_t ep, uint8_t* data, unsigned* size) {
            ep &= 0x7f;
            if (!ep) return R::Unsupported;
            auto& machine = *static_cast<S3c2442Machine*>(p);
            const auto r = machine.usbDevice.in(ep, data, size, true);
            machine.usbHostChanged();
            return r;
        },
        [](void* p, uint8_t ep, unsigned* size) {
            ep &= 0x7f;
            return ep ? static_cast<S3c2442Machine*>(p)->usbDevice.in(ep, nullptr, size, false) : R::Unsupported;
        },
        [](void* p, uint8_t ep, unsigned) {
            ep &= 0x7f;
            return !ep || static_cast<S3c2442Machine*>(p)->usbDevice.outReady(ep);
        }};
    return {this, ops};
}

void S3c2442Machine::uartReceive(unsigned channel, uint8_t byte) {
    if (channel > 2) return;
    uarts[channel].receive(byte, intc);
    updateLines();
}

// UCON bits 11:10 pick the clock: PCLK (00, 10), UEXTCLK (01, taken as PCLK) or FCLK/n (11). The FCLK/n divider is
// shared by the three UARTs: UCON0 bits 15:12 plus 6 when not 0, else UCON1's plus 21, else UCON2 bits 14:12 plus 36;
// UCON2 bit 15 turns the FCLK/n clock on. ASSUMPTION "UART FCLK divider": WM5 sets UCON0 0x4fc5 with UBRDIV0 15 and
// UCON2 0x8fc5 with UBRDIV2 191, which give 115.7 and 9.6 kbit/s from 296 MHz this way.
uint32_t S3c2442Machine::uartBaud(unsigned channel) const {
    if (channel > 2) return 0;
    const auto& u = uarts[channel];
    uint64_t hz = clock.pclk();
    if (((u.ucon >> 10) & 3) == 3) {
        if (!(uarts[2].ucon & 0x8000)) return 0;  // FCLK/n off: no clock
        const uint32_t n0 = (uarts[0].ucon >> 12) & 15, n1 = (uarts[1].ucon >> 12) & 15, n2 = (uarts[2].ucon >> 12) & 7;
        hz = clock.fclk() / (n0 ? n0 + 6 : n1 ? n1 + 21 : n2 + 36);
    }
    return uint32_t(hz / ((uint64_t(u.ubrdiv) + 1) * 16));
}

void S3c2442Machine::setStylus(bool down, uint16_t x, uint16_t y) {
    adc.setStylus(down, x, y, intc);
    updateLines();
}

const uint8_t* S3c2442Machine::sdramSpan(uint32_t pa, size_t n) const {
    if (pa < sdramBase || uint64_t(pa) + n > uint64_t(sdramBase) + options.ramBytes) return nullptr;
    return ramBuffer + (pa - sdramBase);
}

bool S3c2442Machine::screen(std::vector<uint32_t>& pixels, unsigned& width, unsigned& height, std::string& why) const {
    auto memory = [&](uint32_t pa, void* out, size_t n) {
        const uint8_t* at = sdramSpan(pa, n);
        if (!at) return false;
        std::memcpy(out, at, n);
        return true;
    };
    return lcd.frame(memory, pixels, width, height, why);
}

void S3c2442Machine::catchUp() {
    // The instructions the interpreter call has finished; cpuCyclesInProgress counts the one running too.
    const uint32_t inProgress = cpuCyclesInProgress(cpuCore);
    const uint64_t done = inProgress ? inProgress - 1 : 0;
    if (done > batchAdvanced) {
        advance(done - batchAdvanced);
        batchAdvanced = done;
    }
}

void S3c2442Machine::updateLines(bool sfrWrite) {
    const bool irq = intc.irq(), fiq = intc.fiq();
    if (!irq) irqHeld = false;
    else if (!irqLine && sfrWrite && !irqHeld) {
        irqHeld = true;
        irqHeldUntil = retiredCount + cpuCyclesInProgress(cpuCore) + irqWriteLatency;
    }
    if (irq != irqLine && !irqHeld) { cpuIrq(cpuCore, false, irq); irqLine = irq; }
    if (fiq != fiqLine) { cpuIrq(cpuCore, true, fiq); fiqLine = fiq; }
}

// Moves every clock domain on by CPU cycles at the CPU clock as it is now.
void S3c2442Machine::advance(uint64_t cpuCycles) {
    const uint64_t cpuHz = this->cpuHz();
    if (!cpuHz || !cpuCycles) return;
    cycleCount += cpuCycles;
    const uint64_t fromNs = elapsedNs;
    elapsedNs += mulDiv(cpuCycles, 1000000000, cpuHz, nsRest);
    if (pwmToneSink) emitPwmTone(fromNs);
    const uint64_t pclk = mulDiv(cpuCycles, clock.pclk(), cpuHz, pclkRest);
    const uint64_t hclk = mulDiv(cpuCycles, clock.hclk(), cpuHz, hclkRest);
    const uint64_t ticks32k = mulDiv(cpuCycles, 32768, cpuHz, rtcRest);
    if (pclk) {
        pwm.advance(pclk, intc);
        watchdog.advance(pclk, intc);
        adc.advance(pclk, intc);
    }
    if (hclk) lcd.advance(hclk, intc);
    if (ticks32k) rtc.advance(ticks32k, intc);
    if (iis.enabled() && (clock.clkcon & iisClock)) {
        const uint64_t frames = mulDiv(cpuCycles, iisMasterHz(), cpuHz * iis.frameDivider(), iisRest);
        if (frames) audioFrames(frames);
    }
    if (elapsedNs >= wifiNext) wifiService();
    // A watchdog reset (watchdog.resetRequested) waits for the run loop, as this runs inside SFR accesses.
    updateLines();
}

void S3c2442Machine::emitPwmTone(uint64_t fromNs) {
    const auto& timer = pwm.timers[1];
    if (!timer.running || (gpio.con[S3cGpio::b] & 0xc) != 0x8 || !(clock.clkcon & (1u << 8))) return;
    constexpr uint64_t sampleRate = 44100, nsPerSecond = 1000000000;
    const uint64_t first = uint64_t(__uint128_t(fromNs) * sampleRate / nsPerSecond) + 1;
    const uint64_t last = uint64_t(__uint128_t(elapsedNs) * sampleRate / nsPerSecond);
    if (first > last) return;
    const uint64_t divider = pwm.divisor(1);
    if (!divider) return;
    const uint32_t period = timer.buffer + 1;
    const bool repeating = pwm.autoReload(1), inverted = pwm.tcon & (1u << 10);
    const uint64_t ticksToReload = timer.count + 1;
    for (uint64_t i = first; i <= last; ++i) {
        const uint64_t ns = uint64_t((__uint128_t(i) * nsPerSecond + sampleRate - 1) / sampleRate);
        const uint64_t pclk = uint64_t(__uint128_t(ns - fromNs) * clock.pclk() / nsPerSecond);
        const uint64_t ticks = (timer.phase + pclk) / divider;
        const bool reloaded = ticks >= ticksToReload;
        if (reloaded && !repeating) break;
        const uint32_t count = reloaded ? timer.buffer - uint32_t((ticks - ticksToReload) % period)
                                        : timer.count - uint32_t(ticks);
        const uint32_t compare = reloaded ? timer.compare : timer.compareLatch;
        const int highTicks = compare < period ? int(compare + 1) : 0;
        // Centre the digital pulse around zero. Constant pin levels do not make a tone.
        const int level = (compare < period && count <= compare ? int(period) : 0) - highTicks;
        pwmToneSink(int16_t((inverted ? -level : level) * 12288 / int(period)));
    }
}

// CPU cycles until the next timer, watchdog, frame or RTC event, UINT64_MAX with none due.
uint64_t S3c2442Machine::cyclesToEvent(bool wakeOnly, bool fast) const {
    const uint64_t cpuHz = this->cpuHz();
    uint64_t best = UINT64_MAX;
    auto consider = [&](uint64_t ticks, uint64_t hz, uint64_t rest) {
        if (ticks == UINT64_MAX || !hz) return;
        // Cycles c with (c * hz + rest) / cpuHz >= ticks.
        const __uint128_t need = __uint128_t(ticks) * cpuHz;
        const uint64_t cycles = need <= rest ? 1 : uint64_t((need - rest + hz - 1) / hz);
        best = std::min(best, std::max<uint64_t>(cycles, 1));
    };
    // The Wi-Fi chip and access point, in nanoseconds: a frame or scan step can raise its interrupt.
    if (wifiNext != UINT64_MAX)
        best = std::max<uint64_t>(1, wifiNext <= elapsedNs ? 1 : uint64_t((__uint128_t(wifiNext - elapsedNs) * cpuHz + 999999999) / 1000000000));
    // Host work, in nanoseconds: run calls hostService once it's due. Counted with the nanosecond remainder, so the
    // batch ends at the first instruction that reaches it.
    if (hostNextNs != UINT64_MAX && hostService)
        consider(hostNextNs <= elapsedNs ? 0 : hostNextNs - elapsedNs, 1000000000, nsRest);
    if (!wakeOnly) {
        const uint32_t timers = fast ? (~intc.intmsk >> s3cIrq::timer0) & 0x1f : 0x1f;
        consider(std::min({pwm.ticksToEvent(timers), watchdog.ticksToEvent(), adc.ticksToEvent()}), clock.pclk(), pclkRest);
        consider(lcd.ticksToEvent(), clock.hclk(), hclkRest);
        consider(rtc.ticksToEvent(), 32768, rtcRest);
        return std::min(best, audioCyclesToEvent(false, fast));
    }
    auto open = [&](unsigned source) { return !(intc.intmsk & (1u << source)); };
    const uint32_t timers = (~intc.intmsk >> s3cIrq::timer0) & 0x1f;
    const bool wdtInterrupt = open(s3cIrq::wdtAc97) && !(intc.intsubmsk & (1u << s3cSubIrq::wdt));
    consider(std::min(pwm.ticksToEvent(timers), watchdog.ticksToEvent(wdtInterrupt)), clock.pclk(), pclkRest);
    if (open(s3cIrq::lcd)) consider(lcd.ticksToEvent(true), clock.hclk(), hclkRest);
    if (open(s3cIrq::adc) && !(intc.intsubmsk & (1u << s3cSubIrq::adc))) consider(adc.ticksToEvent(), clock.pclk(), pclkRest);
    consider(rtc.ticksToEvent(open(s3cIrq::tick), open(s3cIrq::rtc)), 32768, rtcRest);
    return std::min(best, audioCyclesToEvent(true));
}

// ASSUMPTION "IIS prescaler": the frame clock is the master clock (MPLLin, the crystal, or PCLK) over 384 or
// 256 with IISPSR not dividing it. wavedev.dll sets MPLLin, 384fs and IISPSR 0x42 and mixes at 44100 Hz,
// which is 16934400 / 384; the manual's divide by N + 1 would make it 14700 Hz.
uint64_t S3c2442Machine::iisMasterHz() const { return iis.mpllIn() ? options.crystal : clock.pclk(); }

void S3c2442Machine::audioRate(uint64_t& numerator, uint64_t& denominator) const {
    if (iis.enabled() && (clock.clkcon & iisClock)) {
        numerator = iisMasterHz();
        denominator = iis.frameDivider();
    } else {
        numerator = 0;
        denominator = 1;
    }
}

// ASSUMPTION "UDA1380 power on GPJ0": the codec is off only while GPJ0 is an output driven low (wavedev.dll
// writes GPJDAT bit 0 and nothing seen sets GPJCON).
bool S3c2442Machine::codecPowered() const {
    const bool output = (gpio.con[S3cGpio::j] & 3) == 1;
    return !output || (gpio.dat[S3cGpio::j] & 1);
}

void S3c2442Machine::codecPins() {
    const bool high = (gpio.con[S3cGpio::d] & 3) == 1 && (gpio.dat[S3cGpio::d] & 1);
    if (high && !codecResetHigh) codec.reset();
    codecResetHigh = high;
}

namespace {
    // The uARM card behind the SDI.
    struct VsdCard : S3cSdCard {
        VSD* vsd;
        const S3c2442Machine& machine;
        VsdCard(VSD* v, const S3c2442Machine& m) : vsd(v), machine(m) {}
        unsigned command(uint8_t index, uint32_t argument, uint8_t reply[17], bool& busy) override {
            if (!machine.sdPowered()) return 0;
            switch (vsdCommand(vsd, index, argument, reply)) {
                case SdReplyNone: return 0;
                case SdReply48bitsAndBusy: busy = true; return 48;
                case SdReply48bits: return 48;
                case SdReply136bits: return 136;
            }
            return 0;
        }
        bool readBlock(uint8_t* data, uint32_t size) override {
            return machine.sdPowered() && vsdDataXferBlockFromCard(vsd, data, size) == SdDataOk;
        }
        bool writeBlock(const uint8_t* data, uint32_t size) override {
            return machine.sdPowered() && vsdDataXferBlockToCard(vsd, data, size) == SdDataOk;
        }
    };
}

void S3c2442Machine::setSdCard(VSD* card) {
    if (card == sdVsd) return;
    // A card attached after a state load keeps the transfer the state restored.
    if (sdVsd) sdi.cardRemoved();
    sdVsd = card;
    sdAdapter = card ? std::make_unique<VsdCard>(card, *this) : nullptr;
    sdi.card = sdAdapter.get();
    sdPowerWas = sdPowered();
    sdiService();
    updateLines();
}

bool S3c2442Machine::wifiPowered() const {
    auto drivenHigh = [&](S3cGpio::Port port, unsigned bit) {
        return ((gpio.con[port] >> (2 * bit)) & 3) == 1 && (gpio.dat[port] >> bit & 1);
    };
    return drivenHigh(S3cGpio::c, 8) && drivenHigh(S3cGpio::c, 9);
}

bool S3c2442Machine::wifiLive() const {
    // GPA pins are outputs when their GPACON bit is 0.
    const bool reset = !(gpio.con[S3cGpio::a] >> 14 & 1) && !(gpio.dat[S3cGpio::a] >> 14 & 1);
    return wifiPowered() && !reset;
}

void S3c2442Machine::wifiPins() {
    const bool live = wifiLive();
    if (live != wifiLiveWas) {
        if (wifi.trace) {
            char line[160];
            std::snprintf(line, sizeof line, "%s (GPGCON %08x EXTINT2 %08x EINTMASK %08x)",
                          live ? "power on, out of reset" : "power off or reset", gpio.con[S3cGpio::g], gpio.extint[2],
                          gpio.eintmask);
            wifi.trace(line);
        }
        wifi.reset();
        accessPoint.reset();
        wifiLiveWas = live;
    }
    wifiService();
}

void S3c2442Machine::wifiService() {
    if (wifiLiveWas) {
        wifi.advance(elapsedNs);
        const bool listening = accessPointOn && wifi.listening() == WifiAccessPoint::apChannel;
        accessPoint.advance(elapsedNs, listening);
        wifi.advance(elapsedNs);
        wifiNext = std::min(wifi.nextEvent(), accessPoint.nextEvent(listening));
    } else {
        wifiNext = UINT64_MAX;
    }
    // Unpowered or in reset, the chip lets the line float up to its pull-up (no interrupt).
    const bool level = !wifiLiveWas || !wifi.irq();
    if ((gpio.input[S3cGpio::g] >> 8 & 1) != level) {
        gpio.setInputs(S3cGpio::g, 1u << 8, level ? 1u << 8 : 0, intc);
        updateLines();
        if (wifiBusTrace)
            std::fprintf(stderr, "ACX irq pin %u GPGCON %08x EXTINT2 %08x EINTMASK %08x EINTPEND %08x INTMSK %08x SRCPND %08x\n",
                         level, gpio.con[S3cGpio::g], gpio.extint[2], gpio.eintmask, gpio.eintpend, intc.intmsk, intc.srcpnd);
    }
}

void S3c2442Machine::setAccessPointOn(bool on) {
    if (on == accessPointOn) return;
    accessPointOn = on;
    // Out of range: the station loses its association and has to find the network again.
    accessPoint.reset();
    wifiService();
}

void S3c2442Machine::wifiEthernetIn(const uint8_t* frame, size_t size) {
    if (!wifiLiveWas || !accessPointOn) return;
    accessPoint.ethernetIn(frame, size, elapsedNs);
    wifiService();
}

bool S3c2442Machine::sdPowered() const {
    const bool output = ((gpio.con[S3cGpio::j] >> 2) & 3) == 1;
    return !output || (gpio.dat[S3cGpio::j] & 2);
}

void S3c2442Machine::sdPowerPins() {
    const bool on = sdPowered();
    if (sdPowerWas && !on && sdVsd) {
        vsdPowerOff(sdVsd);
        sdi.cardRemoved();
        sdiService();
    }
    sdPowerWas = on;
}

void S3c2442Machine::sdiService() {
    const int ch = dma.channelFor(S3cDmaRequest::sdi);
    if (ch >= 0) {
        const unsigned unit = dma.transferBytes(unsigned(ch));
        // Each request moves one unit (or a burst); the guard stops at the channel's whole count.
        for (uint32_t guard = 0; guard < 0x100000 && dma.on(unsigned(ch)) && sdi.dmaWants(unit); ++guard)
            dma.service(unsigned(ch), intc);
    }
    intc.level(s3cIrq::sdi, sdi.irq());
}

// GPA1 drives the speaker amplifier (wavedev.dll sets it with no headphones in and clears it with them).
uint32_t S3c2442Machine::audioGain() const {
    if (!codecPowered() || !codec.dacOn()) return 0;
    const bool amplifier = !(gpio.con[S3cGpio::a] & 2) && (gpio.dat[S3cGpio::a] & 2);
    const bool phones = headphonesIn() && codec.headphoneDriverOn();
    return amplifier || phones ? 65536 : 0;
}

void S3c2442Machine::fenceMicrophone(bool on) {
    const bool before = microphoneFences != 0;
    if (on) ++microphoneFences;
    else if (microphoneFences) --microphoneFences;
    if ((microphoneFences != 0) != before && microphone && microphone->fence)
        microphone->fence(microphone->context, microphoneFences != 0);
}

void S3c2442Machine::disarmMicrophone() {
    if (microphone && microphone->disarm) microphone->disarm(microphone->context);
    microphone = nullptr;
}

AudioInputDemand S3c2442Machine::microphoneDemand() const {
    AudioInputDemand d;
    d.fenced = microphoneFences != 0;
    d.active = iis.receiving() && codecPowered() && codec.adcOn();
    d.route = AudioInputRoute::internalMic;
    uint64_t numerator = 0, denominator = 1;
    audioRate(numerator, denominator);
    d.rateNumerator = uint32_t(numerator);
    d.rateDenominator = uint32_t(denominator);
    return d;
}

void S3c2442Machine::audioFrames(uint64_t frames) {
    uint64_t numerator = 0, denominator = 1;
    audioRate(numerator, denominator);
    const bool listening = iis.receiving() && codecPowered() && codec.adcOn();
    for (uint64_t i = 0; i < frames; ++i) {
        int16_t in[2] = {0, 0}, out[2] = {0, 0};
        if (listening) {
            const int16_t sample = microphone && microphone->pull && !microphoneFences
                ? microphone->pull(microphone->context, AudioInputRoute::internalMic, uint32_t(numerator), uint32_t(denominator))
                : 0;
            codec.record(sample, in);
        }
        if (iis.frame(out, in)) {
            codec.play(out[0], out[1]);
            if (pcmSink) pcmSink(out[0], out[1], audioGain());
        }
        pumpAudioDma();
    }
}

// Tops the transmit FIFO up and drains the receive FIFO through the channels serving the IIS.
void S3c2442Machine::pumpAudioDma() {
    for (unsigned guard = 0; guard < S3cIis::depth && iis.txWantsDma(); ++guard) {
        const int ch = dma.channelFor(S3cDmaRequest::iisOut);
        if (ch < 0) break;
        dma.service(unsigned(ch), intc);
    }
    for (unsigned guard = 0; guard < S3cIis::depth && iis.rxWantsDma(); ++guard) {
        const int ch = dma.channelFor(S3cDmaRequest::iisIn);
        if (ch < 0) break;
        dma.service(unsigned(ch), intc);
    }
}

uint64_t S3c2442Machine::audioCyclesToEvent(bool wakeOnly, bool frameBoundary) const {
    if (!iis.enabled() || !(clock.clkcon & iisClock)) return UINT64_MAX;
    uint64_t frames = UINT64_MAX;
    auto check = [&](S3cDmaRequest request, bool moving) {
        if (!moving) return;
        const int ch = dma.channelFor(request);
        if (ch < 0 || !dma.unitBytes(unsigned(ch))) return;
        if (frameBoundary) {
            // A Fast span defers clock advancement. DMA can touch RAM on each frame.
            frames = 1;
            return;
        }
        if (!dma.interruptAtEnd(unsigned(ch))) return;
        if (wakeOnly && (intc.intmsk & (1u << (s3cIrq::dma0 + unsigned(ch))))) return;
        // A frame moves four bytes through the FIFO, which the DMA keeps topped up.
        const uint64_t f = (uint64_t(dma.remaining(unsigned(ch))) * dma.transferBytes(unsigned(ch)) + 3) / 4;
        frames = std::min(frames, std::max<uint64_t>(f, 1));
    };
    check(S3cDmaRequest::iisOut, iis.txDmaOn() && (frameBoundary || iis.transmitting()));
    check(S3cDmaRequest::iisIn, iis.rxDmaOn() && (frameBoundary || iis.receiving()));
    const uint64_t hz = iisMasterHz();
    if (frames == UINT64_MAX || !hz) return UINT64_MAX;
    // Cycles c with (c * hz + iisRest) / (cpuHz * divider) >= frames.
    const __uint128_t need = __uint128_t(frames) * cpuHz() * iis.frameDivider();
    return need <= iisRest ? 1 : std::max<uint64_t>(uint64_t((need - iisRest + hz - 1) / hz), 1);
}

// EINT0-3 and the RTC alarm by their SRCPND bits, EINT4-15 by EINTPEND where EINTMASK lets them through.
uint32_t S3c2442Machine::wakeSources() const {
    return (intc.srcpnd & (0xfu | (1u << s3cIrq::rtc))) | (gpio.eintpend & ~gpio.eintmask & 0xfff0);
}

// Asleep the CPU's clock is off; the cycles are the budget's measure of time at the rate it slept at.
void S3c2442Machine::sleepAdvance(uint64_t cpuCycles) {
    const uint64_t cpuHz = this->cpuHz();
    if (!cpuHz || !cpuCycles) return;
    cycleCount += cpuCycles;
    idleCount += cpuCycles;
    elapsedNs += mulDiv(cpuCycles, 1000000000, cpuHz, nsRest);
    const uint64_t ticks32k = mulDiv(cpuCycles, 32768, cpuHz, rtcRest);
    if (ticks32k) rtc.advance(ticks32k, intc);
}

// The wake-up reset (manual 7, "Power management"). The RTC, the GPIO block with EINTPEND and GSTATUS3-4
// are in the alive part and keep their state; ASSUMPTION "GPIO kept in sleep": the port registers too (the
// rx1950's OAL sets its own sleep pin table and restores the ones it saved). SDRAM held itself in self refresh, so it's kept; the data cache is cleaned to it
// first, as the OAL cleans it before sleeping. Every other block is reset. The sources that woke it stay
// pending for the OAL to read.
void S3c2442Machine::wake() {
    const uint32_t sources = intc.srcpnd & (0xfu | (1u << s3cIrq::rtc));
    lastWake = wakeSources();
    ++wakes;
    resetBlocks();
    gpio.gstatus[2] = 2;  // OFFRST
    for (unsigned n = 0; n < 32; ++n)
        if (sources & (1u << n)) intc.pulse(n);
    const uint32_t live = gpio.eintpend & ~gpio.eintmask;
    intc.level(s3cIrq::eint4to7, live & 0xf0);
    intc.level(s3cIrq::eint8to23, live & 0xffff00);
    startAfterReset();
    updateLines();
}

// nRESET (the reset button): as power on, but the RTC keeps its time and the board's pin levels stay.
// ASSUMPTION "nRESET GSTATUS2": no reset bit is set, so GSTATUS2 reads 0 once the OS has cleared its PWRST
// (nk writes back what it reads at boot). eboot takes PWRST clear as a reset with SDRAM kept and looks for
// its signatures there, the path it also takes after a watchdog reset.
void S3c2442Machine::reset() { hardReset(0); }

void S3c2442Machine::powerOnReset() {
    // Empty the caches first, so no dirty line lands in the cleared SDRAM at the reset's own clean.
    cpuArm920LeanReset(cpuCore);
    std::memset(ramBuffer, 0, options.ramBytes);
    std::memset(steppingstone, 0, sizeof steppingstone);
    bootSram.fill(0);
    hardReset(options.resetCause);
}

// The watchdog's reset: as nRESET, with GSTATUS2 WDTRST.
void S3c2442Machine::watchdogReset() {
    ++watchdogResetCount;
    hardReset(4);
    if (watchdogResetHook) watchdogResetHook();
}

// SDRAM, the RTC and the board's pin inputs are kept; GSTATUS2 is the reset's cause.
void S3c2442Machine::hardReset(uint32_t cause) {
    resetBlocks();
    // The codec's power pin goes back to an input with the GPIO block.
    codec.reset();
    codecResetHigh = false;
    uint32_t inputs[S3cGpio::ports];
    std::memcpy(inputs, gpio.input, sizeof inputs);
    gpio.reset(options.chipId, options.resetCause);
    gpio.gstatus[2] = cause;
    std::memcpy(gpio.input, inputs, sizeof inputs);
    // The Wi-Fi chip's power pins go back to inputs: it loses power.
    wifiPins();
    stopped = {};
    undefinedPending = false;
    startAfterReset();
    updateLines();
}

void S3c2442Machine::startAfterReset() {
    if (resetLoader) {
        resetLoader();
        return;
    }
    start(0);
    if (options.s3c2410 && !nand.loadSteppingstone(steppingstone))
        refuse(0, 4, false, 0, "NAND boot needs a complete steppingstone image");
}

// Every block but the RTC and GPIO back to its reset state, with the CPU's interrupt lines down and its
// caches and translated code dropped. ADC inputs (the board's) and the stylus stay.
void S3c2442Machine::resetBlocks() {
    if (pcStopsArmed) setPcStops(nullptr, 0);
    sleeping = false;
    cpuArm920LeanReset(cpuCore);
    if (fastOn) {
        // The loader writes SDRAM behind the CPU's back, so translated code goes.
        setFastEngine(false);
        cpuArm920DropJit(cpuCore);
        setFastEngine(true);
    }
    intc.reset();
    clock.reset();
    memory.reset();
    pwm.reset();
    watchdog.reset();
    sdi.reset();
    // ASSUMPTION "SD card reset with the SoC": the card starts idle after a reset or a wake.
    if (sdVsd) vsdPowerOff(sdVsd);
    intc.level(s3cIrq::sdi, false);
    usbDevice.reset();
    intc.level(s3cIrq::usbd, false);
    uint16_t inputs[8];
    std::memcpy(inputs, adc.channel, sizeof inputs);
    adc.reset();
    std::memcpy(adc.channel, inputs, sizeof inputs);
    dma.reset();
    iis.reset();
    iic.reset();
    iisRest = 0;
    for (auto& u : uarts) u.reset();
    lcd.reset();
    nand.reset();
    nand.dropCache();
    irqHeld = false;
    batchAdvanced = 0;
    if (irqLine) cpuIrq(cpuCore, false, false);
    if (fiqLine) cpuIrq(cpuCore, true, false);
    irqLine = fiqLine = false;
}

int S3c2442Machine::backlightLevel() const { return pwmPinLevel(0); }

int S3c2442Machine::pwmPinLevel(unsigned pin) const {
    if (sleeping) return -1;
    const unsigned mode = (gpio.con[S3cGpio::b] >> (pin * 2)) & 3;
    if (mode == 1) return (gpio.dat[S3cGpio::b] & (1u << pin)) ? 1000 : 0;
    if (mode != 2) return -1;
    return pwm.outputDuty(pin);
}

bool S3c2442Machine::setPcStops(const uint32_t* pcs, unsigned count) {
    if (!cpuArm920SetCodeHooks(cpuCore, pcs, count)) return false;
    pcStopsArmed = count != 0;
    leaveStop = false;
    return true;
}

S3c2442Stop S3c2442Machine::run(uint64_t instructions) {
    if (stopped.stop == S3c2442Stop::budget) stopped.stop = S3c2442Stop::running;
    if (stopped.stop != S3c2442Stop::running) return stopped.stop;
    const uint64_t target = retiredCount + idleCount + instructions;
    while (stopped.stop == S3c2442Stop::running) {
        const uint64_t used = retiredCount + idleCount;
        // The watchdog ran out with its reset on: the reset happens here, between instructions.
        if (watchdog.resetRequested) {
            watchdogReset();
            continue;
        }
        if (sleeping) {
            if (wakeSources()) {
                wake();
                continue;
            }
            // Host work goes on asleep, on guest time as awake. It can't wake the machine by itself: only a wake
            // source it raises would (wakeSources, checked next time round).
            if (elapsedNs >= hostNextNs && hostService) {
                hostNextNs = UINT64_MAX;
                hostService();
                continue;
            }
            if (used >= target) { stopped.stop = S3c2442Stop::budget; break; }
            // Only the RTC alarm and host work can come by itself; pins come from outside between runs.
            uint64_t skip = target - used;
            const uint64_t ticks = rtc.ticksToEvent(false, true);
            if (ticks != UINT64_MAX && cpuHz()) {
                const __uint128_t need = __uint128_t(ticks) * cpuHz();
                const uint64_t cycles = need <= rtcRest ? 1 : uint64_t((need - rtcRest + 32767) / 32768);
                skip = std::min(skip, std::max<uint64_t>(cycles, 1));
            }
            // Ends on the first cycle that reaches hostNextNs, counted with the nanosecond remainder as awake.
            if (hostNextNs != UINT64_MAX && hostService && cpuHz()) {
                const __uint128_t need = __uint128_t(hostNextNs - elapsedNs) * cpuHz();
                const uint64_t cycles = need <= nsRest ? 1 : uint64_t((need - nsRest + 999999999) / 1000000000);
                skip = std::min(skip, std::max<uint64_t>(cycles, 1));
            }
            sleepAdvance(skip);
            continue;
        }
        // Host work due: before the budget check, so work due at a slice end still comes before the next slice.
        if (elapsedNs >= hostNextNs && hostService) {
            hostNextNs = UINT64_MAX;
            hostService();
            continue;
        }
        if (pcStopsArmed && !leaveStop && cpuArm920CodeHookAt(cpuCore, pc())) {
            stopped.stop = S3c2442Stop::budget;
            stopped.pc = pc();
            return S3c2442Stop::pcStop;
        }
        if (used >= target) { stopped.stop = S3c2442Stop::budget; break; }
        // IDLE in CLKCON or the ARM920T's wait for interrupt: time goes on to the next event.
        if (clock.idle() || cpuArm920Waiting(cpuCore)) {
            if (intc.irq() || intc.fiq()) {
                clock.wake();
                cpuArm920EndWait(cpuCore);
                continue;
            }
            // Masked sources still count while idle, but only an unmasked one can end it. External
            // interrupts (EINT, UART receive) come from outside between runs.
            uint64_t skip = cyclesToEvent(true);
            if (skip == UINT64_MAX) {
                stopped.stop = S3c2442Stop::idleNoWake;
                stopped.pc = pc();
                break;
            }
            skip = std::min(skip, target - used);
            idleCount += skip;
            advance(skip);
            continue;
        }
        const bool fast = fastOn && history.empty() && !leaveStop;
        uint64_t n = history.empty() ? std::min<uint64_t>({fast ? fastSpan : batch, cyclesToEvent(false, fast), target - used}) : 1;
        if (irqHeld) {
            if (retiredCount >= irqHeldUntil) {
                irqHeld = false;
                updateLines();
            } else {
                n = std::min(n, irqHeldUntil - retiredCount);
            }
        }
        if (fast) {
            runFast(n);
            continue;
        }
        if (pcStopsArmed) n = 1;
        leaveStop = false;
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

// One interpreter call of up to n instructions (it ends early at an SFR access, an interrupt or another slow
// path), then their time and the stops it may have hit.
uint32_t S3c2442Machine::step(uint64_t n) {
    batchAdvanced = 0;
    const uint32_t ran = cpuCycle<ARM_MEMORY_SYSTEM_ARM920T, false>(cpuCore, uint32_t(std::max<uint64_t>(n, 1)));
    retiredCount += ran;
    const uint64_t total = ran ? ran : 1;
    advance(total - std::min(total, batchAdvanced));
    batchAdvanced = 0;
    const auto guard = cpuArm920DataGuard(cpuCore);
    if (guard.active && stopped.stop == S3c2442Stop::running) {
        stopped.stop = S3c2442Stop::dataCache;
        stopped.address = guard.address;
        stopped.size = uint8_t(guard.size);
        stopped.write = guard.write;
        stopped.pc = cpuGetCurInstrPC(cpuCore);
    }
    if (undefinedPending && stopped.stop == S3c2442Stop::running) {
        stopped.stop = S3c2442Stop::undefined;
        stopped.pc = undefinedStopPc;
        stopped.value = undefinedStopInstr;
    }
    undefinedPending = false;
    return ran;
}

// Fast: n instructions with no event due, as Exact runs them. Translated blocks run first, then the lean path,
// then the interpreter for one instruction where both refuse (SFR accesses, CP15 writes, interrupts, code not
// compiled yet). Neither makes SFR accesses, so time for what they ran is applied after them; an SFR access in
// the interpreter ends the span, so the next one is worked out from the events as they are then.
void S3c2442Machine::runFast(uint64_t n) {
    uint64_t left = n;
    const uint32_t slack = cpuArm920JitMaxUnchecked(cpuCore);
    uint32_t leanCount = UINT32_MAX;
    bool blPending = false;
    sfrAccessed = false;
    while (left && stopped.stop == S3c2442Stop::running && !watchdog.resetRequested && !clock.idle() &&
           !cpuArm920Waiting(cpuCore)) {
        // With no cost model a run's clocks are its instructions (a Thumb BL pair is 2), and it passes its budget
        // by a block at most (slack instructions, 2 clocks for a pair), so it gets what's left less two blocks.
        if (pcStopsArmed && !blPending && cpuArm920CodeHookAt(cpuCore, pc())) break;
        if (nandAddressed && !blPending) {
            nandAddressed = false;
            if (!pcStopsArmed)
                if (const uint64_t skipped = skipCountLoop(left)) {
                    left -= skipped;
                    continue;
                }
        }
        if (leanCount == UINT32_MAX && !blPending && left > 2 * uint64_t(slack) && cpuArm920JitCanRun(cpuCore)) {
            int stop = arm920JitExit;
            uint32_t instructions = 0;
            const uint32_t budget = uint32_t(std::min<uint64_t>(left - 2 * uint64_t(slack) + 1, UINT32_MAX / 2));
            leanAdvanced = 0;
            cpuArm920RunJit(cpuCore, budget, &stop, budget, &instructions);
            if (instructions) {
                retiredCount += instructions;
                jitRetiredCount += instructions;
                fastOwed += instructions - std::min(instructions, leanAdvanced);
                left -= std::min<uint64_t>(left, instructions);
                if (stop == arm920JitBudget || stop == arm920JitHalt) continue;
            }
            // Stopped at a WTCNT read: a delay loop's passes go at once where they can.
            if (!pcStopsArmed && stop == arm920JitExit && left > slack) {
                settleFast();
                if (const uint64_t skipped = skipDelay(left)) {
                    left -= skipped;
                    continue;
                }
            }
            // Code not compiled yet, a run that keeps stopping straight away or one stopped at a read the lean
            // path takes (WTCNT) goes to the lean path a while. 512 after cold code: shorter spans bounce between
            // the two paths (on the Galaxy Tab 32 ran 65M instructions a second, 512 81M).
            leanCount = stop == arm920JitCold || instructions < 4 ? 512 : stop == arm920JitExit ? 16 : 1;
            continue;
        }
        if (!blPending) {
            uint32_t blNext = ~0u, clocks = 0;
            uint64_t bus = 0;
            const uint32_t count = uint32_t(std::min<uint64_t>(left, leanCount));
            leanCount = UINT32_MAX;
            leanAdvanced = 0;
            const uint32_t ran = cpuArm920RunLeanFor(cpuCore, count, count, &blNext, &bus, &clocks);
            if (ran) {
                retiredCount += ran;
                leanRetiredCount += ran;
                fastOwed += ran - std::min(ran, leanAdvanced);
                left -= std::min<uint64_t>(left, ran);
                blPending = blNext != ~0u;
                if (ran == count) continue;
            }
            if (!left || blPending) continue;
        }
        if (pcStopsArmed && !blPending && cpuArm920CodeHookAt(cpuCore, pc())) break;
        // A BL suffix after a lean prefix, or an instruction neither the JIT nor the lean path runs.
        blPending = false;
        settleFast();
        const uint32_t ran = step(1);
        stepRetiredCount += ran;
        left -= std::min<uint64_t>(left, ran ? ran : 1);
        if (sfrAccessed) break;
    }
    settleFast();
}

// Fast: the busy-waits the rx1950's software polls a register in, where each pass reads it, tests and branches
// back while the wait isn't over:
// - eboot at 8c09b9e4 and 8c09ba58: ldr r3, [r2, #8]; cmp r3, r4; bhs head (until WTCNT is below r4).
// - The microsecond delay of wavedev.dll (017979c0, 1 ms on every WAV_IOControl) and other drivers (017150bc,
//   018f5880, with lr, r1 and r2): ldr t, [b, #8]; sub t, s, t; mov t, t, lsl #16; cmp l, t, lsr #16; bhs head
//   (until the 16-bit start s - WTCNT is above l).
// - The touch driver's wait for a conversion at 01711890: ldr t, [b]; tst t, #0x8000; beq head with b on ADCCON
//   (until ECFLG). ADCCON only changes at a write or the conversion's end, an event, so in a span every pass
//   reads the same. The Z22's pen driver has the same wait at 200b916c, with #0x8000 encoded as 0x80 ror 24.
// - The Palm Z22's microsecond delay (DAL at 200b01f8 and 200b0258, the boot loader at 30640d38): ldr t, [b, #off];
//   cmp t, #0; bne head with b + off on a PWM TCNTO (until the timer reaches 0). The Z22 only.
// At the load, with its base on the register, the passes that stay in the loop within left go at once as the
// lean path would run them: one cycle an instruction, each read seeing the register at its own instruction, and
// the registers and flags as the last of them leaves them. Passes from the first WTCNT reload on aren't taken, so
// the passes that stay are a run from the first. Returns the instructions passed.
uint64_t S3c2442Machine::skipDelay(uint64_t left) {
    uint32_t* r = cpuGetRegisters(cpuCore);
    if (!delaySkip || cpuIsThumb(cpuCore) || !cpuArm920JitCanRun(cpuCore)) return 0;
    const uint32_t head = r[15];
    uint32_t code[5], pa;
    auto fetch = [&](unsigned n) {
        for (unsigned i = 0; i < n; ++i)
            if (!cpuArm920PeekWord(cpuCore, head + 4 * i, &code[i], &pa)) return false;
        return true;
    };
    enum { eboot, delay, adcWait, pwmWait } kind;
    unsigned t, b, sReg = 0, lReg = 0, pass, timer = 0;
    if (!fetch(3)) return 0;
    t = (code[0] >> 12) & 15;
    b = (code[0] >> 16) & 15;
    if (code[0] == 0xe5923008 && code[1] == 0xe1530004 && code[2] == 0x2afffffc) {
        kind = eboot;
        pass = 3;
    } else if (options.s3c2410 && (code[0] & 0xfff00f00) == 0xe5900000 && code[1] == (0xe3500000 | t << 16) &&
               code[2] == 0x1afffffc) {
        kind = pwmWait;
        pass = 3;
    } else if ((code[0] & 0xfff00fff) == 0xe5900000 &&
               (code[1] == (0xe3100902 | t << 16) || (options.s3c2410 && code[1] == (0xe3100c80 | t << 16))) &&
               code[2] == 0x0afffffc) {
        kind = adcWait;
        pass = 3;
    } else if ((code[0] & 0xfff00fff) == 0xe5900008 && fetch(5) && (code[1] & 0xfff0ffff) == (0xe0400000 | t << 12 | t) &&
               code[2] == (0xe1a00800 | t << 12 | t) && (code[3] & 0xfff0ffff) == (0xe1500820 | t) && code[4] == 0x2afffffa) {
        kind = delay;
        pass = 5;
        sReg = (code[1] >> 16) & 15;
        lReg = (code[3] >> 16) & 15;
        if (sReg == t || lReg == t || sReg == 15 || lReg == 15) return 0;
    } else {
        return 0;
    }
    if (t == 15 || b == 15 || t == b) return 0;
    if (kind == pwmWait) {
        // TCNTO0 to TCNTO3 at 0x14 + 12n, TCNTO4 at 0x40.
        const uint32_t va = r[b] + (code[0] & 0xff);
        if ((va & 3) || !cpuArm920PeekWord(cpuCore, va, nullptr, &pa) || (pa & ~0xffu) != 0x51000000u) return 0;
        const uint32_t off = pa & 0xff;
        if (off == 0x40) timer = 4;
        else if (off >= 0x14 && off <= 0x38 && (off - 0x14) % 12 == 0) timer = (off - 0x14) / 12;
        else return 0;
    } else {
        const uint32_t va = r[b] + (kind == adcWait ? 0 : 8);
        if ((va & 3) || !cpuArm920PeekWord(cpuCore, va, nullptr, &pa) ||
            pa != (kind == adcWait ? 0x58000000u : 0x53000008u))
            return 0;
    }
    const uint64_t hz = cpuHz(), pclk = clock.pclk(), most = left / pass;
    if (!hz || !pclk || most < 2) return 0;
    uint64_t passes;
    uint32_t a, c, nzcv;
    if (kind == adcWait) {
        uint32_t v;
        if (adc.read(0, v) != S3cAccess::ok || (v & 0x8000)) return 0;
        passes = most;
        r[t] = v;
        // tst with a rotated immediate: Z, N and C (bit 31 of 0x8000) clear but Z set, V kept.
        nzcv = 0x40000000u | (cpuGetRegExternal(cpuCore, ARM_REG_NUM_CPSR) & 0x10000000u);
    } else {
        // The count pass k reads, k passes after this one, as advance() would bring the watchdog or timer there.
        auto countAt = [&](uint64_t k, uint32_t& v) {
            const uint64_t ticks = uint64_t((__uint128_t(k * pass) * pclk + pclkRest) / hz);
            return kind == pwmWait ? pwm.countAfter(timer, ticks, v) : watchdog.countAfter(ticks, v);
        };
        uint32_t first;
        if (!countAt(0, first)) return 0;
        const uint32_t start = (r[sReg] - first) & 0xffff;
        // Whether pass k stays in the loop; false too from a reload or a 16-bit wrap of start - WTCNT on.
        auto stays = [&](uint64_t k) {
            uint32_t v;
            if (!countAt(k, v)) return false;
            if (kind == eboot) return v >= r[4];
            if (kind == pwmWait) return v != 0;
            return start + (first - v) <= 0xffff && r[lReg] >= ((r[sReg] - v) & 0xffff);
        };
        if (!stays(0)) return 0;
        // The first pass that leaves, or most when they all stay.
        uint64_t lo = 1, hi = most;
        while (lo < hi) {
            const uint64_t mid = lo + (hi - lo) / 2;
            if (stays(mid)) lo = mid + 1;
            else hi = mid;
        }
        passes = lo;
        uint32_t v = 0;
        countAt(passes - 1, v);
        if (kind == eboot) {
            r[3] = v;
            a = v;
            c = r[4];
        } else if (kind == pwmWait) {
            // cmp t, #0.
            r[t] = v;
            a = v;
            c = 0;
        } else {
            r[t] = (r[sReg] - v) << 16;
            a = r[lReg];
            c = r[t] >> 16;
        }
        const uint32_t diff = a - c;
        nzcv = (diff & 0x80000000u) | (diff ? 0 : 0x40000000u) | (a >= c ? 0x20000000u : 0) |
               ((((a ^ c) & (a ^ diff)) >> 31) << 28);
    }
    cpuSetReg(cpuCore, ARM_REG_NUM_CPSR, (cpuGetRegExternal(cpuCore, ARM_REG_NUM_CPSR) & 0x0fffffffu) | nzcv);
    // The last instruction run was the branch back.
    cpuSetCurInstrPC(cpuCore, head + 4 * (pass - 1));
    const uint64_t n = passes * pass;
    retiredCount += n;
    ++delaySkipCount;
    delaySkipRetiredCount += n;
    advance(n);
    return n;
}

// Fast, the Z22 only: the NAND driver's wait after an address (DAL at 204b1c44 and 204b0978), entered after the
// NFADDR write:
//   mov c, #0; head: add c, c, #1; subs d, c, #A; subcss d, d, #B; bcc head
// which passes while c < A + B, with no access. The mov and the passes that stay go at once within left, one cycle
// an instruction as the lean path would run them, with the registers and flags the last of them leaves; the pass
// that leaves runs as usual. Returns the instructions passed.
uint64_t S3c2442Machine::skipCountLoop(uint64_t left) {
    if (!delaySkip || cpuIsThumb(cpuCore)) return 0;
    uint32_t* r = cpuGetRegisters(cpuCore);
    const uint32_t at = r[15];
    uint32_t code[5], pa;
    for (unsigned i = 0; i < 5; ++i)
        if (!cpuArm920PeekWord(cpuCore, at + 4 * i, &code[i], &pa)) return 0;
    const unsigned c = (code[0] >> 12) & 15, d = (code[2] >> 12) & 15;
    auto immediate = [](uint32_t w) {
        const uint32_t v = w & 0xff, rot = ((w >> 8) & 15) * 2;
        return rot ? (v >> rot) | (v << (32 - rot)) : v;
    };
    if (code[0] != (0xe3a00000u | c << 12) || code[1] != (0xe2800001u | c << 16 | c << 12) ||
        (code[2] & 0xfffff000u) != (0xe2500000u | c << 16 | d << 12) ||
        (code[3] & 0xfffff000u) != (0x22500000u | d << 16 | d << 12) || code[4] != 0x3afffffbu || c == d ||
        c == 15 || d == 15)
        return 0;
    const uint64_t a = immediate(code[2]), b = immediate(code[3]), limit = a + b;
    // Pass k (from 0) adds to k + 1 and stays while that is below limit.
    if (limit < 2 || limit > 0xffffffffu || left < 1 + 4 * 2) return 0;
    // Only where the JIT would run next. The NFADDR access's reschedule only asks for the interrupt check the
    // JIT run makes anyway, as cpuArm920RunJit clears it.
    cpuClearSlowPath(cpuCore, SLOW_PATH_REASON_RESCHEDULE);
    if (!cpuArm920JitCanRun(cpuCore)) {
        cpuSetSlowPath(cpuCore, SLOW_PATH_REASON_RESCHEDULE);
        return 0;
    }
    const uint64_t passes = std::min<uint64_t>(limit - 1, (left - 1) / 4);
    const uint32_t v = uint32_t(passes);
    r[c] = v;
    // The last pass's flags: subs d, c, #A, then subcs d, d, #B when it didn't borrow.
    uint32_t x = v, y = uint32_t(a);
    if (v >= a) {
        x = v - uint32_t(a);
        y = uint32_t(b);
    }
    const uint32_t diff = x - y;
    r[d] = diff;
    const uint32_t nzcv = (diff & 0x80000000u) | (diff ? 0 : 0x40000000u) | (x >= y ? 0x20000000u : 0) |
                          ((((x ^ y) & (x ^ diff)) >> 31) << 28);
    cpuSetReg(cpuCore, ARM_REG_NUM_CPSR, (cpuGetRegExternal(cpuCore, ARM_REG_NUM_CPSR) & 0x0fffffffu) | nzcv);
    cpuSetReg(cpuCore, 15, at + 4);
    cpuSetCurInstrPC(cpuCore, at + 16);
    const uint64_t n = 1 + 4 * passes;
    retiredCount += n;
    ++delaySkipCount;
    delaySkipRetiredCount += n;
    advance(n);
    return n;
}

// PWM reads translated code answers (leanRead), as marked access pcs that start their block.
static constexpr uint32_t tickReadPcs[] = {
    0x8004aef4, 0x8004aef8,  // WM5 kernel tick count: its TCNTO4 and TCNTB4 loads
};

bool S3c2442Machine::setFastEngine(bool fast) {
    if (fast == fastOn) return true;
    cpuArm920SetLean(cpuCore, fast ? leanPage : nullptr, fast ? leanGuard : nullptr, this);
    cpuArm920SetLeanRead(cpuCore, fast ? leanRead : nullptr);
    cpuArm920SetLeanWrite(cpuCore, fast ? leanWrite : nullptr);
    cpuArm920SetJitAccessPcs(cpuCore, tickReadPcs, sizeof tickReadPcs / sizeof tickReadPcs[0], true);
    cpuArm920SetJitMixedBlockKeys(cpuCore, true);
    if (fast && !cpuArm920SetJit(cpuCore, true)) {
        cpuArm920SetLean(cpuCore, nullptr, nullptr, this);
        return false;
    }
    if (!fast) cpuArm920SetJit(cpuCore, false);
    // Fast keeps no cache contents: dirty data goes to memory first.
    cpuArm920LeanReset(cpuCore);
    fastOn = fast;
    return true;
}

// SDRAM (bank 6, repeating) and the steppingstone's 4 KB at 0: plain memory with no time and no side effect,
// which the Fast engine reads and writes from host memory. The rest of bank 0 goes through the bus, whose
// mirroring of the steppingstone is an assumption (mmio), so page table walks never memoise it.
uint8_t* S3c2442Machine::leanPage(void* context, uint32_t pa, bool, bool* counted) {
    auto& m = *static_cast<S3c2442Machine*>(context);
    *counted = true;
    if (pa < 0x08000000) return pa < sizeof m.steppingstone ? m.steppingstone : nullptr;
    // The RAM regions create() maps: up to 4 copies of the SDRAM.
    const uint32_t mapped = std::min<uint32_t>(4, bank6Size / m.options.ramBytes) * m.options.ramBytes;
    if (pa >= sdramBase && pa - sdramBase < mapped) return m.ramBuffer + ((pa - sdramBase) & (m.options.ramBytes - 1) & ~0xfffu);
    return nullptr;
}

// SFR accesses Fast takes without ending its run, as they change nothing but the block's own state: WTCNT
// reads, which the OS's delay loops poll, PWM timer reads (the kernel's tick count reads TCNTB4 and TCNTO4),
// and the NAND controller, which has no timing and raises no interrupt.
// For the timers the machine's time is first brought up to the reading instruction, as the interpreter does
// (mmio); with no event due in the span that changes nothing else. Translated code leaves WTCNT to the lean
// path (skipDelay takes its delay loops at the run's exit), and PWM reads too, as its ran counts clocks, except
// at a tick read pc (tickReadPcs): that starts its block, so the run's instructions so far are exact there.
bool S3c2442Machine::leanRead(void* context, uint32_t pa, uint32_t size, uint32_t pc, uint32_t ran, uint32_t, bool,
                              uint32_t* value, uint32_t* cost) {
    auto& m = *static_cast<S3c2442Machine*>(context);
    *cost = 0;
    if ((pa & 0xffffffc0) == 0x4e000000) {
        // As mmio: the data port at its own width, the other registers as a part of the word.
        uint32_t got = 0;
        if ((pa & 0x3c) == m.nand.dataRegister()) {
            if (m.nand.read(m.nand.dataRegister(), size, got) != S3cAccess::ok) return false;
            *value = got;
        } else {
            if (m.nand.read(pa & 0x3c, 4, got) != S3cAccess::ok) return false;
            *value = size == 4 ? got : (got >> ((pa & 3) * 8)) & ((1u << (8 * size)) - 1);
        }
    } else if ((pa == 0x53000008 || (pa >= 0x51000000 && pa <= 0x51000040)) && size == 4 && !(pa & 3)) {
        if (cpuArm920LeanInJit(m.cpuCore)) {
            // pc is only set at a marked pc (cpuArm920SetJitAccessPcs).
            if (pa == 0x53000008 || !pc) return false;
            ran = cpuArm920JitInstructionsNow(m.cpuCore);
        }
        m.settleFast();
        if (ran > m.leanAdvanced) {
            m.advance(ran - m.leanAdvanced);
            m.leanAdvanced = ran;
        }
        if ((pa == 0x53000008 ? m.watchdog.read(8, *value) : m.pwm.read(pa & 0x7f, *value)) != S3cAccess::ok)
            return false;
    } else {
        return false;
    }
    if (m.mmioTrace) m.mmioTrace(pc, pa, size, false, *value);
    return true;
}

bool S3c2442Machine::leanWrite(void* context, uint32_t pa, uint32_t size, uint32_t value, uint32_t, uint32_t,
                               uint32_t* cost) {
    auto& m = *static_cast<S3c2442Machine*>(context);
    *cost = 0;
    // The Z22's NFADDR writes go to the interpreter, which notes them for skipCountLoop.
    if ((pa & 0xffffffc0) != 0x4e000000 || (pa & 3) || (m.options.s3c2410 && (pa & 0x3c) == 8) ||
        m.nand.write(pa & 0x3c, size, value, m.intc) != S3cAccess::ok)
        return false;
    if (m.mmioTrace) m.mmioTrace(cpuGetCurInstrPC(m.cpuCore), pa, size, true, value);
    return true;
}

// Every instruction class the lean path asks about runs there as in the interpreter.
bool S3c2442Machine::leanGuard(uint32_t, const uint32_t*, uint32_t, uint32_t) { return true; }

std::vector<uint32_t> S3c2442Machine::recentPcs() const {
    std::vector<uint32_t> out;
    for (size_t i = 0; i < history.size(); ++i) out.push_back(history[(historyNext + i) % history.size()]);
    return out;
}

// Machine state. The container and visitors are machine_state_archive.h's; the sections are the CPU's (as the
// Zodiac's machine keeps them), the blocks' state() lists and the machine's own counts below.
namespace {
    constexpr uint32_t s3cStateRevision = 1;
    // Sections: identity, CPU, its instruction and data caches, TLB, memory, blocks, machine.
    constexpr uint32_t secIdentity = stateFourcc("S3CI"), secCpu = stateFourcc("CPU "), secIcache = stateFourcc("ICAC"),
                       secDcache = stateFourcc("DCAC"), secTlb = stateFourcc("TLB "), secMemory = stateFourcc("SDRM"),
                       secBlocks = stateFourcc("BLKS"), secMachine = stateFourcc("MACH");
    // Sound (DMA current registers, IIS FIFOs, the codec), its own section so states saved before it load:
    // they start with the FIFOs empty, no DMA run and the codec reset.
    constexpr uint32_t secAudio = stateFourcc("AUDI"), audioStateVersion = 1;
    // The SD card (in or not, its id and uARM card state, its supply) and the SDI's transfer, its own section so
    // states saved before it load with the slot empty and no transfer.
    constexpr uint32_t secCard = stateFourcc("SDCD"), cardStateVersion = 1;
    template <class A> void cardState(A& a, bool& in, std::vector<uint8_t>& id, std::vector<uint8_t>& card, bool& powered,
                                      S3cSdi& sdi) {
        a.DoBool(in).DoVector(id, 64).DoVector(card, 1u << 20).DoBool(powered);
        sdi.runState(a);
    }
    // The Wi-Fi chip and the access point, its own section so states saved before it load with the chip off.
    constexpr uint32_t secWifi = stateFourcc("ACXW"), wifiStateVersion = 1;
    // The USB device's endpoints and control stage, its own section so states saved before it load with the
    // endpoints as after a reset.
    constexpr uint32_t secUsb = stateFourcc("USBD"), usbStateVersion = 1, usbSetupStateVersion = 2;
    // The UARTs' delta CTS bits, their own section so states saved before it load with them clear.
    constexpr uint32_t secUartModem = stateFourcc("UMST"), uartModemStateVersion = 1;
    // The host work schedule (hostNextNs, hostUartNextNs, hostNetNextNs), only while any is set: states without it,
    // or saved with no host attached, load with none due. Version 1 had no hostNetNextNs.
    constexpr uint32_t secHostSchedule = stateFourcc("HSVC"), hostScheduleStateVersion = 2;
    constexpr uint64_t s3cLayout = stateLayoutMix(stateLayoutMix(0xcbf29ce484222325ull, 0x53334332), S3c2442Machine::stateVersion);
}

template <class A, class M> static void blockStates(A& a, M& m) {
    m.intc.state(a);
    m.clock.state(a);
    m.memory.state(a);
    m.pwm.state(a);
    m.watchdog.state(a);
    m.rtc.state(a);
    m.sdi.state(a);
    m.usbDevice.state(a);
    m.adc.state(a);
    m.dma.state(a);
    m.iis.state(a);
    m.iic.state(a);
    m.gpio.state(a);
    for (auto& u : m.uarts) u.state(a);
    m.lcd.state(a);
    m.nand.state(a);
}

// The blocks as one copy, so a load that fails part way leaves the machine's own alone.
struct S3cBlockCopy {
    S3cIntc intc;
    S3cClock clock;
    S3cMemoryController memory;
    S3cPwm pwm;
    S3cWatchdog watchdog;
    S3cRtc rtc;
    S3cSdi sdi;
    S3cUsbDevice usbDevice;
    S3cAdc adc;
    S3cDma dma;
    S3cIis iis;
    S3cIic iic;
    S3cGpio gpio;
    S3cUart uarts[3];
    S3cLcd lcd;
    S3cNand nand;
    explicit S3cBlockCopy(const S3c2442Machine& m)
        : intc(m.intc), clock(m.clock), memory(m.memory), pwm(m.pwm), watchdog(m.watchdog), rtc(m.rtc), sdi(m.sdi),
          usbDevice(m.usbDevice), adc(m.adc), dma(m.dma), iis(m.iis), iic(m.iic), gpio(m.gpio),
          uarts{m.uarts[0], m.uarts[1], m.uarts[2]}, lcd(m.lcd) {}
};

template <class A> static void machineCounts(A& a, uint64_t* counts, size_t n, bool* flags, size_t f, uint32_t& lastWake) {
    for (size_t i = 0; i < n; ++i) a.Do64(counts[i]);
    for (size_t i = 0; i < f; ++i) a.DoBool(flags[i]);
    a.Do32(lastWake);
}

bool S3c2442Machine::saveState(std::vector<uint8_t>& out, std::string& why) {
    if (stopped.stop != S3c2442Stop::running && stopped.stop != S3c2442Stop::budget) {
        why = "the machine has stopped";
        return false;
    }
    auto cpu = std::make_unique<Arm920SavedState>();
    if (!cpuArm920CaptureState(cpuCore, *cpu)) {
        why = "the CPU isn't between instructions";
        return false;
    }
    // A loaded machine starts without translated code, so this one carries on without it too.
    cpuDropTranslatedCode(cpuCore);
    StateContainerWriter file(out, s3cStateRevision, s3cLayout, 0);
    {
        auto a = file.begin(secIdentity, stateVersion);
        uint32_t crystal = options.crystal, ram = options.ramBytes, chip = options.chipId;
        a.Fixed32(crystal).Fixed32(ram).Fixed32(chip);
        file.end();
    }
    { auto a = file.begin(secCpu, Arm920SavedState::stateVersion); cpu->stateCpu(a); file.end(); }
    { auto a = file.begin(secIcache, Arm920SavedState::stateVersion); cpu->stateIcache(a); file.end(); }
    { auto a = file.begin(secDcache, Arm920SavedState::stateVersion); cpu->stateDcache(a); file.end(); }
    { auto a = file.begin(secTlb, Arm920SavedState::stateVersion); cpu->stateTlb(a); file.end(); }
    {
        auto a = file.begin(secMemory, stateVersion);
        a.DoBuffer(ramBuffer, options.ramBytes).DoBuffer(steppingstone, sizeof steppingstone);
        if (options.s3c2410) a.DoBuffer(bootSram.data(), bootSram.size());
        file.end();
    }
    { auto a = file.begin(secBlocks, stateVersion); blockStates(a, *this); file.end(); }
    {
        auto a = file.begin(secAudio, audioStateVersion);
        dma.runState(a);
        iis.runState(a);
        codec.state(a);
        a.Do64(iisRest).DoBool(codecResetHigh);
        file.end();
    }
    {
        auto a = file.begin(secCard, cardStateVersion);
        bool in = sdVsd;
        std::vector<uint8_t> id(sdCardId.begin(), sdCardId.end()), card;
        if (in) vsdMachineSave(sdVsd, card);
        cardState(a, in, id, card, sdPowerWas, sdi);
        file.end();
    }
    {
        auto a = file.begin(secUsb, usbDevice.setConfiguration ? usbSetupStateVersion : usbStateVersion);
        usbDevice.runState(a);
        if (usbDevice.setConfiguration) a.DoBool(usbDevice.setConfiguration);
        file.end();
    }
    {
        auto a = file.begin(secUartModem, uartModemStateVersion);
        for (auto& u : uarts) a.DoBool(u.deltaCts);
        file.end();
    }
    if (hostNextNs != UINT64_MAX || hostNetNextNs != UINT64_MAX ||
        std::any_of(std::begin(hostUartNextNs), std::end(hostUartNextNs), [](uint64_t t) { return t != UINT64_MAX; })) {
        auto a = file.begin(secHostSchedule, hostScheduleStateVersion);
        a.Do64(hostNextNs);
        for (auto& t : hostUartNextNs) a.Do64(t);
        a.Do64(hostNetNextNs);
        file.end();
    }
    {
        auto a = file.begin(secWifi, wifiStateVersion);
        a.DoBool(wifiLiveWas);
        wifi.state(a);
        accessPoint.state(a);
        file.end();
    }
    {
        auto a = file.begin(secMachine, stateVersion);
        uint64_t counts[] = {retiredCount, cycleCount, idleCount, elapsedNs, pclkRest, hclkRest, rtcRest, nsRest,
                             irqHeldUntil, sleeps, wakes, vfpProbes, breakpoints, wifiAccesses};
        bool flags[] = {irqLine, fiqLine, irqHeld, sleeping, debugWriteSeen};
        machineCounts(a, counts, std::size(counts), flags, std::size(flags), lastWake);
        file.end();
    }
    if (saveOwnerSections) saveOwnerSections(file);
    file.finish();
    return true;
}

bool S3c2442Machine::loadState(const uint8_t* data, size_t size, std::string& why) {
    StateContainerReader file;
    if (file.open(data, size) != StateContainerError::ok) {
        why = "not a saved S3C2442 machine, or a damaged one";
        return false;
    }
    if (file.coreRevision != s3cStateRevision || file.layoutFingerprint != s3cLayout) {
        why = "saved by another version of Frond's S3C2442 machine";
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
    if (!open(secIdentity, stateVersion, a)) { why = "not a saved S3C2442 machine"; return false; }
    uint32_t crystal = options.crystal, ram = options.ramBytes, chip = options.chipId;
    a.Fixed32(crystal).Fixed32(ram).Fixed32(chip);
    if (!done(a, "machine")) return false;

    auto cpu = std::make_unique<Arm920SavedState>();
    if (!cpuArm920CaptureState(cpuCore, *cpu)) { why = "the CPU isn't between instructions"; return false; }
    struct Part { uint32_t fourcc; void (Arm920SavedState::*list)(StateReader&); const char* name; };
    const Part parts[] = {{secCpu, &Arm920SavedState::stateCpu<StateReader>, "CPU"},
                          {secIcache, &Arm920SavedState::stateIcache<StateReader>, "instruction cache"},
                          {secDcache, &Arm920SavedState::stateDcache<StateReader>, "data cache"},
                          {secTlb, &Arm920SavedState::stateTlb<StateReader>, "TLB"}};
    for (const auto& part : parts) {
        if (!open(part.fourcc, Arm920SavedState::stateVersion, a)) { why = std::string("no saved ") + part.name; return false; }
        ((*cpu).*part.list)(a);
        if (!done(a, part.name)) return false;
    }
    if (!cpuArm920StateFits(cpuCore, *cpu)) { why = "the saved CPU doesn't fit this one"; return false; }

    if (!open(secMemory, stateVersion, a)) { why = "no saved memory"; return false; }
    std::vector<uint8_t> sdram(options.ramBytes), stone(sizeof steppingstone);
    decltype(bootSram) savedBootSram{};
    a.DoBuffer(sdram.data(), sdram.size()).DoBuffer(stone.data(), stone.size());
    if (options.s3c2410) a.DoBuffer(savedBootSram.data(), savedBootSram.size());
    if (!done(a, "memory")) return false;

    S3cBlockCopy blocks(*this);
    if (!open(secBlocks, stateVersion, a)) { why = "no saved blocks"; return false; }
    blockStates(a, blocks);
    if (!done(a, "blocks")) return false;
    for (const auto& timer : blocks.pwm.timers) {
        if ((timer.buffer | timer.compare | timer.count | timer.compareLatch) > 0xffff) {
            why = "a saved PWM register exceeds 16 bits";
            return false;
        }
    }

    Uda1380 savedCodec;
    uint64_t savedIisRest = 0;
    bool savedCodecReset = false;
    const bool hadSound = file.find(secAudio);
    if (hadSound) {
        if (!open(secAudio, audioStateVersion, a)) { why = "the saved sound is from another version"; return false; }
        blocks.dma.runState(a);
        blocks.iis.runState(a);
        savedCodec.state(a);
        a.Do64(savedIisRest).DoBool(savedCodecReset);
        if (!done(a, "sound")) return false;
    } else {
        blocks.dma.clearRun();
        blocks.iis.clearRun();
    }

    SavedCard savedCard;
    bool savedSdPower = true;
    savedCard.section = file.find(secCard);
    if (savedCard.section) {
        if (!open(secCard, cardStateVersion, a)) { why = "the saved SD card is from another version"; return false; }
        std::vector<uint8_t> id;
        cardState(a, savedCard.in, id, savedCard.card, savedSdPower, blocks.sdi);
        if (!done(a, "SD card")) return false;
        savedCard.id.assign(id.begin(), id.end());
    } else {
        blocks.sdi.clearRun();
    }

    if (const auto* section = file.find(secUsb)) {
        const auto version = section->version;
        if (version != usbStateVersion && (version != usbSetupStateVersion || !options.s3c2410)) {
            why = "the saved USB device is from another version";
            return false;
        }
        a = file.reader(*section);
        blocks.usbDevice.runState(a);
        blocks.usbDevice.setConfiguration = false;
        if (version == usbSetupStateVersion) a.DoBool(blocks.usbDevice.setConfiguration);
        if (!done(a, "USB device")) return false;
    } else {
        blocks.usbDevice.clearRun();
    }

    if (file.find(secUartModem)) {
        if (!open(secUartModem, uartModemStateVersion, a)) { why = "the saved UART modem bits are from another version"; return false; }
        for (auto& u : blocks.uarts) a.DoBool(u.deltaCts);
        if (!done(a, "UART modem bits")) return false;
    } else {
        for (auto& u : blocks.uarts) u.deltaCts = false;
    }

    uint64_t savedHostNext = UINT64_MAX, savedHostUart[3] = {UINT64_MAX, UINT64_MAX, UINT64_MAX}, savedHostNet = UINT64_MAX;
    if (const auto* section = file.find(secHostSchedule)) {
        const uint32_t version = section->version;
        if (version != 1 && version != hostScheduleStateVersion) {
            why = "the saved host schedule is from another version";
            return false;
        }
        a = file.reader(*section);
        a.Do64(savedHostNext);
        for (auto& t : savedHostUart) a.Do64(t);
        if (version >= 2) a.Do64(savedHostNet);
        if (!done(a, "host schedule")) return false;
    }

    auto savedWifi = std::make_unique<Acx100>();
    WifiAccessPoint savedAccessPoint;
    bool savedWifiLive = false;
    const bool hadWifi = file.find(secWifi);
    if (hadWifi) {
        if (!open(secWifi, wifiStateVersion, a)) { why = "the saved Wi-Fi chip is from another version"; return false; }
        a.DoBool(savedWifiLive);
        savedWifi->state(a);
        savedAccessPoint.state(a);
        if (!done(a, "Wi-Fi chip")) return false;
    }

    if (!open(secMachine, stateVersion, a)) { why = "no saved machine counts"; return false; }
    uint64_t counts[14] = {};
    bool flags[5] = {};
    uint32_t wake = 0;
    machineCounts(a, counts, std::size(counts), flags, std::size(flags), wake);
    if (!done(a, "machine counts")) return false;

    // Nothing from here on can fail. No cpuIrq call, so the restored lines make no new edge.
    if (pcStopsArmed) setPcStops(nullptr, 0);
    stateHadSound = hadSound;
    cpuArm920ApplyState(cpuCore, *cpu);
    std::memcpy(ramBuffer, sdram.data(), sdram.size());
    std::memcpy(steppingstone, stone.data(), stone.size());
    bootSram = savedBootSram;
    intc = blocks.intc;
    clock.restoreRegisters(blocks.clock);
    memory = blocks.memory;
    pwm = blocks.pwm;
    watchdog = blocks.watchdog;
    rtc = blocks.rtc;
    sdi = blocks.sdi;
    loadedCard = std::move(savedCard);
    sdPowerWas = savedSdPower;
    usbDevice = blocks.usbDevice;
    adc = blocks.adc;
    dma = blocks.dma;
    iis = blocks.iis;
    iic = blocks.iic;
    codec = savedCodec;
    iisRest = savedIisRest;
    codecResetHigh = savedCodecReset;
    gpio = blocks.gpio;
    for (unsigned c = 0; c < 3; ++c) {
        auto sink = uarts[c].sink;
        uarts[c] = blocks.uarts[c];
        uarts[c].sink = sink;
    }
    lcd = blocks.lcd;
    hostNextNs = savedHostNext;
    std::copy(std::begin(savedHostUart), std::end(savedHostUart), std::begin(hostUartNextNs));
    hostNetNextNs = savedHostNet;
    // Older states had no chip: it starts unpowered, or reset if its pins say it has power.
    stateHadWifi = hadWifi;
    {
        auto trace = std::move(wifi.trace);
        auto send = std::move(wifi.airSend);
        auto tuned = std::move(wifi.airTuned);
        wifi = std::move(*savedWifi);
        wifi.trace = std::move(trace);
        wifi.airSend = std::move(send);
        wifi.airTuned = std::move(tuned);
        auto toStation = std::move(accessPoint.toStation);
        auto out = std::move(accessPoint.ethernetOut);
        accessPoint = std::move(savedAccessPoint);
        accessPoint.toStation = std::move(toStation);
        accessPoint.ethernetOut = std::move(out);
        wifiLiveWas = hadWifi ? savedWifiLive : false;
    }
    // The registers only: the pages, their store and the dirty marks stay this machine's.
    {
        std::vector<uint8_t> bytes;
        StateWriter w(bytes);
        blocks.nand.state(w);
        StateReader r(bytes.data(), bytes.size());
        nand.state(r);
    }
    uint64_t* targets[] = {&retiredCount, &cycleCount, &idleCount, &elapsedNs, &pclkRest, &hclkRest, &rtcRest, &nsRest,
                           &irqHeldUntil, &sleeps, &wakes, &vfpProbes, &breakpoints, &wifiAccesses};
    for (size_t i = 0; i < std::size(targets); ++i) *targets[i] = counts[i];
    irqLine = flags[0];
    fiqLine = flags[1];
    irqHeld = flags[2];
    sleeping = flags[3];
    debugWriteSeen = flags[4];
    lastWake = wake;
    stopped = {};
    undefinedPending = false;
    batchAdvanced = 0;
    leanAdvanced = 0;
    // After the CPU state, so the JIT takes its mapping and permission context from it. Fast starts with its
    // caches cleaned and emptied, over the loaded memory.
    cpuDropTranslatedCode(cpuCore);
    if (fastOn) cpuArm920LeanReset(cpuCore);
    if (clock.changed) clock.changed();
    wifiPins();
    return true;
}
