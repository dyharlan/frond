#ifndef FROND_SERIAL_PRINTER_H
#define FROND_SERIAL_PRINTER_H

// A printer on a board's serial port, in the host's place: Frond Printer on a cable. It takes every byte the
// guest sends as print data and asserts CTS, DSR and DCD while it's on, as a printer's cable does. A job ends
// when the guest drops DTR (its port closes or the line driver goes off) or sends nothing for idleNs of guest
// time; finished jobs join the held output, which the host saves or clears as the IR printer's. Guest time
// and DTR come from HostUartPort::ModemSide.
//
// Runs on the emulation thread. Not session state: a load or reset takes it off the port and throws away a
// job still coming in, and Service attaches again.

#include <cstdint>
#include <string>

#include "HostUartPort.h"
#include "RawPrintJob.h"

class SerialPrinter {
   public:
    static constexpr size_t limit = 16u << 20;
    static constexpr uint64_t idleNs = 5000000000ull;

    bool Start(HostUartPort* port, std::string& error) {
        Stop();
        uint64_t now = 0;
        bool dtr = false;
        if (!port || !port->ModemSide(now, dtr)) {
            error = "This serial port takes no printer.";
            return false;
        }
        this->port = port;
        clock = clockMark = 0;
        Now();
        Service();
        return true;
    }
    void Stop() {
        if (port && attached) port->Detach();
        attached = false;
        port = nullptr;
        job.abort();
    }
    bool Active() const { return port != nullptr; }

    // Between slices: attaches, sets the lines and ends a job on a DTR drop or idle.
    void Service() {
        if (!port) return;
        if (!attached) {
            if (!port->Attach(Read, Write, Pending, Detached, this)) return;
            attached = true;
            port->SetInputs(hostUartCts | hostUartDsr | hostUartDcd);
        }
        uint64_t t = 0;
        bool dtr = false;
        port->ModemSide(t, dtr);
        const uint64_t now = Now();
        if (Receiving() && (!dtr || now - lastByte >= idleNs)) End();
    }

    // Held output: finished jobs not yet saved or cleared, back to back.
    size_t HeldBytes() const { return held.size(); }
    unsigned HeldJobs() const { return heldJobs; }
    bool Receiving() const { return job.state() == RawPrintJob::State::collecting; }
    size_t ReceivingBytes() const { return Receiving() ? job.size() : 0; }
    // Publishes the held output through output, which must copy the bytes; the held output is empty after.
    RawPrintJob::State Save(RawPrintJob::Output output, void* context) {
        if (!held.size()) return RawPrintJob::State::rejected;
        const auto result = held.finish(output, context);
        heldJobs = 0;
        held.begin();
        ++activity;
        return result;
    }
    void Clear() {
        held.abort();
        heldJobs = 0;
        held.begin();
        ++activity;
    }
    // Changes whenever a byte arrives or a job ends.
    uint64_t Activity() const { return activity; }
    // printer idle or printer receiving, then the held jobs and bytes.
    std::string Describe() const {
        if (!port) return "off";
        std::string s = Receiving() ? "printer receiving " + std::to_string(job.size()) : "printer idle";
        if (heldJobs) s += ", " + std::to_string(heldJobs) + " held, " + std::to_string(held.size()) + " bytes";
        return s;
    }
    unsigned Dropped() const { return dropped; }

    SerialPrinter() { held.begin(); }

   private:
    // Guest nanoseconds at the port, carried on across a load that moves the clock back.
    uint64_t Now() {
        uint64_t t = 0;
        bool dtr = false;
        port->ModemSide(t, dtr);
        if (t > clockMark) clock += t - clockMark;
        clockMark = t;
        return clock;
    }
    void End() {
        if (!Receiving()) return;
        ++activity;
        if (job.size() > held.limit() - held.size()) {
            job.abort();
            ++dropped;
            return;
        }
        struct Into {
            static RawPrintJob::Publication Append(void* context, const uint8_t* data, size_t size) {
                return static_cast<RawPrintJob*>(context)->append(data, size) ? RawPrintJob::Publication::published
                                                                              : RawPrintJob::Publication::rejected;
            }
        };
        if (job.finish(Into::Append, &held) == RawPrintJob::State::published) {
            ++heldJobs;
        } else {
            heldJobs = 0;
            held.begin();
        }
    }
    static uint_fast16_t Read(void*) { return hostUartNone; }
    static void Write(uint_fast16_t value, void* context) {
        auto& self = *static_cast<SerialPrinter*>(context);
        if (value & ~0xffu) return;
        const uint8_t byte = uint8_t(value);
        if (!self.Receiving()) self.job.begin();
        if (!self.job.append(&byte, 1)) ++self.dropped;
        self.lastByte = self.Now();
        ++self.activity;
    }
    static bool Pending(void*) { return false; }
    static void Detached(void* context) {
        auto& self = *static_cast<SerialPrinter*>(context);
        self.attached = false;
        if (self.job.abort()) {
            ++self.dropped;
            ++self.activity;
        }
    }

    HostUartPort* port{nullptr};
    bool attached{false};
    RawPrintJob job{limit}, held{limit};
    unsigned heldJobs{0}, dropped{0};
    uint64_t activity{0}, lastByte{0}, clock{0}, clockMark{0};
};

#endif
