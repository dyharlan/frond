#include "soc_Revo.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <iostream>

#include "audio_queue.h"

#include "device_configuration.h"
#include "revo_board.h"

namespace {
// Each machine run covers up to sliceNs of guest time, so input lands within a millisecond of it.
constexpr uint64_t sliceNs = 1000000;
// Run stops after this much host time even short of the guest time asked for, so the app keeps up.
constexpr auto runHostLimit = std::chrono::milliseconds(12);

uint32_t abgr(uint8_t grey) { return 0xff000000u | uint32_t(grey) << 16 | uint32_t(grey) << 8 | grey; }
}  // namespace

SocRevo* SocRevo::Create(const uint8_t* data, size_t size, DeviceType5 device, uint32_t rtcStart, bool fast,
                         std::string& error) {
    const auto epoc = deviceProfileEpocRom5(data, size);
    if (!deviceProfileTakesEpocRom5(device, epoc)) {
        error = epoc == DeviceEpocRom5::revo618c ? "a Revo 618c ROM image (16 MiB); choose the Psion Revo 618c"
                : epoc == DeviceEpocRom5::revo   ? "a Revo ROM image (8 MiB); choose the Psion Revo or Revo Plus"
                                                 : "not a Psion Revo ROM image (EPOC Release 5)";
        return nullptr;
    }
    const auto model = device == deviceTypePsionRevo618c ? revoBoard::RevoModel::r618c
                       : device == deviceTypePsionRevoPlus ? revoBoard::RevoModel::revoPlus
                                                           : revoBoard::RevoModel::revo;
    std::unique_ptr<SocRevo> soc(new SocRevo());
    soc->device = device;
    soc->rom.assign(data, data + size);
    soc->machine = WindermereMachine::create(revoBoard::options(model, rtcStart), soc->rom, fast, error);
    if (!soc->machine) return nullptr;
    soc->displayConfiguration = deviceConfigurationDisplayConfigForDevice(device, DisplayMode::mode_480x160);
    soc->ramSize = soc->machine->dramBytes();
    soc->machine->setPower(revoPower::inputs(soc->battery));
    soc->speaker.out = [s = soc.get()](uint32_t frame) { s->PushFrame(frame); };
    soc->speaker.attach(soc->machine->soc);
    soc->StateChanged();
    // The owner keeps it for the life of the process, like the machine inside.
    return soc.release();
}

void SocRevo::TakeResetLocale() {
    if (!resetLocale) return;
    booted = false;
    if (*resetLocale != Locale()) std::cerr << "Psion Revo: locale " << int(*resetLocale) << " from this reset" << std::endl;
    SetLocale(*resetLocale);
    resetLocale.reset();
}

uint8_t SocRevo::Locale() const { return revoEeprom::locale(machine->eeprom.contents()); }

void SocRevo::SetLocale(uint8_t locale) {
    if (booted) {
        if (locale != Locale()) std::cerr << "Psion Revo: locale " << int(locale) << " at the next reset" << std::endl;
        resetLocale = locale;
        return;
    }
    RevoEepromContents c = machine->eeprom.contents();
    revoEeprom::setLocale(c, locale);
    machine->eeprom.load(c);
}

// The clock PWRCNT picks; Run applies the speed setting on top of it.
uint64_t SocRevo::CoreHz() const { return machine->soc.cpuHz(); }

bool SocRevo::KeySpot(KeyId key, unsigned& column, unsigned& row) {
    auto spot = [&](const char* name) {
        const auto* k = revoBoard::findKey(name);
        column = k->column;
        row = k->row;
        return true;
    };
    switch (key) {
        case keyIdPower: return spot("esc");
        case keyIdUp: return spot("up");
        case keyIdDown: return spot("down");
        case keyIdLeft: return spot("left");
        case keyIdRight: return spot("right");
        default: break;
    }
    const int n = int(key) - int(keyIdKeyboard);
    if (n < 0 || n >= 8 * 7) return false;
    column = unsigned(n / 7);
    row = unsigned(n % 7);
    return true;
}

void SocRevo::StateChanged() {
    const auto stop = machine->stopInfo().stop;
    halted = stop != WinStop::running && stop != WinStop::budget;
    jams.clear();
    // The host's keys and pen are up now.
    for (unsigned c = 0; c < 8; ++c)
        for (unsigned r = 0; r < 7; ++r)
            if (machine->keyDown(c, r)) machine->setKey(c, r, false);
    if (machine->penDown()) machine->setPen(false);
    penDownAt = 0;
    for (auto& column : keyDownAt) std::fill(std::begin(column), std::end(column), 0);
    redraw = true;
    pending = false;
    // The sound starts again from the new state.
    speaker.restart(machine->soc);
    if (audioQueue) audioQueueClear(audioQueue);
}

void SocRevo::PushFrame(uint32_t frame) {
    if (audioQueue && pcmEnabled && !pcmSuspended && !audioFenced) audioQueuePush(audioQueue, frame);
    if (!capture) return;
    std::fwrite(&frame, 4, 1, capture);
    ++captureFrames;
    const unsigned peak = unsigned(std::abs(int(int16_t(frame))));
    if (peak) ++captureLoud;
    capturePeak = std::max(capturePeak, peak);
}

SocRevo::~SocRevo() {
    if (capture) std::fclose(capture);
}

bool SocRevo::SetPcmCapture(const std::string& path) {
    if (capture) std::fclose(capture);
    capture = path.empty() ? nullptr : std::fopen(path.c_str(), "wb");
    captureFrames = captureLoud = 0;
    capturePeak = 0;
    return path.empty() || capture;
}

std::string SocRevo::PcmCaptureSummary() const {
    return std::to_string(captureFrames) + " frames, " + std::to_string(captureLoud) + " not silent, peak " +
           std::to_string(capturePeak);
}

void SocRevo::Reset() {
    SoC::Reset();
    TakeResetLocale();
    machine->softReset();
    StateChanged();
}

void SocRevo::HardReset() {
    SoC::Reset();
    TakeResetLocale();
    // The RTC runs on through it, as its own battery would keep it.
    machine->hardReset(machine->soc.rtc.seconds);
    StateChanged();
}

bool SocRevo::Save() {
    std::string why;
    if (halted || !machine->saveState(saved, why)) {
        std::cerr << "Psion Revo: not saved, " << (halted ? std::string("the machine has stopped") : why) << std::endl;
        return false;
    }
    return true;
}

bool SocRevo::Load(size_t savestateSize, void* savestateData) {
    // A machine started from the ROM has no state to load.
    if (!savestateSize || !savestateData) return true;
    std::string why;
    if (!machine->loadState(static_cast<const uint8_t*>(savestateData), savestateSize, why)) {
        std::cerr << "Psion Revo: saved state refused: " << why << std::endl;
        return false;
    }
    booted = true;
    // The gauge's counts take the change from the saved charge to the setting's.
    machine->setPower(revoPower::inputs(battery));
    StateChanged();
    return true;
}

bool SocRevo::SetBattery(const BatteryPower& value) {
    battery = value;
    machine->setPower(revoPower::inputs(battery));
    return true;
}

SoC::Attention SocRevo::GuestAttention() {
    Attention attention;
    if (machine->power().chargeLight) attention.ledColour = ledRed;
    return attention;
}

void SocRevo::ForwardClock(uint64_t seconds) {
    if (!seconds || halted) return;
    machine->forwardClock(seconds);
}

bool SocRevo::PenPanel(int& left, int& top, int& right, int& bottom) const {
    left = penLeft;
    top = penTop;
    right = penRight;
    bottom = penBottom;
    return true;
}

void SocRevo::JamKey(enum KeyId key, uint32_t durationMsec) {
    unsigned column, row;
    if (halted || !KeySpot(key, column, row)) return;
    machine->setKey(column, row, true);
    jams.push_back({key, machine->nanoseconds() + uint64_t(durationMsec) * 1000000});
}

// Hands queued host input to the machine. An up for a key or the pen that went down less than minHoldNs ago
// waits, with everything after it, for a later call.
void SocRevo::PumpInput() {
    const uint64_t now = machine->nanoseconds();
    for (auto it = jams.begin(); it != jams.end();) {
        unsigned column, row;
        if (it->untilNs > now) { ++it; continue; }
        if (KeySpot(it->key, column, row)) machine->setKey(column, row, false);
        it = jams.erase(it);
    }
    while (keyEventQueue->GetSize()) {
        const KeyEvent event = keyEventQueue->Peek();
        unsigned column, row;
        if (KeySpot(event.key, column, row)) {
            if (!event.keyDown && machine->keyDown(column, row) && now < keyDownAt[column][row] + minHoldNs) break;
            if (event.keyDown && !machine->keyDown(column, row)) keyDownAt[column][row] = now;
            machine->setKey(column, row, event.keyDown);
        }
        keyEventQueue->Pop();
    }
    while (penEventQueue->GetSize()) {
        const PenEvent event = penEventQueue->Peek();
        if (!event.penDown && machine->penDown() && now < penDownAt + minHoldNs) break;
        if (event.penDown && !machine->penDown()) penDownAt = now;
        if (event.penDown)
            machine->setPen(true, std::clamp(event.x, penLeft, penRight), std::clamp(event.y, penTop, penBottom));
        else
            machine->setPen(false);
        penEventQueue->Pop();
    }
}

// Runs the guest for at least maxCycles / cyclesPerSecond of its own time, or for a short stretch of host
// time when it can't keep up, and returns the guest time that passed in the same cycle units.
uint64_t SocRevo::Run(uint64_t maxCycles, uint64_t cyclesPerSecond) {
    if (halted || !cyclesPerSecond) {
        keyEventQueue->Clear();
        penEventQueue->Clear();
        return maxCycles;
    }
    booted = true;
    const uint64_t before = machine->nanoseconds();
    const uint64_t wanted = std::max<uint64_t>(1, uint64_t(__uint128_t(maxCycles) * 1000000000 / cyclesPerSecond));
    // Original and Faster run the CPU at PWRCNT's clock times the multiplier. Uncapped (and --mips) give it
    // cyclesPerSecond clocks a guest second, never fewer than PWRCNT's clock; guest time stays on real time.
    if (FollowsCoreClock()) machine->setClockMultiplier(ClockMultiplierNum(), ClockMultiplierDen());
    else machine->setClockRate(cyclesPerSecond);
    const auto started = std::chrono::steady_clock::now();
    for (;;) {
        PumpInput();
        const uint64_t hz = machine->runHz();
        const uint64_t left = before + wanted - std::min(before + wanted, machine->nanoseconds());
        const uint64_t ns = std::min(sliceNs, std::max<uint64_t>(left, 1));
        const WinStop stop = machine->run(std::max<uint64_t>(1, uint64_t(__uint128_t(ns) * hz / 1000000000)));
        speaker.advanceTo(machine->nanoseconds());
        if (stop != WinStop::budget) {
            halted = true;
            std::cerr << "Psion Revo: the machine stopped: " << machine->stopText() << std::endl;
            break;
        }
        if (machine->nanoseconds() >= before + wanted) break;
        if (hostTimeLimit && std::chrono::steady_clock::now() - started >= runHostLimit) break;
        if (hostTimeLimit && HostInputPending()) break;
    }
    if (halted) return maxCycles;
    const uint64_t elapsed = machine->nanoseconds() - before;
    const __uint128_t credit = __uint128_t(elapsed) * cyclesPerSecond + creditRemainder;
    creditRemainder = uint64_t(credit % 1000000000);
    return uint64_t(std::min<__uint128_t>(credit / 1000000000, UINT64_MAX));
}

// The LCD as greys at the contrast (WindermereMachine::screenGrey), black while it's off or before EPOC has
// set it up.
uint32_t* SocRevo::GetPendingFrame(uint32_t& firstDirtyLine, uint32_t& lastDirtyLine) {
    const unsigned width = displayConfiguration.width, height = displayConfiguration.height;
    if (pixels.size() != size_t(width) * height) {
        pixels.assign(size_t(width) * height, abgr(0));
        redraw = true;
    }
    std::vector<uint8_t> grey;
    unsigned w = 0, h = 0;
    const bool on = LcdEnabled() && machine->screenGrey(grey, w, h) && w == width && h == height;
    for (unsigned y = 0; y < height; ++y) {
        uint32_t* line = pixels.data() + size_t(y) * width;
        bool changed = false;
        for (unsigned x = 0; x < width; ++x) {
            const uint32_t p = on ? abgr(grey[size_t(y) * width + x]) : abgr(0);
            if (line[x] != p) {
                line[x] = p;
                changed = true;
            }
        }
        if (changed || redraw) {
            dirtyFirst = std::min(dirtyFirst, y);
            dirtyLast = std::max(dirtyLast, y);
            pending = true;
        }
    }
    if (redraw) {
        redraw = false;
        ClearFramebufferDirty();
    }
    if (!pending) return nullptr;
    firstDirtyLine = dirtyFirst <= dirtyLast ? dirtyFirst : 0;
    lastDirtyLine = dirtyFirst <= dirtyLast ? dirtyLast : 0;
    return pixels.data();
}

void SocRevo::ResetPendingFrame() {
    pending = false;
    dirtyFirst = UINT32_MAX;
    dirtyLast = 0;
}
