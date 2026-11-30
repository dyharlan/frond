#ifndef FROND_SOC_PALM_Z22_H
#define FROND_SOC_PALM_Z22_H

#include <cstdio>

#include "IrKeyboard.h"
#include "SoC.h"
#include "UsbHostHooks.h"
#include "pace_patch.h"
#include "syscall_dispatch.h"
#include "s3c2442_pen.h"
#include "s3c_nand_store.h"

class SocPalmZ22 final : public SoC, public RomPace {
   public:
    // The caller owns the raw flash until Create succeeds. A session can attach a file-backed NAND
    // after Create; the machine starts from it in Load.
    static SocPalmZ22* Create(uint8_t* flash, size_t size, std::string& error);
    ~SocPalmZ22();

    bool SetFastEngine(bool fast) { return machine->setFastEngine(fast); }
    void UseGuestInputTime(bool use) { guestInputTime = use; }
    bool Halted() const { return halted; }
    std::string StopText() const { return machine->stopText(); }
    uint32_t Pc() const { return machine->pc(); }
    // Fast: instructions run in Dynarmic blocks, and the delay loops skipped.
    uint64_t JitRetired() const { return machine->jitRetired(); }
    uint64_t DelaySkips() const { return machine->delaySkips(); }

    DeviceType5 GetDeviceType() override { return deviceTypePalmZ22; }
    DisplayMode GetDisplayMode() override { return DisplayMode::mode_160x160; }
    uint64_t GetTime() override { return machine->nanoseconds(); }
    uint64_t CoreHz() const override { return machine->clock.cpuClock(); }
    void SetClockMultiplier(uint32_t num, uint32_t den) override;
    uint64_t Run(uint64_t maxCycles, uint64_t cyclesPerSecond) override;
    void Reset() override;
    void HardReset() override;
    bool Save() override;
    bool Load(size_t size, void* data) override;
    Buffer GetRomData() override { return {}; }
    Buffer GetSavestate() override { return {saved.size(), saved.data()}; }
    bool PrepareM68kSupport() override;
    bool RunToNativePc(uint32_t first, uint32_t second, uint64_t maxCycles, uint64_t cyclesPerSecond) override;
    bool RunToPaceSyscall(uint16_t trap, uint64_t maxCycles, uint64_t cyclesPerSecond) override;
    bool ExecuteInjected(uint64_t maxCycles, uint64_t cyclesPerSecond) override;
    const ZodiacPaceSites& PaceSites() const override { return paceSites; }
    bool GuestCallPending() const override { return guestCall; }
    bool GuestRegisters(uint32_t (&registers)[16], uint32_t* cpsr = nullptr) const override;
    bool SetGuestRegister(unsigned reg, uint32_t value) override;
    bool ReadGuest(uint32_t address, void* data, uint32_t size) override;
    bool WriteGuest(uint32_t address, const void* data, uint32_t size) override;
    void SetTrap0Hook(std::function<bool()> hook) override { trap0Hook = std::move(hook); }
    bool SkipTrap0Callout() override { return SetGuestRegister(15, paceSites.trap0Site + 4); }
    bool WakeIdle() override;
    void DumpMMU() override {}
    void SuspendTimerInterrupts(bool) override {}
    void JamKey(KeyId key, uint32_t durationMsec) override;
    bool SetPcmCapture(const std::string& path) override;
    std::string PcmCaptureSummary() const override;
    void SetAudioOutputFenced(bool fenced) override;
    bool BatterySupported() const override { return true; }
    bool SetBattery(const BatteryPower& value) override;
    HostInfraredPort* InfraredHostPort() override;
    // The Palm Universal Wireless Keyboard on the IR port, refused while a host IR link has it.
    bool KeyboardAttached() const override { return irKeyboard.Attached(); }
    void AttachKeyboard(bool value) override;
    bool KeyboardKey(uint8_t code, bool down) override;
    // Lets go of every held key, so focus loss or a session start doesn't leave one down.
    void ReleaseKeyboard() override {
        irKeyboard.ReleaseAll();
        KickKeyboard();
    }
    UsbDevicePort GetUsbPort() { return machine->usbPort(); }
    void SetUsbCable(bool attached);
    bool UsbCableAttached() const { return machine->usbVbus(); }
    bool UsbHostIoPaused() const { return halted || serialCheckpoints || PowerSleeping(); }
    void SetUsbHostHooks(const UsbHostHooks* hooks);
    bool PowerSleeping() const override { return machine->asleep(); }
    uint64_t PowerWakes() const override { return machine->wakeCount(); }
    bool LcdEnabled() override { return !machine->asleep() && machine->lcd.enabled(); }
    uint32_t* GetPendingFrame(uint32_t& first, uint32_t& last) override;
    void ResetPendingFrame() override { lcdView.reset(); }

   protected:
    void OnSetFramebufferDirty() override { redraw = true; }
    std::function<void()> CapturePeripheralInput() override;
    void BeginSerialCheckpoint() override { ++serialCheckpoints; }
    void EndSerialCheckpoint() override { --serialCheckpoints; }
    bool OnSleep() override { return false; }
    void OnWakeup() override {}
    void OnSetAudioQueue(AudioQueue*) override { UpdateToneOutput(); }
    void OnSetPcmOutputEnabled() override { UpdateToneOutput(); }
    void OnSetPcmSuspended() override { UpdateToneOutput(); }
    void OnSdInsert() override {}
    void OnSdRemount() override {}
    void OnSdEject() override {}

   private:
    struct InfraredPort;
    void PumpInput();
    void ApplyBattery();
    void UpdateToneOutput();
    void ReplacePeripheralHosts();
    void KickKeyboard();
    void SaveKeyboard(StateContainerWriter& file);
    static bool LoadKeyboard(const uint8_t* data, size_t size, IrKeyboard& keyboard, std::string& why);
    void ServicePeripheralHosts();
    void SchedulePeripheralHosts(uint64_t earliest);
    void ReleaseInput();
    void ResetMachine(bool holdPower);
    void EndGuestCall();
    bool RunToStop(uint64_t start, uint64_t maxNs);
    bool AccessGuest(uint32_t address, void* data, uint32_t size, bool write);

    std::unique_ptr<S3c2442Machine> machine;
    std::unique_ptr<S3cNandFileStore> pages;
    MemoryBuffer nandPageBuffer{};
    S3cLcdView lcdView;
    std::unique_ptr<InfraredPort> infraredPort;
    IrKeyboard irKeyboard;
    UsbHostHooks usbHostHooks;
    std::FILE* toneCapture{};
    uint64_t capturedFrames{}, capturedNonSilent{};
    unsigned capturedPeak{};
    bool audioFenced{};
    unsigned serialCheckpoints{};
    S3cKeyPacer keys;
    S3cPenPacer pen;
    struct Jam {
        uint8_t bit;
        uint64_t until;
    };
    std::vector<Jam> jams;
    std::vector<uint8_t> saved;
    ZodiacPaceSites paceSites{};
    std::function<bool()> trap0Hook;
    bool guestCall{};
    uint64_t scannedAt{}, frameCalledAt{}, cycleRemainder{};
    int scannedBacklight{-1}, scannedContrast{-1};
    bool redraw{true}, scannedOn{}, guestInputTime{}, halted{};
};

#endif
