#include "soc_Windermere.h"

#include <algorithm>

void Windermere::reset(uint32_t rtcStart) {
    intc.reset();
    for (auto& t : timers) t.reset();
    rtc.reset(rtcStart);
    gpio.reset();
    for (auto& u : uarts) u.reset();
    ssp.reset();
    codec.reset();
    lcd.reset();
    power.reset();
    // ASSUMPTION "Windermere MEMCFG1 at reset": 0, a 32-bit CS0. The bootstrap then sets CS1 to 32 bits too.
    memcfg1 = memcfg2 = dramcfg = pumpcon = bzcont = 0;
    haltRequested = standbyRequested = false;
    tickAcks = 0;
}

void Windermere::advance(uint64_t ticks512k, uint64_t ticks2k, uint64_t ticks32k) {
    for (unsigned n = 0; n < 2; ++n) {
        WinTimer& t = timers[n];
        if (!t.enabled()) continue;
        if (t.advance(t.fastClock() ? ticks512k : ticks2k)) intc.raise(n ? winIrq::tc2 : winIrq::tc1);
    }
    if (ticks32k) rtc.advance(ticks32k, intc);
    // A sample's time: timeNs, the end of this step, less the ticks after it (1953.125 ns each).
    codec.advance(ticks512k, intc, [&](uint8_t byte, uint64_t after) {
        if (!codecSent) return;
        const uint64_t back = after * 15625 / 8;
        codecSent(byte, timeNs > back ? timeNs - back : 0);
    });
}

WinAccess Windermere::access(uint32_t offset, unsigned size, bool write, uint32_t& value) {
    const uint32_t word = offset & ~3u;
    // Narrow writes only at the register's own address; narrow reads take their part of the word.
    if (write && (offset & 3)) return WinAccess::unknown;
    const unsigned shift = (offset & 3) * 8;
    uint32_t v = write ? value : 0;
    WinAccess result = WinAccess::ok;
    auto rw = [&](uint32_t& reg) {
        if (write) reg = v;
        else v = reg;
    };
    auto readOnly = [&](uint32_t reg) {
        if (write) result = WinAccess::unknown;
        else v = reg;
    };
    auto writeOnly = [&](auto&& f) {
        if (!write) result = WinAccess::unknown;
        else f();
    };

    // Only the LCD registers EKern and ECust use; 0x208, 0x20c, 0x22c and the rest stop the machine.
    if (word >= 0x200 && word <= 0x228 && word != 0x208 && word != 0x20c) {
        rw(lcd.reg[(word - 0x200) / 4]);
    } else if (word >= 0x600 && word < 0x620) {
        result = uartAccess(0, word - 0x600, write, v);
        uartLines();
    } else if (word >= 0x700 && word < 0x720) {
        result = uartAccess(1, word - 0x700, write, v);
        uartLines();
    } else if (word >= 0xe00 && word <= 0xe2c) {
        result = gpioAccess(word, write, v);
    } else if ((word >= 0xc00 && word < 0xc10) || (word >= 0xc20 && word < 0xc30)) {
        WinTimer& t = timers[word >= 0xc20];
        switch (word & 0xf) {
            case 0x0:
                if (write) { t.load = v & 0xffff; t.value = t.load; }
                else v = t.load;
                if (write && word == 0xc00 && buzzerChanged) buzzerChanged();
                break;
            case 0x4: readOnly(t.value); break;
            case 0x8:
                rw(t.ctrl);
                t.ctrl &= 0xff;
                if (write && word == 0xc08 && buzzerChanged) buzzerChanged();
                break;
            case 0xc: writeOnly([&] { intc.clear(word >= 0xc20 ? winIrq::tc2 : winIrq::tc1); }); break;
        }
    } else {
        switch (word) {
            case 0x000: rw(memcfg1); break;
            case 0x004: rw(memcfg2); break;
            case 0x100: rw(dramcfg); break;
            // PWRSR: bits 0-5 the 64 Hz divider (EKern ord337 takes (PWRSR - 0x20) & 0x3f).
            case 0x400: readOnly(power.flags | (power.mains ? WinPower::dcDetect : 0) | (power.wakeLevel ? wudr : 0) | (rtc.sub >> 9)); break;
            case 0x404: rw(power.pwrcnt); break;
            case 0x408: writeOnly([&] { ++power.halts; haltRequested = true; }); break;
            case 0x40c:
                writeOnly([&] {
                    ++power.standbys;
                    standbyRequested = true;
                    rtc.endColdStart();
                });
                break;
            case 0x410: writeOnly([&] { intc.clear(winIrq::batteryLow); }); break;
            case 0x414: writeOnly([&] { intc.clear(winIrq::mediaChange); }); break;
            // TEOI clears the watchdog too. ASSUMPTION "Windermere TEOI clears WEINT", as the ARM7100 family's
            // does: EKern enables WEINT right after its first TEOI and resets if it's pending then.
            case 0x418:
                writeOnly([&] {
                    intc.clear(winIrq::tick);
                    intc.clear(winIrq::watchdog);
                    ++tickAcks;
                });
                break;
            // STFCLR: ASSUMPTION "Windermere STFCLR": clears PWRSR's flags.
            case 0x41c: writeOnly([&] { power.flags = 0; }); break;
            case 0x420: writeOnly([&] { intc.clear(winIrq::eint2); }); break;
            case 0x500: readOnly(intc.status()); break;
            case 0x504: readOnly(intc.raw); break;
            case 0x508:
                if (write) intc.enabled |= v & winIrq::allMask;
                else v = intc.enabled;
                break;
            case 0x50c: writeOnly([&] { intc.enabled &= ~v; }); break;
            case 0x628: rw(uarts[0].extra); break;
            case 0x900: rw(pumpcon); break;
            case 0xa00:
                if (write) codec.write(uint8_t(v));
                else v = WinCodec::silence;
                break;
            case 0xa04:
                if (write) codec.setConfig(v);
                else v = codec.confg;
                break;
            case 0xa08: readOnly(codec.flags()); break;
            case 0xa0c: writeOnly([&] { intc.clear(winIrq::codec); }); break;
            case 0xb00: rw(ssp.sscr0); break;
            case 0xb04: rw(ssp.sscr1); break;
            case 0xb0c:
                if (write) ssp.write(v);
                else v = ssp.read();
                break;
            case 0xb14:
                if (write) ssp.sssr = v;
                else v = ssp.status();
                break;
            case 0xc40:
                rw(bzcont);
                if (write && buzzerChanged) buzzerChanged();
                break;
            case 0xd00:
                if (write) rtc.setHalf(false, v);
                else v = rtc.seconds & 0xffff;
                break;
            case 0xd04:
                if (write) rtc.setHalf(true, v);
                else v = rtc.seconds >> 16;
                break;
            case 0xd08:
                if (write) rtc.match = (rtc.match & 0xffff0000u) | (v & 0xffff);
                else v = rtc.match & 0xffff;
                break;
            case 0xd0c:
                if (write) rtc.match = (rtc.match & 0xffff) | (v << 16);
                else v = rtc.match >> 16;
                break;
            case 0xd10: writeOnly([&] { intc.clear(winIrq::rtcMatch); }); break;
            default: result = WinAccess::unknown;
        }
    }
    if (result == WinAccess::ok && !write) value = size == 4 ? v : (v >> shift) & ((1u << (8 * size)) - 1);
    return result;
}

WinAccess Windermere::gpioAccess(uint32_t word, bool write, uint32_t& value) {
    static constexpr int dataPort[12] = {0, 1, 2, 3, -1, -1, -1, -1, 4, -1, -1, -1};
    static constexpr int ddrPort[12] = {-1, -1, -1, -1, 0, 1, 2, 3, -1, 4, -1, -1};
    const unsigned slot = (word - 0xe00) / 4;
    if (word == 0xe28) {
        if (!write) return WinAccess::unknown;
        gpio.kscan = uint8_t(value & 0xf);
        if (pinsChanged) pinsChanged();
        return WinAccess::ok;
    }
    if (word == 0xe2c) {
        if (write) gpio.lcdmux = uint8_t(value);
        else value = gpio.lcdmux;
        return WinAccess::ok;
    }
    const int dp = dataPort[slot], ddp = ddrPort[slot];
    if (dp >= 0) {
        const auto p = WinGpio::Port(dp);
        if (write) {
            gpio.data[p] = uint8_t(value);
            if (pinsChanged) pinsChanged();
        } else {
            // Port A's rows join the board's own levels there (PA7 isn't a row).
            if (p == WinGpio::a && keyboardRows) {
                const uint8_t saved = gpio.input[p];
                gpio.input[p] = uint8_t(saved | keyboardRows(gpio.kscan));
                value = gpio.read(p);
                gpio.input[p] = saved;
            } else {
                value = gpio.read(p);
            }
        }
        return WinAccess::ok;
    }
    if (ddp >= 0) {
        const auto p = WinGpio::Port(ddp);
        if (write) {
            gpio.ddr[p] = uint8_t(value);
            if (pinsChanged) pinsChanged();
        } else {
            value = gpio.ddr[p];
        }
        return WinAccess::ok;
    }
    return WinAccess::unknown;
}

WinAccess Windermere::uartAccess(unsigned n, uint32_t reg, bool write, uint32_t& value) {
    WinUart& u = uarts[n];
    auto changed = [&] { if (u.changed) u.changed(); };
    switch (reg) {
        case 0x00:
            if (write) u.write(uint8_t(value), timeNs);
            else value = u.read();
            return WinAccess::ok;
        case 0x04: if (write) { u.fcr = value & 0x7f; changed(); } else value = u.fcr; return WinAccess::ok;
        case 0x08: if (write) { u.br = value & 0xfff; changed(); } else value = u.br; return WinAccess::ok;
        case 0x0c:
            if (write) {
                const bool was = u.enabled();
                u.con = value & 0xff;
                if (u.enabled() && !was) {
                    u.rxNextNs = timeNs + u.byteNs();
                    u.advanceTo(timeNs);
                }
                changed();
            } else {
                value = u.con;
            }
            return WinAccess::ok;
        case 0x10: if (write) return WinAccess::unknown; value = u.flags(); return WinAccess::ok;
        // INT reads the raw interrupts; a write clears the latched modem status one.
        case 0x14: if (write) u.modemChanged = false; else value = u.raw(); return WinAccess::ok;
        case 0x18: if (write) u.intm = value & 0xff; else value = u.intm; return WinAccess::ok;
        case 0x1c: if (write) return WinAccess::unknown; value = u.masked(); return WinAccess::ok;
    }
    return WinAccess::unknown;
}

void Windermere::advanceUarts(uint64_t now) {
    timeNs = now;
    for (auto& u : uarts) u.advanceTo(now);
    uartLines();
}

void Windermere::uartLines() {
    for (unsigned n = 0; n < 2; ++n) {
        if (uarts[n].masked()) intc.raise(n ? winIrq::uart2 : winIrq::uart1);
        else intc.clear(n ? winIrq::uart2 : winIrq::uart1);
    }
}

void WinUart::startNext(uint64_t at) {
    shifter = tx[txHead];
    txHead = (txHead + 1) % depth;
    --txCount;
    shifting = true;
    txDoneNs = at + byteNs();
}

void WinUart::write(uint8_t byte, uint64_t now) {
    if (txCount >= fifoDepth()) return;  // lost, as the FIFO is full
    tx[(txHead + txCount) % depth] = byte;
    ++txCount;
    if (enabled() && !shifting) startNext(now);
}

uint32_t WinUart::read() {
    if (!rxCount) return 0;
    const uint32_t b = rx[rxHead];
    rxHead = (rxHead + 1) % depth;
    --rxCount;
    return b;
}

// One receive slot at its time: a byte the far end has waiting comes in.
void WinUart::receiveSlot(uint64_t at) {
    uint8_t b;
    if (!pending(at) || !take(b, at)) return;
    ++received;
    if (rxCount < fifoDepth()) {
        rx[(rxHead + rxCount) % depth] = b;
        ++rxCount;
    } else {
        ++overruns;
        rx[(rxHead + rxCount - 1) % depth] |= overrunError;
    }
}

void WinUart::advanceTo(uint64_t now) {
    const uint64_t step = byteNs();
    // With no byte able to come in, the slots move on past now at once.
    if (enabled() && rxNextNs <= now && !receiving()) rxNextNs += ((now - rxNextNs) / step + 1) * step;
    // A catch-up longer than a FIFO (only after a load or a live change mid-run) keeps its last slots.
    if (enabled() && rxNextNs + 2 * depth * step <= now) rxNextNs += ((now - rxNextNs) / step - 2 * depth) * step;
    for (;;) {
        const bool tx = shifting && txDoneNs <= now;
        const bool rxSlot = enabled() && rxNextNs <= now;
        if (!tx && !rxSlot) break;
        if (tx && (!rxSlot || txDoneNs <= rxNextNs)) {
            shifting = false;
            ++sent;
            if (sink) sink(shifter, txDoneNs);
            if (enabled() && txCount) startNext(txDoneNs);
            continue;
        }
        if (receiving()) receiveSlot(rxNextNs);
        rxNextNs += step;
    }
    if (enabled() && !shifting && txCount) startNext(now);
}

uint64_t WinUart::nextEvent() const {
    uint64_t at = shifting ? txDoneNs : UINT64_MAX;
    if (receiving()) at = std::min(at, rxNextNs);
    return at;
}
