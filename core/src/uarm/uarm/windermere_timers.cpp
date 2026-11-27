// Windermere TC1, TC2 and the 32768 Hz domain (RTC seconds, match, the 64 Hz tick and its watchdog).

#include "soc_Windermere.h"

uint64_t WinTimer::advance(uint64_t ticks) {
    if (!enabled() || !ticks) return 0;
    if (ticks <= value) {
        value -= uint32_t(ticks);
        return 0;
    }
    // The first underflow comes value + 1 ticks in; after it the count starts from LOAD (periodic) or
    // 0xffff (free running), so each later one is that + 1 ticks apart.
    ticks -= uint64_t(value) + 1;
    const uint64_t period = uint64_t(periodic() ? load : 0xffff) + 1;
    const uint64_t more = ticks / period;
    value = uint32_t(period - 1 - ticks % period);
    return 1 + more;
}

void WinRtc::advance(uint64_t n, WinIntc& intc) {
    while (n) {
        const uint32_t step = uint32_t(n < ticksToEvent() ? n : ticksToEvent());
        n -= step;
        sub += step;
        if (sub & 511) continue;
        // A 64 Hz tick; one still pending is the watchdog's cue.
        ++ticks;
        if (intc.raw & (1u << winIrq::tick)) {
            intc.raise(winIrq::watchdog);
            ++watchdogs;
        }
        intc.raise(winIrq::tick);
        if (sub == 32768) {
            sub = 0;
            ++seconds;
            if (halvesSet) ++keptSeconds;
            if (seconds == match) intc.raise(winIrq::rtcMatch);
        }
    }
}

void WinRtc::setHalf(bool high, uint32_t v) {
    if (keepNextSet && !halvesSet) keptSeconds = seconds;
    seconds = high ? (seconds & 0xffff) | (v << 16) : (seconds & 0xffff0000u) | (v & 0xffff);
    if (!keepNextSet) return;
    halvesSet |= high ? 2 : 1;
    if (halvesSet != 3) return;
    if (epocDefaultTime(seconds)) seconds = keptSeconds;
    endColdStart();
}

bool WinRtc::epocDefaultTime(uint32_t seconds) {
    if (seconds % 86400 != 36600) return false;
    uint32_t day = seconds / 86400;
    for (unsigned year = 2000;; ++year) {
        const uint32_t length = (year % 4 == 0 && (year % 100 != 0 || year % 400 == 0)) ? 366 : 365;
        if (day < length) return day == 0;
        day -= length;
    }
}
