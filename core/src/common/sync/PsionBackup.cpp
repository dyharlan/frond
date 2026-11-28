#include "PsionBackup.h"

#include <algorithm>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace frondPlp {

namespace fs = std::filesystem;

// ---- HostRemote ----

void HostRemote::OpenFiles() {
    if (!host.rfsv.IsOpen() && !host.rfsv.Connecting()) host.rfsv.Open(nullptr);
}
void HostRemote::OpenPrograms() {
    if (!host.rpcs.IsOpen() && !host.rpcs.Connecting()) host.rpcs.Open(nullptr);
}
void HostRemote::Dir(const std::string& path, std::function<void(int32_t, std::vector<DirEntry>)> done) {
    OpenFiles();
    host.rfsv.Dir(path, std::move(done));
}
void HostRemote::Read(const std::string& path, std::function<void(int32_t, Bytes)> done) {
    OpenFiles();
    host.rfsv.ReadFile(path, std::move(done));
}
void HostRemote::Write(const std::string& path, const Bytes& data, Done done) {
    OpenFiles();
    host.rfsv.WriteFile(path, data, std::move(done));
}
void HostRemote::MakeDir(const std::string& path, Done done) {
    OpenFiles();
    host.rfsv.MakeDir(path, std::move(done));
}
void HostRemote::Delete(const std::string& path, Done done) {
    OpenFiles();
    host.rfsv.Delete(path, std::move(done));
}
void HostRemote::RemoveDir(const std::string& path, Done done) {
    OpenFiles();
    host.rfsv.RemoveDir(path, std::move(done));
}
void HostRemote::Rename(const std::string& from, const std::string& to, Done done) {
    OpenFiles();
    host.rfsv.Rename(from, to, std::move(done));
}
void HostRemote::SetAttributes(const std::string& path, uint32_t set, uint32_t clear, Done done) {
    OpenFiles();
    host.rfsv.SetAttributes(path, set, clear, std::move(done));
}
void HostRemote::SetModified(const std::string& path, uint64_t modified, Done done) {
    OpenFiles();
    host.rfsv.SetModified(path, modified, std::move(done));
}
void HostRemote::DriveInfo(char drive, std::function<void(int32_t, Rfsv32::DriveInfo)> done) {
    OpenFiles();
    host.rfsv.GetDriveInfo(drive, std::move(done));
}
void HostRemote::Exec(const std::string& program, const std::string& arguments, Done done) {
    OpenPrograms();
    host.rpcs.Exec(program, arguments, std::move(done));
}

void HostRemote::Programs(char drive, std::function<void(int32_t, std::vector<Rpcs::Process>)> done) {
    OpenPrograms();
    host.rpcs.QueryDrive(drive, std::move(done));
}
void HostRemote::CommandLine(const std::string& id, std::function<void(int32_t, std::string)> done) {
    OpenPrograms();
    host.rpcs.CommandLine(id, std::move(done));
}
void HostRemote::Stop(const std::string& id, Done done) {
    OpenPrograms();
    host.rpcs.Stop(id, std::move(done));
}

uint64_t JobLimitNs(uint64_t bytes) {
    constexpr uint64_t baseNs = 600000000000ull, mostBytes = 32ull << 20;
    // 4 x 1e9 / 11520 ns a byte.
    constexpr uint64_t perByteNs = 4000000000ull / 11520;
    return baseNs + std::min(bytes, mostBytes) * perByteNs;
}

// ---- Text ----

std::string ErrorText(int32_t status) {
    switch (status) {
        case errNone: return "Done.";
        case errNotFound: return "Not found on the Psion.";
        case -2: return "The Psion had an error.";
        case -4: return "The Psion is out of memory.";
        case -5: return "The Psion doesn't support that.";
        case -6: return "The Psion refused the request.";
        case errAlreadyExists: return "It's already on the Psion.";
        case errPathNotFound: return "That folder isn't on the Psion.";
        case errInUse: return "It's in use on the Psion.";
        case -21: return "The Psion refused it (read-only or in ROM).";
        case -26: return "The Psion's disk is full.";
        case -28: return "That name isn't allowed on the Psion.";
        case errDisconnected: return "The link to the Psion went down.";
        default: return "The Psion answered with error " + std::to_string(status) + ".";
    }
}

std::string Latin1ToUtf8(const std::string& text) {
    std::string out;
    for (unsigned char c : text) {
        if (c < 0x80) {
            out += char(c);
        } else {
            out += char(0xc0 | c >> 6);
            out += char(0x80 | (c & 0x3f));
        }
    }
    return out;
}

std::string Utf8ToLatin1(const std::string& text) {
    std::string out;
    for (size_t i = 0; i < text.size();) {
        const uint8_t c = uint8_t(text[i]);
        uint32_t cp = c;
        size_t need = 0;
        if (c >= 0xc2 && c < 0xe0) need = 1, cp = c & 0x1f;
        else if (c >= 0xe0 && c < 0xf0) need = 2, cp = c & 0x0f;
        else if (c >= 0xf0 && c < 0xf5) need = 3, cp = c & 0x07;
        else if (c >= 0x80) cp = 0xfffd;
        size_t n = 1;
        while (n <= need && i + n < text.size() && (uint8_t(text[i + n]) & 0xc0) == 0x80) {
            cp = cp << 6 | (uint8_t(text[i + n]) & 0x3f);
            n++;
        }
        if (n <= need) cp = 0xfffd;
        i += n;
        out += cp < 0x100 ? char(cp) : '?';
    }
    return out;
}

namespace {

std::string Hex(const std::string& s) {
    static const char digits[] = "0123456789abcdef";
    std::string out;
    for (unsigned char c : s) {
        out += digits[c >> 4];
        out += digits[c & 15];
    }
    return out;
}

bool Unhex(const std::string& s, std::string& out) {
    if (s.size() % 2) return false;
    out.clear();
    for (size_t i = 0; i < s.size(); i += 2) {
        int v = 0;
        for (size_t j = i; j < i + 2; j++) {
            const char c = s[j];
            v <<= 4;
            if (c >= '0' && c <= '9') v |= c - '0';
            else if (c >= 'a' && c <= 'f') v |= c - 'a' + 10;
            else return false;
        }
        out += char(v);
    }
    return true;
}

// The folder part of an EPOC path, with its final backslash.
std::string Parent(const std::string& path) {
    const auto slash = path.rfind('\\');
    return slash == std::string::npos ? std::string() : path.substr(0, slash + 1);
}

std::string Leaf(const std::string& path) {
    const auto slash = path.find_last_of("\\/");
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

// One EPOC name as a host name, or false for one that could leave the folder or isn't a plain name there
// (empty, . or .., a / or NUL, a drive or root).
bool HostName(const std::string& name, fs::path& out) {
    if (name.empty() || name == "." || name == ".." || name.find_first_of(std::string("/\\:\0", 4)) != std::string::npos)
        return false;
    out = fs::u8path(Latin1ToUtf8(name));
    return !out.is_absolute() && !out.has_root_path() && out.has_filename() && out.filename() == out;
}

// A host path for an EPOC path below the drive's root ("System\\Data\\x"). False when a part isn't a safe
// host name (HostName), so nothing outside root is touched.
bool HostPath(const fs::path& root, const std::string& below, fs::path& out) {
    out = root;
    size_t start = 0;
    for (;;) {
        const auto end = below.find('\\', start);
        fs::path part;
        if (!HostName(below.substr(start, end == std::string::npos ? std::string::npos : end - start), part)) return false;
        out /= part;
        if (end == std::string::npos) return true;
        start = end + 1;
    }
}

// Runs steps one after another; each calls next() when done or fail(status, text) to stop.
struct Steps : std::enable_shared_from_this<Steps> {
    std::deque<std::function<void()>> queue;
    std::function<void(JobResult)> done;
    bool finished{false};
    void Next() {
        if (finished) return;
        if (queue.empty()) return Finish({});
        auto step = std::move(queue.front());
        queue.pop_front();
        step();
    }
    void Fail(int32_t status, const std::string& text) { Finish({status, text}); }
    void Finish(JobResult result) {
        if (finished) return;
        finished = true;
        queue.clear();
        auto d = std::move(done);
        if (d) d(std::move(result));
    }
};

struct InstallState {
    Remote& remote;
    char drive;
    std::vector<std::string> written, texts, runs;
    unsigned depth{0};
};

void InstallOne(std::shared_ptr<InstallState> state, std::shared_ptr<Bytes> data, const std::string& sisName,
                std::function<void(JobResult)> done);

void InstallOne(std::shared_ptr<InstallState> state, std::shared_ptr<Bytes> data, const std::string& sisName,
                std::function<void(JobResult)> done) {
    auto sis = std::make_shared<Sis>();
    std::string error;
    if (!sis->Parse(*data, error)) return done({-1, sisName + ": " + error});
    auto steps = std::make_shared<Steps>();
    steps->done = std::move(done);
    for (const SisFile& f : sis->files) {
        // A null record only names a file the program makes later; it has no data to copy.
        if (f.type == SisFile::null) continue;
        const std::string to = Sis::Destination(f, state->drive);
        if (uint64_t(f.offset) + f.length > data->size())
            return steps->Fail(-1, sisName + ": " + f.source + " is missing from the .sis.");
        Bytes body(data->begin() + f.offset, data->begin() + f.offset + f.length);
        switch (f.type) {
            case SisFile::text: {
                std::string t(body.begin(), body.end());
                state->texts.push_back(Latin1ToUtf8(t));
                break;
            }
            case SisFile::component: {
                if (state->depth >= 4) return steps->Fail(-1, sisName + ": embedded .sis files go too deep.");
                auto inner = std::make_shared<Bytes>(std::move(body));
                const std::string innerName = Leaf(f.source);
                steps->queue.push_back([state, inner, innerName, steps] {
                    state->depth++;
                    InstallOne(state, inner, innerName, [state, steps](JobResult r) {
                        state->depth--;
                        if (!r.ok()) return steps->Fail(r.status, r.message);
                        steps->Next();
                    });
                });
                break;
            }
            default: {
                if (to.size() < 3 || to[1] != ':' || to[2] != '\\')
                    return steps->Fail(-1, sisName + ": " + f.source + " has no full destination.");
                auto bytes = std::make_shared<Bytes>(std::move(body));
                steps->queue.push_back([state, to, steps] {
                    state->remote.MakeDir(Parent(to), [steps, to](int32_t s) {
                        if (s != errNone && s != errAlreadyExists)
                            return steps->Fail(s, Latin1ToUtf8(Parent(to)) + ": " + ErrorText(s));
                        steps->Next();
                    });
                });
                steps->queue.push_back([state, to, bytes, steps] {
                    state->remote.Write(to, *bytes, [state, steps, to](int32_t s) {
                        if (s != errNone) return steps->Fail(s, Latin1ToUtf8(to) + ": " + ErrorText(s));
                        state->written.push_back(to);
                        steps->Next();
                    });
                });
                // Run at install (0) or at both install and remove (2); 0x100 asks to wait for it to end.
                if (f.type == SisFile::run && ((f.details & 0xff) == 0 || (f.details & 0xff) == 2))
                    state->runs.push_back(to);
                break;
            }
        }
    }
    // The residual for Add/remove, as the Psion's installer leaves one.
    std::string residualName = sisName.empty() ? "Install.sis" : Utf8ToLatin1(Leaf(sisName));
    if (residualName.size() < 4 || (residualName.compare(residualName.size() - 4, 4, ".sis") != 0 &&
                                    residualName.compare(residualName.size() - 4, 4, ".SIS") != 0))
        residualName += ".sis";
    auto residual = std::make_shared<Bytes>(sis->Residual(*data, state->drive, uint16_t(sis->files.size())));
    if (!residual->empty()) {
        const std::string at = "C:\\System\\Install\\" + residualName;
        steps->queue.push_back([state, steps] {
            state->remote.MakeDir("C:\\System\\Install\\", [steps](int32_t s) {
                if (s != errNone && s != errAlreadyExists) return steps->Fail(s, "C:\\System\\Install: " + ErrorText(s));
                steps->Next();
            });
        });
        steps->queue.push_back([state, steps, residual, at] {
            state->remote.Write(at, *residual, [steps, at](int32_t s) {
                if (s != errNone) return steps->Fail(s, Latin1ToUtf8(at) + ": " + ErrorText(s));
                steps->Next();
            });
        });
    }
    const std::string name = Latin1ToUtf8(sis->name);
    steps->queue.push_back([steps, name, sisName] {
        steps->Finish({errNone, name.empty() ? Leaf(sisName) : name});
    });
    steps->Next();
}

}  // namespace

void InstallSis(Remote& remote, const Bytes& sis, const std::string& sisName, char drive,
                std::function<void(JobResult)> done) {
    auto state = std::make_shared<InstallState>(InstallState{remote, drive, {}, {}, {}, 0});
    auto data = std::make_shared<Bytes>(sis);
    InstallOne(state, data, sisName, [state, done](JobResult r) {
        if (!r.ok()) return done(r);
        // Programs it runs at install go last, once every file is in.
        auto steps = std::make_shared<Steps>();
        const std::string name = r.message;
        steps->done = [state, done, name](JobResult rr) {
            if (!rr.ok()) return done(rr);
            std::string message = name + " installed, " + std::to_string(state->written.size()) +
                                  (state->written.size() == 1 ? " file." : " files.");
            for (const auto& t : state->texts) message += "\n\n" + t;
            done({errNone, message});
        };
        for (const auto& program : state->runs)
            steps->queue.push_back([state, steps, program] {
                state->remote.Exec(program, "", [steps, program](int32_t s) {
                    if (s != errNone) return steps->Fail(s, Latin1ToUtf8(program) + " didn't start: " + ErrorText(s));
                    steps->Next();
                });
            });
        steps->Next();
    });
}

namespace {
struct Launch : std::enable_shared_from_this<Launch> {
    Remote& remote;
    std::vector<std::string> tries;
    std::string app;
    std::function<void(JobResult)> done;
    size_t at{0};
    int32_t last{errNotFound};
    Launch(Remote& remote, std::vector<std::string> tries, std::string app, std::function<void(JobResult)> done)
        : remote(remote), tries(std::move(tries)), app(std::move(app)), done(std::move(done)) {}
    void Try() {
        if (at >= tries.size()) return done({last, app + ": " + ErrorText(last)});
        auto self = shared_from_this();
        remote.Exec(tries[at], "", [self](int32_t s) {
            if (s == errNone) return self->done({errNone, self->app + " started."});
            self->last = s;
            self->at++;
            self->Try();
        });
    }
};
}  // namespace

void LaunchApp(Remote& remote, const std::string& app, std::function<void(JobResult)> done) {
    const std::string name = Utf8ToLatin1(app);
    std::vector<std::string> tries;
    if (name.find('\\') != std::string::npos || name.find(':') != std::string::npos) tries.push_back(name);
    else
        for (const char* drive : {"C", "D", "Z"})
            tries.push_back(std::string(drive) + ":\\System\\Apps\\" + name + "\\" + name + ".app");
    std::make_shared<Launch>(remote, std::move(tries), app, std::move(done))->Try();
}

namespace {
// Writes into a partial folder inside the chosen one and moves backup.txt and the drive's folder up on success,
// so a backup that fails, times out or is dropped leaves the chosen folder as empty as it was.
struct Backup : std::enable_shared_from_this<Backup> {
    Remote& remote;
    std::string top;  // "C:\\"
    fs::path root, partial, files;
    std::ofstream manifest;
    std::deque<std::string> folders{""};  // below the root, each ending in a backslash ("" is the root)
    std::deque<std::pair<std::string, DirEntry>> pending;
    std::vector<std::string> skipped, refused;
    uint64_t count{0}, bytes{0};
    bool finished{false};
    std::function<void(JobResult)> done;
    Backup(Remote& remote) : remote(remote) {}
    ~Backup() {
        if (finished) return;
        manifest.close();
        std::error_code ec;
        fs::remove_all(partial, ec);
    }

    void Finish(JobResult r) {
        if (finished) return;
        finished = true;
        manifest.close();
        if (r.ok() && !manifest) r = {-1, "Couldn't finish backup.txt."};
        std::error_code ec;
        if (r.ok()) {
            fs::rename(partial / "backup.txt", root / "backup.txt", ec);
            if (!ec) fs::rename(files, root / files.filename(), ec);
            if (ec) {
                fs::remove(root / "backup.txt", ec);
                r = {-1, "Couldn't finish the backup folder " + root.u8string() + "."};
            }
        }
        fs::remove_all(partial, ec);
        auto d = std::move(done);
        if (d) d(std::move(r));
    }
    void Step() {
        auto self = shared_from_this();
        if (!pending.empty()) {
            auto item = pending.front();
            pending.pop_front();
            remote.Read(top + item.first, [self, item](int32_t s, Bytes data) { self->Store(item.first, item.second, s, data); });
            return;
        }
        if (!folders.empty()) {
            const std::string below = folders.front();
            folders.pop_front();
            remote.Dir(top + below, [self, below](int32_t s, std::vector<DirEntry> entries) { self->Listed(below, s, entries); });
            return;
        }
        std::string message = "Backed up " + std::to_string(count) + (count == 1 ? " file, " : " files, ") +
                              std::to_string(bytes) + " bytes.";
        if (!skipped.empty()) {
            message += " Skipped, in use on the Psion:";
            for (const auto& s : skipped) message += "\n" + s;
        }
        if (!refused.empty()) {
            message += " Skipped, names the host can't use safely:";
            for (const auto& s : refused) message += "\n" + s;
        }
        Finish({errNone, message});
    }
    void Store(const std::string& below, const DirEntry& entry, int32_t s, const Bytes& data) {
        if (s == errInUse || s == -21) {
            skipped.push_back(Latin1ToUtf8(below));
            return Step();
        }
        if (s != errNone) return Finish({s, Latin1ToUtf8(below) + ": " + ErrorText(s)});
        fs::path out;
        if (!HostPath(files, below, out)) {
            refused.push_back(Latin1ToUtf8(below));
            return Step();
        }
        std::ofstream f(out, std::ios::binary);
        f.write(reinterpret_cast<const char*>(data.data()), std::streamsize(data.size()));
        f.close();
        if (!f) return Finish({-1, "Couldn't write " + out.u8string() + "."});
        char line[96];
        std::snprintf(line, sizeof line, "f\t%x\t%llu\t%zu\t", unsigned(entry.attributes),
                      static_cast<unsigned long long>(entry.modified), data.size());
        manifest << line << Hex(below) << "\n";
        count++;
        bytes += data.size();
        Step();
    }
    void Listed(const std::string& below, int32_t s, const std::vector<DirEntry>& entries) {
        if (s != errNone)
            return Finish({s, (below.empty() ? std::string("The drive") : Latin1ToUtf8(below)) + ": " + ErrorText(s)});
        for (const auto& e : entries) {
            const std::string path = below + e.name;
            fs::path host;
            if (!HostPath(files, path, host)) {
                refused.push_back(Latin1ToUtf8(path));
                continue;
            }
            if (e.attributes & Rfsv32::directory) {
                std::error_code ec;
                fs::create_directories(host, ec);
                if (ec) return Finish({-1, "Couldn't make " + host.u8string() + "."});
                char line[64];
                std::snprintf(line, sizeof line, "d\t%x\t%llu\t", unsigned(e.attributes),
                              static_cast<unsigned long long>(e.modified));
                manifest << line << Hex(path) << "\n";
                folders.push_back(path + "\\");
            } else {
                pending.push_back({path, e});
            }
        }
        Step();
    }
};
}  // namespace

namespace {
struct Closer : std::enable_shared_from_this<Closer> {
    Remote& remote;
    char drive;
    std::function<void(std::function<void(JobResult)>)> job;
    std::function<void(JobResult)> done;
    struct Program {
        std::string id, file, arguments;
    };
    std::vector<Program> programs;
    size_t at{0};
    unsigned polls{0};
    JobResult result;
    std::vector<std::string> notStarted;
    Closer(Remote& remote, char drive) : remote(remote), drive(drive) {}

    void Start() {
        auto self = shared_from_this();
        remote.Programs(drive, [self](int32_t s, std::vector<Rpcs::Process> list) {
            // Without the list (an older Psion) the job runs as things are.
            if (s == errNone)
                for (auto& p : list) self->programs.push_back({p.id, "", p.arguments});
            self->Names();
        });
    }
    void Names() {
        if (at >= programs.size()) {
            at = 0;
            return StopNext();
        }
        auto self = shared_from_this();
        remote.CommandLine(programs[at].id, [self](int32_t s, std::string file) {
            if (s == errNone) self->programs[self->at].file = file;
            self->at++;
            self->Names();
        });
    }
    void StopNext() {
        if (at >= programs.size()) return Poll();
        auto self = shared_from_this();
        remote.Stop(programs[at].id, [self](int32_t) {
            self->at++;
            self->StopNext();
        });
    }
    // Programs take a moment to close: ask again, a few dozen times at most (each a round trip on the link).
    void Poll() {
        auto self = shared_from_this();
        remote.Programs(drive, [self](int32_t s, std::vector<Rpcs::Process> list) {
            bool left = false;
            for (const auto& p : list)
                for (const auto& q : self->programs) left |= p.id == q.id;
            if (s == errNone && left && ++self->polls < 40) return self->Poll();
            // Those still running aren't started a second time after.
            if (s == errNone && left) {
                std::vector<Program> closed;
                for (auto& q : self->programs) {
                    bool running = false;
                    for (const auto& p : list) running |= p.id == q.id;
                    if (!running) closed.push_back(std::move(q));
                }
                self->programs = std::move(closed);
            }
            self->job([self](JobResult r) {
                self->result = std::move(r);
                self->at = 0;
                self->Restart();
            });
        });
    }
    void Restart() {
        if (at >= programs.size()) {
            JobResult r = std::move(result);
            if (!notStarted.empty()) {
                r.message += "\nThese didn't start again:";
                for (const auto& n : notStarted) r.message += "\n" + n;
            }
            auto d = std::move(done);
            return d(std::move(r));
        }
        auto self = shared_from_this();
        const Program& p = programs[at];
        if (p.file.empty()) {
            notStarted.push_back(Latin1ToUtf8(p.id));
            at++;
            return Restart();
        }
        remote.Exec(p.file, p.arguments, [self](int32_t s) {
            if (s != errNone) self->notStarted.push_back(Latin1ToUtf8(self->programs[self->at].id));
            self->at++;
            self->Restart();
        });
    }
};
}  // namespace

void WithProgramsClosed(Remote& remote, char drive, std::function<void(std::function<void(JobResult)>)> job,
                        std::function<void(JobResult)> done) {
    auto c = std::make_shared<Closer>(remote, drive);
    c->job = std::move(job);
    c->done = std::move(done);
    c->Start();
}

namespace {
bool DriveLetter(char drive) { return drive >= 'A' && drive <= 'Z'; }
}  // namespace

void BackupDrive(Remote& remote, char drive, const std::string& folder, std::function<void(JobResult)> done) {
    if (!DriveLetter(drive)) return done({-1, "That isn't a Psion drive."});
    WithProgramsClosed(remote, drive, [&remote, drive, folder](std::function<void(JobResult)> finished) {
        BackupDriveOpen(remote, drive, folder, std::move(finished));
    }, std::move(done));
}

void RestoreDrive(Remote& remote, const std::string& folder, std::function<void(JobResult)> done) {
    std::ifstream manifest(fs::u8path(folder) / "backup.txt", std::ios::binary);
    std::string header;
    std::getline(manifest, header);
    // Not a backup: RestoreDriveOpen says so, with nothing closed.
    if (header.rfind("frond-psion-backup 1 ", 0) != 0 || header.size() != 22 || !DriveLetter(header[21]))
        return RestoreDriveOpen(remote, folder, std::move(done));
    const char drive = header[21];
    WithProgramsClosed(remote, drive, [&remote, folder](std::function<void(JobResult)> finished) {
        RestoreDriveOpen(remote, folder, std::move(finished));
    }, std::move(done));
}

void BackupDriveOpen(Remote& remote, char drive, const std::string& folder, std::function<void(JobResult)> done) {
    if (!DriveLetter(drive)) return done({-1, "That isn't a Psion drive."});
    const fs::path root = fs::u8path(folder);
    std::error_code ec;
    fs::create_directories(root, ec);
    if (ec || !fs::is_directory(root)) return done({-1, "Couldn't make the backup folder " + folder + "."});
    if (!fs::is_empty(root, ec) || ec) return done({-1, "Choose an empty folder for the backup."});
    auto b = std::make_shared<Backup>(remote);
    b->top = std::string(1, drive) + ":\\";
    b->root = root;
    b->partial = root / ".frond-partial";
    b->files = b->partial / std::string(1, drive);
    b->done = std::move(done);
    fs::create_directories(b->files, ec);
    if (!ec) b->manifest.open(b->partial / "backup.txt", std::ios::binary);
    if (!b->manifest || ec) return b->Finish({-1, "Couldn't write the backup folder " + folder + "."});
    b->manifest << "frond-psion-backup 1 " << drive << "\n";
    b->Step();
}

void RestoreDriveOpen(Remote& remote, const std::string& folder, std::function<void(JobResult)> done) {
    const fs::path root = fs::u8path(folder);
    std::ifstream manifest(root / "backup.txt", std::ios::binary);
    std::string header;
    if (!manifest || !std::getline(manifest, header) || header.rfind("frond-psion-backup 1 ", 0) != 0 ||
        header.size() != 22 || header[21] < 'A' || header[21] > 'Z')
        return done({-1, "That folder isn't a Frond backup of a Psion."});
    const char drive = header[21];
    struct Item {
        bool folder;
        uint32_t attributes;
        uint64_t modified;
        std::string path;
    };
    std::vector<Item> items;
    for (std::string line; std::getline(manifest, line);) {
        if (line.empty()) continue;
        std::istringstream in(line);
        std::string type, hexPath;
        Item item{};
        unsigned long long size = 0;
        in >> type >> std::hex >> item.attributes >> std::dec >> item.modified;
        if (type == "f") in >> size;
        in >> hexPath;
        if (!in || (type != "f" && type != "d") || !Unhex(hexPath, item.path) || item.path.empty())
            return done({-1, "backup.txt is damaged."});
        item.folder = type == "d";
        items.push_back(std::move(item));
    }
    const std::string top = std::string(1, drive) + ":\\";
    const fs::path files = root / std::string(1, drive);
    // A name that could reach outside the backup folder (or outside the drive's root on the Psion) is skipped.
    auto refused = std::make_shared<std::vector<std::string>>();
    std::vector<std::pair<Item, fs::path>> safe;
    for (auto& item : items) {
        fs::path host;
        if (HostPath(files, item.path, host)) safe.push_back({std::move(item), std::move(host)});
        else refused->push_back(Latin1ToUtf8(item.path));
    }
    items.clear();
    std::vector<fs::path> hostPaths;
    for (auto& [item, host] : safe) {
        items.push_back(std::move(item));
        hostPaths.push_back(std::move(host));
    }
    auto steps = std::make_shared<Steps>();
    auto skipped = std::make_shared<std::vector<std::string>>();
    auto count = std::make_shared<uint64_t>(0);
    constexpr uint32_t settable = Rfsv32::readOnly | Rfsv32::hidden | Rfsv32::system | Rfsv32::archive;
    // Folders first, then files, then the folders' attributes and times (writing files changes them).
    for (const auto& item : items) {
        if (!item.folder) continue;
        const std::string at = top + item.path;
        steps->queue.push_back([&remote, steps, at] {
            remote.MakeDir(at, [steps, at](int32_t s) {
                if (s != errNone && s != errAlreadyExists) return steps->Fail(s, Latin1ToUtf8(at) + ": " + ErrorText(s));
                steps->Next();
            });
        });
    }
    for (size_t i = 0; i < items.size(); i++) {
        if (items[i].folder) continue;
        const std::string at = top + items[i].path;
        const fs::path from = hostPaths[i];
        const Item it = items[i];
        steps->queue.push_back([&remote, steps, at, from, skipped, it, count] {
            std::ifstream in(from, std::ios::binary);
            auto data = std::make_shared<Bytes>((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            if (!in.good() && !in.eof()) return steps->Fail(-1, "Couldn't read " + from.u8string() + ".");
            // A file the system opens again straight after the write (System.ini) keeps its new time and
            // attributes from the write; that's not a failure.
            auto written = [&remote, steps, at, it, count] {
                ++*count;
                remote.SetModified(at, it.modified, [&remote, steps, at, it](int32_t s2) {
                    if (s2 != errNone && s2 != errInUse) return steps->Fail(s2, Latin1ToUtf8(at) + ": " + ErrorText(s2));
                    remote.SetAttributes(at, it.attributes & settable, ~it.attributes & settable, [steps, at](int32_t s3) {
                        if (s3 != errNone && s3 != errInUse) return steps->Fail(s3, Latin1ToUtf8(at) + ": " + ErrorText(s3));
                        steps->Next();
                    });
                });
            };
            remote.Write(at, *data, [&remote, steps, at, data, skipped, it, written](int32_t s) {
                if (s == errNone) return written();
                if (s == errInUse) {
                    skipped->push_back(Latin1ToUtf8(it.path));
                    return steps->Next();
                }
                if (s != -21) return steps->Fail(s, Latin1ToUtf8(at) + ": " + ErrorText(s));
                // Read-only there: clear the bit and write again, and set it back if the file still won't take it.
                remote.SetAttributes(at, 0, Rfsv32::readOnly, [&remote, steps, at, data, skipped, it, written, s](int32_t c) {
                    if (c != errNone) return steps->Fail(s, Latin1ToUtf8(at) + ": " + ErrorText(s));
                    remote.Write(at, *data, [&remote, steps, at, skipped, it, written](int32_t s2) {
                        if (s2 == errNone) return written();
                        remote.SetAttributes(at, Rfsv32::readOnly, 0, [steps, at, skipped, it, s2](int32_t) {
                            if (s2 != errInUse) return steps->Fail(s2, Latin1ToUtf8(at) + ": " + ErrorText(s2));
                            skipped->push_back(Latin1ToUtf8(it.path));
                            steps->Next();
                        });
                    });
                });
            });
        });
    }
    for (auto item = items.rbegin(); item != items.rend(); ++item) {
        if (!item->folder) continue;
        const std::string at = top + item->path;
        const Item it = *item;
        steps->queue.push_back([&remote, steps, at, it] {
            remote.SetModified(at, it.modified, [&remote, steps, at, it](int32_t) {
                remote.SetAttributes(at, it.attributes & settable, ~it.attributes & settable, [steps](int32_t) { steps->Next(); });
            });
        });
    }
    steps->done = [done, skipped, refused, count](JobResult r) {
        if (!r.ok()) return done(r);
        std::string message = "Restored " + std::to_string(*count) + (*count == 1 ? " file." : " files.");
        if (!skipped->empty()) {
            message += " Skipped, in use on the Psion:";
            for (const auto& s : *skipped) message += "\n" + s;
        }
        if (!refused->empty()) {
            message += " Skipped, names that aren't safe to use:";
            for (const auto& s : *refused) message += "\n" + s;
        }
        done({errNone, message});
    };
    steps->Next();
}

}  // namespace frondPlp
