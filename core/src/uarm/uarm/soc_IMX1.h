#ifndef FROND_SOC_IMX1_H
#define FROND_SOC_IMX1_H

#include <atomic>
#include <functional>
#include <array>
#include <memory>
#include <string>
#include <vector>

#include "BluetoothBackend.h"
#include "SoC.h"
#include "syscall_dispatch.h"
#include "UsbDevicePort.h"
#include "UsbHostHooks.h"
#include "guest_orientation.h"
#include "imx1_boot_probe.h"
#include "imx1_i2c_read_window.h"
#include "pace_patch.h"
#include "zodiac_audio.h"
#include "zodiac_input.h"
#include "zodiac_music.h"
#include "zodiac_panel.h"

// The Tapwave Zodiac in the normal runtime. It runs the guarded i.MX1 machine (imx1_boot_probe.h)
// and nothing else: no PACE or guest calls, and input reaches the ROM as pen samples, pin levels and
// stick values. One per process, as the machine is.

// The machine's options. Every button is released from reset: the pins read high, A7 to A10 and
// D7 to D10 and D12 to D14. The other levels are the bring-up's. A saved state only loads into a
// machine made with these, or with imx1StateAllowBootInputs when only the button levels differ.
Imx1ProbeOptions zodiacMachineOptions(Imx1I2cBus* eeprom, DeviceType5 device = deviceTypeZodiac2);

// How long a hard reset holds power, in ms of guest time. ROM facts: right after reset the boot ROM (20003948)
// makes A7, A10 and D12 inputs, waits, then reads Home (A7), power (A10) and Function (D12) in that order, low
// for pressed; power alone picks boot mode 1. The DAL reads them again at 20085b34 a little later, and once
// power is let go shows "Erase all data?", Function for yes and Home for no. 500 ms was enough on the 1.1 ROM.
inline constexpr uint32_t zodiacHardResetHoldMs = 2000;

// The ROM's address in the guest (file offset 0 there).
inline constexpr uint32_t zodiacRomBase = 0x20000000;

// Where an injected call returns to: never code, as the run stops before fetching it.
inline constexpr uint32_t zodiacInjectedReturn = RomPace::injectedReturn;

// Facts of the 1.1 ROM: the stick filter (Thumb, 20095de6, called only from the stick sample at 2009617a every
// 30 ms) takes the raw axes through r0 and r1 as pointers and writes the filtered ones back. Its state, at r4 from
// 20095dfa on, is x[3] (+0), y[3] (+12), the last raw x and y (+24, +28), the first sample to weigh (+32) and the
// slot the next raw goes in (+36). At 20095e2a r0 and r1 hold the raw axes and r2 and r3 how far each moved from
// the last raw (0 on the first sample); a move over 200 on either drops the sample. The rest weighs the three
// slots 27, 46 and 27 (table 200d3ad4) and divides by 100, so three slots of the same raw give that raw.
inline constexpr uint32_t zodiacStickFilter = 0x20095de6, zodiacStickFilterHook = 0x20095e2a, zodiacStickWeights = 0x200d3ad4;
inline constexpr uint16_t zodiacStickFilterCode[] = {
    0xb5f3, 0xb081, 0x4649, 0x6809, 0x6809, 0x4894, 0x1840, 0x6900, 0x30ff, 0x3001, 0x6804, 0x9901, 0x6808, 0x9902,
    0x6809, 0x69a2, 0x2a00, 0xdd0d, 0x69e3, 0x2b00, 0xdd0a, 0x4282, 0xdd01, 0x1a12, 0xe000, 0x1a82, 0x428b, 0xdd01,
    0x1a5b, 0xe003, 0x1acb, 0xe001, 0x2200, 0x2300, 0x61a0, 0x61e1, 0x2ac8, 0xdc01, 0x2bc8, 0xdd03, 0x4888, 0xbcfe,
    0xbc08, 0x4718, 0x6a62, 0x2500, 0x0092, 0x50a0, 0x6a60, 0x0080, 0x1900, 0x60c1, 0x6a20, 0x2100, 0x2200, 0x2803,
    0xdb00, 0x2000, 0x4e80, 0x0093, 0x447e, 0x58f6, 0x0083, 0x58e7, 0x46b4, 0x437e, 0x191b, 0x68db, 0x1871, 0x4666,
    0x435e, 0x1975, 0x3001, 0x3201, 0x2a03, 0xdbea, 0x2064, 0xf031, 0xfcaa, 0x1c06, 0x1c29, 0x2064, 0xf031, 0xfca5,
    0x9901, 0x600e, 0x9902, 0x6008, 0x6a20, 0x2100, 0x2802, 0xd101, 0x6221, 0xe001, 0x3001, 0x6220, 0x6a60, 0x2802,
    0xd101, 0x6261, 0xe001, 0x3001, 0x6260, 0x2000, 0xe7bf};
inline constexpr uint32_t zodiacStickWeightsData[] = {27, 46, 27};

// Facts of the 1.1 ROM for the Bluetooth shim (zodiac_bluetooth.cpp): BtlsLib's start, stop, write and read
// (ARM), the DAL's doze (Thumb) and the IRQ handler's call of the DAL's interrupt dispatch (ARM, SVC mode), where
// received bytes are handed to the serial driver, and the receive callback's wait for its port (Thumb).
inline constexpr uint32_t zodiacBluetoothHooks[] = {0x200f778c, 0x200f77c8, 0x200f77ec, 0x200f7854, 0x20094534,
                                                    0x200c9ae8, 0x200f6756};

class SocIMX1 : public SoC, public RomPace {
   public:
    // nullptr with the reason in error when the ROM can't run.
    static SocIMX1* Create(const uint8_t* rom, size_t size, std::string& error, DeviceType5 device = deviceTypeZodiac2);

    void Reset() override;
    // A reset through RESET_IN with power held from it on for zodiacHardResetHoldMs of guest time.
    void HardReset() override { HardResetHolding(zodiacHardResetHoldMs); }
    void HardResetHolding(uint32_t holdMs);
    // Whether the hard reset's power hold is still to start, for tests.
    bool HardResetHoldPending() const { return input.jamPending(); }
    uint64_t Run(uint64_t maxCycles, uint64_t cyclesPerSecond) override;
    // Faster: FCLK times the multiplier in the machine's clock model; guest time still comes from its own clock.
    void SetClockMultiplier(uint32_t num, uint32_t den) override;
    // Guest calls through the ROM PACE (paceDiscoverZodiac), the ROM unchanged. RunToPaceSyscall runs until the
    // 68k code calls trap and leaves the machine on the syscall site's bl, with r0 the 68k state and r1 the trap.
    // The machine then stops there again after every injected call, until the next Run lets it go on. While a
    // call is pending the machine runs step by step; with none, Exact and Fast run as before.
    bool RunToPaceSyscall(uint16_t trap, uint64_t maxCycles, uint64_t cyclesPerSecond) override;
    // Runs the call set up in the registers (pc the entry, lr zodiacInjectedReturn) until it returns there.
    // With a TRAP #0 hook set it also stops on the ROM PACE's TRAP #0 frame and calls the hook there.
    bool ExecuteInjected(uint64_t maxCycles, uint64_t cyclesPerSecond) override;
    // Called with the machine on PaceSites().trap0Site (r0 the 68k state) during an injected call. True once it
    // has run the trap and moved pc past the bl (SkipTrap0Callout); false lets the ROM run it. nullptr for none.
    void SetTrap0Hook(std::function<bool()> hook) override { trap0Hook = std::move(hook); }
    bool SkipTrap0Callout() override { return SetGuestRegister(15, paceSites.trap0Site + 4); }
    // Wakes the UI task of an idle 68k app, as a nilEvent would: see WakeIdle in soc_IMX1.cpp.
    bool WakeIdle() override;
    // Native guest calls (zodiac_native.cpp). RunToGuestPc runs until the guest is about to run pc (either
    // state) and leaves it stopped there as a pending call, like RunToPaceSyscall; false with none pending.
    bool RunToGuestPc(uint32_t pc, uint64_t maxCycles, uint64_t cyclesPerSecond);
    // Runs the native call set up in the registers (pc the entry, lr zodiacInjectedReturn in either state) until
    // it returns there. It also stops on the callback addresses (ARM, at most 3) and calls callback with the
    // address, which must move pc on (ReturnFromCallback). The caller puts the registers back.
    bool ExecuteNative(uint64_t maxCycles, uint64_t cyclesPerSecond, const uint32_t* callbacks, unsigned count,
                       const std::function<void(uint32_t)>& callback);
    // Moves pc to target (bit 0 set for Thumb). A change of state goes through a bx r12 in the ROM, run with
    // interrupts masked, and r12 and the masks are put back after it.
    bool JumpGuest(uint32_t target);
    // From an ARM callback stop: returns to lr through a bx lr in the ROM, as the callback itself would.
    bool ReturnFromCallback();
    // The pending call's site, set by RunToGuestPc; the machine stops there again after an ExecuteNative.
    uint32_t NativeSite() const { return nativeSite; }
    bool RomHas(uint32_t address, const void* code, size_t size) const;
    const ZodiacPaceSites& PaceSites() const override { return paceSites; }
    bool GuestCallPending() const override { return guestCall; }
    bool GuestRegisters(uint32_t (&registers)[16], uint32_t* cpsr = nullptr) const override {
        return imx1MachineRegisters(machine, registers, cpsr);
    }
    bool SetGuestRegister(unsigned reg, uint32_t value) override { return imx1MachineSetRegister(machine, reg, value); }
    bool ReadGuest(uint32_t address, void* data, uint32_t size) override {
        return imx1MachineAccessMemory(machine, address, data, size, false);
    }
    bool WriteGuest(uint32_t address, const void* data, uint32_t size) override {
        return imx1MachineAccessMemory(machine, address, const_cast<void*>(data), size, true);
    }
    void AnalogStick(float x, float y) override;
    void SetStickHostTurns(int turns) override;
    bool Save() override;
    bool Load(size_t savestateSize, void* savestateData) override;
    // A state file from the bring-up driver (gzip or plain), made with its boot pin levels.
    bool LoadBringUpState(const uint8_t* data, size_t size);
    Buffer GetRomData() override { return {.size = rom.size(), .data = rom.data()}; }
    Buffer GetSavestate() override { return {.size = saved.size(), .data = saved.data()}; }
    void DumpMMU() override {}
    void JamKey(enum KeyId key, uint32_t durationMsec) override;
    // Guest calls go through the ROM PACE, found at create.
    bool PrepareM68kSupport() override { return paceSites.syscallSite && paceSites.trap0Site; }
    bool GuestServicesSupported() const override { return paceSites.syscallSite && paceSites.trap0Site; }
    bool HardResetSupported() const override { return true; }
    uint64_t GetTime() override;
    uint32_t* GetPendingFrame(uint32_t& firstDirtyLine, uint32_t& lastDirtyLine) override;
    void ResetPendingFrame() override { framePending = false; }
    bool FrameQuarterTurn() const override { return true; }
    unsigned GuestOrientation() override;
    Attention GuestAttention() override;
    DeviceType5 GetDeviceType() override { return device; }
    DisplayMode GetDisplayMode() override { return DisplayMode::mode_480x320; }
    void SuspendTimerInterrupts(bool) override {}
    bool LcdEnabled() override;
    // The battery level reaches the guest through the graphics chip's mode 1 ADC and the ASP's U input, set
    // again after every load and reset.
    // The i.MX1 RTC on by the time a session was closed.
    void ForwardClock(uint64_t seconds) override;
    bool BatterySupported() const override { return true; }
    bool SetBattery(const BatteryPower& value) override;
    // The battery inputs the machine has now, for tests: the ASP U word, the mode 1 sample and GPIO B14 (low
    // on the charger).
    uint16_t BatterySample() const { return imx1MachineAspUInput(machine); }
    uint32_t BatteryGaugeSample() const { return imx1MachineGraphicsMode1(machine); }
    bool ChargerInputLow() const { return !(imx1MachineGpioInput(machine, 1) & (1u << 14)); }
    bool ChargeDoneInputHigh() const { return imx1MachineGpioInput(machine, 0) & (1u << 14); }
    bool HeadphoneInputHigh() const { return imx1MachineGpioInput(machine, 1) & (1u << 16); }
    bool CradleInputLow() const { return !(imx1MachineGpioInput(machine, 3) & (1u << 22)); }
    // Headphones on GPIO B16, high while they are in (the DAL's 20097d40 then mutes the speaker path).
    bool HeadphonesSupported() const override { return true; }
    bool HeadphonesIn() const override { return headphones; }
    bool SetHeadphones(bool in) override;
    // The cradle's HotSync button on GPIO D22, low while held.
    bool CradleButtonSupported() const override { return true; }
    bool CradleButtonDown() const override { return cradleDown; }
    bool SetCradleButton(bool down) override;
    // The cradle: A11 (attach detect) and A1 high and the accessory ID line at the bottom of its ADC range.
    // It's in only while the user put it in: the USB cable plugs into the cradle, so without the cradle the
    // Zodiac sees neither the attach pins nor the bus.
    bool CradleSupported() const override { return true; }
    bool CradleAttached() const override { return cradle; }
    bool CradleSetting() const override { return cradle; }
    bool SetCradle(bool attached) override;
    // The USB bridge's cable, plugged into the cradle. It reaches the Zodiac only with the cradle in.
    bool UsbCableAttached() const { return usbCable; }
    bool SetUsbCable(bool attached);
    // The accessory inputs the machine has now, for tests: A11 and A1 high and the aux ADC sample.
    bool AccessoryPinsHigh() const { return (imx1MachineGpioInput(machine, 0) & 0x802) == 0x802; }
    uint32_t AccessorySample() const { return imx1MachineGraphicsAux(machine); }
    // Holds D22 for 500 ms of guest time. The awake ROM only takes it with the cradle attached.
    bool PressHotSync() override;
    // Asleep is the i.MX1 in stop mode; a wake is leaving it, as Run sees it.
    bool PowerSleeping() const override { return imx1MachineSystemStopped(machine); }
    uint64_t PowerWakes() const override { return wakes; }
    // UART1 is the connector's serial port, UART2 the infrared port (ROM uMX1 driver, IREN on unit 1
    // only). With no peer both see RTS inactive.
    HostUartPort* SerialHostPort() override;
    HostInfraredPort* InfraredHostPort() override;
    // A guest read (database list, export) runs between these and is rolled back after: the UARTs neither
    // take the host's characters nor send theirs meanwhile, and the restore keeps the host peers.
    void BeginSerialCheckpoint() override { ++serialCheckpoints; }
    void EndSerialCheckpoint() override { if (serialCheckpoints) --serialCheckpoints; }
    // The W4200 USB function as a UsbDevicePort, for UsbHostBridge. The bus comes through the cradle, so the
    // bridge's cable counts only with the cradle in (SetUsbCable). Hooks tick between run slices on GetTime's clock; while
    // the host has work due, an idle guest's clock runs on to it instead of waiting.
    UsbDevicePort GetUsbPort();
    void SetUsbHostHooks(const UsbHostHooks* hooks) { usbHostHooks = hooks ? *hooks : UsbHostHooks{}; }
    // Also paused while a guest read runs in a checkpoint, as the guest work may be rolled back.
    bool UsbHostIoPaused() const { return halted || serialCheckpoints || PowerSleeping(); }
    ~SocIMX1();

    // The engine, Exact (the full step with the cache models) or Fast (the lean path in quiet spans). It
    // changes between Run calls only, so always at a slice boundary, and stays through Load and Reset.
    // False on a stopped machine.
    bool SetFastEngine(bool fast) {
        const bool set = imx1MachineSetFastEngine(machine, fast);
        if (directStick.wanted) ApplyCodeHooks();
        return set;
    }
    bool FastEngine() const { return imx1MachineFastEngine(machine); }
    // Instructions retired and idle clocks skipped so far, for speed readouts.
    Imx1MachineCheapStatus Status() const { return imx1MachineGetStatus(machine); }
    bool Halted() const { return halted; }
    // Instructions the Fast engine ran in Dynarmic blocks so far.
    uint64_t JitRetired() const { return imx1MachineJitRetired(machine); }
    uint64_t JitRuns() const { return imx1MachineJitRuns(machine); }
    uint64_t DelaySkips() const { return imx1MachineDelaySkips(machine); }
    uint64_t DelayHaltSkips() const { return imx1MachineDelayHaltSkips(machine); }
    // The pen routine's ASP FIFO wait: skips, rounds and CPU cycles passed (imx1MachineAspPollSkips).
    uint64_t AspPollSkips() const { return imx1MachineAspPollSkips(machine); }
    // Xploids' draw retry: skips and rounds passed (imx1MachineSurfaceWaitSkips).
    uint64_t SurfaceWaitSkips() const { return imx1MachineSurfaceWaitSkips(machine); }
    uint64_t SurfaceWaitRounds() const { return imx1MachineSurfaceWaitRounds(machine); }
    uint64_t AspPollRounds() const { return imx1MachineAspPollRounds(machine); }
    uint64_t AspPollCycles() const { return imx1MachineAspPollCycles(machine); }
    uint64_t YmfReadyReads() const { return imx1MachineYmfReadyReads(machine); }
    // Fast spans past graphics completions and the accesses refused for them (imx1MachineCrossSpans).
    uint64_t CrossSpans() const { return imx1MachineCrossSpans(machine); }
    uint64_t CrossRefusals() const { return imx1MachineCrossRefusals(machine); }
    // Ring submits taken with the board behind the chip (imx1MachineLagSubmits).
    uint64_t LagSubmits() const { return imx1MachineLagSubmits(machine); }
    // Span boundaries taken with the board behind the chip (imx1MachineLagBoundaries).
    uint64_t LagBoundaries() const { return imx1MachineLagBoundaries(machine); }
    // Ring submits that left the chip behind too (imx1MachineDeferredSubmits).
    uint64_t DeferredSubmits() const { return imx1MachineDeferredSubmits(machine); }
    // Charges of crossing spans that ran past the last queued batch's completion (imx1MachineCrossEnds).
    uint64_t CrossEnds() const { return imx1MachineCrossEnds(machine); }
    // The guest time of the last of them in ns, on GetTime's clock, for tests.
    uint64_t YmfLastReadyReadNs() const;
    // The RAM and graphics memory hashed, for comparing where two runs end.
    uint64_t MemoryHash() const { return imx1MachineMemoryHash(machine); }
    uint64_t PcmUnderrunWords() const { return imx1MachinePcmUnderrunWords(machine); }
    // The sound and graphics chips' registers as text (imx1MachineChipSummary).
    std::string ChipSummary() const { return imx1MachineChipSummary(machine); }
    // Run stops after about 12 ms of host time even short of the time asked for, so the app keeps
    // up. Off, a run always reaches its guest time and runs repeat however busy the host is (tools).
    void SetHostTimeLimit(bool on) { hostTimeLimit = on; }
    // Whether a redraw of the frame the machine already has is still owed.
    bool RedrawPending() const { return redraw; }
    // The sound path, for tests.
    ZodiacPcmSink& PcmSink() { return pcm; }
    // The last load found another card in the card store than the one saved in the slot, and left
    // it out. The session start puts it in as a new card.
    bool CardSwappedOnLoad() const { return cardSwapped; }
    // Whether slot 1 has the card attached, for tests.
    bool CardAttached() const { return imx1MachineMmcsdCard(machine) != nullptr; }
    // Slot 2, the W4200's SD slot, holds sdCardStore(1)'s card (Sd2Insert). Whether the machine has it
    // attached, for tests.
    bool SecondCardAttached() const { return imx1MachineGraphicsSdCard(machine) != nullptr; }
    bool HasSecondSdSlot() const override { return true; }
    void SetSdWriteProtect(bool on) override;
    void SetSd2WriteProtect(bool on) override;
    bool Sd2Insert() override;
    void Sd2Eject() override;
    bool Sd2Inserted() const override { return card2In; }
    // Whether the machine has the pen down just now.
    bool PenContact() const { return imx1MachinePenInputs(machine).contactDown; }
    // Why a halted machine stopped, in one line. Empty while it runs.
    std::string StopText() const;
    // Code hooks for tests: each hit is printed with r0 to r3, lr and sp, and run as is.
    void SetTraceHooks(const std::vector<uint32_t>& pcs);
    // Bluetooth: an H4 controller on a Unix socket (BluetoothBackend) in place of the radio, empty for none.
    // See zodiac_bluetooth.cpp.
    bool SetBluetooth(const std::string& path, std::string& error) override;
    std::string BluetoothState() override;
    // Guest ticks at the Bluetooth driver's last start call, for tests.
    uint64_t BluetoothLastStart() const { return bluetooth.lastStart; }
    // Music hooks (zodiac_music.h): code hooks at the ROM's Tapwave Midi Library catch the guest's SMF and MIDI
    // calls as events in guest time. Off by default; with them off no hook is set. False, with them off, when the
    // ROM's library isn't one Frond knows. log prints each event on stderr and drops it.
    bool SetMusicHooks(bool on, bool log = false);
    bool MusicHooksOn() const { return music.on; }
    // The guest's FM music left out of the sound played, while a SoundFont or MIDI output plays it instead. Only
    // the host's copy of the sound changes. Turned off again when the music hooks go off.
    void SetFmMuted(bool muted) {
        fmMuted = muted;
        if (machine) imx1MachineSetFmOutputMuted(machine, muted);
    }
    bool FmMuted() const { return fmMuted; }
    // The FM engine's samples so far and how many sounded, for the speed log.
    void FmSamples(uint64_t& samples, uint64_t& sounding) const {
        samples = sounding = 0;
        if (machine) imx1MachineYmfSamples(machine, &samples, &sounding);
    }
    // Direct stick, Fast only: a code hook in the ROM's stick filter (zodiacStickFilter above) fills its
    // history with each raw sample, so the filtered value is the stick as it is now and no jump is dropped. Exact
    // never gets the hook. False, with it off, when the ROM's filter isn't one Frond knows.
    bool SetDirectStick(bool on);
    bool DirectStickOn() const { return directStick.wanted && directStick.known && FastEngine(); }
    // Stick samples the hook has taken so far, for tests.
    uint64_t DirectStickSamples() const { return directStick.samples; }
    // The events caught, for the player and tests.
    zodiac_music::Hooks& MusicHooks() { return music.hooks; }
    const zodiac_music::Library& MusicLibrary() const { return music.library; }

   protected:
    void OnSetFramebufferDirty() override { redraw = true; }
    bool OnSleep() override { return false; }
    void OnWakeup() override {}
    void OnSetAudioQueue(struct AudioQueue* queue) override { pcm.queue = queue; }
    void OnSetPcmOutputEnabled() override { pcm.enabled = pcmEnabled; }
    void OnSetPcmSuspended() override { pcm.suspended = pcmSuspended; }
    void OnSdInsert() override;
    void OnSdRemount() override;
    void OnSdEject() override;

   protected:
    // A checkpoint restore puts back the host's held keys and pen, the cradle button and the sound stream as
    // they were, and holds the sound output until the checkpoint ends; a real load or reset starts them over.
    std::function<void()> CapturePeripheralInput() override;

   private:
    explicit SocIMX1(DeviceType5 type);
    const DeviceType5 device;
    void PumpInput();
    void StateChanged();
    // Runs until the pc stop or for ticks of guest time. True on the stop.
    bool RunToStop(uint64_t ticks);
    // Sets the machine's code hooks: the trace hooks, Bluetooth's, direct stick's and the music hooks.
    void ApplyCodeHooks();
    // A run ended on a code hook: Bluetooth takes it, or the instruction runs.
    void CodeHookHit();
    std::vector<uint32_t> traceHooks;
    // Host only, never saved: a reset or load drops the guest's opens and handles.
    struct Music {
        bool on{false}, log{false}, searched{false}, found{false};
        zodiac_music::Library library;
        zodiac_music::Hooks hooks;
    } music;
    // SetFmMuted's setting, host only.
    bool fmMuted{false};
    // SetDirectStick's setting, host only.
    struct DirectStick {
        bool wanted{false}, searched{false}, known{false};
        uint64_t samples{0};
    } directStick;
    void DirectStickHook(const uint32_t (&r)[16]);
    void MusicHook(uint32_t pc, const uint32_t (&r)[16]);
    // The Bluetooth shim (zodiac_bluetooth.cpp). Host only: the guest's side of it is in guest memory.
    // started: the guest's start went to the backend and no stop came since, so the hooks stay on while it runs
    // even with no controller set. A started radio whose backend closed is down: its starts are refused until the
    // guest's stop or its next burst of radio setup. lastStart: guest ticks at the last start call. lastDoze: guest
    // ticks at the last doze entry. portShutSince: guest ticks at the first delivery ended at the port wait with no
    // bytes taken since, 0 for none. A checkpoint restore puts these and driverR9 back with the guest. address: the
    // radio's BD_ADDR (least significant byte first), made once for this machine, so it stays the same over every
    // stop and start.
    struct Bluetooth {
        std::string path, lastError;
        BluetoothBackend backend;
        std::array<uint8_t, 6> address{};
        bool romKnown{false}, started{false}, delivering{false};
        // The data of the callback a delivery is running, whether it was ended at its wait for the port, its
        // passes there, the bytes it read since the last one and the bytes the delivery read.
        uint32_t deliveringData{0}, portWaitHits{0}, readSincePortWait{0}, readInDelivery{0};
        bool callbackEnded{false};
        uint64_t lastDoze{0}, lastStart{0}, portShutSince{0};
        // r9 at the driver's writes and reads, most recent first, which find BtlsLib's globals. The stack calls
        // the driver from more than one task, each with its own table.
        std::array<uint32_t, 4> driverR9{};
    } bluetooth;
    bool BluetoothHook(uint32_t pc, const uint32_t (&r)[16]);
    bool BluetoothHooksOn() const { return bluetooth.romKnown && (!bluetooth.path.empty() || bluetooth.started); }
    // pilb's globals for the registers' r9, 0 when they aren't mapped.
    uint32_t BluetoothGlobals(uint32_t r9);
    bool BluetoothRunning(uint32_t r9, uint32_t* globals = nullptr);
    void BluetoothReturn(uint32_t result);
    // False, with nothing run, when the r9's callback isn't the driver's.
    bool BluetoothDeliver(uint32_t globals, uint32_t r9);
    bool BluetoothPortOpen(uint32_t r9, uint32_t data);
    // Runs a callback the guest was sent to until it returns to zodiacInjectedReturn. False if it doesn't.
    bool BluetoothRunCallback();
    void BluetoothDown(const std::string& why);
    void BluetoothNoteR9(uint32_t r9);
    void PollBluetooth();
    void EndGuestCall();
    ZodiacPaceSites paceSites{};
    bool guestCall{false};
    uint32_t nativeSite{0};
    std::function<bool()> trap0Hook;
    // Puts the battery, headphone, cradle and cradle button settings on the machine's inputs.
    bool ApplyBattery();
    bool ApplyHeadphones();
    bool ApplyCradle();
    bool SetCradleInputs(bool& setting, bool attached);
    int traceStick[2]{0, 0};
    bool headphones{false}, cradleDown{false}, cradle{false}, usbCable{false};
    // Minimum D22 hold in guest ticks, with a release queued by button-up or HotSync.
    uint64_t hotSyncTicks{0};
    bool cradleReleasePending{false};
    UsbHostHooks usbHostHooks{};
    void TickUsbHost();
    bool UsbHostEventPending();
    bool wasStopped{false};
    uint64_t wakes{0};
    struct SerialPort;
    struct InfraredPort;
    std::unique_ptr<SerialPort> serialPort;
    std::unique_ptr<InfraredPort> infraredPort;
    unsigned serialCheckpoints{0};
    // Puts the UARTs' RTS inputs and host peers back on the machine after it was made, loaded or reset.
    // A checkpoint restore wires the same peers to the loaded UARTs, with the RTS levels the state has.
    void ApplyUartLines();
    bool LoadState(const uint8_t* data, size_t size, uint32_t flags);
    // Puts the card in slot 1 or takes it out to match cardIn, card detect pin included. A change the
    // machine refuses just now is tried again on the next Run.
    bool sdProtected{}, sd2Protected{};
    void SyncCard();
    // The same for slot 2, card2In and vsd2.
    void SyncSecondCard();

    std::vector<uint8_t> rom, saved, powerOn;
    // Slot 2's card on sdCardStore(1), made at its first insert.
    VSD* vsd2{nullptr};
    bool card2In{false}, card2Sync{false};
    std::unique_ptr<Imx1I2cReadWindow> eeprom;
    Imx1Machine* machine{nullptr};
    bool halted{false};
    bool hostTimeLimit{true};

    // The panel frame handed to the frontend, a copy, so the machine's frame is acknowledged at
    // once. The frontend turns it on the GPU.
    std::vector<uint32_t> view = std::vector<uint32_t>(size_t(zodiacPanelWidth) * zodiacPanelHeight);
    bool framePending{false}, redraw{true};
    GuestOrientationTracker orientationTracker;
    // The stick as the host pushed it, and the quarter turns the guest's screen has: the guest gets the
    // stick turned to match what the player sees.
    std::atomic<float> stickHostX{0}, stickHostY{0};
    std::atomic<int> stickTurns{0}, stickHostTurns{0};
    void PushStick();

    // Guest time in CLK32 ticks (32768 a second) that Run still owes the main loop, as cycles.
    uint64_t creditRemainder{0};

    ZodiacInput input;

    // The sound out, pushed to the host's queue while PCM output is on and not suspended.
    ZodiacPcmSink pcm;

    // The SD card in slot 1 over the shared card store. The ROM speaks SD 1.x only, so cards stay at 2 GB.
    struct VSD* vsd{nullptr};
    bool cardIn{false}, cardSync{false}, cardSwapped{false};
};

#endif
