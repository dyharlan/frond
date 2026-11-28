#ifndef FROND_SOC_WINDERMERE_H
#define FROND_SOC_WINDERMERE_H

// The Windermere ASIC of the Psion Revo (and the 5mx): its register blocks at physical 0x80000000, which EPOC
// reaches at virtual 0x58000000. Each block keeps its registers; Windermere::access answers an access by
// offset and gives unknown for anything not modelled, so the machine can stop with the address. Time comes
// in through advance() in each block's own clock: 512 kHz and 2 kHz for the timers, 32768 Hz for the RTC,
// the 64 Hz tick and PWRSR's divider. Facts are from the M0 survey of the Revo ROM unless marked.

#include <cstdint>
#include <functional>
#include <vector>

namespace winIrq {
// INTSR bits (MAME's Windermere layout; TINT 11, EINT2 6, EINT3 7 and RTC match 10 match EKern's use).
enum : unsigned {
    extFiq = 0, batteryLow = 1, watchdog = 2, mediaChange = 3, codec = 4, eint1 = 5, eint2 = 6, eint3 = 7,
    tc1 = 8, tc2 = 9, rtcMatch = 10, tick = 11, uart1 = 12, uart2 = 13, lcd = 14, sspEnd = 15,
};
// Sources that go to FIQ, the rest to IRQ.
constexpr uint32_t fiqMask = 0xf;
constexpr uint32_t allMask = 0xffff;
}

enum class WinAccess : uint8_t { ok, unknown };

struct WinIntc {
    uint32_t raw = 0, enabled = 0;
    void reset() { raw = enabled = 0; }
    void raise(unsigned bit) { raw |= 1u << bit; }
    void clear(unsigned bit) { raw &= ~(1u << bit); }
    uint32_t status() const { return raw & enabled; }
    template <class A> void state(A& a) { a.Do32(raw).Do32(enabled).Require(!(raw >> 16) && !(enabled >> 16), "intc"); }
    bool irq() const { return status() & ~winIrq::fiqMask; }
    bool fiq() const { return status() & winIrq::fiqMask; }
};

// TC1 or TC2: a 16-bit down counter. CTRL bit 7 enables it, bit 6 picks periodic (reload from LOAD at
// underflow) over free running (wrap to 0xffff), bit 3 picks 512 kHz over 2 kHz (the standby wait runs
// 0x19 counts with 0x88 and takes about 49 us). ASSUMPTION "Windermere timer underflow": the interrupt and
// the reload come on the tick after the count reads 0, as on the ARM7100, and a LOAD write sets the count.
struct WinTimer {
    uint32_t load = 0, value = 0xffff, ctrl = 0;
    void reset() { load = 0; value = 0xffff; ctrl = 0; }
    bool enabled() const { return ctrl & 0x80; }
    bool periodic() const { return ctrl & 0x40; }
    bool fastClock() const { return ctrl & 0x08; }
    // Ticks of its clock; returns the underflows in them.
    uint64_t advance(uint64_t ticks);
    // Ticks of its clock to the next underflow, UINT64_MAX while it's off.
    uint64_t ticksToEvent() const { return enabled() ? uint64_t(value) + 1 : UINT64_MAX; }
    template <class A> void state(A& a) {
        a.Do32(load).Do32(value).Do32(ctrl).Require(load <= 0xffff && value <= 0xffff && ctrl <= 0xff, "timer");
    }
};

// The 32768 Hz domain: the RTC's seconds and match, the 64 Hz tick (TINT) and PWRSR's divider. The watchdog
// (WEINT, FIQ) fires when a tick comes while the last one is still pending; TEOI clears both.
struct WinRtc {
    uint32_t seconds = 0, match = 0;
    // 32768 Hz ticks into the current second.
    uint32_t sub = 0;
    uint64_t ticks = 0, watchdogs = 0;
    // EPOC's cold start (EKern 0x50007664) always sets its default time, 10:10:00 on 1 Jan of the ROM's year
    // (the default locale adds no offset). With keepNextSet, set by the machine on a cold start, the first
    // whole setting of the seconds (both halves, in either order) is dropped when it is such a time, so the RTC
    // keeps the time it has. It is cleared by that setting or by the first standby, whichever comes first, so
    // a setting after a cold start that never reached EKern's (one that switched off first) goes in.
    bool keepNextSet = false;
    // The halves written since keepNextSet was set (bit 0 0xd00, bit 1 0xd04) and the seconds before them.
    uint8_t halvesSet = 0;
    uint32_t keptSeconds = 0;
    void reset(uint32_t start) {
        seconds = start; match = 0; sub = 0; ticks = watchdogs = 0; keepNextSet = false; halvesSet = 0; keptSeconds = 0;
    }
    // A write of the low (0xd00) or high (0xd04) half of the seconds.
    void setHalf(bool high, uint32_t v);
    void endColdStart() { keepNextSet = false; halvesSet = 0; }
    // 10:10:00 on 1 Jan of a year from 2000, in seconds from 2000.
    static bool epocDefaultTime(uint32_t seconds);
    void advance(uint64_t n, WinIntc& intc);
    // 32768 Hz ticks to the next tick or second.
    uint64_t ticksToEvent() const { return 512 - (sub & 511); }
    template <class A> void state(A& a) {
        a.Do32(seconds).Do32(match).Do32(sub).Do64(ticks).Do64(watchdogs).DoBool(keepNextSet).Do8(halvesSet).Do32(keptSeconds);
        a.Require(sub < 32768 && halvesSet < 3, "rtc");
    }
};

// Ports A to E, each 8 bits. A, B and E drive the pins whose DDR bit is set; C and D drive those whose DDR
// bit is clear (the sense is inverted there). A read gives the latch on driven pins and input on the rest.
// KSCAN picks what drives the keyboard columns: 0 all high, 1 all low, 2 none, 8 + n column n alone.
struct WinGpio {
    enum Port : unsigned { a, b, c, d, e, count };
    uint8_t data[count]{}, ddr[count]{}, input[count]{};
    uint8_t kscan = 0, lcdmux = 0;
    void reset() {
        for (unsigned p = 0; p < count; ++p) data[p] = ddr[p] = 0;
        kscan = lcdmux = 0;
    }
    uint8_t driven(Port p) const { return p == c || p == d ? uint8_t(~ddr[p]) : ddr[p]; }
    uint8_t read(Port p) const { return uint8_t((data[p] & driven(p)) | (input[p] & ~driven(p))); }
    // A pin's level as the board sees it: the latch where driven, else the board's input.
    bool pin(Port p, unsigned bit) const { return (read(p) >> bit) & 1; }
    bool output(Port p, unsigned bit) const { return (driven(p) >> bit) & 1; }
    template <class A> void state(A& a) {
        a.DoBuffer(data, count).DoBuffer(ddr, count).DoBuffer(input, count).Do8(kscan).Do8(lcdmux);
        a.Require(kscan <= 0xf, "kscan");
    }
};

// A UART (0x600 UART1, the IrDA one; 0x700 UART2, the RS-232 dock and ECust's debug port). Layout from
// EKern's accessors and Euart1.pdd's and Euart2.pdd's use of them:
//   DR 0x00: write queues a byte, read takes one with its error flags in bits 8-10 (8 framing, 9 parity,
//   10 overrun; Euart2's receive loop 0x50083ed8 turns them into EPOC's frame, parity and overrun errors).
//   FCR 0x04: bit 0 break, bits 1-2 parity, bit 3 two stop bits, bit 4 FIFOs on, bits 5-6 word length.
//   BR 0x08: divisor; bits a second = 460800 / (BR + 1) (Euart1's table: 9600 is 47, 115200 is 3).
//   CON 0x0c: bit 0 enable, bit 2 SIR (IrDA) on UART1.
//   FLG 0x10: bits 0-2 the modem inputs (below), 3 busy, 4 receive empty, 5 transmit full, 6 receive full,
//   7 transmit empty.
//   INT 0x14 raw interrupts (a write clears the latched modem status one), INTM 0x18 the mask, INTR 0x1c the
//   masked ones Euart2's handler reads: bit 0 receive, bit 1 transmit, bit 2 modem status.
// Euart2's signals (0x50083c08) read FLG bit 0 clear as CTS, bit 1 set as DSR and bit 2 clear as DCD; the
// board sets modemInputs in those senses. A change of them latches INT bit 2 until a write to INT.
// Bytes take 10 bit times to go out and come in. ASSUMPTION "Windermere UART interrupts": receive while the
// receive FIFO holds a byte, transmit while the transmit FIFO is at most half full (empty with FIFOs off),
// as on the PrimeCell UART but without its receive threshold and timeout. FIFOs hold 16 bytes (1 when off);
// a byte that comes in to a full one is lost (an overrun) and the last byte in the FIFO gets bit 10, as the
// EP7211's UARTDR does.
// Receive runs on byte slots rxNextNs apart from the enable, whether a far end is there or not, so the
// state is the same with or without one.
struct WinUart {
    static constexpr unsigned depth = 16;
    static constexpr uint32_t overrunError = 0x400;
    uint32_t fcr = 0, br = 0, con = 0, intm = 0;
    // UART1's 0x628, unknown (EKern ord90 writes 2): kept as written.
    uint32_t extra = 0;
    uint64_t sent = 0, received = 0, overruns = 0;
    uint8_t tx[depth]{};
    // Each received byte with its error bits (8-10).
    uint16_t rx[depth]{};
    uint32_t txHead = 0, txCount = 0, rxHead = 0, rxCount = 0;
    // The byte in the shifter goes out at txDoneNs; the next byte can come in at rxNextNs.
    bool shifting = false;
    uint8_t shifter = 0;
    uint64_t txDoneNs = 0, rxNextNs = 0;
    // FLG bits 0-2 as the board's lines give them, and INT bit 2 latched by a change of them.
    uint8_t modemInputs = 0;
    bool modemChanged = false;
    // Each byte sent, at the time its last bit goes out.
    std::function<void(uint8_t, uint64_t)> sink;
    // The line's far end, each called with the byte slot's time: live says a byte can come in at all (a peer
    // there and the line open), pending that one is waiting and take gets it. Null live is no far end.
    std::function<bool()> live;
    std::function<bool(uint64_t)> pending;
    std::function<bool(uint8_t&, uint64_t)> take;
    // CON, FCR or BR written.
    std::function<void()> changed;

    void reset() {
        fcr = br = con = intm = extra = 0;
        txHead = txCount = rxHead = rxCount = 0;
        shifting = false;
        shifter = 0;
        modemChanged = false;
    }
    bool enabled() const { return con & 1; }
    bool sir() const { return con & 4; }
    unsigned fifoDepth() const { return fcr & 0x10 ? depth : 1; }
    uint32_t baud() const { return 460800 / ((br & 0xfff) + 1); }
    uint64_t byteNs() const { return 10ull * 1000000000 / baud(); }
    bool receiving() const { return enabled() && live && pending && take && live(); }
    uint32_t flags() const {
        return (modemInputs & 7) | (shifting || txCount ? 0x08 : 0) | (rxCount ? 0 : 0x10) |
               (txCount >= fifoDepth() ? 0x20 : 0) | (rxCount >= fifoDepth() ? 0x40 : 0) | (txCount ? 0 : 0x80);
    }
    uint32_t raw() const {
        if (!enabled()) return modemChanged ? 4u : 0u;
        return (rxCount ? 1u : 0u) | (txCount <= (fifoDepth() == 1 ? 0 : depth / 2) ? 2u : 0u) | (modemChanged ? 4u : 0u);
    }
    uint32_t masked() const { return raw() & intm; }
    // The board's modem inputs (FLG bits 0-2); a change latches the modem status interrupt.
    void setModemInputs(uint8_t bits) {
        bits &= 7;
        if (bits != modemInputs) modemChanged = true;
        modemInputs = bits;
    }
    void write(uint8_t byte, uint64_t now);
    uint32_t read();
    // Time moves to now: bytes finish going out and come in from the far end, in time order.
    void advanceTo(uint64_t now);
    // The next time advanceTo has work, UINT64_MAX with none: a byte going out, or the next receive slot
    // while a byte can come in.
    uint64_t nextEvent() const;
    template <class A> void state(A& a) {
        a.Do32(fcr).Do32(br).Do32(con).Do32(intm).Do32(extra).Do64(sent).Do64(received).Do64(overruns);
        a.DoBuffer(tx, depth).DoBuffer16(rx, depth).Do32(txHead).Do32(txCount).Do32(rxHead).Do32(rxCount);
        a.DoBool(shifting).Do8(shifter).Do64(txDoneNs).Do64(rxNextNs).Do8(modemInputs).DoBool(modemChanged);
        a.Require(txHead < depth && txCount <= depth && rxHead < depth && rxCount <= depth && modemInputs < 8, "uart fifo");
    }

   private:
    void startNext(uint64_t at);
    void receiveSlot(uint64_t at);
};

// The SSP to the ADS7843-type ADC. SSCR0 bits 0-3 are the frame size less one, bit 7 the enable; SSSR bit 2
// receive not empty, bit 3 busy. Each SSDR write gives one received frame at once. A frame's byte goes out
// in SSDR bits 15-8 and comes back in bits 7-0 (EKern's ADC read, ord327 and ord461). ASSUMPTION "ADS7843
// replies": after a command byte (bit 7 set, channel in bits 6-4) the next two frames give the 12-bit
// result as busy, D11-D5, then D4-D0 in the top five bits, as on the ADS7843.
struct WinSsp {
    uint32_t sscr0 = 0, sscr1 = 0, sssr = 0;
    uint8_t rx[16]{};
    uint32_t rxHead = 0, rxCount = 0;
    uint16_t result = 0;
    uint32_t phase = 0;  // frames since the last command
    uint64_t conversions = 0, channelConversions[8]{};
    // The ADC's eight inputs, 12 bits each, set by the board.
    uint16_t channel[8]{};
    void reset() { sscr0 = sscr1 = sssr = 0; rxHead = rxCount = 0; phase = 0; result = 0; }
    void write(uint32_t value);
    uint32_t read();
    uint32_t status() const { return (sssr & ~0xcu) | (rxCount ? 4u : 0u); }
    template <class A> void state(A& a) {
        a.Do32(sscr0).Do32(sscr1).Do32(sssr).DoBuffer(rx, sizeof rx).Do32(rxHead).Do32(rxCount).Do16(result);
        a.Do32(phase).Do64(conversions);
        for (auto& c : channelConversions) a.Do64(c);
        a.DoBuffer16(channel, 8).Require(rxHead < 16 && rxCount <= 16, "ssp fifo");
    }
};

// The codec interface to the MSM7717: 8-bit A-law samples at 8 kHz through an 8-byte transmit FIFO. From
// Esdrv.pdd (0x50098020) and EKern's accessors (0x5000d8a0-0x5000d8e8): CONFG 3 starts it and 0 stops it,
// the interrupt handler (0x500983d4) writes CODR until COLFG bit 1 says the FIFO is full and ends with COEOI,
// and INTENS bit 4 is the codec's interrupt. A-law: Esdrv pads with 0x55 (A-law's zero) and the ROM's alarm
// sounds (Record files in Z:\System\Alarms) end in runs of 0x55.
// Every 64 ticks of the 512 kHz clock (8 kHz) while CONFG bits 0-1 aren't both clear, the codec takes the next
// byte from the FIFO and raises the interrupt while 4 or fewer are left; COEOI clears it. ASSUMPTION
// "Windermere codec FIFO": the interrupt at half full, the last byte sent again when the FIFO runs dry, a byte
// written to a full FIFO dropped, the FIFO emptied and the sample clock started afresh when CONFG turns it on
// or off (on also starts from 0x55, so a new sound doesn't begin with the last one's byte), an interrupt
// already raised staying up after CONFG turns it off until COEOI, COLFG's other bits 0, and CODR reads as 0x55
// (the Revo has no microphone).
struct WinCodec {
    static constexpr unsigned depth = 8, ticksPerSample = 64;
    static constexpr uint8_t silence = 0x55;
    uint32_t confg = 0, lastSample = 0;
    uint64_t samples = 0;
    // The transmit FIFO, 512 kHz ticks into the current sample, the byte being sent and counts.
    uint8_t fifo[depth]{};
    uint32_t head = 0, count = 0, phase = 0;
    uint8_t out = silence;
    uint64_t played = 0, underruns = 0, overruns = 0;
    void reset() {
        confg = lastSample = 0;
        samples = 0;
        clearFifo();
        out = silence;
        played = underruns = overruns = 0;
    }
    void clearFifo() { head = count = phase = 0; }
    bool on() const { return confg & 3; }
    uint32_t flags() const { return count >= depth ? 2u : 0u; }
    void write(uint8_t byte) {
        lastSample = byte;
        ++samples;
        if (count >= depth) { ++overruns; return; }
        fifo[(head + count) % depth] = byte;
        ++count;
    }
    void setConfig(uint32_t v) {
        const bool was = on();
        confg = v & 0xff;
        if (was != on()) clearFifo();
        if (!was && on()) out = silence;
    }
    // 512 kHz ticks to the next sample, UINT64_MAX while off.
    uint64_t ticksToEvent() const { return on() ? ticksPerSample - phase : UINT64_MAX; }
    // Moves on by ticks; each sample sent calls sent(byte, ticks from it to the end of the step).
    template <class F> void advance(uint64_t ticks, WinIntc& intc, F&& sent) {
        if (!on()) return;
        while (ticks >= ticksPerSample - phase) {
            ticks -= ticksPerSample - phase;
            phase = 0;
            if (count) {
                out = fifo[head];
                head = (head + 1) % depth;
                --count;
            } else {
                ++underruns;
            }
            ++played;
            if (count <= depth / 2) intc.raise(winIrq::codec);
            sent(out, ticks);
        }
        phase += uint32_t(ticks);
    }
    // In the blocks section, as before state version 8.
    template <class A> void state(A& a) { a.Do32(confg).Do32(lastSample).Do64(samples); }
    // The FIFO and the sample clock, a section of their own from state version 8.
    template <class A> void stateFifo(A& a) {
        a.DoBuffer(fifo, depth).Do32(head).Do32(count).Do32(phase).Do8(out).Do64(played).Do64(underruns).Do64(overruns);
        a.Require(head < depth && count <= depth && phase < ticksPerSample, "codec fifo");
    }
};

// BZCONT: bit 0 the buzzer's level; with bit 1 set each TC1 underflow toggles the buzzer instead (MAME's
// layout). EKern's tone (0x5000c8e4) sets bit 1 with TC1 periodic at 512 kHz and LOAD 256000 / f - 1, a tone
// of f Hz; its click (0x5000ca78) clears bit 1 and holds bit 0 high for 6 or 13 writes. Nothing reads it back.
namespace winBuzzer {
constexpr uint32_t level = 1, timerToggle = 2;
}

// The LCD controller's registers. LCDCTL bit 0 turns the panel on, DBAR1 is the frame's physical address,
// LCDT0 bits 4-9 give the width (+16) and LCDT1 bits 0-9 the height (+1). 0x214 and 0x21C are unknown
// (EKern ord156 and ord157 read them); they keep what was written and start at 0.
struct WinLcd {
    uint32_t reg[12]{};  // 0x200 to 0x22c
    void reset() { for (auto& r : reg) r = 0; }
    bool on() const { return reg[0] & 1; }
    uint32_t frame() const { return reg[4]; }
    unsigned width() const { return (reg[8] & 0x3f0) + 16; }
    unsigned height() const { return (reg[9] & 0x3ff) + 1; }
    template <class A> void state(A& a) { a.DoBuffer32(reg, 12); }
};

// One frame as the panel shows it: each pixel's palette value, 0 (clear) to 15 (darkest).
struct WinFrame {
    unsigned width = 0, height = 0, bpp = 0;
    uint16_t palette[16]{};
    std::vector<uint8_t> level;
};

// The frame at lcd.frame(): 16 palette words, then the pixels, rows packed, the first pixel in each byte's
// low bits. Palette word 0 bits 12-13 give the depth, 0 1 bpp, 1 2 bpp, 2 4 bpp (ASSUMPTION "Windermere
// palette depth": EPOC writes 0x200e for its 16 greys; 3 for 8 bpp isn't used by EPOC and gives false). Each
// word's low 4 bits are the level its pixel value shows. read(pa, dst, n) fills n bytes, false if it can't.
// With the panel off every pixel is 0.
bool winLcdDecode(const WinLcd& lcd, const std::function<bool(uint32_t, void*, size_t)>& read, WinFrame& out);

// Memory configuration, power, pump and buzzer registers kept as written.
struct WinPower {
    uint32_t pwrcnt = 0;
    uint32_t halts = 0, standbys = 0;
    // PWRSR's flags outside the divider. EKern's startup reason (0x5000d10c) reads bit 13 as a cold start
    // (power on), bit 12 as a power fail and bit 11 as a warm start; with none it's the reset button. It clears
    // them with STFCLR after. The machine sets coldStart at power on and on a hard reset. ASSUMPTION
    // "Windermere PWRSR flags": bits 14-15 at 0. Bit 9 (WUON) latches a press of
    // the wake-up pin, bit 8 (WUDR) reads the pin; EKern's standby loop (0x5000e2c4) reads both after an
    // EINT2 wake and only wakes for good with WUON set. ASSUMPTION "Windermere WUON and WUDR": the
    // ARM7100 family's SYSFLG layout, WUON cleared by STFCLR.
    static constexpr uint32_t coldStart = 0x2000;
    uint32_t flags = 0;
    bool wakeLevel = false;
    // PWRSR bit 7 (DCDET): mains in. A board input, set by the machine; not reset and not saved.
    static constexpr uint32_t dcDetect = 0x80;
    bool mains = false;
    void reset() { pwrcnt = 0; halts = standbys = 0; flags = 0; wakeLevel = false; }
    // PWRCNT bit 2: CPU at 10 x the 3.6864 MHz crystal, else 5 x.
    bool fastClock() const { return pwrcnt & 4; }
    template <class A> void state(A& a) { a.Do32(pwrcnt).Do32(halts).Do32(standbys).Do32(flags).DoBool(wakeLevel); }
};

class Windermere {
   public:
    static constexpr uint32_t base = 0x80000000, size = 0x1000;
    static constexpr uint32_t crystal = 3686400;

    void reset(uint32_t rtcStart);
    // One access at offset (0 to 0xfff) of size bytes. Byte and halfword reads give their part of the word;
    // narrower writes only reach the byte-wide registers (GPIO, KSCAN, UART CON and the masks) and go in as
    // the register's value. unknown leaves value alone.
    WinAccess access(uint32_t offset, unsigned size, bool write, uint32_t& value);

    // The wake-up pin (the On key on the Revo): a press raises EINT2 and sets WUON.
    void wakePin(bool level) {
        if (level && !power.wakeLevel) {
            power.flags |= wuon;
            intc.raise(winIrq::eint2);
        }
        power.wakeLevel = level;
    }
    static constexpr uint32_t wudr = 1u << 8, wuon = 1u << 9;

    uint32_t cpuHz() const { return crystal * (power.fastClock() ? 10 : 5); }
    // Time in each clock domain; underflows and ticks raise their interrupts.
    void advance(uint64_t ticks512k, uint64_t ticks2k, uint64_t ticks32k);
    // Guest time in ns, set by the machine before each access and as time moves (the UARTs use it).
    uint64_t timeNs = 0;
    void advanceUarts(uint64_t now);
    // The UART interrupts as levels on INTSR from their masked state.
    void uartLines();

    WinIntc intc;
    WinTimer timers[2];
    WinRtc rtc;
    WinGpio gpio;
    WinUart uarts[2];
    WinSsp ssp;
    WinCodec codec;
    WinLcd lcd;
    WinPower power;
    uint32_t memcfg1 = 0, memcfg2 = 0, dramcfg = 0, pumpcon = 0, bzcont = 0;
    // TEOI writes: the ticks EKern has taken.
    uint64_t tickAcks = 0;

    // Every block's registers for a saved machine; the callbacks stay the machine's.
    template <class A> void state(A& a) {
        intc.state(a);
        for (auto& t : timers) t.state(a);
        rtc.state(a);
        gpio.state(a);
        for (auto& u : uarts) u.state(a);
        ssp.state(a);
        codec.state(a);
        lcd.state(a);
        power.state(a);
        a.Do32(memcfg1).Do32(memcfg2).Do32(dramcfg).Do32(pumpcon).Do32(bzcont).Do64(tickAcks);
        a.DoBool(haltRequested).DoBool(standbyRequested);
    }

    // A HALT or STBY write, for the machine to idle or stop at.
    bool haltRequested = false, standbyRequested = false;
    // After a write to a GPIO data, DDR or KSCAN register, for the board's pins.
    std::function<void()> pinsChanged;
    // Port A's inputs while KSCAN drives the columns (the board's key matrix); null reads no keys down.
    std::function<uint8_t(uint8_t kscan)> keyboardRows;
    // Each codec sample as it's sent, with its guest time in ns.
    std::function<void(uint8_t, uint64_t)> codecSent;
    // After a write to BZCONT or to TC1's LOAD or CTRL, at timeNs, for the sound to follow the buzzer.
    std::function<void()> buzzerChanged;

   private:
    WinAccess gpioAccess(uint32_t word, bool write, uint32_t& value);
    WinAccess uartAccess(unsigned n, uint32_t reg, bool write, uint32_t& value);
};

#endif
