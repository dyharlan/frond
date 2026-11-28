#include "PsionSync.h"

#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <stdexcept>

#include "EpocAgenda.h"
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
const std::string agendaPath = "C:\\Documents\\Agenda";
const std::string agendaStaged = "C:\\Documents\\Agenda.frond";
// The apps let go of their files a moment after they close: in-use answers are tried again, each try a
// round trip on the link.
constexpr int inUseTries = 80;
}  // namespace

struct PsionPimSync::Session : std::enable_shared_from_this<Session> {
    Remote* remote{nullptr};
    std::function<void(JobResult)> finished;
    frondSync::SyncLibrary library;
    frondSync::ProfileSyncLock lock;
    frondSync::SyncProfile profile;
    frondSync::ProfileInfo info;
    frondSync::Assignment assignment;
    std::unique_ptr<frondSync::EpocContactSync> sync;
    std::unique_ptr<frondSync::EpocAgendaSync> agenda;
    frondSync::PimSyncCounts counts, agendaCounts;
    std::string key, message, agendaNote;
    Bytes original, updated, agendaOriginal, agendaUpdated;
    bool hasAgenda{false};
    // The profile transaction Contacts and Agenda share, open until Keep or Drop.
    bool changeOpen{false};

    ~Session() {
        if (changeOpen) profile.RollBackPimChange();
    }

    void Stage(const std::string& stage) {
        SyncManager::Get().Update([&](SyncStatus& s) { s.stage = stage; });
    }
    void Fail(const std::string& why) {
        auto done = std::move(finished);
        if (done) done({-1, why});
    }

    // Tries again after an in-use answer.
    void Retry(int tries, std::function<void(std::function<void(int32_t)>)> step, std::function<void(int32_t)> then) {
        auto self = shared_from_this();
        step([self, tries, step, then](int32_t s) {
            if (s != errInUse || tries <= 1) return then(s);
            self->remote->DriveInfo('C', [self, tries, step, then](int32_t, Rfsv32::DriveInfo) {
                self->Retry(tries - 1, step, then);
            });
        });
    }

    void Start() {
        Stage("reading");
        auto self = shared_from_this();
        auto data = std::make_shared<Bytes>();
        Retry(inUseTries, [self, data](std::function<void(int32_t)> next) {
            self->remote->Read(contactsPath, [data, next](int32_t s, Bytes d) {
                *data = std::move(d);
                next(s);
            });
        }, [self, data](int32_t s) {
            if (s == errNotFound || s == errPathNotFound) {
                self->message = "There are no contacts on the Psion yet. Open Contacts there once, then sync.";
                auto done = std::move(self->finished);
                return done({errNone, self->message});
            }
            if (s != errNone) return self->Fail("Contacts.cdb: " + ErrorText(s));
            self->original = std::move(*data);
            self->ReadAgenda();
        });
    }

    void ReadAgenda() {
        auto self = shared_from_this();
        auto data = std::make_shared<Bytes>();
        Retry(inUseTries, [self, data](std::function<void(int32_t)> next) {
            self->remote->Read(agendaPath, [data, next](int32_t s, Bytes d) {
                *data = std::move(d);
                next(s);
            });
        }, [self, data](int32_t s) {
            if (s == errNotFound || s == errPathNotFound) {
                self->agendaNote = "There's no Agenda file on the Psion yet.";
            } else if (s != errNone) {
                return self->Fail("Agenda: " + ErrorText(s));
            } else {
                self->agendaOriginal = std::move(*data);
                self->hasAgenda = true;
            }
            self->Merge();
        });
    }

    // Writes a file under another name, then swaps it in for the old one.
    void Swap(const std::string& path, const std::string& staged, const Bytes& data, const std::string& name,
              std::function<void()> then) {
        auto self = shared_from_this();
        remote->Write(staged, data, [self, path, staged, name, then](int32_t s) {
            if (s != errNone) return self->Fail(name + ": " + ErrorText(s));
            self->Retry(inUseTries, [self, path](std::function<void(int32_t)> next) { self->remote->Delete(path, next); },
                        [self, path, staged, name, then](int32_t d) {
                if (d != errNone && d != errNotFound) {
                    self->remote->Delete(staged, [](int32_t) {});
                    return self->Fail(name + ": " + ErrorText(d));
                }
                self->remote->Rename(staged, path, [self, name, then](int32_t r) {
                    if (r != errNone) return self->Fail(name + ": " + ErrorText(r));
                    then();
                });
            });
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
            if (hasAgenda)
                std::ofstream(keep / "Agenda", std::ios::binary)
                    .write(reinterpret_cast<const char*>(agendaOriginal.data()), std::streamsize(agendaOriginal.size()));
            if (!profile.BeginPimChange(error)) throw std::runtime_error(error);
            changeOpen = true;
            const std::string scope = key + "/" + assignment.generation;
            sync = std::make_unique<frondSync::EpocContactSync>(profile, key, scope, true);
            if (!sync->Run(original, updated, counts, error)) throw std::runtime_error(error);
            if (hasAgenda) {
                Stage("agenda");
                agenda = std::make_unique<frondSync::EpocAgendaSync>(profile, key, scope);
                if (!agenda->Run(agendaOriginal, agendaUpdated, agendaCounts, error)) throw std::runtime_error(error);
                if (!agenda->Skipped().empty()) agendaNote = "Agenda left as it is: " + agenda->Skipped();
            }
        } catch (const std::exception& e) {
            return Fail(e.what());
        }
        if (!updated.empty() || !agendaUpdated.empty()) Stage("writing");
        auto self = shared_from_this();
        auto writeAgenda = [self] {
            if (self->agendaUpdated.empty()) return self->Finish();
            self->Swap(agendaPath, agendaStaged, self->agendaUpdated, "Agenda", [self] { self->Finish(); });
        };
        if (updated.empty()) return writeAgenda();
        Swap(contactsPath, stagedPath, updated, "Contacts.cdb", writeAgenda);
    }

    // The file is in place; the profile's changes wait for Keep.
    void Finish() {
        message = "Contacts synced: " + std::to_string(counts.uploaded) + " to the Psion, " +
                  std::to_string(counts.downloaded) + " from it, " + std::to_string(counts.deleted) + " deleted";
        if (counts.conflicts) message += ", " + std::to_string(counts.conflicts) + " changed on both sides kept as copies";
        message += ".";
        if (agenda && agendaNote.empty()) {
            const auto& a = agendaCounts;
            message += " Agenda synced: " + std::to_string(a.uploaded) + " to the Psion, " + std::to_string(a.downloaded) +
                       " from it, " + std::to_string(a.deleted) + " deleted";
            if (a.conflicts) message += ", " + std::to_string(a.conflicts) + " changed on both sides kept as copies";
            message += ".";
        }
        if (agenda && !agenda->Note().empty()) message += " " + agenda->Note();
        if (!agendaNote.empty()) message += " " + agendaNote;
        auto done = std::move(finished);
        done({errNone, message});
    }

    bool Keep(std::string& error) {
        // The actions are marked done inside the transaction, then it's committed: a failure anywhere drops it all.
        if (sync && !sync->Commit(error)) return false;
        if (agenda && !agenda->Finish(error)) return false;
        if (changeOpen) {
            if (!profile.CommitPimChange(error)) return false;
            changeOpen = false;
        }
        sync.reset();
        agenda.reset();
        if (!profile.IsOpen()) return true;
        assignment.lastSync = frondSync::NowSeconds();
        std::string ignored;
        library.FinishAssignment(assignment, ignored);
        profile.Log(key, "Psion sync: " + message);
        return true;
    }

    // Drops the profile's changes, then logs why.
    void Drop(const std::string& why) {
        sync.reset();
        agenda.reset();
        if (changeOpen) profile.RollBackPimChange();
        changeOpen = false;
        if (profile.IsOpen() && !key.empty()) profile.Log(key, "Psion sync: " + why);
    }
};

namespace {
void EndStatus(bool ok, const std::string& message) {
    SyncManager::Get().Update([&](SyncStatus& s) {
        s.state = ok ? SyncStatus::State::done : SyncStatus::State::failed;
        s.message = message;
        ++s.syncs;
    });
}
}  // namespace

PsionPimSync::PsionPimSync() = default;

PsionPimSync::~PsionPimSync() {
    if (!owns || settled) return;
    std::string message = "The sync stopped before it ended.";
    Settle(false, message);
}

void PsionPimSync::Start(Remote& remote, std::function<void(JobResult)> done) {
    auto& manager = SyncManager::Get();
    if (owns || manager.Status().state == SyncStatus::State::syncing) return done({-1, "A sync is already running."});
    owns = true;
    manager.Update([](SyncStatus& s) {
        const auto count = s.syncs;
        s = {};
        s.syncs = count;
        s.state = SyncStatus::State::syncing;
        s.transport = "serial";
        s.stage = "connecting";
    });
    session = std::make_shared<Session>();
    session->remote = &remote;
    auto kept = session;
    WithProgramsClosed(remote, 'C', [kept](std::function<void(JobResult)> finished) {
        kept->finished = std::move(finished);
        kept->Start();
    }, std::move(done));
}

bool PsionPimSync::Settle(bool ok, std::string& message) {
    if (!owns || settled) return true;
    if (session) session->remote = nullptr;
    if (ok) {
        std::string error;
        if (session && !session->Keep(error)) {
            message = "The sync profile couldn't be saved: " + error;
            return false;
        }
        settled = true;
        EndStatus(true, session && !session->message.empty() ? session->message : message);
        session.reset();
        return true;
    }
    settled = true;
    if (session) session->Drop(message);
    session.reset();
    EndStatus(false, message);
    return true;
}

}  // namespace frondPlp
