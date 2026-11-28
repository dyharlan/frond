#include "PsionSync.h"

#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <stdexcept>

#include "EpocPim.h"
#include "Sha256.h"
#include "SyncManager.h"
#include "SyncStore.h"

namespace frondPlp {
namespace {

namespace fs = std::filesystem;
using frondSync::SyncManager;
using frondSync::SyncStatus;

const std::string contactsPath = "C:\\System\\Data\\Contacts.cdb";
const std::string stagedPath = "C:\\System\\Data\\Contacts.frond";
// The apps let go of their files a moment after they close: in-use answers are tried again, each try a
// round trip on the link.
constexpr int inUseTries = 80;

struct Session : std::enable_shared_from_this<Session> {
    Remote& remote;
    std::function<void(JobResult)> finished;
    frondSync::SyncLibrary library;
    frondSync::ProfileSyncLock lock;
    frondSync::SyncProfile profile;
    frondSync::ProfileInfo info;
    frondSync::Assignment assignment;
    std::unique_ptr<frondSync::EpocContactSync> sync;
    frondSync::PimSyncCounts counts;
    std::string key;
    Bytes original, updated;

    explicit Session(Remote& remote) : remote(remote) {}

    void Stage(const std::string& stage) {
        SyncManager::Get().Update([&](SyncStatus& s) { s.stage = stage; });
    }
    void Fail(const std::string& message) {
        if (profile.IsOpen() && !key.empty()) profile.Log(key, "Psion sync: " + message);
        sync.reset();
        auto done = std::move(finished);
        if (done) done({-1, message});
    }

    // Tries again after an in-use answer.
    void Retry(int tries, std::function<void(std::function<void(int32_t)>)> step, std::function<void(int32_t)> then) {
        auto self = shared_from_this();
        step([self, tries, step, then](int32_t s) {
            if (s != errInUse || tries <= 1) return then(s);
            self->remote.DriveInfo('C', [self, tries, step, then](int32_t, Rfsv32::DriveInfo) {
                self->Retry(tries - 1, step, then);
            });
        });
    }

    void Start() {
        Stage("reading");
        auto self = shared_from_this();
        auto data = std::make_shared<Bytes>();
        Retry(inUseTries, [self, data](std::function<void(int32_t)> next) {
            self->remote.Read(contactsPath, [data, next](int32_t s, Bytes d) {
                *data = std::move(d);
                next(s);
            });
        }, [self, data](int32_t s) {
            if (s == errNotFound || s == errPathNotFound) {
                auto done = std::move(self->finished);
                return done({errNone, "There are no contacts on the Psion yet. Open Contacts there once, then sync."});
            }
            if (s != errNone) return self->Fail("Contacts.cdb: " + ErrorText(s));
            self->original = std::move(*data);
            self->Merge();
        });
    }

    void Identify(const std::string& identity) {
        auto& manager = SyncManager::Get();
        const auto options = manager.Options();
        std::string error;
        if (!library.Open(manager.Root(), error)) throw std::runtime_error(error);
        key = options.machineKey.empty() ? "psion:" + identity : frondSync::MachineDeviceKey(options.machineKey);
        std::optional<frondSync::ProfileInfo> chosen;
        const auto assigned = library.FindAssignment(key);
        const std::string wanted = !options.profile.empty() ? options.profile : assigned ? std::string() : "Default";
        if (wanted.empty()) chosen = library.FindProfile(assigned->profileId);
        else if (!(chosen = library.FindProfile(wanted))) {
            frondSync::ProfileInfo made;
            if (!library.CreateProfile(wanted, made, error)) throw std::runtime_error(error);
            chosen = made;
        }
        if (!chosen) throw std::runtime_error("The device's sync profile is gone. Choose one in Sync.");
        if (!lock.Acquire(library.Root(), chosen->id, error)) throw std::runtime_error(error);
        const auto current = library.FindProfile(chosen->id);
        if (!current || current->folder != chosen->folder) throw std::runtime_error("The sync profile changed.");
        info = *current;
        if (!profile.Open(library.ProfilePath(info), error)) throw std::runtime_error(error);
        if (!library.Assign(key, info.id, error, "psion")) throw std::runtime_error(error);
        const auto selected = library.FindAssignment(key);
        if (!selected || selected->profileId != info.id) throw std::runtime_error("The device's profile assignment changed.");
        assignment = *selected;
        manager.Update([&](SyncStatus& s) { s.profile = info.name; });
    }

    void Merge() {
        Stage("contacts");
        try {
            frondSync::EpocContacts book;
            std::string error;
            if (!book.Load(original, error)) throw std::runtime_error("Contacts.cdb: " + error);
            Identify(book.Identity());
            // A copy of the Psion's file as it was, kept in the profile until the next sync.
            const fs::path keep = fs::u8path(library.ProfilePath(info)) / "psion" /
                                  frondSync::Sha256Hex(reinterpret_cast<const uint8_t*>(key.data()), key.size()).substr(0, 16);
            std::error_code ec;
            fs::create_directories(keep, ec);
            std::ofstream(keep / "Contacts.cdb", std::ios::binary)
                .write(reinterpret_cast<const char*>(original.data()), std::streamsize(original.size()));
            sync = std::make_unique<frondSync::EpocContactSync>(profile, key, key + "/" + assignment.generation);
            if (!sync->Run(original, updated, counts, error)) throw std::runtime_error(error);
        } catch (const std::exception& e) {
            return Fail(e.what());
        }
        if (updated.empty()) return Finish();
        Stage("writing");
        auto self = shared_from_this();
        remote.Write(stagedPath, updated, [self](int32_t s) {
            if (s != errNone) return self->Fail("Contacts.cdb: " + ErrorText(s));
            self->Retry(inUseTries, [self](std::function<void(int32_t)> next) { self->remote.Delete(contactsPath, next); },
                        [self](int32_t d) {
                if (d != errNone && d != errNotFound) {
                    self->remote.Delete(stagedPath, [](int32_t) {});
                    return self->Fail("Contacts.cdb: " + ErrorText(d));
                }
                self->remote.Rename(stagedPath, contactsPath, [self](int32_t r) {
                    if (r != errNone) return self->Fail("Contacts.cdb: " + ErrorText(r));
                    self->Finish();
                });
            });
        });
    }

    void Finish() {
        std::string error;
        if (sync && !sync->Commit(error)) return Fail(error);
        sync.reset();
        assignment.lastSync = frondSync::NowSeconds();
        library.FinishAssignment(assignment, error);
        std::string message = "Contacts synced: " + std::to_string(counts.uploaded) + " to the Psion, " +
                              std::to_string(counts.downloaded) + " from it, " + std::to_string(counts.deleted) + " deleted";
        if (counts.conflicts) message += ", " + std::to_string(counts.conflicts) + " changed on both sides kept as copies";
        message += ".";
        profile.Log(key, "Psion sync: " + message);
        auto done = std::move(finished);
        done({errNone, message});
    }
};

}  // namespace

void SyncPsionPim(Remote& remote, std::function<void(JobResult)> done) {
    auto& manager = SyncManager::Get();
    if (manager.Status().state == SyncStatus::State::syncing) return done({-1, "A sync is already running."});
    manager.Update([](SyncStatus& s) {
        const auto count = s.syncs;
        s = {};
        s.syncs = count;
        s.state = SyncStatus::State::syncing;
        s.transport = "serial";
        s.stage = "connecting";
    });
    auto report = [done](JobResult r) {
        SyncManager::Get().Update([&](SyncStatus& s) {
            s.state = r.ok() ? SyncStatus::State::done : SyncStatus::State::failed;
            s.message = r.message;
            ++s.syncs;
        });
        done(std::move(r));
    };
    WithProgramsClosed(remote, 'C', [&remote](std::function<void(JobResult)> finished) {
        auto session = std::make_shared<Session>(remote);
        session->finished = std::move(finished);
        session->Start();
    }, report);
}

}  // namespace frondPlp
