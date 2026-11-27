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
            if (seconds == match) intc.raise(winIrq::rtcMatch);
        }
    }
}
