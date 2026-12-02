#include "soc_PalmZ22.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <iostream>

#include "CPU.h"
#include "audio_queue.h"
#include "device_configuration.h"
#include "device_profile5.h"
#include "HostUartPort.h"
#include "machine_state_archive.h"
#include "native_boundary.h"

namespace {
constexpr uint32_t ramBytes = 16u << 20;
constexpr uint64_t nsPerSecond = 1000000000;

int keyBit(KeyId key) {
    switch (key) {
        case keyIdPower: return 0;
        case keyIdHard2: return 1;
        case keyIdHard1: return 2;
        case keyIdSelect: return 3;
        case keyIdUp: return 4;
        case keyIdDown: return 5;
        case keyIdLeft: return 6;
        case keyIdRight: return 7;
        default: return -1;
    }
}
}

struct SocPalmZ22::InfraredPort final : HostInfraredPort {
    explicit InfraredPort(SocPalmZ22& soc) : soc(soc) {}

    uint64_t Time() override { return soc.GetTime(); }
    bool SetHooks(const SerialHostHooks* next) override {
        // Not while the infrared keyboard has the port or still has bytes for the guest.
        if (next && (soc.halted || soc.irKeyboard.Attached() || soc.irKeyboard.Pending())) return false;
        hooks = next ? *next : SerialHostHooks{};
        soc.machine->hostUartNextNs[1] = next ? Time() : UINT64_MAX;
        Kick();
        return true;
    }
    bool PowerEnabled() override {
        const auto& m = *soc.machine;
        // GPE8 shuts the transceiver down. GPH4/5 route its data pins to UART1.
        const bool enabled = (m.gpio.con[S3cGpio::e] & (3u << 16)) == (1u << 16) &&
                             !(m.gpio.dat[S3cGpio::e] & (1u << 8));
        return enabled && !m.asleep() && (m.clock.clkcon & (1u << 11)) && m.uarts[1].infrared() &&
               (m.gpio.con[S3cGpio::h] & 0xf00) == 0xa00;
    }
    bool ReceiveEnabled() override { return PowerEnabled() && soc.machine->uarts[1].receiverOn(); }
    HostUartMode Mode() override {
        const auto& uart = soc.machine->uarts[1];
        const bool powered = PowerEnabled();
        return {soc.machine->uartBaud(1), uart.ulcon & 0x7f, powered && uart.receiverOn(), powered && uart.transmitterOn()};
    }
    void Kick() override { soc.SchedulePeripheralHosts(Time()); }
    bool HostIoPaused() override { return soc.halted || soc.serialCheckpoints; }
    bool Sleeping() override { return soc.PowerSleeping(); }
    bool KeyboardAttached() override { return soc.irKeyboard.Attached(); }

    void CheckMode() {
        auto mode = Mode();
        const bool power = PowerEnabled();
        const bool changed = mode.baud != last.baud || mode.format != last.format ||
                             mode.receive != last.receive || mode.transmit != last.transmit || power != lastPower;
        last = mode;
        lastPower = power;
        if (changed && hooks.modeChanged) hooks.modeChanged(hooks.context);
    }

    SocPalmZ22& soc;
    SerialHostHooks hooks;
    HostUartMode last;
    bool lastPower{};
};

SocPalmZ22* SocPalmZ22::Create(uint8_t* flash, size_t size, std::string& error) {
    if (size != palmZ22NandBytes5) {
        error = "expected a 32 MiB Palm Z22 NAND with spare bytes";
        return nullptr;
    }

    auto soc = std::unique_ptr<SocPalmZ22>(new SocPalmZ22());
    S3c2442Options options;
    options.crystal = 12000000;
    options.ramBytes = ramBytes;
    options.chipId = 0x32410002;
    options.s3c2410 = true;
    options.usbSenseBit = 1;
    options.usbSenseActiveHigh = true;
    options.usbPullupPort = S3cGpio::e;
    options.usbPullupBit = 7;
    options.pinLevels[S3cGpio::g] &= ~((1u << 1) | (1u << 2));
    options.pinLevels[S3cGpio::e] &= ~((1u << 1) | (1u << 2));
    soc->machine = S3c2442Machine::create(options, error);
    if (!soc->machine) return nullptr;
    soc->cpu = soc->machine->cpu();
    soc->machine->saveOwnerSections = [s = soc.get()](StateContainerWriter& file) { s->SaveKeyboard(file); };
    soc->syscallDispatch = initSyscallDispatch(soc.get());

    if (!memoryBufferAllocate(&soc->nandPageBuffer, MEMORY_BUFFER_GRANULARITY)) {
        error = "the NAND page buffer could not be allocated";
        return nullptr;
    }
    constexpr NandSpecs specs = {
        .bytesPerPage = S3cNand::pageSize,
        .blocksPerDevice = 2048,
        .pagesPerBlockLg2 = 5,
        .flags = NAND_FLAG_SAMSUNG_ADDRESSED_VIA_AREAS,
        .devIdLen = 2,
        .devId = {0xec, 0x75},
    };
    const Reschedule noReschedule{.rescheduleCb = [](void*, uint32_t) {}, .ctx = nullptr};
    soc->nand = nandInit(flash, &soc->nandPageBuffer, noReschedule, size, &specs, nullptr, nullptr);
    if (!soc->nand) {
        error = "could not initialise the NAND store";
        return nullptr;
    }

    soc->pages = std::make_unique<S3cNandFileStore>(soc->nand);
    soc->machine->nand.setStore(soc->pages.get());
    soc->ApplyBattery();
    soc->machine->hostService = [board = soc.get()] { board->ServicePeripheralHosts(); };
    soc->machine->usbNotify = [board = soc.get()] { board->SchedulePeripheralHosts(board->GetTime()); };
    soc->machine->uartSink = [board = soc.get()](unsigned channel, uint8_t byte) {
        auto* ir = board->infraredPort.get();
        if (channel == 1 && ir && !ir->HostIoPaused() && ir->PowerEnabled() && ir->hooks.write)
            ir->hooks.write(byte, ir->hooks.context);
    };
    soc->ramSize = ramBytes;
    soc->displayConfiguration = deviceConfigurationDisplayConfigForDevice(deviceTypePalmZ22, soc->GetDisplayMode());
    return soc.release();
}

SocPalmZ22::~SocPalmZ22() {
    if (toneCapture) std::fclose(toneCapture);
    if (syscallDispatch) destroySyscallDispatch(syscallDispatch);
    machine.reset();
    pages.reset();
    if (nand) nandDestroy(nand);
    memoryBufferRelease(&nandPageBuffer);
}

void SocPalmZ22::ReleaseInput() {
    keys.clear();
    jams.clear();
    for (unsigned bit = 0; bit < 8; ++bit) machine->setPin(S3cGpio::f, bit, true);
    pen.clear(*machine);
    redraw = true;
    cycleRemainder = 0;
}

void SocPalmZ22::Reset() { ResetMachine(false); }

void SocPalmZ22::HardReset() { ResetMachine(true); }

void SocPalmZ22::ResetMachine(bool holdPower) {
    SoC::Reset();
    EndGuestCall();
    paceSites = {};
    ReleaseInput();
    irKeyboard.Reset();
    // Hold Power through the Palm Powered screen. Palm OS asks before erasing.
    if (holdPower) JamKey(keyIdPower, 3000);
    machine->reset();
    halted = false;
    ApplyBattery();
    ReplacePeripheralHosts();
}

bool SocPalmZ22::Save() {
    std::string why;
    if (halted) why = "the machine has stopped";
    else if (syscallDispatchInProgress(syscallDispatch)) why = "a guest call is in progress";
    else if (machine->saveState(saved, why)) return true;
    std::cerr << "Palm Z22: not saved, " << why << '\n';
    return false;
}

namespace {
    // The infrared keyboard's section in the machine's state container: attached, its queue and held keys.
    constexpr uint32_t secIrKeyboard = stateFourcc("IRKB"), irKeyboardStateVersion = 1;
}

void SocPalmZ22::SaveKeyboard(StateContainerWriter& file) {
    if (irKeyboard.Idle()) return;
    auto a = file.begin(secIrKeyboard, irKeyboardStateVersion);
    irKeyboard.State(a);
    file.end();
}

// A state without the section (an older session, or no keyboard in use) loads detached with nothing queued.
bool SocPalmZ22::LoadKeyboard(const uint8_t* data, size_t size, IrKeyboard& keyboard, std::string& why) {
    keyboard = IrKeyboard{};
    StateContainerReader file;
    if (file.open(data, size) != StateContainerError::ok) {
        why = "not a saved S3C2442 machine, or a damaged one";
        return false;
    }
    const auto* section = file.find(secIrKeyboard);
    if (!section) return true;
    if (section->version != irKeyboardStateVersion) {
        why = "the saved infrared keyboard is from another version";
        return false;
    }
    auto a = file.reader(*section);
    keyboard.State(a);
    if (!a.complete() || !keyboard.Valid()) {
        why = "the saved infrared keyboard doesn't fit";
        return false;
    }
    return true;
}

bool SocPalmZ22::Load(size_t size, void* data) {
    if (!size) {
        machine->powerOnReset();
        irKeyboard = IrKeyboard{};
    } else {
        std::string why;
        auto keyboard = std::make_unique<IrKeyboard>();
        if (!data || !LoadKeyboard(static_cast<const uint8_t*>(data), size, *keyboard, why) ||
            !machine->loadState(static_cast<const uint8_t*>(data), size, why)) {
            std::cerr << "Palm Z22: saved state refused: " << why << '\n';
            return false;
        }
        irKeyboard = *keyboard;
        // The keyboard's bytes go out through the port's service, made on first use.
        if (!irKeyboard.Idle()) InfraredHostPort();
    }
    EndGuestCall();
    paceSites = {};
    redraw = true;
    halted = false;
    if (!RestoringCheckpoint()) {
        ApplyBattery();
        ReleaseInput();
        ReplacePeripheralHosts();
    }
    return true;
}

std::function<void()> SocPalmZ22::CapturePeripheralInput() {
    return [this, keys = keys, pen = pen, jams = jams, remainder = cycleRemainder] {
        this->keys = keys;
        this->pen = pen;
        this->jams = jams;
        cycleRemainder = remainder;
    };
}

bool SocPalmZ22::PrepareM68kSupport() {
    if (halted || machine->asleep()) return false;
    // P051's small and large ROM images are loaded into SDRAM. Match the mapped PACE code within
    // the large image, as the NAND layout and contents change when Palm OS writes to the store.
    constexpr uint32_t paceWindow = 0x20200000;
    if (paceSites.entry) {
        uint32_t callout;
        if (cpuInspectRead(cpu, paceSites.syscallSite, &callout, sizeof(callout)) &&
            callout == (0xeb000000u | (((paceSites.calloutSyscall - paceSites.syscallSite - 8) >> 2) & 0xffffffu)))
            return true;
    }
    std::vector<uint8_t> code(0x20000);
    paceSites = {};
    return cpuInspectRead(cpu, paceWindow, code.data(), uint32_t(code.size())) &&
           paceDiscoverZodiac(&paceSites, paceWindow, code.data(), code.size());
}

bool SocPalmZ22::GuestRegisters(uint32_t (&registers)[16], uint32_t* cpsr) const {
    if (halted || machine->asleep()) return false;
    std::memcpy(registers, cpuGetRegisters(cpu), sizeof(registers));
    if (cpuIsThumb(cpu)) registers[15] |= 1;
    if (cpsr) *cpsr = cpuGetRegExternal(cpu, ARM_REG_NUM_CPSR);
    return true;
}

bool SocPalmZ22::SetGuestRegister(unsigned reg, uint32_t value) {
    if (halted || !guestCall || cpuIsThumb(cpu) || reg > ARM_REG_NUM_CPSR) return false;
    // The call sites and the return stop are ARM. Restore flags and interrupt masks in the same mode.
    if (reg == ARM_REG_NUM_CPSR) {
        const uint32_t current = cpuGetRegExternal(cpu, ARM_REG_NUM_CPSR);
        if ((value & 0x3f) != (current & 0x3f)) return false;
    } else if (reg == 15 && (value & 3)) {
        return false;
    }
    cpuSetReg(cpu, reg, value);
    return true;
}

bool SocPalmZ22::AccessGuest(uint32_t address, void* data, uint32_t size, bool write) {
    if (!size) return true;
    if (halted || !data || !guestCall ||
        !(write ? cpuInspectWritableRamRange(cpu, address, size, true) : cpuInspectRamRange(cpu, address, size)))
        return false;
    auto* bytes = static_cast<uint8_t*>(data);
    for (uint32_t i = 0; i < size;) {
        const uint32_t at = address + i;
        const uint_fast8_t width = !(at & 3) && size - i >= 4 ? 4 : !(at & 1) && size - i >= 2 ? 2 : 1;
        if (!cpuMemOpExternal(cpu, bytes + i, at, width, write)) return false;
        i += width;
    }
    return true;
}

bool SocPalmZ22::ReadGuest(uint32_t address, void* data, uint32_t size) {
    return AccessGuest(address, data, size, false);
}

bool SocPalmZ22::WriteGuest(uint32_t address, const void* data, uint32_t size) {
    return AccessGuest(address, const_cast<void*>(data), size, true);
}

void SocPalmZ22::EndGuestCall() {
    machine->setPcStops(nullptr, 0);
    guestCall = false;
}

bool SocPalmZ22::RunToStop(uint64_t start, uint64_t maxNs) {
    const auto resets = machine->watchdogResets();
    do {
        const uint64_t before = GetTime();
        const auto slice = std::min<uint64_t>(1000000, maxNs - (before - start));
        PumpInput();
        SchedulePeripheralHosts(before);
        const auto stop = machine->run(std::max<uint64_t>(1, uint64_t(__uint128_t(slice) * FollowHz() / nsPerSecond)));
        if (machine->watchdogResets() != resets || machine->asleep()) return false;
        if (stop == S3c2442Stop::pcStop) return true;
        if (stop != S3c2442Stop::budget) {
            halted = true;
            return false;
        }
        if (GetTime() == before) return false;
    } while (GetTime() - start < maxNs);
    return false;
}

bool SocPalmZ22::WakeIdle() { return !guestCall && NativeBoundary::WakeIdle(*this); }

bool SocPalmZ22::RunToNativePc(uint32_t first, uint32_t second, uint64_t maxCycles, uint64_t cyclesPerSecond) {
    if (guestCall || halted || machine->asleep() || !cyclesPerSecond) return false;
    const uint32_t stops[] = {first, second};
    if (!machine->setPcStops(stops, second ? 2 : 1)) return false;
    const uint64_t maxNs = std::max<uint64_t>(1, uint64_t(__uint128_t(maxCycles) * nsPerSecond / cyclesPerSecond));
    const bool found = RunToStop(GetTime(), maxNs);
    machine->setPcStops(nullptr, 0);
    return found;
}

bool SocPalmZ22::RunToPaceSyscall(uint16_t trap, uint64_t maxCycles, uint64_t cyclesPerSecond) {
    if (!paceSites.syscallSite || !cyclesPerSecond || halted) return false;
    const uint64_t start = GetTime();
    const uint64_t maxNs = std::max<uint64_t>(1, uint64_t(__uint128_t(maxCycles) * nsPerSecond / cyclesPerSecond));
    if (!machine->setPcStops(&paceSites.syscallSite, 1)) return false;
    do {
        if (!RunToStop(start, maxNs)) break;
        uint32_t regs[16];
        if (GuestRegisters(regs) && regs[15] == paceSites.syscallSite && (regs[1] & 0xffff) == trap &&
            !(regs[0] & 3) && cpuInspectWritableRamRange(cpu, regs[0], 0x4c, true)) {
            guestCall = true;
            return true;
        }
        machine->leavePcStop();
    } while (GetTime() - start < maxNs);
    EndGuestCall();
    return false;
}

bool SocPalmZ22::ExecuteInjected(uint64_t maxCycles, uint64_t cyclesPerSecond) {
    if (!guestCall || !cyclesPerSecond || halted) return false;
    const uint64_t start = GetTime();
    const uint64_t maxNs = std::max<uint64_t>(1, uint64_t(__uint128_t(maxCycles) * nsPerSecond / cyclesPerSecond));
    const uint32_t stops[] = {injectedReturn, paceSites.trap0Site};
    bool returned = false;
    if (!machine->setPcStops(stops, trap0Hook ? 2 : 1)) return false;
    while (GetTime() - start < maxNs && RunToStop(start, maxNs)) {
        if (machine->pc() == injectedReturn) {
            returned = true;
            break;
        }
        if (trap0Hook()) {
            // A host callback can run a nested call and leave its own stops.
            if (!machine->setPcStops(stops, trap0Hook ? 2 : 1)) break;
        } else {
            machine->leavePcStop();
        }
    }
    machine->setPcStops(&paceSites.syscallSite, 1);
    return returned;
}

bool SocPalmZ22::SetPcmCapture(const std::string& path) {
    if (toneCapture) std::fclose(toneCapture);
    toneCapture = path.empty() ? nullptr : std::fopen(path.c_str(), "wb");
    capturedFrames = capturedNonSilent = 0;
    capturedPeak = 0;
    UpdateToneOutput();
    return path.empty() || toneCapture;
}

std::string SocPalmZ22::PcmCaptureSummary() const {
    return std::to_string(capturedFrames) + " frames, " + std::to_string(capturedNonSilent) +
           " not silent, peak " + std::to_string(capturedPeak);
}

void SocPalmZ22::SetAudioOutputFenced(bool fenced) {
    audioFenced = fenced;
    UpdateToneOutput();
}

void SocPalmZ22::UpdateToneOutput() {
    if (audioFenced || (!toneCapture && !(audioQueue && pcmEnabled && !pcmSuspended))) {
        machine->pwmToneSink = {};
        return;
    }
    machine->pwmToneSink = [this](int16_t sample) {
        const uint32_t frame = uint16_t(sample) | (uint32_t(uint16_t(sample)) << 16);
        if (audioQueue && pcmEnabled && !pcmSuspended) audioQueuePush(audioQueue, frame);
        if (toneCapture) {
            std::fwrite(&frame, sizeof frame, 1, toneCapture);
            ++capturedFrames;
            if (sample) ++capturedNonSilent;
            capturedPeak = std::max(capturedPeak, unsigned(std::abs(int(sample))));
        }
    };
}

bool SocPalmZ22::SetBattery(const BatteryPower& value) {
    battery = value;
    ApplyBattery();
    return true;
}

void SocPalmZ22::ApplyBattery() {
    // HALBattery2410 returns the low ten bits of AIN0 minus 0x2ee, clamped to a byte.
    machine->adc.channel[0] = 0x2ee + battery.Percent() * 0xff / 100;
    SetUsbCable(UsbCableAttached());
}

void SocPalmZ22::SetUsbCable(bool attached) {
    // The stock DAL reads GPG0 low for the charger and high for USB data. The data cable uses the same jack.
    machine->setPin(S3cGpio::g, 0, attached || !battery.ExternalPower());
    machine->setUsbVbus(attached, battery.ExternalPower());
}

void SocPalmZ22::SetUsbHostHooks(const UsbHostHooks* hooks) {
    usbHostHooks = hooks ? *hooks : UsbHostHooks{};
    SchedulePeripheralHosts(GetTime());
}

HostInfraredPort* SocPalmZ22::InfraredHostPort() {
    if (!infraredPort) infraredPort = std::make_unique<InfraredPort>(*this);
    return infraredPort.get();
}

void SocPalmZ22::AttachKeyboard(bool value) {
    InfraredHostPort();
    if (value && infraredPort->hooks.read) return;
    irKeyboard.Attach(value);
    KickKeyboard();
}

void SocPalmZ22::KickKeyboard() {
    if (!infraredPort || infraredPort->hooks.read || !irKeyboard.Pending()) return;
    auto& next = machine->hostUartNextNs[1];
    next = std::min(next, GetTime());
    SchedulePeripheralHosts(GetTime());
}

bool SocPalmZ22::KeyboardKey(uint8_t code, bool down) {
    // A press only reaches a listening receiver; a release always goes, so no key stays held.
    if (down && !(infraredPort && infraredPort->ReceiveEnabled())) return false;
    if (!irKeyboard.Key(code, down)) return false;
    KickKeyboard();
    return true;
}

void SocPalmZ22::ReplacePeripheralHosts() {
    if (infraredPort && infraredPort->hooks.replaced)
        infraredPort->hooks.replaced(infraredPort->hooks.context);
    if (usbHostHooks.replaced) usbHostHooks.replaced(usbHostHooks.context);
}

void SocPalmZ22::SchedulePeripheralHosts(uint64_t earliest) {
    uint64_t at = UINT64_MAX;
    if (infraredPort && (infraredPort->hooks.read || irKeyboard.Pending()) && !infraredPort->HostIoPaused())
        at = machine->hostUartNextNs[1];
    if (usbHostHooks.tick && !UsbHostIoPaused()) {
        const uint64_t wake = usbHostHooks.wake ? usbHostHooks.wake(usbHostHooks.context) : GetTime();
        at = std::min(at, wake);
    }
    machine->hostNextNs = std::max(at, earliest);
}

void SocPalmZ22::ServicePeripheralHosts() {
    const uint64_t now = GetTime();
    if (infraredPort && !infraredPort->HostIoPaused()) {
        auto& ir = *infraredPort;
        ir.CheckMode();
        const auto hooks = ir.hooks;
        auto& next = machine->hostUartNextNs[1];
        if (hooks.read && next <= now) {
            next = (now / 1000000 + 1) * 1000000;
            if (ir.Sleeping()) {
                // The transceiver loses traffic received while the board is asleep.
                for (unsigned i = 0; i < 4096 && (!hooks.pending || hooks.pending(hooks.context)); ++i)
                    if (hooks.read(hooks.context) & ~0xffu) break;
            } else if (ir.ReceiveEnabled() && machine->uarts[1].rxRoom() &&
                       (!hooks.pending || hooks.pending(hooks.context))) {
                const uint64_t baud = machine->uartBaud(1);
                if (baud) {
                    const uint_fast16_t byte = hooks.read(hooks.context);
                    if (!(byte & ~0xffu)) {
                        machine->uartReceive(1, uint8_t(byte));
                        next = now + 10000000000ull / baud;
                    }
                }
            }
        } else if (!hooks.read && irKeyboard.Pending() && next <= now) {
            // Keyboard packets at its own 9600 baud pace, held while the receiver is off or full.
            next = now + 1145834;
            if (ir.ReceiveEnabled() && machine->uarts[1].rxRoom()) {
                const uint_fast16_t byte = irKeyboard.Read(now);
                if (!(byte & ~0xffu)) machine->uartReceive(1, uint8_t(byte));
            }
            if (!irKeyboard.Pending()) next = UINT64_MAX;
        }
    }
    if (usbHostHooks.tick && !UsbHostIoPaused() &&
        (!usbHostHooks.wake || usbHostHooks.wake(usbHostHooks.context) <= now))
        usbHostHooks.tick(usbHostHooks.context, now);
    SchedulePeripheralHosts(now + 1);
}

void SocPalmZ22::SetClockMultiplier(uint32_t num, uint32_t den) {
    SoC::SetClockMultiplier(num, den);
    machine->setClockMultiplier(ClockMultiplierNum(), ClockMultiplierDen());
}

void SocPalmZ22::JamKey(KeyId key, uint32_t durationMsec) {
    const int bit = keyBit(key);
    if (bit < 0) return;
    keys.jam(*machine, S3cGpio::f, bit, true);
    jams.push_back({uint8_t(bit), GetTime() + uint64_t(durationMsec) * 1000000});
}

void SocPalmZ22::PumpInput() {
    const uint64_t now = GetTime();
    for (auto jam = jams.begin(); jam != jams.end();) {
        if (jam->until > now) {
            ++jam;
            continue;
        }
        keys.jam(*machine, S3cGpio::f, jam->bit, false);
        jam = jams.erase(jam);
    }
    while (keyEventQueue->GetSize()) {
        const auto event = keyEventQueue->Pop();
        const int bit = keyBit(event.key);
        if (bit >= 0) keys.push(S3cGpio::f, bit, event.keyDown, guestInputTime ? now : event.hostMsec * 1000000);
    }
    while (penEventQueue->GetSize()) {
        const auto event = penEventQueue->Pop();
        const int x = std::clamp(event.x, 0, int(displayConfiguration.width) - 1);
        const int y = std::clamp(event.y, 0, int(displayConfiguration.height + displayConfiguration.graffitiHeight) - 1);
        // Pen ADC mapping for the Z22 panel, including the Graffiti area below the LCD.
        pen.push(event.penDown, 200 + 38 * x / 10, 880 - 34 * y / 10, guestInputTime ? now : event.hostMsec * 1000000);
    }
    keys.pump(*machine);
    pen.pump(*machine);
}

uint64_t SocPalmZ22::Run(uint64_t maxCycles, uint64_t cyclesPerSecond) {
    if (guestCall) EndGuestCall();
    if (halted || !cyclesPerSecond || !maxCycles) return maxCycles;
    constexpr uint64_t sliceNs = 1000000;
    const uint64_t before = GetTime();
    const uint64_t wanted = std::max<uint64_t>(1, uint64_t(__uint128_t(maxCycles) * nsPerSecond / cyclesPerSecond));
    const auto started = std::chrono::steady_clock::now();
    do {
        PumpInput();
        SchedulePeripheralHosts(GetTime());
        const auto slice = std::min(sliceNs, wanted - std::min(wanted, GetTime() - before));
        const auto stop = machine->run(std::max<uint64_t>(1, uint64_t(__uint128_t(slice) * FollowHz() / nsPerSecond)));
        if (stop != S3c2442Stop::budget) {
            halted = true;
            return maxCycles;
        }
        if (!guestInputTime && std::chrono::steady_clock::now() - started >= std::chrono::milliseconds(12)) break;
    } while (GetTime() - before < wanted && !HostInputPending());
    runInstructions = machine->retired();
    const __uint128_t credit = __uint128_t(GetTime() - before) * cyclesPerSecond + cycleRemainder;
    cycleRemainder = uint64_t(credit % nsPerSecond);
    return uint64_t(std::min<__uint128_t>(credit / nsPerSecond, UINT64_MAX));
}

uint32_t* SocPalmZ22::GetPendingFrame(uint32_t& first, uint32_t& last) {
    S3cLcd::Layout layout;
    std::string why;
    const bool on = LcdEnabled() && machine->lcd.layout(layout, why);
    const int backlight = on ? machine->backlightLevel() : -1;
    const int contrast = on ? machine->contrastLevel() : -1;
    const uint64_t now = GetTime();
    const bool paused = now == frameCalledAt && now != scannedAt;
    frameCalledAt = now;
    if (!redraw && !paused && on == scannedOn && backlight == scannedBacklight && contrast == scannedContrast &&
        now >= scannedAt && now - scannedAt < nsPerSecond / 120)
        return lcdView.take(first, last);

    scannedAt = now;
    scannedOn = on;
    scannedBacklight = backlight;
    scannedContrast = contrast;
    // The high setting is 161/256 duty. Preserve the panel's full colour there.
    constexpr int high = 161 * 1000 / 256;
    const unsigned light = backlight < 0 ? 255 : unsigned(std::min(backlight, high) * 255 / high);
    // The stock slider changes TCMPB2 with TCNTB2 set to 280. Keep its centre at the panel's
    // original colours and limit how much the darkest and lightest settings change the image.
    constexpr int contrastLow = 26 * 1000 / 281, contrastCentre = 90 * 1000 / 281,
                  contrastHigh = 150 * 1000 / 281;
    const int level = std::clamp(contrast < 0 ? contrastCentre : contrast, contrastLow, contrastHigh);
    const int range = level < contrastCentre ? contrastCentre - contrastLow : contrastHigh - contrastCentre;
    const int gain = 256 + (level - contrastCentre) * 64 / range;
    lcdView.scan(displayConfiguration.width, displayConfiguration.height, on ? &layout : nullptr,
                 [&](uint32_t pa, size_t n) { return machine->sdramSpan(pa, n); }, light, gain);
    if (redraw) {
        redraw = false;
        ClearFramebufferDirty();
        lcdView.all();
    }
    return lcdView.take(first, last);
}
