#ifndef FROND_PLP_NCP_H
#define FROND_PLP_NCP_H

// NCP, the channel layer of the Psion Link Protocol, over a Link. The PC's end, as EPOC Release 5 machines
// speak it; facts from plptools (ncpd, GPL-2.0, read for the protocol only).
//
// Each link data frame is [to channel][from channel][1 last, 2 more to come][up to 250 bytes]; channel 0
// carries control messages, [0][from channel][type][data]. The Psion opens with NCP_INFO (protocol 6 and its
// clock) and a connect to the PC's "LINK.*"; the PC answers both and connects to the Psion's "LINK.*" in
// turn. Clients then connect to the Psion's servers by name: "SYS$RFSV.*" straight away, others after
// registering the name through the link channel, which answers with the name to connect to.

#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <string>

#include "PlpLink.h"

namespace frondPlp {

class Ncp {
   public:
    // On the PC's end the link's deliver and changed hooks are taken.
    explicit Ncp(Link& link);

    // NCP_INFO's answer carries the PC's clock in seconds since 1970; the Psion only compares it. Fixed
    // for runs that have to repeat.
    std::function<uint32_t()> hostTime;

    // Both link channels are up: clients can connect.
    bool Ready() const { return linkChannel != 0 && linkRemote >= 0; }
    std::function<void()> ready;

    // Opens a channel to the Psion's server. Names other than SYS$RFSV are registered first. opened runs
    // once with the outcome; data runs with each whole message; closed runs if an open channel goes with the
    // link or the Psion closes it (not after Close).
    using Opened = std::function<void(bool ok)>;
    using Data = std::function<void(const Bytes&)>;
    using Closed = std::function<void()>;
    int Connect(const std::string& server, Opened opened, Data data, Closed closed = nullptr);
    // A message on an open channel, split into frames of up to 250 bytes.
    bool Send(int channel, const Bytes& message);
    void Close(int channel);
    bool Open(int channel) const;

    // The guest's clock from its NCP_INFO, 0 before.
    uint32_t PsionTime() const { return psionTime; }
    uint8_t PsionVersion() const { return psionVersion; }

    // Every control message with its direction, for logs.
    std::function<void(bool fromPsion, uint8_t type, const Bytes& body)> traceControl;

   private:
    enum ControlType : uint8_t {
        xoff = 1, xon = 2, connectToServer = 3, connectResponse = 4, channelClosed = 5, ncpInfo = 6,
        channelDisconnect = 7, ncpEnd = 8
    };
    struct Channel {
        int remote{-1};
        std::string name;
        bool open{false}, linkChannel{false};
        Opened opened;
        Data data;
        Closed closed;
        Bytes partial;
    };
    void Receive(const Bytes& frame);
    void Control(uint8_t from, uint8_t type, const Bytes& body);
    void SendControl(uint8_t from, uint8_t type, const Bytes& body);
    void LinkMessage(const Bytes& message);
    void ConnectByName(int channel, const std::string& name);
    void Reset();
    int FreeChannel();

    Link& link;
    std::map<int, Channel> channels;
    std::map<int, bool> held;  // the Psion's XOFF, by its channel
    std::map<int, std::deque<Bytes>> pendingSends;  // frames held by an XOFF
    std::map<uint16_t, int> registering;  // serial number to channel
    uint16_t registerSerial{0x1234};
    int linkChannel{0}, linkRemote{-1};
    uint32_t psionTime{0};
    uint8_t psionVersion{0};
    friend class Host;
};

}  // namespace frondPlp

#endif
