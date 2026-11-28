#ifndef FROND_SOC_REVO_H
#define FROND_SOC_REVO_H

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "SoC.h"
#include "revo_sound.h"
#include "windermere_machine.h"

// The Psion Revo in the normal runtime: the Windermere machine (windermere_machine.h) with the Revo board
// (revo_board.h). EPOC, so no PACE or guest calls. The session's NOR is the ROM image; DRAM, with the C:
// drive in it, is in the saved state. One per process, as the CPU is.
//
// Input: host keys revoKey(column, row) are the keyboard, keyIdPower is Esc (the On key) and the four
// arrow ids are the arrow keys. The pen reaches the panel past the LCD for the icon bar (penLeft to
// penRight, penTop to penBottom in LCD pixels).
class SocRevo : public SoC {
   public:
    static constexpr int penLeft = -46, penTop = -18, penRight = 512, penBottom = 210;

    // device is the Revo, Revo Plus or 618c. rtcStart is the RTC's seconds at power on, from 2000-01-01 00:00
    // (EPOC's own cold start setting is dropped, WindermereOptions::keepClockOnColdStart). fast picks the Fast
    // engine (FastEngine says whether it is on). nullptr with the reason in error for a ROM image the device
    // doesn't take.
    static SocRevo* Create(const uint8_t* rom, size_t size, DeviceType5 device, uint32_t rtcStart, bool fast,
                           std::string& error);
    bool FastEngine() const { return machine->fastEngine(); }
    // The locale EPOC booted with, from the EEPROM: 0 UK, 2 US (a Revo Plus with US is the Diamond Mako).
    // EPOC reads it only as it boots, so SetLocale on a machine that has run or loaded a state keeps the new
    // one until the next Reset or HardReset, and Locale stays the running one until then.
    uint8_t Locale() const;
    void SetLocale(uint8_t locale);

    // The reset button: a warm boot with C: kept.
    void Reset() override;
    // A cold start: DRAM cleared, so C: is empty, with the RTC running on.
    void HardReset() override;
    bool HardResetSupported() const override { return true; }
    uint64_t Run(uint64_t maxCycles, uint64_t cyclesPerSecond) override;
    uint64_t CoreHz() const override;
    bool RunToPaceSyscall(uint16_t, uint64_t, uint64_t) override { return false; }
    bool ExecuteInjected(uint64_t, uint64_t) override { return false; }
    bool Save() override;
    bool Load(size_t savestateSize, void* savestateData) override;
    Buffer GetRomData() override { return {.size = rom.size(), .data = rom.data()}; }
    Buffer GetSavestate() override { return {.size = saved.size(), .data = saved.data()}; }
    void DumpMMU() override {}
    void JamKey(enum KeyId key, uint32_t durationMsec) override;
    bool PrepareM68kSupport() override { return false; }
    bool GuestServicesSupported() const override { return false; }
    uint64_t GetTime() override { return machine->nanoseconds(); }
    uint32_t* GetPendingFrame(uint32_t& firstDirtyLine, uint32_t& lastDirtyLine) override;
    void ResetPendingFrame() override;
    DeviceType5 GetDeviceType() override { return device; }
    DisplayMode GetDisplayMode() override { return DisplayMode::mode_480x160; }
    void SuspendTimerInterrupts(bool) override {}
    // Off in standby or with the panel off.
    bool LcdEnabled() override { return !machine->inStandby() && machine->soc.lcd.on(); }
    bool PowerSleeping() const override { return machine->inStandby(); }
    // UART1 in SIR mode behind the IR transceiver, for beaming and the IR phone.
    HostInfraredPort* InfraredHostPort() override { return machine->infraredPort(); }
    // UART2 on the dock's RS-232, for a PTY or TCP endpoint (plptools' ncpd) or Frond's own PLP link.
    HostUartPort* SerialHostPort() override { return machine->serialPort(); }
    // The battery setting on the ADC, mains, the charger and the gauge (revo_power.h).
    bool BatterySupported() const override { return true; }
    bool SetBattery(const BatteryPower& value) override;
    // The dock's red charge light while charging.
    Attention GuestAttention() override;
    void ForwardClock(uint64_t seconds) override;
    // The codec and buzzer to the audio queue (revo_sound.h); pcm-capture writes every frame made.
    bool SetPcmCapture(const std::string& path) override;
    std::string PcmCaptureSummary() const override;
    void SetAudioOutputFenced(bool fenced) override { audioFenced = fenced; }
    bool PenPanel(int& left, int& top, int& right, int& bottom) const override;

    // Run stops after about 12 ms of host time, or when host input is waiting, even short of the time asked
    // for, so the app keeps up. Off, it ends on guest time only.
    void SetHostTimeLimit(bool on) { hostTimeLimit = on; }
    bool Halted() const { return halted; }
    std::string StopText() const { return halted ? machine->stopText() : std::string(); }
    WindermereMachine& Machine() { return *machine; }

   protected:
    void OnSetFramebufferDirty() override { redraw = true; }
    bool OnSleep() override { return false; }
    void OnWakeup() override {}
    void OnSetAudioQueue(struct AudioQueue*) override {}
    void OnSetPcmOutputEnabled() override {}
    void OnSetPcmSuspended() override {}
    void OnSdInsert() override {}
    void OnSdRemount() override {}
    void OnSdEject() override {}

   private:
    SocRevo() = default;

   public:
    ~SocRevo();

   private:
    void PumpInput();
    // After a load or reset: host keys and pen up, the frame drawn again.
    void StateChanged();
    // The matrix spot of a host key, false for a key the Revo hasn't got.
    static bool KeySpot(KeyId key, unsigned& column, unsigned& row);

    std::vector<uint8_t> rom, saved;
    DeviceType5 device{deviceTypePsionRevo};
    std::unique_ptr<WindermereMachine> machine;
    bool halted{false}, hostTimeLimit{true};
    // Run or a state load has started EPOC; a locale set after that waits in resetLocale.
    bool booted{false};
    std::optional<uint8_t> resetLocale;
    // A reset puts resetLocale in the EEPROM before EPOC boots again.
    void TakeResetLocale();
    // Guest time the pen and each key last went down: an up waits until it has been down minHoldNs, so a
    // quick host click still reaches EKeyb's scan and Exyin's readings.
    static constexpr uint64_t minHoldNs = 80000000;
    uint64_t penDownAt{0}, keyDownAt[8][7]{};
    // Keys held through JamKey, let go when guest time reaches untilNs.
    struct Jam { KeyId key; uint64_t untilNs; };
    std::vector<Jam> jams;
    // The frame handed out, 0xffBBGGRR, and its rows changed since the last ResetPendingFrame.
    std::vector<uint32_t> pixels;
    uint32_t dirtyFirst{UINT32_MAX}, dirtyLast{0};
    bool pending{false}, redraw{true};
    // Guest ns Run still owes the main loop, as cycles.
    uint64_t creditRemainder{0};
    // The speaker's frames. They're made whether PCM output is on or not; only the push to the queue is
    // skipped, so the stream is the same either way.
    RevoSpeaker speaker;
    bool audioFenced{false};
    void PushFrame(uint32_t frame);
    FILE* capture{nullptr};
    uint64_t captureFrames{0}, captureLoud{0};
    unsigned capturePeak{0};
};

#endif
