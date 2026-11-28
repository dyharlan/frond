#include "PlpServices.h"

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

Host::Host(std::function<uint64_t()> clock, const Link::Options& options)
    : link(options), ncp(link), rfsv(ncp), rpcs(ncp), clock(std::move(clock)) {}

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
