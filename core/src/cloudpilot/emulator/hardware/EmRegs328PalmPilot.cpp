/* -*- mode: C++; tab-width: 4 -*- */
/* ===================================================================== *\
        Copyright (c) 2000-2001 Palm, Inc. or its subsidiaries.
        All rights reserved.

        This file is part of the Palm OS Emulator.

        This program is free software; you can redistribute it and/or modify
        it under the terms of the GNU General Public License as published by
        the Free Software Foundation; either version 2 of the License, or
        (at your option) any later version.
\* ===================================================================== */

#include "EmRegs328PalmPilot.h"

#include "EmCommon.h"
#include "EmBankRegs.h"
#include "EmRegs328Prv.h"
#include "EmSession.h"  // GetDevice
#include "EmBattery.h"  // gBattery
#include "EmSPISlaveADS784x.h"
#include "EmTransportSerial.h"
#include "Fifo.h"
#include "savestate/ChunkHelper.h"
#include "savestate/Savestate.h"
#include "savestate/SavestateLoader.h"
#include "savestate/SavestateProbe.h"

#include "PalmPack.h"
#define NON_PORTABLE
#include "328Jerry/IncsPrv/HardwareTD1.h"  // hwrTD1PortFLCDEnableOn, etc.
#include "HwrMiscFlags.h"                  // hwrMiscFlagIDRocky
#undef NON_PORTABLE
#include "PalmPackPop.h"

// The 2 MB upgrade card puts an ST16C650A on the odd byte lane, two bytes per register.
class EmRegsGordonUART : public EmRegs {
   public:
    explicit EmRegsGordonUART(EmRegs328PalmPilot& board) : board(board) {}

    void Initialize() override { EmHAL::AddCycleConsumer(Cycle, this); }
    void Dispose() override { EmHAL::RemoveCycleConsumer(Cycle, this); }
    void Reset(Bool hardwareReset) override {
        if (!hardwareReset) return;
        const bool wasEnabled = IrEnabled();
        ier = fcr = lcr = mcr = efr = scratch = 0;
        divisor = 0;
        rx.Clear();
        tx.Clear();
        txInterrupt = true;
        nextService = 0;
        UpdateInterrupt();
        if (wasEnabled) EmHAL::LineDriverChanged(kUARTIR);
    }

    void SetSubBankHandlers() override {
        SetHandler(static_cast<ReadFunction>(&EmRegsGordonUART::Read),
                   static_cast<WriteFunction>(&EmRegsGordonUART::Write), kBase, 16);
    }
    uint8* GetRealAddress(emuptr) override { return nullptr; }
    emuptr GetAddressStart() override { return kBase; }
    uint32 GetAddressRange() override { return 16; }
    bool IrEnabled() const { return (mcr & 0x40) && !(ier & 0x10); }

    void Save(Savestate<ChunkType>& state) override { SaveTo(state); }
    void Save(SavestateProbe<ChunkType>& state) override { SaveTo(state); }
    void Load(SavestateLoader<ChunkType>& state) override {
        auto* chunk = state.GetChunk(ChunkType::regsGordonUART);
        if (!chunk || chunk->Get32() != 1) {
            state.NotifyError();
            return;
        }
        LoadChunkHelper helper(*chunk);
        SaveLoad(helper);
        if (!rx.Valid() || !tx.Valid()) {
            rx.Clear();
            tx.Clear();
            state.NotifyError();
            return;
        }
        UpdateInterrupt();
    }

   private:
    static constexpr emuptr kBase = 0x10e00000;

    template <typename T>
    void SaveTo(T& state) {
        auto* chunk = state.GetChunk(ChunkType::regsGordonUART);
        if (!chunk) return;
        chunk->Put32(1);
        SaveChunkHelper helper(*chunk);
        SaveLoad(helper);
    }

    template <typename T>
    void SaveLoad(T& helper) {
        helper.Do(typename T::Pack8() << ier << fcr << lcr << mcr)
            .Do(typename T::Pack8() << efr << scratch)
            .Do16(divisor).DoBool(txInterrupt).Do64(nextService);
        rx.DoSaveLoad(helper);
        tx.DoSaveLoad(helper);
    }

    uint8 Interrupt() const {
        if ((ier & 1) && rx.Size()) return 4;
        if ((ier & 2) && txInterrupt) return 2;
        return 1;
    }

    void UpdateInterrupt() { board.SetGordonIRQ(Interrupt() != 1); }

    uint8 ReadRegister(unsigned index) {
        if (lcr == 0xbf && index == 2) return efr;
        if ((lcr & 0x80) && lcr != 0xbf && index < 2)
            return index == 0 ? uint8(divisor) : uint8(divisor >> 8);

        switch (index) {
            case 0: return rx.Pop();
            case 1: return ier;
            case 2: {
                const auto interrupt = Interrupt();
                if (interrupt == 2) txInterrupt = false;
                return interrupt | ((fcr & 1) ? 0xc0 : 0);
            }
            case 3: return lcr;
            case 4: return mcr;
            case 5: return (rx.Size() ? 1 : 0) | (tx.Size() ? 0 : 0x60);
            case 6: return 0x30;
            case 7: return scratch;
        }
        return 0;
    }

    void WriteRegister(unsigned index, uint8 value) {
        if (lcr == 0xbf && index == 2) {
            efr = value;
            return;
        }
        if ((lcr & 0x80) && lcr != 0xbf && index < 2) {
            divisor = index == 0 ? uint16((divisor & 0xff00) | value)
                                 : uint16((divisor & 0x00ff) | (uint16(value) << 8));
            return;
        }

        switch (index) {
            case 0:
                if (tx.Size() < ((fcr & 1) ? 32u : 1u)) tx.Push(value);
                txInterrupt = false;
                break;
            case 1: ier = value; break;
            case 2:
                if ((value & 2) || ((fcr ^ value) & 1)) rx.Clear();
                if ((value & 4) || ((fcr ^ value) & 1)) {
                    tx.Clear();
                    txInterrupt = true;
                }
                fcr = value & ~6;
                break;
            case 3: lcr = value; break;
            case 4: mcr = value; break;
            case 7: scratch = value; break;
        }
    }

    uint32 Read(emuptr address, int size) {
        uint32 value = 0;
        for (int i = 0; i < size; ++i) {
            const unsigned offset = address + i - kBase;
            value = (value << 8) | ((offset & 1) ? ReadRegister(offset / 2) : 0xff);
        }
        UpdateInterrupt();
        return value;
    }

    void Write(emuptr address, int size, uint32 value) {
        const bool wasEnabled = IrEnabled();
        for (int i = 0; i < size; ++i) {
            const unsigned offset = address + i - kBase;
            if (offset & 1) WriteRegister(offset / 2, uint8(value >> (8 * (size - 1 - i))));
        }
        UpdateInterrupt();
        if (IrEnabled() != wasEnabled) EmHAL::LineDriverChanged(kUARTIR);
    }

    static void Cycle(void* context, uint64 cycles, bool) {
        static_cast<EmRegsGordonUART*>(context)->Service(cycles);
    }

    void Service(uint64 cycles) {
        if (cycles < nextService || !divisor) return;
        const unsigned dataBits = (lcr & 3) + 5;
        const unsigned stopBits = (lcr & 4) ? 2 : 1;
        const unsigned parityBits = (lcr & 8) ? 1 : 0;
        const auto parity = parityBits ? ((lcr & 0x10) ? EmTransportSerial::kEvenParity
                                                      : EmTransportSerial::kOddParity)
                                       : EmTransportSerial::kNoParity;
        nextService = cycles + divisor * 16u * (1 + dataBits + stopBits + parityBits);
        const bool sending = tx.Size();

        if (IrEnabled()) {
            auto* transport = gSession->GetTransportSerial(kUARTIR);
            const long baud = EmHAL::GetSystemClockFrequency() / (16u * divisor);
            const auto& current = transport->GetConfig();
            if (!current.fIrda || current.fBaud != baud || current.fParity != parity ||
                current.fDataBits != dataBits || current.fStopBits != stopBits) {
                EmTransportSerial::Config config;
                config.fBaud = baud;
                config.fParity = parity;
                config.fDataBits = dataBits;
                config.fStopBits = stopBits;
                config.fHwrHandshake = 0;
                config.fIrda = true;
                transport->SetConfig(config);
            }
            if (rx.Size() < ((fcr & 1) ? 32u : 1u) && transport->CanRead()) {
                long count = 1;
                uint8 byte = 0;
                if (transport->Read(count, &byte) && count == 1) rx.Push(byte);
            }
            if (sending) {
                const uint8 byte = tx.Pop();
                long count = 1;
                transport->Write(count, &byte);
            }
        } else if (sending) {
            tx.Pop();
        }
        if (sending && !tx.Size()) txInterrupt = true;
        UpdateInterrupt();
    }

    EmRegs328PalmPilot& board;
    Fifo<uint8> rx{32}, tx{32};
    uint8 ier{0}, fcr{0}, lcr{0}, mcr{0}, efr{0}, scratch{0};
    uint16 divisor{0};
    bool txInterrupt{true};
    uint64 nextService{0};
};

// ---------------------------------------------------------------------------
//		� EmRegs328PalmPilot::GetLCDScreenOn
// ---------------------------------------------------------------------------

Bool EmRegs328PalmPilot::GetLCDScreenOn(void) {
    return (READ_REGISTER(portFData) & hwrTD1PortFLCDEnableOn) != 0;
}

// ---------------------------------------------------------------------------
//		� EmRegs328PalmPilot::GetLCDBacklightOn
// ---------------------------------------------------------------------------

Bool EmRegs328PalmPilot::GetLCDBacklightOn(void) {
    return model != Model::pilot && (READ_REGISTER(portGData) & hwrTD1PortGBacklightOn) != 0;
}

// ---------------------------------------------------------------------------
//		� EmRegs328PalmPilot::GetLineDriverState
// ---------------------------------------------------------------------------
// Return whether or not the line drivers for the given object are open or
// closed.

Bool EmRegs328PalmPilot::GetLineDriverState(EmUARTDeviceType type) {
    if (type == kUARTSerial) return (READ_REGISTER(portGData) & hwrTD1PortGSerialOn) != 0;

    if (type == kUARTIR && gordonUART) return gordonUART->IrEnabled();
    if (type == kUARTIR && model == Model::other)
        return (READ_REGISTER(portJData) & hwrTD1PortJIrOn) == 0;

    return false;
}

EmUARTDeviceType EmRegs328PalmPilot::GetUARTDevice(int uartNum) {
    if (!gordonUART) return EmRegs328::GetUARTDevice(uartNum);
    return GetLineDriverState(kUARTSerial) ? kUARTSerial : kUARTNone;
}

void EmRegs328PalmPilot::AddGordonUART() {
    gordonUART = new EmRegsGordonUART(*this);
    EmBankRegs::AddSubBank(gordonUART);
}

void EmRegs328PalmPilot::SetGordonIRQ(bool asserted) {
    const uint16 old = READ_REGISTER(intPendingHi);
    const uint16 next = asserted ? old | hwr328IntHiIRQ3 : old & ~hwr328IntHiIRQ3;
    if (next == old) return;
    WRITE_REGISTER(intPendingHi, next);
    UpdateInterrupts();
}

// The Palm III (Rocky board ID). Other 328 boards are left as they were.
bool EmRegs328PalmPilot::RunsIdDetect() {
    if (fIdDetect < 0 && gSession)
        fIdDetect = gSession->GetDevice().HardwareID() == hwrMiscFlagIDRocky ? 1 : 0;
    return fIdDetect == 1;
}

namespace {
    uint16 AlkalineBatteryCount() {
        // Two AAA cells, from 1.60 V empty to 3.00 V full, at 78 counts per volt.
        const unsigned centivolts = 160 + 140 * gBattery.Percent() / 100;
        return (centivolts * 78 + 50) / 100;
    }

    class PilotADC : public EmSPISlave {
       public:
        uint16 DoExchange(uint16 control, uint16 data) override {
            if ((control & hwr328SPIMControlBitsMask) != 15) return data;
            // HwrBatteryLevel reads the eight-bit result from bits 8:1 of a 16-bit exchange.
            return AlkalineBatteryCount() << 1;
        }
    };

    // The Palm III's ADS7843: channel 2 is the battery. OS 3.0 has no sysBatteryData; its SysBatteryInfo takes
    // 78 steps per volt and reads its alkaline cells as 1.60 V empty to 3.00 V full, so the setting follows that line.
    class PalmIIIADC : public EmSPISlaveADS784x {
       public:
        PalmIIIADC()
            : EmSPISlaveADS784x(kChannelUnused, kChannelPenY, kChannelVirtualInput, kChannelUnused,
                                kChannelUnused, kChannelPenX, kChannelDockSerial, kChannelUnused) {}

        uint16 ReadVirtualInput(unsigned) const override {
            uint16 count;
            if (TableBatteryCount(false, count)) return count;
            return AlkalineBatteryCount() << 4;
        }
    };
}  // namespace

EmRegs328PalmPilot::EmRegs328PalmPilot(Model model) : model(model) {
    if (model == Model::other)
        fSPISlaveADC = std::make_unique<PalmIIIADC>();
    else
        fSPISlaveADC = std::make_unique<PilotADC>();
}

EmRegs328PalmPilot::~EmRegs328PalmPilot() = default;

void EmRegs328PalmPilot::Reset(Bool hardwareReset) {
    EmRegs328::Reset(hardwareReset);
    if (hardwareReset) fSPISlaveADC->Reset();
}

void EmRegs328PalmPilot::Save(Savestate<ChunkType>& savestate) {
    EmRegs328::Save(savestate);
    if (RunsIdDetect()) fSPISlaveADC->Save(savestate);
}

void EmRegs328PalmPilot::Save(SavestateProbe<ChunkType>& savestate) {
    EmRegs328::Save(savestate);
    if (RunsIdDetect()) fSPISlaveADC->Save(savestate);
}

void EmRegs328PalmPilot::Load(SavestateLoader<ChunkType>& loader) {
    EmRegs328::Load(loader);
    if (RunsIdDetect()) fSPISlaveADC->Load(loader);
}

EmSPISlave* EmRegs328PalmPilot::GetSPISlave() {
    if (READ_REGISTER(portFData) & hwrTD1PortFADCSOff) return nullptr;
    // The early Pilots use PG4 low to select the battery input. The Palm III selects it with an ADC command.
    if (model != Model::other ? !(READ_REGISTER(portGData) & hwrTD1PortGBattOff) : RunsIdDetect())
        return fSPISlaveADC.get();
    return nullptr;
}

// ---------------------------------------------------------------------------
//		� EmRegs328PalmPilot::GetPortInputValue
// ---------------------------------------------------------------------------
// Return the GPIO values for the pins on the port.  These values are used
// if the select pins are high.

uint8 EmRegs328PalmPilot::GetPortInputValue(int port) {
    uint8 result = EmRegs328::GetPortInputValue(port);

    if (port == 'M') {
        // Ensure that bit hwrTD1PortMDockIn is set.  If it's clear, HotSync
        // will sync via the modem instead of the serial port.

        result |= hwrTD1PortMDockIn;
    }

    // PE7 is high on the Pilot without a backlight and on the Palm III, where it triggers ID DETECT.
    if (port == 'E' && (model == Model::pilot || RunsIdDetect())) result |= hwrTD1PortENoBacklight;

    return result;
}
