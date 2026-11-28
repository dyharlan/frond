#include "PlpNcp.h"

#include <algorithm>

namespace frondPlp {

namespace {
constexpr size_t frameData = 250;
constexpr uint8_t lastPart = 1, morePart = 2;
const char* const rfsvName = "SYS$RFSV";

std::string CString(const Bytes& b, size_t at) {
    std::string s;
    for (size_t i = at; i < b.size() && b[i]; i++) s.push_back(char(b[i]));
    return s;
}
}  // namespace

Ncp::Ncp(Link& link) : link(link) {
    link.deliver = [this](const Bytes& frame) { Receive(frame); };
    link.changed = [this](bool up) {
        if (!up) Reset();
    };
}

void Ncp::Reset() {
    // Every channel goes; their owners hear after the state is clear, so they can connect again later.
    auto gone = std::move(channels);
    channels.clear();
    held.clear();
    pendingSends.clear();
    registering.clear();
    linkChannel = 0;
    linkRemote = -1;
    for (auto& [n, c] : gone) {
        if (!c.open && c.opened)
            c.opened(false);
        else if (c.open && c.closed)
            c.closed();
    }
}

int Ncp::FreeChannel() {
    for (int n = 1; n < 256; n++)
        if (!channels.count(n)) return n;
    return 0;
}

void Ncp::SendControl(uint8_t from, uint8_t type, const Bytes& body) {
    if (traceControl) traceControl(false, type, body);
    Bytes f{0, from, type};
    f.insert(f.end(), body.begin(), body.end());
    link.Send(f);
}

void Ncp::Receive(const Bytes& frame) {
    if (frame.size() < 2) return;
    uint8_t to = frame[0], from = frame[1];
    if (to == 0) {
        if (frame.size() < 3) return;
        Control(from, frame[2], Bytes(frame.begin() + 3, frame.end()));
        return;
    }
    if (frame.size() < 3) return;
    auto it = channels.find(to);
    if (it == channels.end()) return;
    Channel& c = it->second;
    c.partial.insert(c.partial.end(), frame.begin() + 3, frame.end());
    if (frame[2] == lastPart) {
        Bytes message;
        message.swap(c.partial);
        if (c.linkChannel)
            LinkMessage(message);
        else if (c.data)
            c.data(message);
    }
}

void Ncp::Control(uint8_t from, uint8_t type, const Bytes& body) {
    if (traceControl) traceControl(true, type, body);
    switch (type) {
        case ncpInfo: {
            psionVersion = body.empty() ? 0 : body[0];
            if (body.size() >= 5)
                psionTime = uint32_t(body[1]) | uint32_t(body[2]) << 8 | uint32_t(body[3]) << 16 |
                            uint32_t(body[4]) << 24;
            // Answer with the Psion's own version and the PC's clock.
            uint32_t t = hostTime ? hostTime() : 0;
            SendControl(0, ncpInfo, {psionVersion, uint8_t(t), uint8_t(t >> 8), uint8_t(t >> 16), uint8_t(t >> 24)});
            break;
        }
        case connectToServer: {
            std::string name = CString(body, 0);
            if (name == "LINK.*") {
                if (!linkChannel) {
                    linkChannel = FreeChannel();
                    Channel& c = channels[linkChannel];
                    c.linkChannel = true;
                    c.name = "LINK.*";
                }
                SendControl(uint8_t(linkChannel), connectResponse, {from, 0});
                // Our side of the link channel connects to the Psion's LINK.* from the same channel.
                if (linkRemote < 0) ConnectByName(linkChannel, "LINK.*");
            } else {
                // No servers on the PC's end: the file isn't there (E_PSI_FILE_NXIST, -33 as a byte).
                SendControl(0, connectResponse, {from, uint8_t(-33)});
            }
            break;
        }
        case connectResponse: {
            if (body.size() < 2) break;
            int forChannel = body[0];
            auto it = channels.find(forChannel);
            if (it == channels.end()) break;
            Channel& c = it->second;
            if (body[1] != 0) {
                Opened o = c.opened;
                channels.erase(it);
                if (forChannel == linkChannel) linkChannel = 0;
                if (o) o(false);
                break;
            }
            c.remote = from;
            if (c.linkChannel) {
                linkRemote = from;
                if (ready) ready();
            } else {
                c.open = true;
                if (c.opened) c.opened(true);
            }
            break;
        }
        case xoff:
            held[from] = true;
            break;
        case xon: {
            held.erase(from);
            auto waiting = std::move(pendingSends[from]);
            pendingSends.erase(from);
            for (auto& f : waiting) link.Send(f);
            break;
        }
        case channelDisconnect: {
            if (body.empty()) break;
            int local = body[0];
            auto it = channels.find(local);
            if (it == channels.end()) break;
            Opened o = it->second.open ? nullptr : it->second.opened;
            Closed cl = it->second.open ? it->second.closed : nullptr;
            if (local == linkChannel) {
                linkChannel = 0;
                linkRemote = -1;
            }
            channels.erase(it);
            if (o) o(false);
            if (cl) cl();
            break;
        }
        default:
            break;
    }
}

void Ncp::ConnectByName(int channel, const std::string& name) {
    Bytes b(name.begin(), name.end());
    b.push_back(0);
    SendControl(uint8_t(channel), connectToServer, b);
}

int Ncp::Connect(const std::string& server, Opened opened, Data data, Closed closed) {
    if (!Ready()) return 0;
    int n = FreeChannel();
    if (!n) return 0;
    Channel& c = channels[n];
    c.name = server;
    c.opened = std::move(opened);
    c.data = std::move(data);
    c.closed = std::move(closed);
    if (server == rfsvName) {
        ConnectByName(n, server + ".*");
    } else {
        // Register the name through the link channel: [0][serial word][name][0].
        uint16_t serial = registerSerial++;
        registering[serial] = n;
        Bytes m{0, uint8_t(serial), uint8_t(serial >> 8)};
        m.insert(m.end(), server.begin(), server.end());
        m.push_back(0);
        Send(linkChannel, m);
    }
    return n;
}

void Ncp::LinkMessage(const Bytes& m) {
    // The register answer: [1][serial word][result word][word][name], or only the first five on a failure
    // (EPOC's error, such as when the server's .RSY isn't installed).
    if (m.size() < 5 || m[0] != 1) return;
    uint16_t serial = uint16_t(m[1] | m[2] << 8);
    uint16_t result = uint16_t(m[3] | m[4] << 8);
    auto it = registering.find(serial);
    if (it == registering.end()) return;
    int n = it->second;
    registering.erase(it);
    auto c = channels.find(n);
    if (c == channels.end()) return;
    if (result != 0 || m.size() < 7) {
        Opened o = c->second.opened;
        channels.erase(c);
        if (o) o(false);
        return;
    }
    std::string name = CString(m, 7);
    if (name.size() < 4) name += ".*";
    ConnectByName(n, name);
}

bool Ncp::Send(int channel, const Bytes& message) {
    auto it = channels.find(channel);
    if (it == channels.end()) return false;
    Channel& c = it->second;
    int remote = c.linkChannel ? linkRemote : c.remote;
    if (remote < 0) return false;
    size_t at = 0;
    do {
        size_t n = std::min(frameData, message.size() - at);
        Bytes f{uint8_t(remote), uint8_t(channel), uint8_t(at + n < message.size() ? morePart : lastPart)};
        f.insert(f.end(), message.begin() + at, message.begin() + at + n);
        at += n;
        if (held.count(remote))
            pendingSends[remote].push_back(std::move(f));
        else
            link.Send(f);
    } while (at < message.size());
    return true;
}

void Ncp::Close(int channel) {
    auto it = channels.find(channel);
    if (it == channels.end()) return;
    if (it->second.remote >= 0) SendControl(uint8_t(channel), channelDisconnect, {uint8_t(it->second.remote)});
    channels.erase(it);
}

bool Ncp::Open(int channel) const {
    auto it = channels.find(channel);
    return it != channels.end() && it->second.open;
}

}  // namespace frondPlp
