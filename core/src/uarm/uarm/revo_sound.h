#ifndef FROND_REVO_SOUND_H
#define FROND_REVO_SOUND_H

// The Revo's speaker for the host: the codec's A-law samples and the buzzer mixed into one level, made into
// 44100 Hz stereo signed 16-bit frames (the left sample in the low half) on guest time. Each frame is the
// level averaged over its own stretch of guest ns, so a buzzer click of a few microseconds still shows, and
// the mix goes through a DC blocker as the speaker is AC coupled. All integer, so the same events give the
// same frames. Frames are only made while something sounds and for tailNs after; in between, the frame
// clock jumps on and nothing is pushed. None of this reaches the guest: the machine runs the same with or
// without it.

#include <algorithm>
#include <cstdint>
#include <functional>

#include "soc_Windermere.h"

namespace revoSound {
// G.711 A-law to a linear level, -32256 to 32256.
inline int32_t alaw(uint8_t byte) {
    const uint8_t a = byte ^ 0x55;
    int32_t t = (a & 0x0f) << 4;
    const unsigned segment = (a & 0x70) >> 4;
    if (segment == 0) t += 8;
    else t = (t + 0x108) << (segment - 1);
    return a & 0x80 ? t : -t;
}

// The codec's gain on the speaker as 16.16: PD0 (codec power) and PD1 (amplifier) both driven high, as Esdrv
// sets them, else 0. ECust's volume (0x500800e4, levels 0-3) drives PE0-1 with 3 - level. ASSUMPTION "Revo
// volume steps": each step on PE0-1 is 6 dB quieter, the buzzer doesn't go through it or the amplifier
// (Esdrv never touches PD1 for its tones, and EKern's key click doesn't either).
inline uint32_t codecGain(const WinGpio& gpio) {
    auto high = [&](WinGpio::Port p, unsigned bit) { return gpio.output(p, bit) && gpio.pin(p, bit); };
    if (!high(WinGpio::d, 0) || !high(WinGpio::d, 1)) return 0;
    const unsigned step = (high(WinGpio::e, 0) ? 1 : 0) | (high(WinGpio::e, 1) ? 2 : 0);
    return 65536u >> step;
}
}  // namespace revoSound

class RevoSound {
   public:
    static constexpr uint64_t hostRate = 44100;
    // The buzzer's level when high, before the DC blocker.
    static constexpr int32_t buzzerLevel = 12000;
    // Frames go on this long after the last sound, so the DC blocker and the codec's last level settle.
    static constexpr uint64_t tailNs = 50000000;
    // A codec level holds until the next sample, or this long without one (two sample periods).
    static constexpr uint64_t codecHoldNs = 250000;
    using Push = std::function<void(uint32_t)>;

    // A codec sample at its guest time, already scaled to the speaker.
    void codec(uint64_t ns, int32_t level, const Push& push) {
        renderTo(ns, push);
        codecLevel = level;
        codecEndNs = ns + codecHoldNs;
        live(ns);
    }
    // The buzzer at ns: its level, and while toggling the timer's ticks to the first toggle, then between
    // toggles, each tickNs8 / 8 ns long (0 first for no toggles: the timer is off).
    void buzzer(uint64_t ns, bool level, bool toggles, uint64_t first, uint64_t period, uint64_t tickNs8, const Push& push) {
        renderTo(ns, push);
        const bool was = buzzerHigh;
        if (!toggles) buzzerHigh = level;
        toggling = toggles && first && period && tickNs8;
        if (toggling) {
            edgeOrigin8 = __uint128_t(ns) * 8;
            edgeTicks = first;
            edgePeriod = period;
            edgeTick8 = tickNs8;
            edgeNs = edgeAt();
        }
        if (toggling || buzzerHigh != was) live(ns);
    }
    // Frames up to ns.
    void advanceTo(uint64_t ns, const Push& push) { renderTo(ns, push); }
    // Silence from ns, as after a reset or a state load.
    void restart(uint64_t ns) {
        codecLevel = 0;
        codecEndNs = 0;
        buzzerHigh = toggling = false;
        liveUntilNs = 0;
        jump(ns);
    }
    uint64_t frames() const { return made; }

   private:
    static uint64_t frameStart(uint64_t k) { return uint64_t(__uint128_t(k) * 1000000000 / hostRate); }
    static uint64_t frameAt(uint64_t ns) { return uint64_t(__uint128_t(ns) * hostRate / 1000000000); }
    uint64_t edgeAt() const { return uint64_t((edgeOrigin8 + __uint128_t(edgeTicks) * edgeTick8) / 8); }
    int32_t level() const { return codecLevel + (buzzerHigh ? buzzerLevel : 0); }
    void live(uint64_t ns) { liveUntilNs = std::max(liveUntilNs, ns + tailNs); }
    // The frame clock to the frame holding ns, with nothing summed and the DC blocker settled at the level now.
    void jump(uint64_t ns) {
        pos = ns;
        frame = frameAt(ns);
        acc = 0;
        accFrom = std::max(ns, frameStart(frame));
        lastIn = level();
        lastOut = 0;
    }
    void renderTo(uint64_t target, const Push& push) {
        if (target <= pos) return;
        while (pos < target) {
            // Quiet: nothing toggling, past the tail and the DC blocker settled. The clock jumps to target.
            if (!toggling && pos >= liveUntilNs && lastOut > -2 && lastOut < 2) {
                if (codecEndNs <= target) codecLevel = 0;
                jump(target);
                return;
            }
            const uint64_t end = frameStart(frame + 1);
            uint64_t until = std::min(target, end);
            if (codecLevel && codecEndNs > pos) until = std::min(until, codecEndNs);
            if (toggling) until = std::min(until, std::max(edgeNs, pos));
            acc += int64_t(level()) * int64_t(until - pos);
            pos = until;
            if (codecLevel && pos >= codecEndNs) codecLevel = 0;
            while (toggling && pos >= edgeNs) {
                buzzerHigh = !buzzerHigh;
                edgeTicks += edgePeriod;
                edgeNs = edgeAt();
                liveUntilNs = std::max(liveUntilNs, pos + tailNs);
            }
            if (pos == end) emit(push);
        }
    }
    void emit(const Push& push) {
        const uint64_t start = std::max(accFrom, frameStart(frame)), end = frameStart(frame + 1);
        const int32_t in = end > start ? int32_t(acc / int64_t(end - start)) : level();
        // y = x - x' + 0.9979 y': a high-pass at about 15 Hz.
        const int64_t y = int64_t(in) - lastIn + int64_t(lastOut) * 65400 / 65536;
        lastIn = in;
        lastOut = int32_t(std::clamp<int64_t>(y, -(int64_t(1) << 20), int64_t(1) << 20));
        const int16_t v = int16_t(std::clamp<int32_t>(lastOut, -32768, 32767));
        ++made;
        if (push) push(uint32_t(uint16_t(v)) | uint32_t(uint16_t(v)) << 16);
        ++frame;
        acc = 0;
        accFrom = end;
    }

    uint64_t pos = 0, frame = 0, accFrom = 0, made = 0;
    int64_t acc = 0;
    int32_t codecLevel = 0, lastIn = 0, lastOut = 0;
    uint64_t codecEndNs = 0, liveUntilNs = 0;
    bool buzzerHigh = false, toggling = false;
    __uint128_t edgeOrigin8 = 0;
    uint64_t edgeTicks = 0, edgePeriod = 0, edgeTick8 = 0, edgeNs = 0;
};

// The Windermere's codec and buzzer to a RevoSound: attach sets the blocks' callbacks, which read the pins and
// TC1 at each change. Frames go to out. All on the machine's thread.
struct RevoSpeaker {
    RevoSound sound;
    RevoSound::Push out;

    void attach(Windermere& soc) {
        soc.codecSent = [this, &soc](uint8_t byte, uint64_t ns) {
            const int32_t level = int32_t(int64_t(revoSound::alaw(byte)) * revoSound::codecGain(soc.gpio) / 65536);
            sound.codec(ns, level, out);
        };
        soc.buzzerChanged = [this, &soc] { buzzerNow(soc); };
    }
    void buzzerNow(const Windermere& soc) {
        const WinTimer& t = soc.timers[0];
        const bool toggles = soc.bzcont & winBuzzer::timerToggle;
        const bool running = toggles && t.enabled();
        const uint64_t first = running ? uint64_t(t.value) + 1 : 0;
        const uint64_t period = uint64_t(t.periodic() ? t.load : 0xffff) + 1;
        // 512 kHz ticks are 1953.125 ns, 2 kHz ones 500 us; in eighths of a ns.
        const uint64_t tick8 = t.fastClock() ? 15625 : 4000000;
        sound.buzzer(soc.timeNs, soc.bzcont & winBuzzer::level, toggles, first, period, tick8, out);
    }
    // After a reset or a state load: silence from now, then the buzzer as the blocks have it.
    void restart(const Windermere& soc) {
        sound.restart(soc.timeNs);
        buzzerNow(soc);
    }
    void advanceTo(uint64_t ns) { sound.advanceTo(ns, out); }
};

#endif
