#include "PlpServices.h"

#include <algorithm>
#include <memory>

namespace frondPlp {

void PutU16(Bytes& b, uint16_t v) {
    b.push_back(uint8_t(v));
    b.push_back(uint8_t(v >> 8));
}

void PutU32(Bytes& b, uint32_t v) {
    for (int i = 0; i < 4; i++) b.push_back(uint8_t(v >> (8 * i)));
}

uint16_t GetU16(const Bytes& b, size_t at) { return at + 2 <= b.size() ? uint16_t(b[at] | b[at + 1] << 8) : 0; }

uint32_t GetU32(const Bytes& b, size_t at) {
    if (at + 4 > b.size()) return 0;
    return uint32_t(b[at]) | uint32_t(b[at + 1]) << 8 | uint32_t(b[at + 2]) << 16 | uint32_t(b[at + 3]) << 24;
}

namespace {
void PutName(Bytes& b, const std::string& name) {
    PutU16(b, uint16_t(name.size()));
    b.insert(b.end(), name.begin(), name.end());
}
}  // namespace

void Server::Open(std::function<void(bool)> done) {
    if (IsOpen()) {
        if (done) done(true);
        return;
    }
    channel = ncp.Connect(
        name,
        [this, done](bool ok) {
            if (!ok) {
                channel = 0;
                Fail();
            }
            if (done) done(ok);
            if (ok) Next();
        },
        [this](const Bytes& m) { Answer(m); },
        [this] {
            // The link went or the Psion closed the channel: what was asked fails, Open works again.
            channel = 0;
            Fail();
        });
    if (!channel && done) done(false);
}

void Server::Close() {
    if (channel) ncp.Close(channel);
    channel = 0;
    Fail();
}

void Server::Queue(Bytes request, Reply reply) {
    pending.push_back({std::move(request), std::move(reply)});
    Next();
}

void Server::Next() {
    if (busy || pending.empty() || !IsOpen()) return;
    busy = true;
    ncp.Send(channel, pending.front().request);
}

void Server::Fail() {
    busy = false;
    // Requests the replies make while the channel is gone (closing a handle) fail too: their handles belong
    // to the old link.
    while (!pending.empty() && !IsOpen()) {
        auto waiting = std::move(pending);
        pending.clear();
        for (auto& p : waiting)
            if (p.reply) p.reply(errDisconnected, {});
    }
}

void Rfsv32::Request(uint16_t command, const Bytes& arguments, Reply reply) {
    Bytes b;
    PutU16(b, command);
    PutU16(b, operation++);
    b.insert(b.end(), arguments.begin(), arguments.end());
    Queue(std::move(b), std::move(reply));
}

void Rfsv32::Answer(const Bytes& m) {
    if (!busy || pending.empty()) return;
    // A reply for another request (a late one from before) is dropped.
    if (m.size() < 4 || GetU16(m, 2) != GetU16(pending.front().request, 2)) return;
    Pending p = std::move(pending.front());
    pending.pop_front();
    busy = false;
    int32_t status = errDisconnected;
    Bytes data;
    if (m.size() >= 8 && GetU16(m, 0) == 0x11) {
        status = int32_t(GetU32(m, 4));
        data.assign(m.begin() + 8, m.end());
    }
    if (p.reply) p.reply(status, data);
    Next();
}

void Rfsv32::DriveList(std::function<void(int32_t, uint32_t)> done) {
    Request(getDriveList, {}, [done](int32_t status, const Bytes& d) {
        uint32_t bits = 0;
        if (status == errNone && d.size() == 26)
            for (int i = 0; i < 26; i++)
                if (d[i]) bits |= 1u << i;
        done(status, bits);
    });
}

std::vector<DirEntry> Rfsv32::ParseDir(const Bytes& d) {
    std::vector<DirEntry> out;
    size_t at = 0;
    while (at + 36 <= d.size()) {
        uint32_t shortLen = GetU32(d, at), longLen = GetU32(d, at + 32);
        DirEntry e;
        e.attributes = GetU32(d, at + 4);
        e.size = GetU32(d, at + 8);
        e.modified = uint64_t(GetU32(d, at + 12)) | uint64_t(GetU32(d, at + 16)) << 32;
        for (int i = 0; i < 3; i++) e.uid[i] = GetU32(d, at + 20 + 4 * i);
        size_t n = at + 36;
        if (n + longLen > d.size()) break;
        e.name.assign(d.begin() + n, d.begin() + n + longLen);
        n += longLen;
        n = (n + 3) & ~size_t(3);
        n += shortLen;
        n = (n + 3) & ~size_t(3);
        out.push_back(std::move(e));
        at = n;
    }
    return out;
}

void Rfsv32::Dir(const std::string& path, std::function<void(int32_t, std::vector<DirEntry>)> done) {
    Bytes a;
    // Hidden, system and folders as well as plain files, with their UIDs.
    PutU32(a, hidden | system | directory | 0x10000000);
    PutName(a, path);
    Request(openDir, a, [this, done](int32_t status, const Bytes& d) {
        if (status != errNone || d.size() < 4) {
            done(status, {});
            return;
        }
        uint32_t handle = GetU32(d, 0);
        auto entries = std::make_shared<std::vector<DirEntry>>();
        auto step = std::make_shared<std::function<void()>>();
        *step = [this, handle, entries, step, done] {
            Bytes h;
            PutU32(h, handle);
            Request(readDir, h, [this, handle, entries, step, done](int32_t s, const Bytes& r) {
                if (s == errNone) {
                    auto more = ParseDir(r);
                    entries->insert(entries->end(), more.begin(), more.end());
                    (*step)();
                    return;
                }
                Bytes c;
                PutU32(c, handle);
                Request(closeHandle, c, [](int32_t, const Bytes&) {});
                done(s == errEof ? errNone : s, std::move(*entries));
                *step = nullptr;
            });
        };
        (*step)();
    });
}

void Rfsv32::ReadFile(const std::string& path, std::function<void(int32_t, Bytes)> done) {
    Bytes a;
    PutU32(a, shareReaders);
    PutName(a, path);
    Request(openFile, a, [this, done](int32_t status, const Bytes& d) {
        if (status != errNone || d.size() < 4) {
            done(status, {});
            return;
        }
        uint32_t handle = GetU32(d, 0);
        auto data = std::make_shared<Bytes>();
        auto step = std::make_shared<std::function<void()>>();
        *step = [this, handle, data, step, done] {
            Bytes r;
            PutU32(r, handle);
            PutU32(r, readChunk);
            Request(readFile, r, [this, handle, data, step, done](int32_t s, const Bytes& chunk) {
                if (s == errNone && !chunk.empty()) {
                    data->insert(data->end(), chunk.begin(), chunk.end());
                    (*step)();
                    return;
                }
                Bytes c;
                PutU32(c, handle);
                Request(closeHandle, c, [](int32_t, const Bytes&) {});
                done(s == errEof ? errNone : s, std::move(*data));
                *step = nullptr;
            });
        };
        (*step)();
    });
}

void Rfsv32::WriteFile(const std::string& path, const Bytes& bytes, std::function<void(int32_t)> done) {
    Bytes a;
    PutU32(a, readWrite);
    PutName(a, path);
    auto data = std::make_shared<Bytes>(bytes);
    Request(replaceFile, a, [this, data, done](int32_t status, const Bytes& d) {
        if (status != errNone || d.size() < 4) {
            done(status);
            return;
        }
        uint32_t handle = GetU32(d, 0);
        auto at = std::make_shared<size_t>(0);
        auto step = std::make_shared<std::function<void()>>();
        *step = [this, handle, data, at, step, done] {
            size_t n = std::min<size_t>(readChunk, data->size() - *at);
            if (n == 0) {
                Bytes c;
                PutU32(c, handle);
                Request(closeHandle, c, [done](int32_t s, const Bytes&) { done(s); });
                *step = nullptr;
                return;
            }
            Bytes w;
            PutU32(w, handle);
            w.insert(w.end(), data->begin() + *at, data->begin() + *at + n);
            *at += n;
            Request(writeFile, w, [this, handle, step, done](int32_t s, const Bytes&) {
                if (s != errNone) {
                    Bytes c;
                    PutU32(c, handle);
                    Request(closeHandle, c, [](int32_t, const Bytes&) {});
                    done(s);
                    *step = nullptr;
                    return;
                }
                (*step)();
            });
        };
        (*step)();
    });
}

void Rfsv32::Delete(const std::string& path, std::function<void(int32_t)> done) {
    Bytes a;
    PutName(a, path);
    Request(deleteFile, a, [done](int32_t s, const Bytes&) { done(s); });
}

void Rfsv32::MakeDir(const std::string& path, std::function<void(int32_t)> done) {
    std::string p = path;
    if (p.empty() || p.back() != '\\') p += '\\';
    Bytes a;
    PutName(a, p);
    Request(mkDirAll, a, [done](int32_t s, const Bytes&) { done(s); });
}

void Rfsv32::RemoveDir(const std::string& path, std::function<void(int32_t)> done) {
    std::string p = path;
    if (p.empty() || p.back() != '\\') p += '\\';
    Bytes a;
    PutName(a, p);
    Request(rmDir, a, [done](int32_t s, const Bytes&) { done(s); });
}

void Rfsv32::Rename(const std::string& from, const std::string& to, std::function<void(int32_t)> done) {
    Bytes a;
    PutName(a, from);
    PutName(a, to);
    Request(renameFile, a, [done](int32_t s, const Bytes&) { done(s); });
}

void Rfsv32::SetAttributes(const std::string& path, uint32_t set, uint32_t clear, std::function<void(int32_t)> done) {
    Bytes a;
    PutU32(a, set);
    PutU32(a, clear);
    PutName(a, path);
    Request(setAtt, a, [done](int32_t s, const Bytes&) { done(s); });
}

void Rfsv32::SetModified(const std::string& path, uint64_t modified, std::function<void(int32_t)> done) {
    Bytes a;
    PutU32(a, uint32_t(modified));
    PutU32(a, uint32_t(modified >> 32));
    PutName(a, path);
    Request(setModified, a, [done](int32_t s, const Bytes&) { done(s); });
}

void Rfsv32::GetDriveInfo(char drive, std::function<void(int32_t, DriveInfo)> done) {
    Bytes a;
    const char upper = drive >= 'a' && drive <= 'z' ? char(drive - 32) : drive;
    PutU32(a, uint32_t(upper - 'A'));
    Request(driveInfo, a, [done](int32_t s, const Bytes& d) {
        DriveInfo info;
        if (s == errNone && d.size() >= 40) {
            info.mediaType = GetU32(d, 0);
            info.size = uint64_t(GetU32(d, 20)) | uint64_t(GetU32(d, 24)) << 32;
            info.free = uint64_t(GetU32(d, 28)) | uint64_t(GetU32(d, 32)) << 32;
            for (size_t i = 40; i < d.size() && d[i]; i++) info.name.push_back(char(d[i]));
        } else if (s == errNone) {
            s = -1;
        }
        done(s, info);
    });
}

void Rpcs::Request(uint8_t command, const Bytes& arguments, Reply reply) {
    Bytes b{command};
    b.insert(b.end(), arguments.begin(), arguments.end());
    Queue(std::move(b), std::move(reply));
}

void Rpcs::Answer(const Bytes& m) {
    if (!busy || pending.empty()) return;
    Pending p = std::move(pending.front());
    pending.pop_front();
    busy = false;
    int32_t status = m.empty() ? errDisconnected : int32_t(int8_t(m[0]));
    Bytes data;
    if (!m.empty()) data.assign(m.begin() + 1, m.end());
    if (p.reply) p.reply(status, data);
    Next();
}

void Rpcs::GetMachineInfo(std::function<void(int32_t, MachineInfo)> done) {
    Request(getMachineInfo, {}, [done](int32_t status, const Bytes& d) {
        MachineInfo mi;
        if (status == errNone && d.size() == 256) {
            mi.type = GetU32(d, 0);
            mi.romMajor = d[4];
            mi.romMinor = d[5];
            mi.romBuild = GetU16(d, 6);
            for (size_t i = 16; i < 32 && d[i]; i++) mi.name.push_back(char(d[i]));
            mi.uid = uint64_t(GetU32(d, 44)) << 32 | GetU32(d, 40);
            mi.country = GetU32(d, 56);
            mi.ramSize = GetU32(d, 136);
            mi.romSize = GetU32(d, 140);
            mi.ramFree = GetU32(d, 148);
        } else if (status == errNone) {
            status = -1;
        }
        done(status, mi);
    });
}

void Rpcs::Exec(const std::string& program, const std::string& arguments, std::function<void(int32_t)> done) {
    // The program's name padded with zeros to 128 bytes, then the tail's length with its leading space, the
    // space and the tail ended by a zero.
    Bytes a(program.begin(), program.end());
    a.resize(std::max<size_t>(a.size() + 1, 128), 0);
    a.push_back(uint8_t(arguments.size() + 1));
    a.push_back(' ');
    a.insert(a.end(), arguments.begin(), arguments.end());
    a.push_back(0);
    Request(execProgram, a, [done](int32_t s, const Bytes&) { done(s); });
}

namespace {
// A zero-ended string from at, moving at past it; false without the zero.
bool TakeString(const Bytes& d, size_t& at, std::string& out) {
    const auto end = std::find(d.begin() + std::min(at, d.size()), d.end(), uint8_t(0));
    if (end == d.end()) return false;
    out.assign(d.begin() + at, end);
    at = size_t(end - d.begin()) + 1;
    return true;
}
}  // namespace

void Rpcs::QueryDrive(char drive, std::function<void(int32_t, std::vector<Process>)> done) {
    Request(queryDrive, {uint8_t(drive)}, [done](int32_t status, const Bytes& d) {
        // This reply has its status last: put the message back together and read that.
        if (status == errDisconnected && d.empty()) return done(status, {});
        Bytes m{uint8_t(status)};
        m.insert(m.end(), d.begin(), d.end());
        const int32_t last = int32_t(int8_t(m.back()));
        m.pop_back();
        std::vector<Process> list;
        size_t at = 0;
        Process p;
        while (last == errNone && at < m.size() && TakeString(m, at, p.id) && TakeString(m, at, p.arguments))
            list.push_back(p);
        done(last, std::move(list));
    });
}

void Rpcs::CommandLine(const std::string& id, std::function<void(int32_t, std::string)> done) {
    Bytes a(id.begin(), id.end());
    a.push_back(0);
    Request(getCommandLine, a, [done](int32_t status, const Bytes& d) {
        std::string line;
        size_t at = 0;
        if (status == errNone && !TakeString(d, at, line)) line.assign(d.begin(), d.end());
        done(status, line);
    });
}

void Rpcs::Stop(const std::string& id, std::function<void(int32_t)> done) {
    Bytes a(id.begin(), id.end());
    a.push_back(0);
    Request(stopProgram, a, [done](int32_t status, const Bytes&) { done(status); });
}

void Rpcs::GetOwnerInfo(std::function<void(int32_t, std::vector<std::string>)> done) {
    Request(getOwnerInfo, {}, [done](int32_t status, const Bytes& d) {
        std::vector<std::string> lines;
        if (status == errNone) {
            // Lines separated by 0x06.
            std::string line;
            for (uint8_t c : d) {
                if (c == 0) break;
                if (c == 6) {
                    lines.push_back(line);
                    line.clear();
                } else {
                    line.push_back(char(c));
                }
            }
            lines.push_back(line);
        }
        done(status, lines);
    });
}

namespace {
constexpr uint8_t clipInit = 0x00, clipListen = 0x04, clipNotify = 0x08;
}

void Rclip::Open(std::function<void(bool)> done) {
    if (ready || channel) {
        if (done) done(ready);
        return;
    }
    opening = std::move(done);
    channel = ncp.Connect(
        "CLIPSVR.RSY",
        [this](bool ok) {
            if (!ok) {
                channel = 0;
                auto o = std::move(opening);
                opening = nullptr;
                if (o) o(false);
                return;
            }
            ncp.Send(channel, {clipInit, 0x00, 0x01});
        },
        [this](const Bytes& m) { Answer(m); }, [this] { Lost(); });
    if (!channel) {
        auto o = std::move(opening);
        opening = nullptr;
        if (o) o(false);
    }
}

void Rclip::Answer(const Bytes& m) {
    if (m.size() == 3 && m[0] == clipInit && opening) {
        ready = m[1] == 0x00 && m[2] == 0x01;
        auto o = std::move(opening);
        opening = nullptr;
        if (ready) ncp.Send(channel, {clipListen});
        if (o) o(ready);
    } else if (m.size() == 1 && m[0] == 0x00 && ready) {
        // Listen answered: the clipboard changed. Listen again first, so a change while the PC reads isn't lost.
        ncp.Send(channel, {clipListen});
        if (changed) changed();
    } else if (m.size() == 1 && m[0] == clipNotify && notifying) {
        auto n = std::move(notifying);
        notifying = nullptr;
        n(true);
    }
}

bool Rclip::Notify(std::function<void(bool)> done) {
    if (!ready || notifying) return false;
    notifying = done ? std::move(done) : [](bool) {};
    ncp.Send(channel, {clipNotify, 0x00});
    return true;
}

void Rclip::Lost() {
    channel = 0;
    ready = false;
    auto o = std::move(opening);
    auto n = std::move(notifying);
    opening = notifying = nullptr;
    if (o) o(false);
    if (n) n(false);
}

void Rclip::Close() {
    if (channel) ncp.Close(channel);
    Lost();
}

namespace {
// The clipboard store's UIDs and their checksum, and the plain text section's type.
constexpr uint32_t clipUid0 = 0x10000037, clipUid1 = 0x1000003b, clipUidCheck = 0x4739d53b, clipText = 0x10000033;

uint32_t U32(const Bytes& b, size_t at) { return uint32_t(b[at] | b[at + 1] << 8 | b[at + 2] << 16 | uint32_t(b[at + 3]) << 24); }
void Put32(Bytes& b, uint32_t v) {
    for (int i = 0; i < 4; i++) b.push_back(uint8_t(v >> 8 * i));
}
}  // namespace

std::string ClipboardText(const Bytes& f) {
    if (f.size() < 0x15 || U32(f, 0) != clipUid0 || U32(f, 4) != clipUid1 || U32(f, 8) != 0 ||
        U32(f, 12) != clipUidCheck)
        return {};
    const size_t table = U32(f, 16);
    if (table >= f.size()) return {};
    // The section table: a byte giving its length in words, then type and offset pairs.
    const size_t words = f[table];
    std::string out;
    for (size_t i = 0; i + 1 < words && table + 1 + 4 * (i + 2) <= f.size(); i += 2) {
        if (U32(f, table + 1 + 4 * i) != clipText) continue;
        const size_t at = U32(f, table + 1 + 4 * i + 4);
        if (at + 4 > f.size()) continue;
        const size_t length = std::min<size_t>(U32(f, at), f.size() - at - 4);
        for (size_t j = 0; j < length; j++) {
            const uint8_t c = f[at + 4 + j];
            switch (c) {
                case 0: j = length; break;
                case 6: case 7: out += '\n'; break;
                case 8: out += '\f'; break;
                case 9: case 10: out += '\t'; break;
                case 11: out += '-'; break;
                case 12: break;  // a potential hyphen
                case 15: case 16: out += ' '; break;
                default:
                    if (c < 0x80) {
                        if (c >= 0x20) out += char(c);
                    } else {
                        out += char(0xc0 | c >> 6);
                        out += char(0x80 | (c & 0x3f));
                    }
            }
        }
    }
    return out;
}

Bytes ClipboardFile(const std::string& text) {
    std::string latin;
    for (size_t i = 0; i < text.size();) {
        // UTF-8 in; a bad or cut short sequence is one '?' (cp 0xfffd), as is anything past Latin-1.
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
        if (cp == '\r') continue;
        if (cp == '\n') latin += char(6);
        else if (cp == '\f') latin += char(8);
        else if (cp == '\t') latin += char(9);
        else if (cp < 0x20) continue;
        else latin += cp < 0x100 ? char(cp) : '?';
    }
    Bytes f;
    Put32(f, clipUid0);
    Put32(f, clipUid1);
    Put32(f, 0);
    Put32(f, clipUidCheck);
    Put32(f, 0x14);
    f.push_back(2);
    Put32(f, clipText);
    Put32(f, 0x1d);
    Put32(f, uint32_t(latin.size()));
    f.insert(f.end(), latin.begin(), latin.end());
    f.push_back(0);  // Word wants it ended
    return f;
}

void Wprt::Init(std::function<void(bool)> done) {
    Queue({init, 2, 0}, [done](int32_t s, const Bytes& m) {
        if (done) done(s == errNone && m.size() == 3 && m[0] == 0 && m[1] == 2 && m[2] == 0);
    });
}

void Wprt::Get(Reply done) { Queue({get}, std::move(done)); }

void Wprt::Cancel(Reply done) { Queue({cancel}, std::move(done)); }

bool Wprt::Cancelled(const Bytes& p) {
    static const uint8_t mark[15] = {0x2a, 0x2a, 0x09, 0, 0, 0, 0x82, 0x2e, 0, 0, 0xc6, 0x41, 0, 0, 0};
    return p.size() == 15 && std::equal(p.begin(), p.end(), mark);
}

void Wprt::Answer(const Bytes& m) {
    if (!busy || pending.empty()) return;
    Pending p = std::move(pending.front());
    pending.pop_front();
    busy = false;
    if (p.reply) p.reply(errNone, m);
    Next();
}

Host::Host(std::function<uint64_t()> clock, const Link::Options& options)
    : link(options), ncp(link), rfsv(ncp), rpcs(ncp), rclip(ncp), wprt(ncp), clock(std::move(clock)) {}

uint_fast16_t Host::ReadByte(void* p) {
    auto* h = static_cast<Host*>(p);
    h->Service();
    uint8_t b;
    return h->link.NextByte(b) ? b : 0x100;
}

void Host::WriteByte(uint_fast16_t byte, void* p) {
    auto* h = static_cast<Host*>(p);
    h->link.Receive(uint8_t(byte), h->clock());
}

bool Host::HasBytes(void* p) { return static_cast<Host*>(p)->link.Pending(); }

}  // namespace frondPlp
