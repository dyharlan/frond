#ifndef FROND_REVO_GAUGE_H
#define FROND_REVO_GAUGE_H

// The Revo's BQ2018 fuel gauge on PD7 (HDQ, one open-drain line pulled up). EKern bit-bangs it with its own
// microsecond delays (0x50004550, 7.35 loops a microsecond at 36.864 MHz):
//   break: low 200 then high 40 (0x50004504), then the address byte, bit 7 set for a write.
//   write bit (0x500042c0): low, 20 more for a 1 before it goes high, 70, high, 100. LSB first.
//   read bit (0x50004320): wait for the gauge to pull the line low, sample it 72 later, wait 71 and then
//   for the line to go high again; each wait gives up after 0xf9f passes or when INTSR changes.
// The registers EPOC uses: 0x7c/0x7d the charge count, 0x7e/0x7f the discharge count, 0x7a/0x7b the
// self-discharge count (low byte first), 0x74 the clear register (EPOC writes 0x1f to clear the counts), and
// RAM bytes 0x6c-0x6f (EPOC's own load total), 0x70/0x71 (the offset from its full level) and 0x72 (0xaa once
// EPOC has set the gauge up; anything else and it seeds the gauge from the ADC battery voltage).
// The gauge lives on the battery, so a reset of the Revo leaves it alone.
//
// Timing: EKern's delays are its own instruction loops plus soft-float set-up, so their length depends on the
// engine and the clock. The gauge measures each break's low time and reads everything against it: a low
// under a third of a break is a 1, under three quarters a 0, longer a break. Its answers use the same unit:
// each bit starts a break apart, low for a fifth (1) or three fifths (0) of it, the first 1.3 breaks after
// the address's last bit started. The two absolute limits (the shortest first break, the longest low to time
// one by) are at Original's clock; at Faster or Uncapped guest time runs that much slower against EKern's
// loops, so they shrink by the same factor (setRate). ASSUMPTION "BQ2018 timing": relative timings that fit EKern's waits, not
// the datasheet's microseconds.
// ASSUMPTION "BQ2018 counters": the counts saturate at 0xffff; the clear register's bits 0-4 clear the
// discharge, charge, self-discharge, discharge time and charge time counts. Only the three counts EPOC reads
// move; the time counts read 0.

#include <cstdint>
#include <cstring>

struct RevoGauge {
    static constexpr uint8_t ccrLow = 0x7c, dcrLow = 0x7e, scrLow = 0x7a, clr = 0x74;
    // A low longer than this is too long to time a break by, at Original's clock.
    static constexpr uint64_t maxPulseNs = 2000000;
    // The shortest low taken as a first break, at Original's clock.
    static constexpr uint64_t minBreakNs = 150000;

    enum Phase : uint8_t { idle, address, data, respond };

    uint8_t ram[128]{};
    uint16_t dcr = 0, ccr = 0, scr = 0;
    // The battery's charge in discharge counts, as last set (setCharge); known is false until the first.
    int64_t charge = 0;
    bool known = false;

    // HDQ receiver.
    Phase phase = idle;
    bool hostLow = false;
    uint8_t shift = 0, bits = 0, addr = 0, reply = 0;
    uint64_t lowSince = 0, breakNs = 0, lastFall = 0, replyAt = 0;
    // The CPU's clock and the clock it runs at (Hz): the absolute limits scale by clockHz / runHz. Not
    // saved; the machine sets it before each host() call.
    uint64_t clockHz = 1, runHz = 1;
    // Reads answered, for the probe. Not saved.
    uint64_t replies = 0;

    void setRate(uint64_t clock, uint64_t run) {
        clockHz = clock ? clock : 1;
        runHz = run ? run : 1;
    }
    uint64_t scaled(uint64_t ns) const { return uint64_t(__uint128_t(ns) * clockHz / runHz); }

    void clear() {
        std::memset(ram, 0, sizeof ram);
        dcr = ccr = scr = 0;
        charge = 0;
        known = false;
        phase = idle;
        hostLow = false;
        shift = bits = addr = reply = 0;
        lowSince = breakNs = lastFall = replyAt = 0;
    }

    uint8_t read(uint8_t a) const {
        switch (a) {
            case ccrLow: return uint8_t(ccr);
            case ccrLow + 1: return uint8_t(ccr >> 8);
            case dcrLow: return uint8_t(dcr);
            case dcrLow + 1: return uint8_t(dcr >> 8);
            case scrLow: return uint8_t(scr);
            case scrLow + 1: return uint8_t(scr >> 8);
            case 0x76: case 0x77: case 0x78: case 0x79: case clr: return 0;
        }
        return ram[a & 0x7f];
    }
    void write(uint8_t a, uint8_t v) {
        if (a == clr) {
            if (v & 1) dcr = 0;
            if (v & 2) ccr = 0;
            if (v & 4) scr = 0;
            return;
        }
        if (a >= 0x76) return;  // the counts are read only
        ram[a & 0x7f] = v;
    }

    // The battery's charge moved to counts (discharge counts, 1/16 mAh at EPOC's scale): the discharge count
    // takes a fall, the charge count a rise over chargeEfficiency percent (EPOC counts a charge count at
    // that much of a discharge one).
    void setCharge(int64_t counts, unsigned chargeEfficiency) {
        if (!known) {
            charge = counts;
            known = true;
            return;
        }
        auto add = [](uint16_t& c, int64_t n) { c = uint16_t(c + n > 0xffff ? 0xffff : c + n); };
        if (counts < charge) add(dcr, charge - counts);
        else if (counts > charge && chargeEfficiency) add(ccr, ((counts - charge) * 100 + chargeEfficiency - 1) / chargeEfficiency);
        charge = counts;
    }

    // The line's level as the gauge drives it at now: false while it pulls low.
    bool released(uint64_t now) const {
        if (phase != respond || now < replyAt || !breakNs) return true;
        const uint64_t k = (now - replyAt) / breakNs;
        if (k >= 8) return true;
        const uint64_t in = (now - replyAt) % breakNs;
        return in >= ((reply >> k) & 1 ? breakNs / 5 : breakNs * 3 / 5);
    }
    // The first time after now that the gauge's level changes, UINT64_MAX with none to come.
    uint64_t nextChange(uint64_t now) const {
        if (phase != respond || !breakNs) return UINT64_MAX;
        if (now < replyAt) return replyAt;
        const uint64_t k = (now - replyAt) / breakNs;
        if (k >= 8) return UINT64_MAX;
        const uint64_t start = replyAt + k * breakNs;
        const uint64_t rise = start + ((reply >> k) & 1 ? breakNs / 5 : breakNs * 3 / 5);
        if (now < rise) return rise;
        return k + 1 < 8 ? start + breakNs : UINT64_MAX;
    }

    // The host's drive on the line at now: low or let go.
    void host(bool low, uint64_t now) {
        if (low == hostLow) return;
        hostLow = low;
        if (low) {
            if (phase == respond && now >= replyAt + 8 * breakNs) phase = idle;
            lowSince = now;
            return;
        }
        const uint64_t width = now - lowSince;
        // A long low is a break too (the host holds the line low from reset until its first break ends), but
        // too long to measure one by: the last break's length stands, and with none yet the gauge waits for one.
        if (width > scaled(maxPulseNs)) {
            phase = breakNs ? address : idle;
            shift = bits = 0;
            return;
        }
        if (phase == idle || phase == respond || width >= breakNs * 3 / 4) {
            if (phase != idle || width >= scaled(minBreakNs)) {
                breakNs = width;
                phase = address;
                shift = bits = 0;
            }
            return;
        }
        const bool one = width < breakNs / 3;
        shift = uint8_t(shift >> 1 | (one ? 0x80 : 0));
        lastFall = lowSince;
        if (++bits < 8) return;
        bits = 0;
        if (phase == address) {
            addr = shift & 0x7f;
            if (shift & 0x80) {
                phase = data;
            } else {
                reply = read(addr);
                ++replies;
                replyAt = lastFall + breakNs * 13 / 10;
                phase = respond;
            }
        } else {
            write(addr, shift);
            phase = idle;
        }
        shift = 0;
    }

    template <class A> void state(A& a) {
        uint8_t p = phase;
        a.DoBuffer(ram, sizeof ram).Do16(dcr).Do16(ccr).Do16(scr);
        uint64_t c = uint64_t(charge);
        a.Do64(c).DoBool(known).Do8(p).DoBool(hostLow).Do8(shift).Do8(bits).Do8(addr).Do8(reply);
        a.Do64(lowSince).Do64(breakNs).Do64(lastFall).Do64(replyAt);
        charge = int64_t(c);
        phase = Phase(p);
        a.Require(p <= respond && bits < 8 && addr < 0x80, "gauge");
    }
};

#endif
