#ifndef FROND_PSION_JOBS_H
#define FROND_PSION_JOBS_H

// The runner's Psion jobs (install, launch, files, backup and restore) on the Revo's dock port: Frond's PLP
// link takes the port for the job's length, the guest runs until the job ends, and a failed job that could
// have changed the Psion loads the checkpoint taken before it. Runs on the emulation thread.

#include <algorithm>
#include <cstring>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

// Palm OS's errNone macro would break the PLP headers' own errNone.
#pragma push_macro("errNone")
#undef errNone
#include "plp/PlpServices.h"
#include "sync/PsionBackup.h"
#include "sync/PsionSync.h"
#pragma pop_macro("errNone")
#include "soc_Revo.h"

namespace frondNative {

struct PsionJobReply {
    bool ok{false};
    std::string code{"failed"}, message;
};

using PsionJob = std::function<void(frondPlp::Remote&, std::function<void(frondPlp::JobResult)>)>;

// A frontend path ("/Documents/Notes", "/" for the root) as the EPOC path on drive, Latin-1. False for a
// name EPOC won't take.
inline bool psionPath(const std::string& path, char drive, std::string& out, bool root = true) {
    if (path.empty() || path.front() != '/' || path.size() > 255) return false;
    if (path == "/") {
        out = std::string(1, drive) + ":\\";
        return root;
    }
    if (path.back() == '/') return false;
    out = std::string(1, drive) + ":";
    size_t start = 1;
    while (start <= path.size()) {
        const auto end = std::min(path.find('/', start), path.size());
        const std::string name = path.substr(start, end - start);
        if (name.empty() || name == "." || name == ".." || name.front() == ' ' || name.back() == ' ') return false;
        for (unsigned char c : name)
            if (c < 32 || std::strchr("\\:*?\"<>|", c)) return false;
        out += "\\" + frondPlp::Utf8ToLatin1(name);
        start = end + 1;
    }
    return true;
}

// Runs job with the link on soc's dock port. checkpoint: a failure loads the state from before the job.
// cancelled is asked between slices. The job's guest time limit grows with the bytes it moves over the link
// (frondPlp::JobLimitNs), starting from expectedBytes. settle, when given, runs once the link is gone: with true
// after a job that worked (false back fails the job, so the checkpoint is loaded), with false after one that
// didn't, once the checkpoint is loaded.
using PsionSettle = std::function<bool(bool ok, std::string& message)>;
inline PsionJobReply runPsionJob(SocRevo& soc, const PsionJob& job, bool checkpoint, const std::function<bool()>& cancelled,
                                 uint64_t expectedBytes = 0, const PsionSettle& settle = {}) {
    HostUartPort* port = soc.SerialHostPort();
    if (!port) return {false, "unsupported", "This device has no dock port."};
    std::vector<uint8_t> saved;
    if (checkpoint) {
        if (!soc.Save()) return {false, "checkpoint", "The machine couldn't be checkpointed before the job."};
        const Buffer b = soc.GetSavestate();
        saved.assign(static_cast<const uint8_t*>(b.data), static_cast<const uint8_t*>(b.data) + b.size);
    }
    WindermereMachine& machine = soc.Machine();
    auto host = std::make_unique<frondPlp::Host>([&machine] { return machine.uartTimeNs(); });
    // The Psion's own clock (RTC seconds from 2000), as Unix time, so the link doesn't move it.
    host->ncp.hostTime = [&machine] { return uint32_t(machine.soc.rtc.seconds + 946684800u); };
    bool detached = false, started = false, finished = false;
    frondPlp::JobResult result{-1, ""};
    std::unique_ptr<frondPlp::HostRemote> remote;
    struct Context {
        frondPlp::Host* host;
        bool* detached;
        uint64_t moved;
    } context{host.get(), &detached, 0};
    const bool attached = port->Attach(
        [](void* c) {
            auto* context = static_cast<Context*>(c);
            const uint_fast16_t byte = frondPlp::Host::ReadByte(context->host);
            if (byte < 0x100) context->moved++;
            return byte;
        },
        [](uint_fast16_t byte, void* c) {
            auto* context = static_cast<Context*>(c);
            context->moved++;
            frondPlp::Host::WriteByte(byte, context->host);
        },
        [](void* c) { return frondPlp::Host::HasBytes(static_cast<Context*>(c)->host); },
        [](void* c) { *static_cast<Context*>(c)->detached = true; }, &context);
    if (!attached) return {false, "busy", "The dock port can't take the link just now."};
    port->SetInputs(hostUartCts | hostUartDsr | hostUartDcd);
    host->ncp.ready = [&] {
        // NCP comes up again after the Psion restarts the link; the job runs once.
        if (started) return;
        started = true;
        remote = std::make_unique<frondPlp::HostRemote>(*host);
        job(*remote, [&](frondPlp::JobResult r) {
            if (finished) return;
            result = std::move(r);
            finished = true;
        });
    };
    host->Start();
    // A Psion asleep is woken with its On key first.
    if (soc.PowerSleeping()) soc.JamKey(keyIdPower, 100);
    const uint64_t hz = soc.CoreHz(), start = soc.GetTime();
    // EPOC answers within a few ms when Remote link is on; give it a few seconds to wake.
    constexpr uint64_t answerNs = 15000000000ull;
    PsionJobReply reply;
    for (;;) {
        if (finished) {
            reply = {result.ok(), result.ok() ? "done" : "psion", result.message};
            break;
        }
        if (cancelled && cancelled()) {
            reply = {false, "cancelled", "Cancelled."};
            break;
        }
        if (detached || soc.Halted()) {
            reply = {false, "failed", "The machine stopped during the job."};
            break;
        }
        const uint64_t now = soc.GetTime() - start;
        if (!started && now >= answerNs) {
            reply = {false, "no-link",
                     "The Psion didn't answer on the dock port. Turn Remote link on in its Control panel (Cable, 115200)."};
            break;
        }
        if (now >= frondPlp::JobLimitNs(std::max(expectedBytes, context.moved))) {
            reply = {false, "timeout", "The Psion stopped answering during the job."};
            break;
        }
        soc.Run(hz / 50, hz);
        host->Service();
    }
    if (!detached) port->Detach();
    // The host first: its pending callbacks (the job's state) go while the remote they were made with is still there.
    host.reset();
    remote.reset();
    if (reply.ok && settle && !settle(true, reply.message)) {
        reply.ok = false;
        reply.code = "failed";
    }
    if (!reply.ok && checkpoint) {
        if (soc.Load(saved.size(), saved.data()))
            reply.message += (!reply.message.empty() && reply.message.back() == '.' ? " " : ". ") +
                             std::string("The Psion is as it was before.");
        else
            reply.message += " The checkpoint couldn't be loaded back.";
    }
    if (!reply.ok && settle) settle(false, reply.message);
    return reply;
}

}  // namespace frondNative

#endif
