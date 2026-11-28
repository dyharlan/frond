#ifndef FROND_SERIAL_MODEM_H
#define FROND_SERIAL_MODEM_H

// An external Hayes modem on a board's serial port (capabilities.modem), in the host's place: the core's
// frondModem::HayesModem whose calls reach PPP and slirp, as the Palm modem and the IR phone do. The board's
// port gives guest time and DTR through HostUartPort::ModemSide. The modem has its own power, so it keeps its
// settings while the guest's line driver is off; with the driver off DTR reads as dropped.
//
// To the guest: CTS and DSR asserted, DCD while a call is up. Runs on the emulation thread. Not session
// state: a load or reset takes it off the port and drops a call (NO CARRIER), and Service attaches again.

#include <cstdint>
#include <memory>
#include <string>

#include "HostUartPort.h"
#include "modem/HayesModem.h"
#include "modem/PppServer.h"
#include "net/SlirpIp.h"

class SerialModem {
   public:
    // False with the reason in error for a port without ModemSide or when slirp won't start.
    bool Start(HostUartPort* port, std::string& error) {
        Stop();
        uint64_t now = 0;
        bool dtr = false;
        if (!port || !port->ModemSide(now, dtr)) {
            error = "This serial port has no modem.";
            return false;
        }
        auto made = std::make_unique<Engine>();
        if (!made->network.Valid()) {
            error = "slirp did not start";
            return false;
        }
        engine = std::move(made);
        this->port = port;
        clock = clockMark = 0;
        Now();
        engine->modem.SetPower(true, Now());
        engine->modem.SetDTR(false, Now());
        Service();
        return true;
    }
    void Stop() {
        if (port && attached) {
            port->Detach();
        }
        attached = false;
        port = nullptr;
        engine.reset();
        lastInputs = -1;
    }
    bool Active() const { return bool(engine); }
    // Between slices: attaches, follows DTR, runs the modem and sets the lines.
    void Service() {
        if (!engine) return;
        if (!attached) {
            if (!port->Attach(Read, Write, Pending, Detached, this)) return;
            attached = true;
            lastInputs = -1;
        }
        Step();
        const int inputs = hostUartCts | hostUartDsr | (Carrier() ? hostUartDcd : 0);
        if (inputs != lastInputs && port->SetInputs(uint8_t(inputs))) lastInputs = inputs;
        if (engine->modem.Available()) port->Kick();
    }
    // modem idle, modem dialling or modem online SPEED, as the Palm runner gives.
    std::string Describe() const {
        if (!engine) return "off";
        switch (engine->modem.GetState()) {
            case frondModem::HayesModem::State::Dialling: return "modem dialling";
            case frondModem::HayesModem::State::Online:
            case frondModem::HayesModem::State::OnlineCommand:
                return "modem online " + std::to_string(engine->modem.LineSpeed());
            default: return "modem idle";
        }
    }
    const frondModem::HayesModem* Modem() const { return engine ? &engine->modem : nullptr; }
    const frondModem::PppServer* Ppp() const { return engine ? &engine->ppp : nullptr; }

   private:
    struct Engine {
        frondNet::SlirpIp network;
        frondModem::PppServer ppp{network};
        frondModem::HayesModem modem{ppp};
    };
    bool Carrier() const {
        const auto s = engine->modem.GetState();
        return s == frondModem::HayesModem::State::Online || s == frondModem::HayesModem::State::OnlineCommand;
    }
    // Guest nanoseconds at the port, carried on across a load that moves the clock back.
    uint64_t Now() {
        uint64_t t = 0;
        bool dtr = false;
        port->ModemSide(t, dtr);
        if (t > clockMark) clock += t - clockMark;
        clockMark = t;
        return clock;
    }
    // DTR as the guest drives it now, then the modem's own time.
    void Step() {
        uint64_t t = 0;
        bool dtr = false;
        port->ModemSide(t, dtr);
        const uint64_t now = Now();
        if (dtr != engine->modem.Dtr()) engine->modem.SetDTR(dtr, now);
        engine->modem.Service(now);
    }
    static uint_fast16_t Read(void* context) {
        auto& self = *static_cast<SerialModem*>(context);
        self.Step();
        uint8_t byte;
        return self.engine->modem.Read(&byte, 1) == 1 ? byte : hostUartNone;
    }
    static void Write(uint_fast16_t value, void* context) {
        auto& self = *static_cast<SerialModem*>(context);
        if (value & ~0xffu) return;
        self.Step();
        const uint8_t byte = uint8_t(value);
        self.engine->modem.Write(&byte, 1, self.Now());
    }
    static bool Pending(void* context) {
        auto& self = *static_cast<SerialModem*>(context);
        self.Step();
        return self.engine->modem.Available() != 0;
    }
    // A load or reset: the call has gone; Service attaches to the new machine.
    static void Detached(void* context) {
        auto& self = *static_cast<SerialModem*>(context);
        self.attached = false;
        self.lastInputs = -1;
        if (self.engine) self.engine->modem.Drop(self.Now());
    }

    HostUartPort* port{nullptr};
    std::unique_ptr<Engine> engine;
    bool attached{false};
    int lastInputs{-1};
    uint64_t clock{0}, clockMark{0};
};

#endif
