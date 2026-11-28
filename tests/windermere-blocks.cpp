// The Windermere blocks on their own: register access and unknown offsets, interrupt enables and FIQ/IRQ,
// TC1/TC2 underflows, the 64 Hz tick, its watchdog and the RTC, PWRSR and PWRCNT, GPIO DDR sense, UART
// idle flags, the ADC replies as EKern reads them, the Revo EEPROM read through the GPIO pins, the codec's
// FIFO, COLFG and interrupt on the 512 kHz clock, the buzzer's callbacks, and the speaker's frames
// (revo_sound.h): A-law, the amplifier and volume pins, a click, a TC1 tone and the quiet gaps.

#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "revo_board.h"
#include "revo_eeprom.h"
#include "revo_sound.h"
#include "soc_Windermere.h"

namespace {
uint32_t rd(Windermere& w, uint32_t off, unsigned size = 4) {
    uint32_t v = 0xdeadbeef;
    assert(w.access(off, size, false, v) == WinAccess::ok);
    return v;
}
void wr(Windermere& w, uint32_t off, uint32_t v, unsigned size = 4) {
    assert(w.access(off, size, true, v) == WinAccess::ok);
}
bool unknown(Windermere& w, uint32_t off, bool write, unsigned size = 4) {
    uint32_t v = 0;
    return w.access(off, size, write, v) == WinAccess::unknown;
}

void testUnknown() {
    Windermere w;
    w.reset(0);
    for (uint32_t off : {0x008u, 0x0fcu, 0x208u, 0x20cu, 0x22cu, 0x230u, 0x510u, 0x518u, 0x620u, 0x800u, 0xa10u, 0xb08u, 0xc10u,
                         0xc44u, 0xd14u, 0xe30u, 0xffcu})
        assert(unknown(w, off, false) && unknown(w, off, true));
    // Write-only and read-only registers the other way.
    assert(unknown(w, 0x400, true) && unknown(w, 0x408, false) && unknown(w, 0x50c, false) && unknown(w, 0xc04, true));
    assert(unknown(w, 0xe28, false) && unknown(w, 0x610, true) && unknown(w, 0xa08, true));
    // A narrow write off the register's own address.
    assert(unknown(w, 0xe01, true, 1));
    // The stubs M0 named keep what was written.
    wr(w, 0x214, 0x1234);
    wr(w, 0x21c, 0x5678);
    wr(w, 0x628, 2);
    assert(rd(w, 0x214) == 0x1234 && rd(w, 0x21c) == 0x5678 && rd(w, 0x628) == 2);
}

void testInterrupts() {
    Windermere w;
    w.reset(0);
    w.intc.raise(winIrq::tick);
    w.intc.raise(winIrq::batteryLow);
    assert(rd(w, 0x504) == ((1u << winIrq::tick) | 2) && rd(w, 0x500) == 0);
    assert(!w.intc.irq() && !w.intc.fiq());
    wr(w, 0x508, 1u << winIrq::tick);
    assert(w.intc.irq() && !w.intc.fiq() && rd(w, 0x500) == 1u << winIrq::tick);
    wr(w, 0x508, 2);
    assert(w.intc.fiq() && rd(w, 0x508) == ((1u << winIrq::tick) | 2));
    wr(w, 0x50c, 0xffffffff);
    assert(rd(w, 0x508) == 0 && !w.intc.irq() && !w.intc.fiq());
    // End-of-interrupt registers.
    wr(w, 0x418, 0);
    wr(w, 0x410, 0);
    assert(w.intc.raw == 0 && w.tickAcks == 1);
    w.intc.raise(winIrq::eint2);
    w.intc.raise(winIrq::tc1);
    w.intc.raise(winIrq::tc2);
    w.intc.raise(winIrq::rtcMatch);
    w.intc.raise(winIrq::codec);
    for (uint32_t eoi : {0x420u, 0xc0cu, 0xc2cu, 0xd10u, 0xa0cu}) wr(w, eoi, 0);
    assert(w.intc.raw == 0);
}

void testTimers() {
    Windermere w;
    w.reset(0);
    // Free running at 512 kHz: LOAD sets the count, the first underflow is value + 1 ticks in, then every 0x10000.
    wr(w, 0xc00, 0x19);
    wr(w, 0xc08, 0x88, 1);
    assert(rd(w, 0xc04) == 0x19 && rd(w, 0xc08, 1) == 0x88);
    w.advance(0x19, 0, 0);
    assert(rd(w, 0xc04) == 0 && !(w.intc.raw & (1u << winIrq::tc1)));
    w.advance(1, 0, 0);
    assert(rd(w, 0xc04) == 0xffff && (w.intc.raw & (1u << winIrq::tc1)));
    WinTimer t;
    t.ctrl = 0x80;
    t.value = 5;
    assert(t.advance(6 + 0x10000 * 2) == 3 && t.value == 0xffff);
    // Periodic: reloads from LOAD.
    t.ctrl = 0xc0;
    t.load = 9;
    t.value = 9;
    assert(t.ticksToEvent() == 10);
    assert(t.advance(10) == 1 && t.value == 9);
    assert(t.advance(25) == 2 && t.value == 4);
    // Off: nothing moves.
    t.ctrl = 0;
    assert(t.advance(1000) == 0 && t.value == 4 && t.ticksToEvent() == UINT64_MAX);
    // TC2 on the 2 kHz clock ignores 512 kHz ticks.
    wr(w, 0xc20, 3);
    wr(w, 0xc28, 0xc0, 1);
    w.advance(1000, 3, 0);
    assert(rd(w, 0xc24) == 0 && !(w.intc.raw & (1u << winIrq::tc2)));
    w.advance(0, 1, 0);
    assert(rd(w, 0xc24) == 3 && (w.intc.raw & (1u << winIrq::tc2)));
}

void testRtcAndPower() {
    Windermere w;
    w.reset(0x12345678);
    assert(rd(w, 0xd00) == 0x5678 && rd(w, 0xd04) == 0x1234);
    // 64 Hz: one tick every 512 RTC ticks, PWRSR's divider counts them.
    w.advance(0, 0, 511);
    assert(w.rtc.ticks == 0 && (rd(w, 0x400) & 0x3f) == 0);
    w.advance(0, 0, 1);
    assert(w.rtc.ticks == 1 && (w.intc.raw & (1u << winIrq::tick)) && (rd(w, 0x400) & 0x3f) == 1);
    // Still pending at the next tick: the watchdog.
    w.advance(0, 0, 512);
    assert(w.rtc.ticks == 2 && (w.intc.raw & (1u << winIrq::watchdog)) && w.rtc.watchdogs == 1);
    wr(w, 0x418, 0);
    assert(!(w.intc.raw & ((1u << winIrq::watchdog) | (1u << winIrq::tick))));
    // The second goes over after 32768, with the match.
    wr(w, 0xd0c, 0x1234);
    wr(w, 0xd08, 0x5679);
    w.advance(0, 0, 32768 - 1024);
    assert(rd(w, 0xd00) == 0x5679 && (w.intc.raw & (1u << winIrq::rtcMatch)) && (rd(w, 0x400) & 0x3f) == 0);
    assert(w.rtc.ticks == 64);
    wr(w, 0xd04, 0xabcd);
    wr(w, 0xd00, 0x0001);
    assert(w.rtc.seconds == 0xabcd0001);
    // PWRCNT bit 2: 36.864 MHz, else 18.432.
    assert(w.cpuHz() == 18432000);
    wr(w, 0x404, 4);
    assert(w.cpuHz() == 36864000 && rd(w, 0x404) == 4);
    wr(w, 0x408, 0);
    assert(w.haltRequested && w.power.halts == 1);
}

void testGpio() {
    Windermere w;
    w.reset(0);
    unsigned changes = 0;
    w.pinsChanged = [&] { ++changes; };
    w.gpio.input[WinGpio::a] = 0x55;
    w.gpio.input[WinGpio::c] = 0x0f;
    // A: DDR set drives the pin.
    wr(w, 0xe00, 0xf0, 1);
    wr(w, 0xe10, 0xc0, 1);
    assert(rd(w, 0xe00, 1) == ((0xf0 & 0xc0) | (0x55 & 0x3f)) && rd(w, 0xe10, 1) == 0xc0);
    // C: DDR set makes the pin an input.
    wr(w, 0xe08, 0xff, 1);
    wr(w, 0xe18, 0x10, 1);
    assert(rd(w, 0xe08, 1) == ((0xff & 0xef) | (0x0f & 0x10)));
    assert(w.gpio.output(WinGpio::c, 3) && !w.gpio.output(WinGpio::c, 4));
    // E at 0xe20 and 0xe24; KSCAN and LCDMUX.
    wr(w, 0xe20, 5, 1);
    wr(w, 0xe24, 7, 1);
    assert(rd(w, 0xe20, 1) == 5);
    wr(w, 0xe28, 9, 1);
    assert(w.gpio.kscan == 9);
    w.keyboardRows = [](uint8_t kscan) { return uint8_t(kscan == 9 ? 0x21 : 0); };
    wr(w, 0xe10, 0, 1);
    // The rows join the board's own levels on port A.
    assert(rd(w, 0xe00, 1) == (0x21 | 0x55) && w.gpio.input[WinGpio::a] == 0x55);
    assert(changes == 8);
    // A byte read of the word gives its own byte.
    wr(w, 0x900, 0x11223344);
    assert(rd(w, 0x901, 1) == 0x33 && rd(w, 0x902, 2) == 0x1122);
}

void testUartAndSsp() {
    Windermere w;
    w.reset(0);
    std::string out;
    w.uarts[1].sink = [&](uint8_t b, uint64_t) { out += char(b); };
    assert(rd(w, 0x710, 1) == 0x90 && rd(w, 0x610) == 0x90 && rd(w, 0x700) == 0 && rd(w, 0x61c) == 0);
    // Disabled, bytes wait in the FIFO (1 deep with FIFOs off); enabled at 115200 each takes 10 bit times.
    wr(w, 0x700, 'h');
    wr(w, 0x700, 'x');
    assert(out.empty() && (rd(w, 0x710, 1) & 0x28) == 0x28);
    wr(w, 0x704, 0x70);  // FIFOs on, 8 bits
    wr(w, 0x708, 3);
    assert(w.uarts[1].baud() == 115200 && w.uarts[1].byteNs() == 86805);
    w.timeNs = 1000;
    wr(w, 0x70c, 1, 1);
    assert(rd(w, 0x70c, 1) == 1 && (rd(w, 0x710, 1) & 0x88) == 0x88);
    wr(w, 0x700, 'i');
    w.advanceUarts(1000 + 86804);
    assert(out.empty());
    w.advanceUarts(1000 + 86805);
    assert(out == "h" && (rd(w, 0x710, 1) & 0x08));
    w.advanceUarts(1000 + 2 * 86805);
    assert(out == "hi" && w.uarts[1].sent == 2 && rd(w, 0x710, 1) == 0x90);
    // Transmit interrupt while the FIFO is at most half full, through INTM to INTR and INTSR bit 13.
    assert(rd(w, 0x714, 1) == 2 && rd(w, 0x71c, 1) == 0 && !(w.intc.raw & (1u << winIrq::uart2)));
    wr(w, 0x718, 2, 1);
    assert(rd(w, 0x71c, 1) == 2 && (w.intc.raw & (1u << winIrq::uart2)));
    for (unsigned n = 0; n < 10; ++n) wr(w, 0x700, '0' + n);
    assert(rd(w, 0x71c, 1) == 0 && !(w.intc.raw & (1u << winIrq::uart2)));
    w.advanceUarts(w.timeNs + 2 * 86805);
    assert(rd(w, 0x71c, 1) == 2);
    wr(w, 0x718, 0, 1);
    // Receive: the far end's bytes come in a byte time apart; one into a full FIFO is lost.
    std::string far = "abcdefghijklmnopqr";
    // Each byte is asked for at its own slot's time, even when several are caught up at once.
    std::vector<uint64_t> asked;
    w.uarts[0].live = [] { return true; };
    w.uarts[0].pending = [&](uint64_t) { return !far.empty(); };
    w.uarts[0].take = [&](uint8_t& b, uint64_t at) { asked.push_back(at); b = uint8_t(far[0]); far.erase(0, 1); return true; };
    wr(w, 0x604, 0x70);
    wr(w, 0x608, 47);
    const uint64_t t0 = w.timeNs;
    wr(w, 0x60c, 5, 1);
    wr(w, 0x618, 1, 1);
    assert(w.uarts[0].nextEvent() == t0 + 1041666 && (rd(w, 0x610, 1) & 0x10));
    w.advanceUarts(t0 + 1041666);
    assert(rd(w, 0x61c, 1) == 1 && (w.intc.raw & (1u << winIrq::uart1)) && rd(w, 0x600) == 'a');
    assert(rd(w, 0x61c, 1) == 0 && !(w.intc.raw & (1u << winIrq::uart1)));
    w.advanceUarts(t0 + 18 * 1041666);
    assert(rd(w, 0x610, 1) & 0x40);
    for (size_t i = 0; i < asked.size(); ++i) assert(asked[i] == t0 + (i + 1) * 1041666);
    // The overrun shows on the last byte the FIFO kept (DR bit 10), as EPOC's Euart reads it.
    std::string got;
    uint32_t last = 0;
    while (!(rd(w, 0x610, 1) & 0x10)) {
        last = rd(w, 0x600);
        got += char(last);
    }
    assert(got == "bcdefghijklmnopq" && w.uarts[0].overruns == 1 && far.empty() && last == (0x400u | 'q'));
    // With no far end able to send, no receive slot is an event and the slots move on all the same.
    w.uarts[0].live = [] { return false; };
    assert(w.uarts[0].nextEvent() == UINT64_MAX);
    w.advanceUarts(t0 + 1000 * 1041666 + 5);
    assert(w.uarts[0].rxNextNs == t0 + 1001 * 1041666);
    // The modem inputs on FLG bits 0-2; a change latches INT bit 2 until INT is written.
    w.uarts[1].setModemInputs(5);
    assert((rd(w, 0x710, 1) & 7) == 5 && (rd(w, 0x714, 1) & 4));
    wr(w, 0x714, 0);
    assert(!(rd(w, 0x714, 1) & 4));
    w.uarts[1].live = nullptr;
    w.uarts[0].live = nullptr;
    w.uarts[0].pending = nullptr;
    w.uarts[0].take = nullptr;
    // EKern's ADC read: frames cmd, 0, 0, cmd, 0, 0 out, six reads back, the 5th and 6th give the result.
    w.ssp.channel[6] = 0xabc;
    wr(w, 0xb00, 0x87);
    for (uint32_t f : {0xe400u, 0u, 0u, 0xe400u, 0u, 0u}) wr(w, 0xb0c, f);
    assert(rd(w, 0xb14) & 4);
    uint32_t r[6];
    for (auto& v : r) v = rd(w, 0xb0c);
    assert(!(rd(w, 0xb14) & 0xc));
    assert((((r[4] & 0x7f) << 5) | ((r[5] & 0xf8) >> 3)) == 0xabc);
    assert((((r[1] & 0x7f) << 5) | ((r[2] & 0xf8) >> 3)) == 0xabc);
    assert(w.ssp.conversions == 2);
}

// Reads the EEPROM as ECust does: CS high, start bit, read opcode 10, six address bits, then 16 data bits
// MSB first on PE3, each bit on a clock rising edge on PB1.
// Counters and rests a run leaves behind are all back at zero after reset, so a second start matches a first.
void testReset() {
    Windermere w;
    w.reset(5);
    w.rtc.ticks = w.rtc.watchdogs = w.tickAcks = 9;
    w.power.halts = w.power.standbys = w.power.flags = 3;
    w.lcd.reg[2] = 1;
    w.reset(5);
    assert(!w.rtc.ticks && !w.rtc.watchdogs && !w.tickAcks);
    assert(!w.power.halts && !w.power.standbys && !w.power.flags && !w.lcd.reg[2]);
}

// Esdrv's start, as its handler does it: CONFG 3, then each interrupt fills CODR while COLFG bit 1 is clear
// and writes COEOI.
void testCodec() {
    Windermere w;
    w.reset(0);
    std::vector<std::pair<uint8_t, uint64_t>> sent;
    w.codecSent = [&](uint8_t b, uint64_t ns) { sent.push_back({b, ns}); };
    // Off: no samples, no interrupt, no event.
    assert(rd(w, 0xa08) == 0 && w.codec.ticksToEvent() == UINT64_MAX);
    w.timeNs = 1000000;
    w.advance(640, 0, 0);
    assert(sent.empty() && !(w.intc.raw & (1u << winIrq::codec)));
    // CODR reads as A-law silence; writes before the start are dropped by the FIFO clear at CONFG.
    assert(rd(w, 0xa00) == 0x55);
    wr(w, 0xa00, 0x12, 1);
    wr(w, 0xa04, 3, 1);
    assert(w.codec.count == 0 && rd(w, 0xa04) == 3 && w.codec.ticksToEvent() == 64);
    // The first sample time: an empty FIFO sends the last byte again and asks for more.
    w.timeNs = 2000000;
    w.advance(64, 0, 0);
    assert(sent.size() == 1 && sent[0].first == 0x55 && sent[0].second == 2000000 && w.codec.underruns == 1);
    assert(w.intc.raw & (1u << winIrq::codec));
    unsigned filled = 0;
    while (!(rd(w, 0xa08, 1) & 2)) wr(w, 0xa00, 0x80 + filled++, 1);
    assert(filled == 8 && rd(w, 0xa08) == 2);
    wr(w, 0xa00, 0x99, 1);
    assert(w.codec.overruns == 1 && w.codec.count == 8);
    wr(w, 0xa0c, 0);
    assert(!(w.intc.raw & (1u << winIrq::codec)));
    // Three samples go with no interrupt (7, 6, 5 left); the fourth leaves 4 and raises it. A step ending
    // mid-sample gives each sample's own time.
    w.timeNs = 3000000;
    w.advance(3 * 64 + 10, 0, 0);
    assert(sent.size() == 4 && !(w.intc.raw & (1u << winIrq::codec)) && rd(w, 0xa08) == 0);
    assert(sent[1].first == 0x80 && sent[3].first == 0x82);
    assert(sent[3].second == 3000000 - 10 * 15625 / 8 && sent[1].second == 3000000 - (2 * 64 + 10) * 15625 / 8);
    assert(w.codec.ticksToEvent() == 54);
    w.advance(54, 0, 0);
    assert(sent.size() == 5 && sent[4].first == 0x83 && (w.intc.raw & (1u << winIrq::codec)));
    // Off again: the FIFO empties and samples stop.
    wr(w, 0xa04, 0, 1);
    assert(w.codec.count == 0 && w.codec.ticksToEvent() == UINT64_MAX);
    w.advance(1000, 0, 0);
    assert(sent.size() == 5);
    // A reset clears it all.
    wr(w, 0xa04, 3, 1);
    wr(w, 0xa00, 1, 1);
    w.reset(0);
    assert(!w.codec.on() && !w.codec.count && !w.codec.played && !w.codec.samples);
}

// The buzzer callback follows BZCONT and TC1's LOAD and CTRL writes, not TC2's or other registers.
void testBuzzerWrites() {
    Windermere w;
    w.reset(0);
    unsigned calls = 0;
    w.buzzerChanged = [&] { ++calls; };
    wr(w, 0xc40, 1, 1);
    assert(calls == 1 && rd(w, 0xc40) == 1);
    wr(w, 0xc00, 0x100);
    wr(w, 0xc08, 0xc8, 1);
    assert(calls == 3);
    wr(w, 0xc20, 0x100);
    wr(w, 0xc28, 0xc8, 1);
    wr(w, 0xc0c, 0);
    (void)rd(w, 0xc04);
    assert(calls == 3);
}

// Mean of |frame| over a stretch and the left/right match.
double meanLevel(const std::vector<uint32_t>& f, size_t from, size_t to) {
    double sum = 0;
    for (size_t i = from; i < to; ++i) {
        assert(uint16_t(f[i]) == uint16_t(f[i] >> 16));
        sum += std::abs(int(int16_t(f[i])));
    }
    return to > from ? sum / double(to - from) : 0;
}

void testSpeaker() {
    // G.711 A-law: 0x55 and 0xd5 the two smallest levels, 0x2a and 0xaa the largest.
    assert(revoSound::alaw(0x55) == -8 && revoSound::alaw(0xd5) == 8);
    assert(revoSound::alaw(0x2a) == -32256 && revoSound::alaw(0xaa) == 32256);
    assert(revoSound::alaw(0x54) == -24 && revoSound::alaw(0x45) == -264);

    Windermere w;
    w.reset(0);
    // PD0 and PD1 are driven where the DDR bit is clear: both high is unity; PE0-1 take 6 dB each.
    assert(revoSound::codecGain(w.gpio) == 0);
    w.gpio.data[WinGpio::d] = 1;
    assert(revoSound::codecGain(w.gpio) == 0);
    w.gpio.data[WinGpio::d] = 3;
    assert(revoSound::codecGain(w.gpio) == 65536);
    w.gpio.ddr[WinGpio::d] = 2;
    assert(revoSound::codecGain(w.gpio) == 0);
    w.gpio.ddr[WinGpio::d] = 0;
    w.gpio.ddr[WinGpio::e] = 3;
    w.gpio.data[WinGpio::e] = 3;
    assert(revoSound::codecGain(w.gpio) == 8192);
    w.gpio.data[WinGpio::e] = 1;
    assert(revoSound::codecGain(w.gpio) == 32768);
    w.gpio.data[WinGpio::e] = 0;

    std::vector<uint32_t> frames;
    RevoSpeaker speaker;
    speaker.out = [&](uint32_t f) { frames.push_back(f); };
    speaker.attach(w);
    w.timeNs = 0;
    speaker.restart(w);
    // Nothing sounding: no frames at all.
    speaker.advanceTo(1000000000);
    assert(frames.empty());

    // A click: BZCONT bit 0 high for 10 us, as EKern's key click holds it. One frame carries it, then the
    // DC blocker takes the level back and the frames stop after the tail.
    w.timeNs = 1000000000;
    wr(w, 0xc40, 1, 1);
    w.timeNs += 10000;
    wr(w, 0xc40, 0, 1);
    speaker.advanceTo(1200000000);
    const size_t tail = frames.size();
    assert(tail >= 44100 / 20 && tail < 44100 / 20 + 50);
    int peak = 0;
    for (uint32_t f : frames) peak = std::max(peak, std::abs(int(int16_t(f))));
    assert(peak > 3000 && peak < RevoSound::buzzerLevel);
    assert(int16_t(frames.back()) == 0 || std::abs(int(int16_t(frames.back()))) < 2);

    // A tone: TC1 periodic at 512 kHz with LOAD 255 (256000 / 1000 - 1), BZCONT bit 1, as EKern's tone does
    // for 1 kHz. Count the sign changes over half a second.
    frames.clear();
    w.timeNs = 2000000000;
    wr(w, 0xc40, 2, 1);
    wr(w, 0xc08, 0x48, 1);
    wr(w, 0xc00, 255);
    wr(w, 0xc08, 0xc8, 1);
    speaker.advanceTo(2500000000);
    assert(frames.size() >= 22049 && frames.size() <= 22051);
    unsigned crossings = 0;
    for (size_t i = 1; i < frames.size(); ++i)
        if ((int16_t(frames[i - 1]) < 0) != (int16_t(frames[i]) < 0)) ++crossings;
    assert(crossings >= 995 && crossings <= 1005);
    assert(meanLevel(frames, 4410, frames.size()) > 4000);
    // Tone off as EKern does it: BZCONT 0 and TC1 stopped. The tail follows, then nothing.
    w.timeNs = 2500000000;
    wr(w, 0xc40, 0, 1);
    wr(w, 0xc08, 0x48, 1);
    speaker.advanceTo(3000000000);
    const size_t afterTone = frames.size();
    assert(afterTone - 22050 < 44100 / 10);
    speaker.advanceTo(4000000000);
    assert(frames.size() == afterTone);

    // The codec through the amplifier: a full-scale A-law square at 1 kHz (4 samples each way), then the
    // same with PD1 low, which is silent.
    w.gpio.data[WinGpio::d] = 3;
    frames.clear();
    w.timeNs = 5000000000;
    wr(w, 0xa04, 3, 1);
    for (unsigned n = 0; n < 4000; ++n) {
        while (!(rd(w, 0xa08) & 2)) {
            static unsigned written = 0;
            wr(w, 0xa00, (written++ / 4) & 1 ? 0xaa : 0x2a, 1);
        }
        w.timeNs += 125000;
        w.advance(64, 0, 0);
        speaker.advanceTo(w.timeNs);
    }
    assert(w.codec.played == 4000 && w.codec.underruns == 0);
    assert(frames.size() >= 22000 && frames.size() <= 22100);
    assert(meanLevel(frames, 4410, frames.size()) > 25000);
    w.gpio.data[WinGpio::d] = 1;
    const size_t loud = frames.size();
    for (unsigned n = 0; n < 4000; ++n) {
        while (!(rd(w, 0xa08) & 2)) wr(w, 0xa00, 0xaa, 1);
        w.timeNs += 125000;
        w.advance(64, 0, 0);
        speaker.advanceTo(w.timeNs);
    }
    assert(meanLevel(frames, loud + 4410, frames.size()) < 2);

    // The same events give the same frames.
    auto run = [] {
        Windermere m;
        m.reset(0);
        std::vector<uint32_t> out;
        RevoSpeaker s;
        s.out = [&](uint32_t f) { out.push_back(f); };
        s.attach(m);
        s.restart(m);
        m.timeNs = 123456789;
        wr(m, 0xc40, 2, 1);
        wr(m, 0xc00, 99);
        wr(m, 0xc08, 0xc8, 1);
        s.advanceTo(323456789);
        return out;
    };
    assert(run() == run());
}

void testEeprom() {
    const RevoEepromContents c = revoEeprom::make(8u << 20, "FROND0000000001", 2);
    assert(revoEeprom::valid(c) && c.bytes[3] == 0 && c.bytes[0x3a] == 0xf2 && c.bytes[0x28] == 15);
    assert(char(c.bytes[0x29] ^ 'P') == 'F');
    assert(c.bytes[0x22] == 0x6c && c.bytes[0x23] == 0x02 && c.bytes[0x27] == 0x1e && c.bytes[0x10] == 0xff);
    assert(revoEeprom::make(16u << 20, "", 0).bytes[3] == 1);
    // A locale change keeps the checksum and the rest; the Mako's is the Revo Plus's with US.
    RevoEepromContents us = revoEeprom::make(16u << 20, "FROND0000000001", 0);
    revoEeprom::setLocale(us, 2);
    assert(revoEeprom::valid(us) && revoEeprom::locale(us) == 2 && us.bytes[0x3a] == 0xf2 && us.bytes[0x3b] == 0xf2);
    for (size_t i = 0; i < 0x7f; ++i)
        if (i != 0x3a && i != 0x3b) assert(us.bytes[i] == revoEeprom::make(16u << 20, "FROND0000000001", 0).bytes[i]);
    assert(us.bytes == revoEeprom::make(16u << 20, "FROND0000000001", 2).bytes);
    // The models' boards: DRAM, the ROM split and the locale.
    using revoBoard::RevoModel;
    const auto revo = revoBoard::options(RevoModel::revo, 0), plus = revoBoard::options(RevoModel::revoPlus, 0),
               mako = revoBoard::options(RevoModel::mako, 0), r618c = revoBoard::options(RevoModel::r618c, 0);
    assert(revo.ramBytes == (8u << 20) && revo.romChipBytes == (4u << 20) && revo.eeprom.bytes == revoBoard::revo(0).eeprom.bytes);
    assert(plus.ramBytes == (16u << 20) && plus.romChipBytes == (4u << 20) && revoEeprom::locale(plus.eeprom) == 0);
    assert(mako.ramBytes == (16u << 20) && mako.romChipBytes == (4u << 20) && revoEeprom::locale(mako.eeprom) == 2);
    assert(r618c.ramBytes == (16u << 20) && r618c.romChipBytes == (8u << 20) && revoEeprom::locale(r618c.eeprom) == 0);
    assert(plus.eeprom.bytes[3] == 1 && revo.eeprom.bytes[3] == 0 && revoBoard::romBytes(RevoModel::r618c) == (16u << 20));
    Windermere w;
    w.reset(0);
    RevoEeprom e;
    e.load(c);
    w.pinsChanged = [&] { revoEepromPins(w, e); };
    wr(w, 0xe14, 0x3f, 1);
    wr(w, 0xe24, 7, 1);
    uint8_t b = 0, pe = 0;
    auto setB = [&](uint8_t v) { b = v; wr(w, 0xe04, b, 1); };
    auto clockBit = [&](bool bit) {
        pe = uint8_t(bit ? 4 : 0);
        wr(w, 0xe20, pe, 1);
        setB(uint8_t(b | 2));
        setB(uint8_t(b & ~2));
    };
    for (unsigned word : {0u, 0x14u, 0x1du, 0x3fu}) {
        setB(1);
        const unsigned command = 0x180 | word;  // start, read, address
        for (int i = 8; i >= 0; --i) clockBit((command >> i) & 1);
        unsigned value = 0;
        for (int i = 0; i < 16; ++i) {
            clockBit(false);
            value = (value << 1) | ((rd(w, 0xe20, 1) >> 3) & 1);
        }
        setB(0);
        const unsigned want = c.bytes[2 * word] | c.bytes[2 * word + 1] << 8;
        if (value != want) std::fprintf(stderr, "EEPROM word %02x: %04x, wanted %04x\n", word, value, want);
        assert(value == want);
    }
    assert(e.contents().bytes == c.bytes);
}
}

int main() {
    testUnknown();
    testInterrupts();
    testTimers();
    testRtcAndPower();
    testGpio();
    testUartAndSsp();
    testReset();
    testEeprom();
    testCodec();
    testBuzzerWrites();
    testSpeaker();
    std::printf("windermere-blocks: ok\n");
    return 0;
}
