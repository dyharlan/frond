// The Windermere machine with the Revo board, without firmware: the LCD frame at each depth with its
// palette and the contrast, the keyboard matrix through KSCAN with keys held together, the On key on the
// wake-up pin, the pen on EINT3 with its readings through the SSP, standby ended by the On key, the battery
// and mains inputs, the BQ2018 gauge over HDQ on PD7 and the dock serial port. The
// ROM is a few hand-made instructions; registers are reached through soc.access as the guest would.

#include <algorithm>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "CPU.h"
#include "HostInfrared.h"
// HayesModem.h has unused parameters this file's -Wextra -Werror would stop on.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-parameter"
#include "SerialModem.h"
#pragma GCC diagnostic pop
#include "SerialPrinter.h"
#include "ir/Sir.h"
#include "machine_state_archive.h"
#include "revo_board.h"
#include "revo_gauge.h"
#include "revo_power.h"
#include "windermere_machine.h"

namespace {
uint32_t rd(WindermereMachine& m, uint32_t off, unsigned size = 4) {
    uint32_t v = 0xdeadbeef;
    assert(m.soc.access(off, size, false, v) == WinAccess::ok);
    return v;
}
void wr(WindermereMachine& m, uint32_t off, uint32_t v, unsigned size = 4) {
    assert(m.soc.access(off, size, true, v) == WinAccess::ok);
}

std::unique_ptr<WindermereMachine> make(std::vector<uint32_t> program = {0xeafffffe}) {
    std::vector<uint8_t> rom(program.size() * 4);
    for (size_t i = 0; i < program.size(); ++i)
        for (unsigned b = 0; b < 4; ++b) rom[4 * i + b] = uint8_t(program[i] >> (8 * b));
    std::string error;
    auto m = WindermereMachine::create(revoBoard::revo(0), rom, false, error);
    if (!m) std::fprintf(stderr, "machine: %s\n", error.c_str());
    assert(m);
    return m;
}

// The LCD as EPOC sets it up: 480 x 160, frame at 0xc000d000.
constexpr uint32_t frameBase = 0xc000d000;
void lcdOn(WindermereMachine& m) {
    wr(m, 0x210, frameBase);
    wr(m, 0x220, 0x010109d0);
    wr(m, 0x224, 0x0101089f);
    wr(m, 0x200, 3);
}

void writePalette(WindermereMachine& m, unsigned depth) {
    uint8_t head[32];
    for (unsigned i = 0; i < 16; ++i) {
        // Level 15 - i, so value 0 is the darkest, with the depth in word 0.
        const uint16_t w = uint16_t((15 - i) | (i == 0 ? depth << 12 : 0));
        head[2 * i] = uint8_t(w);
        head[2 * i + 1] = uint8_t(w >> 8);
    }
    assert(m.writeDram(frameBase, head, sizeof head));
}

void testFrame() {
    auto m = make();
    lcdOn(*m);
    const unsigned w = 480, h = 160;
    for (unsigned depth = 0; depth < 3; ++depth) {
        const unsigned bpp = 1u << depth, values = 1u << bpp;
        writePalette(*m, depth);
        // Pixel n gets value n % values, packed from each byte's low bits.
        std::vector<uint8_t> pixels(w * h * bpp / 8);
        for (unsigned p = 0; p < w * h; ++p)
            pixels[p * bpp / 8] |= uint8_t((p % values) << (bpp * (p % (8 / bpp))));
        assert(m->writeDram(frameBase + 32, pixels.data(), pixels.size()));
        WinFrame f;
        assert(m->screen(f));
        assert(f.width == w && f.height == h && f.bpp == bpp && f.level.size() == w * h);
        for (unsigned p = 0; p < w * h; ++p) assert(f.level[p] == 15 - p % values);
    }
    // 8 bpp isn't known.
    writePalette(*m, 3);
    WinFrame f;
    assert(!m->screen(f));
    // Panel off: all clear.
    writePalette(*m, 2);
    wr(*m, 0x200, 2);
    assert(m->screen(f) && f.bpp == 4);
    for (uint8_t l : f.level) assert(l == 0);
    // A frame outside DRAM.
    wr(*m, 0x200, 3);
    wr(*m, 0x210, 0x80000000);
    assert(!m->screen(f));
}

void testContrast() {
    auto m = make();
    lcdOn(*m);
    writePalette(*m, 2);
    std::vector<uint8_t> px(240, 0x10);  // pixels alternate value 0 (level 15) and 1 (level 14)
    assert(m->writeDram(frameBase + 32, px.data(), px.size()));
    // ECust's setting 10: PB2-5 = ~10 & 15 = 5, PD5 = 1 (bit 4 of ~10).
    wr(*m, 0xe04, 5 << 2);
    wr(*m, 0xe0c, 1 << 5);
    assert(m->contrast() == 10);
    std::vector<uint8_t> grey;
    unsigned w = 0, h = 0;
    assert(m->screenGrey(grey, w, h) && w == 480 && h == 160);
    assert(grey[0] == 0 && grey[1] == revoBoard::shade(14, 10) && grey[480 * 2] == 0);
    // Every level is evenly spaced at the default, and darker at a higher setting.
    for (unsigned l = 0; l < 16; ++l) assert(revoBoard::shade(uint8_t(l), 10) == 255 - l * 17);
    assert(revoBoard::shade(8, 20) < revoBoard::shade(8, 10) && revoBoard::shade(8, 0) > revoBoard::shade(8, 10));
    assert(revoBoard::shade(0, 31) < 255 && revoBoard::shade(0, 20) == 255);
    // The user's offset moves it and clamps.
    m->userContrast = 5;
    assert(m->contrast() == 15);
    m->userContrast = 40;
    assert(m->contrast() == 31);
    m->userContrast = -40;
    assert(m->contrast() == 0);
    m->userContrast = 0;
    wr(*m, 0xe04, 0);
    wr(*m, 0xe0c, 0);
    assert(m->contrast() == 31);
}

// Port A as EKeyb reads it after picking columns with KSCAN.
uint8_t scan(WindermereMachine& m, uint32_t kscan) {
    wr(m, 0xe28, kscan, 1);
    return uint8_t(rd(m, 0xe00, 1) & 0x7f);
}

void testKeyboard() {
    auto m = make();
    wr(*m, 0xe10, 0, 1);  // port A all inputs
    for (unsigned c = 0; c < 8; ++c) assert(scan(*m, 8 + c) == 0);
    assert(scan(*m, 0) == 0);
    // Every key in the table reads at its own spot alone.
    for (const auto& k : revoBoard::revoKeys) {
        m->setKey(k.column, k.row, true);
        assert(scan(*m, 0) == 1u << k.row && scan(*m, 1) == 0 && scan(*m, 2) == 0);
        for (unsigned c = 0; c < 8; ++c) assert(scan(*m, 8 + c) == (c == k.column ? 1u << k.row : 0));
        m->setKey(k.column, k.row, false);
    }
    // Several held, in one column and across columns: each column reads only its own, no ghosts.
    const auto* a = revoBoard::findKey("a");
    const auto* s = revoBoard::findKey("s");
    const auto* q = revoBoard::findKey("q");
    const auto* shift = revoBoard::findKey("lshift");
    const auto* space = revoBoard::findKey("space");
    assert(a && s && q && shift && space && a->column == s->column);
    for (const auto* k : {a, s, q, shift, space}) m->setKey(k->column, k->row, true);
    assert(scan(*m, 8 + a->column) == ((1u << a->row) | (1u << s->row)));
    assert(scan(*m, 8 + q->column) == 1u << q->row);
    assert(scan(*m, 8 + shift->column) == ((1u << shift->row) | (1u << space->row)));
    assert(scan(*m, 0) == ((1u << a->row) | (1u << s->row) | (1u << q->row) | (1u << shift->row) | (1u << space->row)));
    for (unsigned c = 0; c < 8; ++c)
        if (c != a->column && c != q->column && c != shift->column) assert(scan(*m, 8 + c) == 0);
    m->setKey(s->column, s->row, false);
    assert(scan(*m, 8 + a->column) == 1u << a->row);
    // A row pin the guest drives reads its latch, not the key.
    wr(*m, 0xe00, 0, 1);
    wr(*m, 0xe10, 1u << a->row, 1);
    assert(!(scan(*m, 8 + a->column) & (1u << a->row)));
    // Names and spots.
    assert(revoBoard::findKey("esc")->column == revoBoard::onColumn && revoBoard::findKey("esc")->row == revoBoard::onRow);
    assert(!revoBoard::findKey("nope"));
}

void testOnKey() {
    auto m = make();
    assert(!(rd(*m, 0x504) & (1u << winIrq::eint2)) && !(rd(*m, 0x400) & 0x300));
    m->setKey(revoBoard::onColumn, revoBoard::onRow, true);
    assert(rd(*m, 0x504) & (1u << winIrq::eint2));
    assert((rd(*m, 0x400) & 0x300) == 0x300);
    wr(*m, 0x420, 0);  // E2EOI
    assert(!(rd(*m, 0x504) & (1u << winIrq::eint2)));
    // Held: no new edge.
    m->setKey(revoBoard::onColumn, revoBoard::onRow, true);
    assert(!(rd(*m, 0x504) & (1u << winIrq::eint2)));
    m->setKey(revoBoard::onColumn, revoBoard::onRow, false);
    assert((rd(*m, 0x400) & 0x300) == 0x200);
    wr(*m, 0x41c, 0);  // STFCLR
    assert(!(rd(*m, 0x400) & 0x300));
    // Other keys don't touch the pin.
    m->setKey(0, 0, true);
    assert(!(rd(*m, 0x504) & (1u << winIrq::eint2)) && !(rd(*m, 0x400) & 0x300));
}

// One ADS7843 conversion as EKern does it: command, 0, 0 out; the 2nd and 3rd frames back hold the result.
uint16_t convert(WindermereMachine& m, unsigned channel) {
    wr(m, 0xb00, 0x87);
    for (uint32_t f : {(0x80u | channel << 4) << 8, 0u, 0u}) wr(m, 0xb0c, f);
    uint32_t r[3];
    for (auto& v : r) v = rd(m, 0xb0c);
    return uint16_t(((r[1] & 0x7f) << 5) | ((r[2] & 0xf8) >> 3));
}

void testPen() {
    auto m = make();
    assert(!(rd(*m, 0x504) & (1u << winIrq::eint3)));
    // Points on the LCD and on the panel around it come back where they went in.
    const int points[][2] = {{0, 0}, {479, 159}, {240, 80}, {455, 105}, {12, 140}, {-30, 40}, {200, 190}};
    for (const auto& p : points) {
        m->setPen(true, p[0], p[1]);
        assert(m->penDown() && (rd(*m, 0x504) & (1u << winIrq::eint3)));
        const uint16_t rawX = convert(*m, revoBoard::touchXChannel), rawY = convert(*m, revoBoard::touchYChannel);
        int x = 0, y = 0;
        revoBoard::touchPoint(rawX, rawY, x, y);
        assert(x == p[0] && y == p[1]);
    }
    // The interrupt reaches the CPU only once enabled, and goes with the pen.
    wr(*m, 0x508, 1u << winIrq::eint3);
    assert(rd(*m, 0x500) & (1u << winIrq::eint3));
    m->setPen(false);
    assert(!m->penDown() && !(rd(*m, 0x504) & (1u << winIrq::eint3)) && !rd(*m, 0x500));
    // Readings run from the left of the LCD to the right as X grows, and from the bottom up as Y grows.
    uint16_t x0, y0, x1, y1;
    revoBoard::touchReading(0, 0, x0, y0);
    revoBoard::touchReading(479, 159, x1, y1);
    assert(x1 > x0 && y1 < y0);
}

void testStandby() {
    // mov r0, #0x80000000; mov r1, #0x40; str r1, [r0, #0x508] (INTENS EINT2); str r1, [r0, #0x40c] (STBY);
    // mov r2, #1; b .
    auto m = make({0xe3a00102, 0xe3a01040, 0xe5801508, 0xe580140c, 0xe3a02001, 0xeafffffe});
    assert(m->run(36864) == WinStop::budget);
    assert(m->inStandby() && m->soc.power.standbys == 1);
    // Time runs on in standby: the tick keeps counting but isn't enabled, so nothing wakes it.
    const uint64_t ticks = m->soc.rtc.ticks;
    assert(m->run(36864000 / 8) == WinStop::budget && m->inStandby() && m->soc.rtc.ticks > ticks);
    assert(cpuGetRegisters(m->cpu())[2] == 0);
    // Another key doesn't: the keyboard has no interrupt (EKeyb polls) and only Esc drives the wake-up pin.
    const auto* enter = revoBoard::findKey("enter");
    assert(enter && !(enter->column == revoBoard::onColumn && enter->row == revoBoard::onRow));
    m->setKey(enter->column, enter->row, true);
    assert(m->run(368640) == WinStop::budget && m->inStandby());
    assert(cpuGetRegisters(m->cpu())[2] == 0 && !(m->soc.power.flags & Windermere::wuon));
    assert(!(m->soc.intc.raw & (1u << winIrq::eint2)));
    m->setKey(enter->column, enter->row, false);
    // On does; the CPU goes on after the STBY write (and takes no interrupt, as IRQs are off after reset).
    m->setKey(revoBoard::onColumn, revoBoard::onRow, true);
    assert(m->run(36864) == WinStop::budget && !m->inStandby());
    assert(cpuGetRegisters(m->cpu())[2] == 1);
    assert(m->idleCycles() > 36864000 / 8);
}
}

// A source raised but masked (the pen's EINT3 with INTENS only letting EINT2 through) leaves the machine in
// standby; enabling it wakes it.
void testMaskedWake() {
    auto m = make({0xe3a00102, 0xe3a01040, 0xe5801508, 0xe580140c, 0xe3a02001, 0xeafffffe});
    assert(m->run(36864) == WinStop::budget && m->inStandby());
    m->setPen(true, 100, 50);
    assert(rd(*m, 0x504) & (1u << winIrq::eint3));
    assert(m->run(368640) == WinStop::budget && m->inStandby());
    assert(cpuGetRegisters(m->cpu())[2] == 0);
    wr(*m, 0x508, (1u << winIrq::eint2) | (1u << winIrq::eint3));
    assert(m->run(36864) == WinStop::budget && !m->inStandby());
    assert(cpuGetRegisters(m->cpu())[2] == 1);
}

// The clock on a cold start: PWRSR's cold start flag is set at power on and on a hard reset, not on a soft
// one, and STFCLR clears it. The first setting of the seconds after a cold start, when it is EPOC's default
// time, is dropped whole in either half order; later ones go in, as does any after the first standby. A soft
// reset keeps the RTC and drops nothing; a hard reset keeps the RTC too.
void testColdStartClock() {
    auto setRtc = [](WindermereMachine& m, uint32_t s) { wr(m, 0xd04, s >> 16); wr(m, 0xd00, s & 0xffff); };
    auto rtc = [](WindermereMachine& m) { return rd(m, 0xd00) | rd(m, 0xd04) << 16; };
    WindermereOptions o = revoBoard::revo(849106553);
    std::string error;
    auto m = WindermereMachine::create(o, std::vector<uint8_t>{0xfe, 0xff, 0xff, 0xea}, false, error);
    assert(m);
    assert(rd(*m, 0x400) & WinPower::coldStart);
    wr(*m, 0x41c, 0);
    assert(!(rd(*m, 0x400) & WinPower::coldStart));
    setRtc(*m, 36600);
    assert(rtc(*m) == 849106553);
    setRtc(*m, 900000000);
    assert(rtc(*m) == 900000000);

    m->softReset();
    assert(!(rd(*m, 0x400) & WinPower::coldStart) && rtc(*m) == 900000000);
    setRtc(*m, 900000100);
    assert(rtc(*m) == 900000100);

    m->hardReset(m->soc.rtc.seconds);
    assert((rd(*m, 0x400) & WinPower::coldStart) && rtc(*m) == 900000100);
    setRtc(*m, 36600);
    assert(rtc(*m) == 900000100);

    // The default time with the low half first is dropped too; a setting that isn't the default goes in and
    // ends the cold start, so the default after it goes in.
    m->hardReset(900000100);
    wr(*m, 0xd00, 36600 & 0xffff);
    wr(*m, 0xd04, 36600 >> 16);
    assert(rtc(*m) == 900000100 && !m->soc.rtc.keepNextSet);
    m->hardReset(900000100);
    setRtc(*m, 900000200);
    assert(rtc(*m) == 900000200 && !m->soc.rtc.keepNextSet);
    setRtc(*m, 36600);
    assert(rtc(*m) == 36600);
    // A cold start that switches off before EPOC's setting: the first standby ends it, so the user's first
    // setting goes in, even the default time.
    m->hardReset(900000100);
    wr(*m, 0x40c, 0);
    assert(!m->soc.rtc.keepNextSet);
    setRtc(*m, 36600);
    assert(rtc(*m) == 36600);
    // 10:10 on 1 Jan of a later ROM year is EPOC's too; 10:10 on 2 Jan isn't.
    assert(WinRtc::epocDefaultTime(36600) && WinRtc::epocDefaultTime(366 * 86400 + 36600));
    assert(WinRtc::epocDefaultTime(revoBoard::secondsFrom2000(2001, 1, 1, 10, 10, 0)));
    assert(!WinRtc::epocDefaultTime(86400 + 36600) && !WinRtc::epocDefaultTime(36601));

    // Off, EPOC's own setting goes in, as on the real Revo.
    o.keepClockOnColdStart = false;
    auto real = WindermereMachine::create(o, std::vector<uint8_t>{0xfe, 0xff, 0xff, 0xea}, false, error);
    assert(real);
    setRtc(*real, 36600);
    assert(rtc(*real) == 36600);

    // The runner's host time: seconds from 2000-01-01.
    assert(revoBoard::secondsFrom2000(2000, 1, 1, 0, 0, 0) == 0);
    assert(revoBoard::secondsFrom2000(2000, 1, 1, 10, 10, 0) == 36600);
    assert(revoBoard::secondsFrom2000(2000, 3, 1, 0, 0, 0) == 60 * 86400);
    assert(revoBoard::secondsFrom2000(2026, 11, 27, 14, 55, 53) == 849106553);
    assert(revoBoard::secondsFrom2000(1999, 12, 31, 23, 59, 59) == -1);
}

// Across a reset: On held is the pin's level only (no WUON, no EINT2), the --adc levels come back on the
// touch channels with the pen up and the pen's readings with it down, and port A keeps PA7's board level
// beside the key rows.
void testReset() {
    WindermereOptions o = revoBoard::revo(0);
    o.adc[revoBoard::touchXChannel] = 1234;
    o.adc[revoBoard::touchYChannel] = 567;
    o.pinLevels[0] = 0x80;
    std::string error;
    auto m = WindermereMachine::create(o, std::vector<uint8_t>{0xfe, 0xff, 0xff, 0xea}, false, error);
    assert(m);
    m->setKey(revoBoard::onColumn, revoBoard::onRow, true);
    m->start();
    assert(m->soc.power.wakeLevel && !(m->soc.power.flags & Windermere::wuon));
    assert(!(rd(*m, 0x504) & (1u << winIrq::eint2)));
    // A press after the reset is seen.
    m->setKey(revoBoard::onColumn, revoBoard::onRow, false);
    m->setKey(revoBoard::onColumn, revoBoard::onRow, true);
    assert((m->soc.power.flags & Windermere::wuon) && (rd(*m, 0x504) & (1u << winIrq::eint2)));
    m->setKey(revoBoard::onColumn, revoBoard::onRow, false);

    m->setPen(true, 200, 80);
    const uint16_t penX = m->soc.ssp.channel[revoBoard::touchXChannel], penY = m->soc.ssp.channel[revoBoard::touchYChannel];
    assert(penX != 1234 && penY != 567);
    m->start();
    assert(m->soc.ssp.channel[revoBoard::touchXChannel] == penX && m->soc.ssp.channel[revoBoard::touchYChannel] == penY);
    assert(rd(*m, 0x504) & (1u << winIrq::eint3));
    m->setPen(false);
    m->start();
    assert(m->soc.ssp.channel[revoBoard::touchXChannel] == 1234 && m->soc.ssp.channel[revoBoard::touchYChannel] == 567);

    // KSCAN 0 (all columns) with a key down in row 2: PA2 and PA7.
    m->setKey(0, 2, true);
    wr(*m, 0xe28, 0);
    assert(rd(*m, 0xe00) == 0x84);
    m->setKey(0, 2, false);
    assert(rd(*m, 0xe00) == 0x80);
}

// A saved state carries on in a new machine as the first one does, and a refused state leaves the machine
// as it was. The program counts in DRAM with timer 1 running at 512 kHz periodic.
void testState() {
    const std::vector<uint32_t> program = {0xe3a00103, 0xe2811001, 0xe5801000, 0xeafffffc};
    std::vector<uint8_t> saved, ranOn, refusedBefore, refusedAfter;
    std::string why;
    {
        auto m = make(program);
        wr(*m, 0xc00, 300);
        wr(*m, 0xc08, 0xc8);
        m->setKey(3, 2, true);
        m->setPen(true, -30, 190);
        m->userContrast = 4;
        assert(m->run(100000) == WinStop::budget);
        assert(m->saveState(saved, why));
        assert(m->run(250000) == WinStop::budget);
        assert(m->saveState(ranOn, why));
    }
    auto m = make(program);
    assert(m->loadState(saved.data(), saved.size(), why));
    assert(m->keyDown(3, 2) && m->penDown() && m->userContrast == 4);
    assert(m->run(250000) == WinStop::budget);
    std::vector<uint8_t> loaded;
    assert(m->saveState(loaded, why));
    assert(loaded == ranOn);

    // Cut short, then from another ROM: both refused with the machine left as it was.
    assert(m->saveState(refusedBefore, why));
    const std::vector<uint8_t> bad(saved.begin(), saved.end() - 7);
    assert(!m->loadState(bad.data(), bad.size(), why));
    assert(m->saveState(refusedAfter, why) && refusedAfter == refusedBefore);
    m.reset();
    auto other = make({0xeafffffe});
    assert(other->saveState(refusedBefore, why));
    assert(!other->loadState(saved.data(), saved.size(), why));
    assert(other->saveState(refusedAfter, why) && refusedAfter == refusedBefore);
}

// The codec on guest time: a sample every 125 us whatever the run's slices, the interrupt at half full, and
// the FIFO and sample clock carried through a save and load.
void testCodecState() {
    const std::vector<uint32_t> program = {0xeafffffe};
    std::vector<uint8_t> saved, ranOn;
    std::string why;
    uint64_t sent = 0;
    {
        auto m = make(program);
        m->soc.codecSent = [&](uint8_t, uint64_t) { ++sent; };
        wr(*m, 0xa04, 3, 1);
        for (uint8_t b = 0; b < 8; ++b) wr(*m, 0xa00, 0x80 + b, 1);
        assert(rd(*m, 0xa08) == 2);
        // 18.432 MHz: 2304 clocks a sample. Three go in 7000 clocks, the interrupt not yet up.
        assert(m->run(7000) == WinStop::budget);
        assert(m->soc.codec.played == 3 && m->soc.codec.count == 5 && !(m->soc.intc.raw & (1u << winIrq::codec)));
        assert(m->saveState(saved, why));
        for (unsigned n = 0; n < 50; ++n) assert(m->run(1000) == WinStop::budget);
        assert(m->soc.codec.played == 24 && m->soc.codec.count == 0 && m->soc.codec.underruns == 16);
        assert(m->soc.intc.raw & (1u << winIrq::codec));
        assert(m->saveState(ranOn, why));
        assert(sent == 24);
    }
    // The same runs after the load come to the same state.
    auto m = make(program);
    assert(m->loadState(saved.data(), saved.size(), why));
    assert(m->soc.codec.played == 3 && m->soc.codec.count == 5 && m->soc.codec.on());
    for (unsigned n = 0; n < 50; ++n) assert(m->run(1000) == WinStop::budget);
    std::vector<uint8_t> loaded;
    assert(m->saveState(loaded, why));
    assert(loaded == ranOn);
    // A version 7 state (no CODC section, its own layout fingerprint) loads with the FIFO empty and runs on.
    {
        StateContainerReader file;
        assert(file.open(saved.data(), saved.size()) == StateContainerError::ok);
        std::vector<uint8_t> old;
        StateContainerWriter writer(old, file.coreRevision,
                                    stateLayoutMix(stateLayoutMix(0xcbf29ce484222325ull, 0x57494e44), 7), file.flags);
        for (const char* name : {"WINI", "CPU ", "ICAC", "TLB ", "C710", "DRAM", "BLKS", "EEPR", "BQ18", "MACH"}) {
            const char fourcc[5] = {name[0], name[1], name[2], name[3], 0};
            const StateSection* s = file.find(stateFourcc(fourcc));
            assert(s);
            const bool machine = s->version == WindermereMachine::stateVersion;
            StateWriter w = writer.begin(s->fourcc, machine ? 7 : s->version);
            w.DoBuffer(const_cast<uint8_t*>(saved.data() + s->offset), size_t(s->size));
            writer.end();
        }
        assert(file.find(stateFourcc("CODC")));
        writer.finish();
        auto v7 = make(program);
        assert(v7->loadState(old.data(), old.size(), why));
        assert(v7->soc.codec.on() && v7->soc.codec.count == 0 && v7->soc.codec.phase == 0 && v7->soc.codec.played == 0);
        const uint64_t at = v7->nanoseconds();
        for (unsigned n = 0; n < 50; ++n) assert(v7->run(1000) == WinStop::budget);
        assert(v7->nanoseconds() > at && v7->soc.codec.played == 21 && v7->soc.codec.underruns == 21);
        // A state with an unknown fingerprint is still refused.
        std::vector<uint8_t> bad;
        StateContainerWriter badWriter(bad, file.coreRevision, 12345, file.flags);
        badWriter.finish();
        assert(!v7->loadState(bad.data(), bad.size(), why));
    }
    // A restart sends 0x55 first, not the last sound's byte.
    {
        auto r = make(program);
        wr(*r, 0xa04, 3, 1);
        wr(*r, 0xa00, 0xaa, 1);
        assert(r->run(3000) == WinStop::budget && r->soc.codec.out == 0xaa);
        wr(*r, 0xa04, 0, 1);
        wr(*r, 0xa04, 3, 1);
        assert(r->soc.codec.out == 0x55);
    }
    // Off, no events: a long run takes one step.
    wr(*m, 0xa04, 0, 1);
    const uint64_t played = m->soc.codec.played;
    assert(m->run(10000000) == WinStop::budget && m->soc.codec.played == played);
}

// The clock multiplier (Faster and Uncapped): the CPU gets num / den times the clocks a guest second, so the
// same clocks take less guest time and the timers count less of them; 1 / 1 is PWRCNT's clock.
void testClockMultiplier() {
    WindermereOptions o = revoBoard::revo(0);
    std::string error;
    auto m = WindermereMachine::create(o, std::vector<uint8_t>{0xfe, 0xff, 0xff, 0xea}, false, error);
    assert(m);
    const uint64_t hz = m->soc.cpuHz();
    assert(m->runHz() == hz);
    const uint64_t clocks = hz / 100;
    uint64_t ns = m->nanoseconds();
    assert(m->run(clocks) == WinStop::budget);
    const uint64_t plain = m->nanoseconds() - ns;
    m->setClockMultiplier(2, 1);
    assert(m->runHz() == 2 * hz);
    ns = m->nanoseconds();
    assert(m->run(clocks) == WinStop::budget);
    const uint64_t doubled = m->nanoseconds() - ns;
    assert(doubled * 2 >= plain - 2 && doubled * 2 <= plain + 2);
    m->setClockMultiplier(0, 0);
    assert(m->runHz() == hz);
    // Uncapped's rate, never under PWRCNT's clock, follows a PWRCNT change at once.
    m->setClockRate(100000000);
    assert(m->runHz() == 100000000);
    m->setClockRate(1000);
    assert(m->runHz() == hz);
    m->soc.power.pwrcnt ^= 4;
    const uint64_t other = m->soc.cpuHz();
    assert(other != hz && m->runHz() == other);
    m->setClockRate(100000000);
    assert(m->runHz() == 100000000);
    m->soc.power.pwrcnt ^= 4;
    m->setClockMultiplier(1, 1);
    assert(m->runHz() == hz);
}

// The battery setting as EKern reads it: every level's channel 2 gives that level back through EKern's sums
// on battery and while charging (six levels on battery a level out), mains on PWRSR bit 7, the charger on PB7, the battery low FIQ on the line's
// rise only, and all of it through a reset and a state load.
void testPower() {
    for (bool charger : {false, true})
        for (unsigned p = 0; p <= 100; ++p) {
            const uint16_t n = revoPower::batteryCount(p, charger);
            const unsigned got = revoPower::levelFor(revoPower::chargeMah(revoPower::batteryMv(n, revoPower::referenceCount), charger));
            // On battery EKern's table is too steep for these to have a count of their own: the next one reads.
            const bool none = !charger && (p == 31 || p == 33 || p == 63 || p == 65 || p == 68 || p == 72);
            if (none ? got + 1 < p || got > p + 1 : got != p)
                std::fprintf(stderr, "level %u%s: channel 2 %u reads %u\n", p, charger ? " charging" : "", n, got);
            assert(none ? got + 1 >= p && got <= p + 1 : got == p);
        }
    BatteryPower b;
    assert(BatteryPower::Parse("level 40 battery", b));
    auto m = make();
    m->setPower(revoPower::inputs(b));
    assert(convert(*m, 2) == revoPower::batteryCount(40, false) && convert(*m, 6) == revoPower::referenceCount);
    assert(!(rd(*m, 0x400) & 0x80));
    wr(*m, 0xe14, 0x00, 1);  // PB7 an input
    assert(!(rd(*m, 0xe04, 1) & 0x80));
    assert(!(m->soc.intc.raw & (1u << winIrq::batteryLow)));
    assert(BatteryPower::Parse("level 40 charging", b));
    m->setPower(revoPower::inputs(b));
    assert(rd(*m, 0x400) & 0x80);
    assert(rd(*m, 0xe04, 1) & 0x80);
    assert(m->power().chargeLight);
    assert(convert(*m, 2) == revoPower::batteryCount(40, true));
    // Full on the charger: mains, the charger stopped, no light.
    m->setPower(revoPower::inputs(BatteryPower{}));
    assert((rd(*m, 0x400) & 0x80) && !(rd(*m, 0xe04, 1) & 0x80) && !m->power().chargeLight);
    // Level 0 on battery: battery low once; STFCLR leaves mains alone.
    assert(BatteryPower::Parse("level 0 battery", b));
    m->setPower(revoPower::inputs(b));
    assert(m->soc.intc.raw & (1u << winIrq::batteryLow));
    wr(*m, 0x410, 0);
    m->setPower(revoPower::inputs(b));
    assert(!(m->soc.intc.raw & (1u << winIrq::batteryLow)));
    // The line stays up at level 0: a reset or a state load latches it again.
    m->softReset();
    assert(m->soc.intc.raw & (1u << winIrq::batteryLow));
    wr(*m, 0x410, 0);
    m->hardReset(0);
    assert(m->soc.intc.raw & (1u << winIrq::batteryLow));
    wr(*m, 0x410, 0);
    {
        std::vector<uint8_t> low;
        std::string why;
        assert(m->saveState(low, why));
        // A load restores the latch as saved (cleared here), whatever this machine had.
        auto other = make();
        other->setPower(revoPower::inputs(b));
        assert(other->loadState(low.data(), low.size(), why));
        assert(!(other->soc.intc.raw & (1u << winIrq::batteryLow)));
        other->setPower(revoPower::inputs(b));
        assert(!(other->soc.intc.raw & (1u << winIrq::batteryLow)));
        auto full = make();
        assert(full->loadState(low.data(), low.size(), why));
        assert(!(full->soc.intc.raw & (1u << winIrq::batteryLow)));
        // A state saved with the line down, loaded where the setting has it up: the setting raises it.
        auto fine = make();
        std::vector<uint8_t> high;
        assert(fine->saveState(high, why));
        auto lowSet = make();
        lowSet->setPower(revoPower::inputs(b));
        assert(lowSet->loadState(high.data(), high.size(), why));
        assert(!(lowSet->soc.intc.raw & (1u << winIrq::batteryLow)));
        lowSet->setPower(revoPower::inputs(b));
        assert(lowSet->soc.intc.raw & (1u << winIrq::batteryLow));
    }
    m->setPower(revoPower::inputs(BatteryPower{}));
    wr(*m, 0x41c, 0);
    assert(rd(*m, 0x400) & 0x80);
    // Resets and a load keep the setting.
    assert(BatteryPower::Parse("level 70 charging", b));
    m->setPower(revoPower::inputs(b));
    m->softReset();
    assert((rd(*m, 0x400) & 0x80) && convert(*m, 2) == revoPower::batteryCount(70, true));
    m->hardReset(0);
    assert((rd(*m, 0x400) & 0x80) && convert(*m, 2) == revoPower::batteryCount(70, true));
    std::vector<uint8_t> saved;
    std::string why;
    assert(m->saveState(saved, why));
    auto other = make();
    assert(other->loadState(saved.data(), saved.size(), why));
    assert(!(rd(*other, 0x400) & 0x80) && convert(*other, 2) == other->power().battery);
}

// HDQ on PD7 as EKern drives it, at the CPU's clock: a break, an address and data byte LSB first, a 1 a short
// low and a 0 a long one; then a read, the gauge's answer bit by bit a break apart. The counts follow the
// battery's charge, the clear register clears them, and the gauge and its RAM stay through a hard reset and
// a state load.
struct Hdq {
    WindermereMachine& m;
    uint64_t unitNs;
    // Runs the guest's loop for ns of guest time.
    void wait(uint64_t ns) {
        const uint64_t end = m.nanoseconds() + ns;
        while (m.nanoseconds() < end) assert(m.run(std::max<uint64_t>(1, (end - m.nanoseconds()) * m.runHz() / 1000000000)) == WinStop::budget);
    }
    void line(bool high) { wr(m, 0xe0c, high ? 0x80 : 0x00, 1); }
    void brk() { line(false); wait(200 * unitNs); line(true); wait(40 * unitNs); }
    void bit(bool one) { line(false); wait(20 * unitNs); if (one) line(true); wait(70 * unitNs); line(true); wait(100 * unitNs); }
    void byte(uint8_t v) { for (unsigned i = 0; i < 8; ++i) bit((v >> i) & 1); }
    void write(uint8_t a, uint8_t v) { brk(); byte(a | 0x80); byte(v); }
    // Reads as EKern does: wait for low, sample 72 later, wait for high.
    int read(uint8_t a) {
        brk();
        byte(a);
        wr(m, 0xe1c, 0x80, 1);  // PD7 an input (the DDR sense is inverted on port D)
        unsigned v = 0;
        for (unsigned i = 0; i < 8; ++i) {
            unsigned passes = 0;
            while (m.gauge.released(m.nanoseconds())) {
                if (++passes > 4000) return -1;
                wait(unitNs);
            }
            wait(72 * unitNs);
            if (m.gauge.released(m.nanoseconds())) v |= 1u << i;
            wait(71 * unitNs);
            while (!m.gauge.released(m.nanoseconds())) wait(unitNs);
        }
        wr(m, 0xe1c, 0x00, 1);
        return int(v);
    }
};

void testGauge() {
    auto m = make();
    wr(*m, 0x404, 4);  // 36.864 MHz
    wr(*m, 0xe1c, 0x00, 1);
    // EKern's delays are instruction loops, so at Faster and Uncapped they take that much less guest time:
    // Original, 2x, then Uncapped at 500 MHz and 4 GHz, switched on the same machine.
    struct Rate { uint64_t num, den, hz; };
    for (const Rate& r : {Rate{1, 1, 0}, Rate{2, 1, 0}, Rate{1, 1, 500000000}, Rate{1, 1, 4000000000ull}})
    for (uint64_t unit : {1000u, 2100u}) {
        if (r.hz) m->setClockRate(r.hz);
        else m->setClockMultiplier(r.num, r.den);
        Hdq h{*m, std::max<uint64_t>(1, unit * m->soc.cpuHz() / m->runHz())};
        h.line(true);
        h.wait(3000000);  // the line idles high
        h.write(0x72, 0xaa);
        h.write(0x70, 0x5a);
        assert(m->gauge.ram[0x72] == 0xaa && m->gauge.ram[0x70] == 0x5a);
        assert(h.read(0x72) == 0xaa && h.read(0x70) == 0x5a);
        // The gauge's level changes are events: the next one is never in the past.
        h.brk();
        h.byte(0x72);
        wr(*m, 0xe1c, 0x80, 1);
        for (uint64_t at = m->gauge.nextChange(m->nanoseconds()); at != UINT64_MAX; at = m->gauge.nextChange(m->nanoseconds())) {
            assert(at > m->nanoseconds());
            h.wait(at - m->nanoseconds());
        }
        wr(*m, 0xe1c, 0x00, 1);
        h.write(0x72, 0);
        assert(m->gauge.ram[0x72] == 0);
    }
    m->setClockMultiplier(1, 1);
    // Counts: the first setting is where the battery is; a fall adds to the discharge count, a rise to the
    // charge count over the charge efficiency.
    BatteryPower b;
    assert(BatteryPower::Parse("level 50 battery", b));
    m->gauge.clear();
    m->setPower(revoPower::inputs(b));
    assert(m->gauge.dcr == 0 && m->gauge.ccr == 0);
    assert(BatteryPower::Parse("level 20 battery", b));
    m->setPower(revoPower::inputs(b));
    const int64_t fall = (revoPower::middleCentiMah(50) - revoPower::middleCentiMah(20)) * revoPower::countsPerMah / 100;
    assert(m->gauge.dcr == fall && m->gauge.ccr == 0);
    assert(BatteryPower::Parse("level 30 battery", b));
    m->setPower(revoPower::inputs(b));
    assert(m->gauge.ccr * 78 / 100 >= 694 - 1 && m->gauge.ccr * 78 / 100 <= 694 + 1);
    Hdq h{*m, 1000};
    assert(h.read(0x7e) == (m->gauge.dcr & 0xff) && h.read(0x7f) == m->gauge.dcr >> 8);
    assert(h.read(0x7c) == (m->gauge.ccr & 0xff));
    h.write(0x74, 0x1f);
    assert(m->gauge.dcr == 0 && m->gauge.ccr == 0 && h.read(0x7e) == 0);
    h.write(0x72, 0xaa);
    m->hardReset(0);
    assert(m->gauge.ram[0x72] == 0xaa);
    std::vector<uint8_t> saved;
    std::string why;
    assert(m->saveState(saved, why));
    auto other = make();
    assert(other->loadState(saved.data(), saved.size(), why) && other->gauge.ram[0x72] == 0xaa);
}

// UART1 in SIR mode with the transceiver on (PC5) reaches the IR phone through HostInfrared: the phone answers
// discovery at 9600 bits a second as it does a Palm, and with PC5 low it hears nothing.
void testInfraredPhone() {
    auto m = make();
    wr(*m, 0x404, 4);
    HostInfrared ir;
    std::string error;
    assert(ir.StartPhone(m->infraredPort(), error));
    wr(*m, 0x604, 0x70);  // FIFOs on, 8 bits
    wr(*m, 0x608, 47);    // 9600
    wr(*m, 0x60c, 5, 1);  // enabled, SIR
    assert(!m->infraredOn() && !m->infraredPort()->PowerEnabled());
    wr(*m, 0xe08, 0x20, 1);  // PC5: transceiver on
    assert(m->infraredOn() && m->infraredPort()->Mode().baud == 9600);
    frondIr::SirUnwrapper unwrap;
    std::vector<frondIr::Bytes> frames;
    auto pump = [&](uint64_t ns) {
        const uint64_t end = m->nanoseconds() + ns;
        while (m->nanoseconds() < end) {
            assert(m->run(m->runHz() / 1000) == WinStop::budget);
            while (!(rd(*m, 0x610, 1) & 0x10))
                if (unwrap.Feed(uint8_t(rd(*m, 0x600)))) frames.push_back(unwrap.Frame());
        }
    };
    auto send = [&](const frondIr::Bytes& frame) {
        std::vector<uint8_t> wire;
        frondIr::SirWrap(frame, 10, wire);
        for (uint8_t b : wire) {
            while (rd(*m, 0x610, 1) & 0x20) pump(1000000);
            wr(*m, 0x600, b);
        }
        while (rd(*m, 0x610, 1) & 0x08) pump(1000000);
    };
    auto discovery = [&](uint8_t slot) {
        frondIr::Bytes f{0xff, 0x3f, 0x01, 0x52, 0x65, 0x76, 0x6f, 0xff, 0xff, 0xff, 0xff, 0x01, slot, 0x00};
        if (slot == 0xff) f.insert(f.end(), {0x82, 0x04, 0x00, 'R', 'e', 'v', 'o'});
        return f;
    };
    auto answered = [&] {
        for (const auto& f : frames)
            if (f.size() >= 11 && f[1] == 0xbf && f[2] == 0x01 && f[7] == 0x52 && f[10] == 0x6f) return true;
        return false;
    };
    // Transceiver off: the frames go nowhere.
    wr(*m, 0xe08, 0x00, 1);
    for (uint8_t slot = 0; slot < 6; ++slot) {
        send(discovery(slot));
        pump(60000000);
    }
    assert(frames.empty() && m->soc.uarts[0].sent > 0);
    wr(*m, 0xe08, 0x20, 1);
    for (uint8_t slot = 0; slot < 6; ++slot) {
        send(discovery(slot));
        pump(60000000);
    }
    send(discovery(0xff));
    pump(20000000);
    if (!answered()) std::fprintf(stderr, "ir phone: %zu frames, %s\n", frames.size(), ir.PhoneStats().c_str());
    assert(answered() && m->soc.uarts[0].overruns == 0);
    // Connect at 9600, then turn the UART off and on as EPOC does around a speed change: the
    // transceiver stays powered, so the phone keeps the link and answers a poll with RR, not DM.
    frondIr::Bytes phoneAddress;
    for (const auto& f : frames)
        if (f.size() >= 11 && f[1] == 0xbf) phoneAddress.assign(f.begin() + 3, f.begin() + 7);
    frondIr::Bytes snrm{0xff, 0x93, 0x52, 0x65, 0x76, 0x6f};
    snrm.insert(snrm.end(), phoneAddress.begin(), phoneAddress.end());
    snrm.insert(snrm.end(), {0x6a, 0x01, 0x01, 0x02});
    frames.clear();
    send(snrm);
    pump(100000000);
    assert(!frames.empty() && frames.back()[0] == 0x6a && frames.back()[1] == 0x73);
    wr(*m, 0x60c, 4, 1);
    assert(!m->infraredOn() && m->infraredPort()->PowerEnabled());
    ir.Service();
    wr(*m, 0x60c, 5, 1);
    ir.Service();
    frames.clear();
    send({0x6b, 0x11});
    pump(50000000);
    assert(!frames.empty() && frames.back().size() == 2 && frames.back()[0] == 0x6a && frames.back()[1] == 0x11);
    // A reset tells the phone its link went.
    m->softReset();
    assert(!m->infraredOn());
    ir.Stop();
}

// UART1's receive slots run whether a peer is there or not: two machines with IR on for 10 s, one with the
// phone attached, save the same state; one saved without a peer and loaded with the phone attached takes no
// burst of bytes or overruns, and the phone answers discovery after it.
void testInfraredLoad() {
    auto setUp = [](WindermereMachine& m) {
        wr(m, 0x404, 4);
        wr(m, 0x604, 0x70);
        wr(m, 0x608, 47);
        wr(m, 0x60c, 5, 1);
        wr(m, 0xe08, 0x20, 1);
    };
    auto runFor = [](WindermereMachine& m, uint64_t ns) {
        const uint64_t end = m.nanoseconds() + ns;
        while (m.nanoseconds() < end) assert(m.run(m.runHz() / 1000) == WinStop::budget);
    };
    auto bare = make(), attached = make();
    setUp(*bare);
    setUp(*attached);
    HostInfrared ir;
    std::string error, why;
    assert(ir.StartPhone(attached->infraredPort(), error));
    runFor(*bare, 10000000000ull);
    runFor(*attached, 10000000000ull);
    assert(bare->soc.uarts[0].rxNextNs == attached->soc.uarts[0].rxNextNs);
    assert(bare->soc.uarts[0].rxNextNs > bare->nanoseconds() && bare->soc.uarts[0].rxNextNs <= bare->nanoseconds() + bare->soc.uarts[0].byteNs());
    std::vector<uint8_t> a, b;
    assert(bare->saveState(a, why) && attached->saveState(b, why) && a == b);
    ir.Stop();
    auto loaded = make();
    HostInfrared phone;
    assert(phone.StartPhone(loaded->infraredPort(), error));
    assert(loaded->loadState(a.data(), a.size(), why));
    runFor(*loaded, 50000000);
    assert(loaded->soc.uarts[0].received == 0 && loaded->soc.uarts[0].overruns == 0);
    frondIr::SirUnwrapper unwrap;
    bool answered = false;
    frondIr::Bytes f{0xff, 0x3f, 0x01, 0x52, 0x65, 0x76, 0x6f, 0xff, 0xff, 0xff, 0xff, 0x00, 0x00, 0x00};
    for (uint8_t slot = 0; slot < 6 && !answered; ++slot) {
        f[12] = slot;
        std::vector<uint8_t> wire;
        frondIr::SirWrap(f, 10, wire);
        for (uint8_t c : wire) {
            while (rd(*loaded, 0x610, 1) & 0x20) runFor(*loaded, 1000000);
            wr(*loaded, 0x600, c);
        }
        for (unsigned ms = 0; ms < 60; ++ms) {
            runFor(*loaded, 1000000);
            while (!(rd(*loaded, 0x610, 1) & 0x10))
                if (unwrap.Feed(uint8_t(rd(*loaded, 0x600)))) {
                    const auto& got = unwrap.Frame();
                    answered |= got.size() >= 11 && got[1] == 0xbf;
                }
        }
    }
    assert(answered && loaded->soc.uarts[0].overruns == 0);
    phone.Stop();
}

// The dock serial port (UART2) as the host's peer: the host's lines on FLG, the RS-232 driver on PC3 and RTS on
// PC0 holding input back, bytes each way, and the lines going off when the host lets go.
std::function<void()> modemService = [] {};

struct DockPeer {
    std::string in, out;
    static uint_fast16_t read(void* c) {
        auto* p = static_cast<DockPeer*>(c);
        if (p->in.empty()) return hostUartNone;
        const uint8_t b = uint8_t(p->in[0]);
        p->in.erase(0, 1);
        return b;
    }
    static void write(uint_fast16_t b, void* c) { static_cast<DockPeer*>(c)->out += char(b); }
    static bool active(void* c) { return !static_cast<DockPeer*>(c)->in.empty(); }
};

void testDockSerial() {
    auto m = make();
    auto runFor = [&](uint64_t ns) {
        const uint64_t end = m->nanoseconds() + ns;
        while (m->nanoseconds() < end) assert(m->run(m->runHz() / 1000) == WinStop::budget);
    };
    // No cable: CTS and DCD read as off (bits 0 and 2 set), DSR off (bit 1 clear).
    assert((rd(*m, 0x710) & 7) == 5);
    HostUartPort* port = m->serialPort();
    DockPeer peer;
    assert(port->Attach(DockPeer::read, DockPeer::write, DockPeer::active, nullptr, &peer));
    assert(port->SetInputs(hostUartCts | hostUartDsr | hostUartDcd));
    assert((rd(*m, 0x710) & 7) == 2 && (rd(*m, 0x714) & 4));
    wr(*m, 0x714, 0);
    assert(!(rd(*m, 0x714) & 4));
    assert(!port->ReceiverEnabled() && !port->WantsInput());
    // Port C driven (its DDR reads clear as out), PC3 up for the driver, PC0 and PC1 low for RTS and DTR.
    wr(*m, 0xe18, 0, 1);
    wr(*m, 0xe08, 0x08, 1);
    wr(*m, 0x708, 3);
    wr(*m, 0x704, 0x70);
    wr(*m, 0x70c, 1);
    assert(port->ReceiverEnabled() && port->WantsInput() && port->Mode().baud == 115200);
    peer.in = "hi";
    runFor(1000000);
    assert(peer.in.empty() && rd(*m, 0x700) == 'h' && rd(*m, 0x700) == 'i');
    wr(*m, 0x700, 'x');
    runFor(1000000);
    assert(peer.out == "x");
    // RTS off: the host holds its bytes.
    wr(*m, 0xe08, 0x09, 1);
    peer.in = "z";
    runFor(1000000);
    assert(!port->WantsInput() && peer.in == "z" && m->soc.uarts[1].received == 2);
    // A load with the cable still in: the host is let go but its lines stay, so DCD doesn't drop and come back.
    wr(*m, 0x714, 0);
    std::vector<uint8_t> saved;
    std::string why;
    assert(m->saveState(saved, why));
    assert(m->loadState(saved.data(), saved.size(), why));
    assert((rd(*m, 0x710) & 7) == 2 && !(rd(*m, 0x714) & 4));
    assert(port->Attach(DockPeer::read, DockPeer::write, DockPeer::active, nullptr, &peer));
    port->Detach();
    assert((rd(*m, 0x710) & 7) == 5);
}

// The Hayes modem on the dock: AT commands answered, DSR and CTS from the modem, DCD while a call is up, DTR
// dropped hangs up.
void testDockModem() {
    auto m = make();
    auto runFor = [&](uint64_t ns) {
        const uint64_t end = m->nanoseconds() + ns;
        while (m->nanoseconds() < end) {
            assert(m->run(m->runHz() / 1000) == WinStop::budget);
            modemService();
        }
    };
    SerialModem modem;
    modemService = [&] { modem.Service(); };
    std::string error;
    assert(modem.Start(m->serialPort(), error));
    modem.Service();
    // CTS and DSR asserted, DCD off.
    assert((rd(*m, 0x710) & 7) == 6);
    // Port C driven, the RS-232 driver on, RTS and DTR asserted; 115200 with the FIFOs.
    wr(*m, 0xe18, 0, 1);
    wr(*m, 0xe08, 0x08, 1);
    wr(*m, 0x708, 3);
    wr(*m, 0x704, 0x70);
    wr(*m, 0x70c, 1);
    std::string got;
    auto send = [&](const std::string& text) {
        for (char c : text) {
            while (rd(*m, 0x710) & 0x20) runFor(100000);
            wr(*m, 0x700, uint8_t(c));
        }
    };
    auto receive = [&](uint64_t ns, const char* until = nullptr) {
        const uint64_t end = m->nanoseconds() + ns;
        while (m->nanoseconds() < end && !(until && got.find(until) != std::string::npos)) {
            runFor(200000);
            while (!(rd(*m, 0x710) & 0x10)) got += char(rd(*m, 0x700) & 0xff);
        }
    };
    send("AT\r");
    receive(20000000);
    assert(got.find("OK\r\n") != std::string::npos);
    got.clear();
    send("ATDT5551234\r");
    // Dial tone, the digits, then ringing and training: about 10 s.
    receive(20000000000ull, "CONNECT");
    assert(got.find("CONNECT") != std::string::npos && modem.Describe().rfind("modem online", 0) == 0);
    assert((rd(*m, 0x710) & 7) == 2);
    // DTR off (PC1 high): the modem hangs up.
    got.clear();
    wr(*m, 0xe08, 0x0a, 1);
    receive(20000000);
    assert(got.find("NO CARRIER") != std::string::npos && modem.Describe() == "modem idle");
    assert((rd(*m, 0x710) & 7) == 6);
    // A load drops the modem off the port; it attaches again with the lines as they were.
    std::vector<uint8_t> saved;
    assert(m->saveState(saved, error) && m->loadState(saved.data(), saved.size(), error));
    modem.Service();
    assert((rd(*m, 0x710) & 7) == 6 && modem.Describe() == "modem idle");
    modem.Stop();
    assert((rd(*m, 0x710) & 7) == 5);
    modemService = [] {};
}

// Frond Printer on the dock port: CTS, DSR and DCD up; a job ends when DTR drops or after 5 s with nothing,
// and a load throws away a job still coming in.
void testDockPrinter() {
    auto m = make();
    SerialPrinter printer;
    auto runFor = [&](uint64_t ns) {
        const uint64_t end = m->nanoseconds() + ns;
        while (m->nanoseconds() < end) {
            assert(m->run(m->runHz() / 1000) == WinStop::budget);
            printer.Service();
        }
    };
    std::string error;
    assert(printer.Start(m->serialPort(), error));
    assert((rd(*m, 0x710) & 7) == 2 && printer.Describe() == "printer idle");
    wr(*m, 0xe18, 0, 1);
    wr(*m, 0xe08, 0x08, 1);
    wr(*m, 0x708, 3);
    wr(*m, 0x704, 0x70);
    wr(*m, 0x70c, 1);
    auto send = [&](const std::string& text) {
        for (char c : text) {
            while (rd(*m, 0x710) & 0x20) runFor(100000);
            wr(*m, 0x700, uint8_t(c));
        }
        runFor(5000000);
    };
    send("Hello\r\n\f");
    assert(printer.Receiving() && printer.ReceivingBytes() == 8);
    // DTR drops: the job ends once the line has been quiet a few byte times (20 ms at least).
    wr(*m, 0xe08, 0x0a, 1);
    runFor(2000000);
    assert(printer.Receiving());
    runFor(30000000);
    assert(!printer.Receiving() && printer.HeldJobs() == 1 && printer.HeldBytes() == 8);
    // A second job ends after 5 s with nothing.
    wr(*m, 0xe08, 0x08, 1);
    send("two");
    runFor(4000000000ull);
    assert(printer.Receiving());
    runFor(1500000000ull);
    assert(printer.HeldJobs() == 2 && printer.HeldBytes() == 11);
    struct Out {
        static RawPrintJob::Publication Take(void* to, const uint8_t* d, size_t n) {
            static_cast<std::string*>(to)->assign(reinterpret_cast<const char*>(d), n);
            return RawPrintJob::Publication::published;
        }
    };
    std::string out;
    // A save that writes nothing keeps the held output.
    struct Refuse {
        static RawPrintJob::Publication Take(void*, const uint8_t*, size_t) { return RawPrintJob::Publication::rejected; }
    };
    assert(printer.Save(Refuse::Take, nullptr) == RawPrintJob::State::rejected && printer.HeldJobs() == 2 &&
           printer.HeldBytes() == 11);
    assert(printer.Save(Out::Take, &out) == RawPrintJob::State::published && out == "Hello\r\n\ftwo");
    assert(printer.HeldBytes() == 0);
    // DTR low all through a job spread over many slices: one job.
    wr(*m, 0xe08, 0x0a, 1);
    runFor(1000000);
    send("low dtr");
    runFor(100000000);
    assert(printer.Receiving() && printer.ReceivingBytes() == 7);
    runFor(5500000000ull);
    assert(printer.HeldJobs() == 1 && printer.HeldBytes() == 7);
    printer.Clear();
    // A DTR blip between two slices' looks still splits the jobs; bytes still in the FIFO at a drop join
    // the job it ends.
    wr(*m, 0xe08, 0x08, 1);
    send("AB");
    wr(*m, 0xe08, 0x0a, 1);
    wr(*m, 0xe08, 0x08, 1);
    send("CD");
    wr(*m, 0x700, uint8_t('E'));
    wr(*m, 0xe08, 0x0a, 1);
    runFor(30000000);
    assert(!printer.Receiving() && printer.HeldJobs() == 2);
    assert(printer.Save(Out::Take, &out) == RawPrintJob::State::published && out == "ABCDE");
    // A load throws away the job coming in.
    send("three");
    std::vector<uint8_t> saved;
    assert(m->saveState(saved, error) && m->loadState(saved.data(), saved.size(), error));
    assert(!printer.Receiving() && printer.Dropped() == 1);
    printer.Service();
    assert((rd(*m, 0x710) & 7) == 2);
    printer.Stop();
    assert((rd(*m, 0x710) & 7) == 5);
}

// SerialPrinter on a bare port: a job past the limit is thrown away whole and the rest refused until the line
// goes idle, then the next job comes in as usual.
void testSerialPrinterLimit() {
    struct Port final : HostUartPort {
        Write write{};
        void* context{};
        uint64_t now = 0;
        bool Attach(Read, Write w, Active, Detached, void* c) override {
            write = w;
            context = c;
            return true;
        }
        void Detach() override { write = nullptr; }
        bool SetInputs(uint8_t) override { return true; }
        bool WantsInput() const override { return false; }
        bool ReceiverEnabled() const override { return true; }
        uint32_t DisableCount() const override { return 0; }
        void Kick() override {}
        HostUartMode Mode() const override { return {115200, 0, true, true}; }
        bool ModemSide(uint64_t& t, bool& dtr) const override {
            t = now;
            dtr = true;
            return true;
        }
    } port;
    SerialPrinter printer;
    std::string error;
    assert(printer.Start(&port, error));
    for (size_t i = 0; i <= SerialPrinter::limit + 100; i++) port.write('x', port.context);
    assert(!printer.Receiving() && printer.Refusing() && printer.Overflows() == 1 && printer.Dropped() == 1);
    assert(printer.Describe() == "printer refusing a job over 16 MB, 1 too big");
    port.now += SerialPrinter::idleNs;
    printer.Service();
    assert(!printer.Refusing() && printer.HeldJobs() == 0);
    port.write('y', port.context);
    port.now += SerialPrinter::idleNs;
    printer.Service();
    assert(printer.HeldJobs() == 1 && printer.HeldBytes() == 1);
}

int main() {
    testFrame();
    testContrast();
    testKeyboard();
    testOnKey();
    testPen();
    testStandby();
    testMaskedWake();
    testReset();
    testColdStartClock();
    testState();
    testCodecState();
    testClockMultiplier();
    testPower();
    testGauge();
    testInfraredPhone();
    testInfraredLoad();
    testDockSerial();
    testDockModem();
    testDockPrinter();
    testSerialPrinterLimit();
    std::puts("windermere-machine: ok");
    return 0;
}
