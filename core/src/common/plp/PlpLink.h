#ifndef FROND_PLP_LINK_H
#define FROND_PLP_LINK_H

// The Psion Link Protocol's link layer, the PC's end, as EPOC Release 5 machines speak it over a serial line.
// Facts from plptools (ncpd's link and data link, GPL-2.0, read for the protocol only) and from the Revo's own
// replies.
//
// A frame on the wire: SYN DLE STX, the payload with DLE sent as DLE DLE and ETX as DLE EOT, DLE ETX, then
// the CRC-16 (polynomial 0x1021, starting at 0, high byte first) of the payload as it was before stuffing.
// The payload's first byte is the type in its high nibble (0x00 ack, 0x10 disconnect, 0x20 connect, 0x30
// data) and the sequence number in its low one. With bit 3 set the number is extended: the next byte holds
// its bits 3-10, so it counts to 0x7ff.
//
// Connecting: the PC sends a connect with sequence 1 (0x21); EPOC answers a connect with sequence 4 and a
// 4-byte magic number, which the PC acks with sequence 0. Data then runs from sequence 1 each way, each frame
// acked with its own number, up to 8 waiting for their acks. All on the caller's clock (guest nanoseconds):
// the caller feeds bytes in with Receive, takes bytes out with NextByte and calls Service for the resends.

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <string>
#include <vector>

namespace frondPlp {

using Bytes = std::vector<uint8_t>;

uint16_t Crc16(const uint8_t* data, size_t size, uint16_t crc = 0);

// The payload as a frame on the wire; epoc stuffs ETX as DLE EOT (EPOC's side does, SIBO's doesn't).
void EncodeFrame(const Bytes& payload, bool epoc, Bytes& out);

// Frames out of a byte stream. Bytes outside a frame are skipped; a frame whose CRC doesn't match, one longer
// than maxFrame or one cut short by a new SYN DLE STX is dropped and counted.
class FrameDecoder {
   public:
    // EPOC's longest is an NCP frame of 250 bytes and its headers; this leaves room.
    static constexpr size_t maxFrame = 1024;
    // True when byte ends a good frame, then in Frame().
    bool Feed(uint8_t byte);
    const Bytes& Frame() const { return frame; }
    uint64_t BadFrames() const { return bad; }
    void Reset() { state = State::hunt; frame.clear(); }

   private:
    enum class State { hunt, dle, stx, body, bodyDle, crcHigh, crcLow };
    State state{State::hunt};
    Bytes frame;
    uint16_t crc{0}, received{0};
    uint64_t bad{0};
};

class Link {
   public:
    enum class State { idle, connecting, up, down };
    static constexpr unsigned window = 8;
    static constexpr uint16_t seqMask = 0x7ff;

    struct Options {
        // A frame not acked in this long goes again, up to retries times, then the link is down.
        uint64_t resendNs = 1000000000;
        unsigned retries = 8;
        // The connect is sent this often until EPOC answers.
        uint64_t connectEveryNs = 1000000000;
    };
    Link() = default;
    explicit Link(const Options& options) : options(options) {}

    // Starts (or starts again) connecting at now.
    void Start(uint64_t now);
    // Sends a disconnect and goes down.
    void Stop();
    State GetState() const { return state; }
    bool Up() const { return state == State::up; }

    // A byte from the Psion at now.
    void Receive(uint8_t byte, uint64_t now);
    // A byte for the Psion, false with none waiting.
    bool NextByte(uint8_t& out);
    bool Pending() const { return !wire.empty(); }
    // Resends and the connect at their time.
    void Service(uint64_t now);
    // The next time Service has work, UINT64_MAX with none.
    uint64_t NextServiceNs() const;

    // A data frame's payload (an NCP frame); queued while the window is full or the link isn't up yet.
    void Send(const Bytes& payload, uint64_t now);
    // At the last time the link was given.
    void Send(const Bytes& payload) { Send(payload, clock); }
    uint64_t Time() const { return clock; }
    // Data frames that came in, in order, once each.
    std::function<void(const Bytes&)> deliver;
    // The link came up or went down.
    std::function<void(bool up)> changed;

    struct Counters {
        uint64_t framesIn{}, framesOut{}, resends{}, duplicates{}, badFrames{};
    };
    Counters GetCounters() const;
    // Each frame's payload with its direction, for logs and recorded exchanges (null for none).
    std::function<void(bool fromPsion, const Bytes& payload)> trace;

   private:
    struct Waiting {
        uint16_t seq;
        Bytes payload;
        uint64_t sentAt;
        unsigned tries;
    };
    void Frame(const Bytes& payload);
    void SendAck(uint16_t seq);
    void SendData(uint16_t seq, const Bytes& data, uint64_t now);
    void Pump(uint64_t now);
    void Handle(const Bytes& frame, uint64_t now);
    void Down();

    Options options{};
    State state{State::idle};
    FrameDecoder decoder;
    std::deque<uint8_t> wire;
    std::deque<Bytes> queued;
    std::deque<Waiting> waiting;
    uint16_t txSeq{1}, rxSeq{0};
    uint64_t connectAt{0}, clock{0};
    Counters counters{};
};

}  // namespace frondPlp

#endif
