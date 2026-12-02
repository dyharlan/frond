#ifndef _I2CDEV_MAX7310_H_
#define _I2CDEV_MAX7310_H_

#include <cstdint>

#include "pxa_I2C.h"
#include "savestate/savestateAll.h"

class Max7310 {
   public:
    bool Attach(PxaI2c* bus, void (*outputsChanged)(void*), void* context) {
        observer = outputsChanged;
        observerContext = context;
        return pxaI2cDeviceAdd(bus, [](void* context, ActionI2C action, uint_fast8_t value) {
            return static_cast<Max7310*>(context)->Transfer(action, value);
        }, this);
    }

    uint8_t DrivenHigh() const { return output & ~configuration; }
    uint8_t DrivenLow() const { return ~output & ~configuration; }

    template <typename T>
    void Save(T& savestate) {
        auto chunk = savestate.GetChunk(ChunkType::max7310, 0);
        if (!chunk) return;
        SaveChunkHelper helper(*chunk);
        uint8_t transaction = uint8_t(phase);
        helper.Do(typename decltype(helper)::Pack8() << output << polarity << configuration << timeout)
            .Do(typename decltype(helper)::Pack8() << selected << transaction);
    }

    template <typename T>
    void Load(T& loader) {
        auto chunk = loader.GetChunkOrFail(ChunkType::max7310, 0, "MAX7310");
        if (!chunk) return;
        LoadChunkHelper helper(*chunk);
        uint8_t nextOutput, nextPolarity, nextConfiguration, nextTimeout, nextSelected, transaction;
        helper.Do(typename decltype(helper)::Pack8() << nextOutput << nextPolarity << nextConfiguration << nextTimeout)
            .Do(typename decltype(helper)::Pack8() << nextSelected << transaction);
        if (chunk->HasError() || nextSelected > timeoutRegister || nextTimeout > 1 || transaction > uint8_t(Phase::read)) {
            loader.NotifyError();
            return;
        }

        output = nextOutput;
        polarity = nextPolarity;
        configuration = nextConfiguration;
        timeout = nextTimeout;
        selected = nextSelected;
        phase = Phase(transaction);
    }

   private:
    static constexpr uint8_t address = 0x18;
    enum Register : uint8_t { inputRegister, outputRegister, polarityRegister, configRegister, timeoutRegister };
    enum class Phase : uint8_t { idle, address, select, write, read };

    uint_fast8_t Transfer(ActionI2C action, uint8_t value) {
        switch (action) {
            case i2cStart:
            case i2cRestart:
                phase = Phase::address;
                return 0;
            case i2cStop:
                phase = Phase::idle;
                return 0;
            case i2cTx:
                return Transmit(value);
            case i2cRx:
                return phase == Phase::read ? ReadRegister() : 0;
        }
        return 0;
    }

    bool Transmit(uint8_t value) {
        switch (phase) {
            case Phase::address:
                if ((value >> 1) != address) {
                    phase = Phase::idle;
                    return false;
                }
                phase = value & 1 ? Phase::read : Phase::select;
                return true;
            case Phase::select:
                if (value > timeoutRegister) {
                    phase = Phase::idle;
                    return false;
                }
                selected = value;
                phase = Phase::write;
                return true;
            case Phase::write:
                WriteRegister(value);
                return true;
            default:
                return false;
        }
    }

    uint8_t ReadRegister() const {
        switch (selected) {
            case inputRegister: return DrivenHigh() | (polarity & configuration);
            case outputRegister: return output;
            case polarityRegister: return polarity;
            case configRegister: return configuration;
            case timeoutRegister: return timeout;
        }
        return 0xff;
    }

    void WriteRegister(uint8_t value) {
        const uint8_t oldHigh = DrivenHigh(), oldLow = DrivenLow();
        switch (selected) {
            case outputRegister: output = value; break;
            case polarityRegister: polarity = value; break;
            case configRegister: configuration = value; break;
            case timeoutRegister: timeout = value & 1; break;
            case inputRegister: break;
        }
        if (observer && (oldHigh != DrivenHigh() || oldLow != DrivenLow()))
            observer(observerContext);
    }

    void (*observer)(void*){};
    void* observerContext{};
    uint8_t output = 0, polarity = 0xf0, configuration = 0xff, timeout = 1;
    uint8_t selected = inputRegister;
    Phase phase = Phase::idle;
};

#endif  // _I2CDEV_MAX7310_H_
