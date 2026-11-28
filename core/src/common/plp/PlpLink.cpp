#include "PlpLink.h"

#include <cstdint>

namespace frondPlp {

namespace {
constexpr uint8_t syn = 0x16, dle = 0x10, stx = 0x02, etx = 0x03, eot = 0x04;
constexpr uint8_t typeAck = 0x00, typeDisconnect = 0x10, typeConnect = 0x20, typeData = 0x30;

// The link header: type and sequence, extended past 7.
void PutHeader(Bytes& out, uint8_t type, uint16_t seq) {
    seq &= Link::seqMask;
    if (seq > 7) {
        out.push_back(type | 8 | (seq & 7));
        out.push_back(uint8_t(seq >> 3));
    } else {
        out.push_back(type | seq);
    }
}
}  // namespace

uint16_t Crc16(const uint8_t* data, size_t size, uint16_t crc) {
    for (size_t i = 0; i < size; i++) {
        crc ^= uint16_t(data[i]) << 8;
        for (int bit = 0; bit < 8; bit++) crc = (crc & 0x8000) ? uint16_t((crc << 1) ^ 0x1021) : uint16_t(crc << 1);
    }
    return crc;
}

void EncodeFrame(const Bytes& payload, bool epoc, Bytes& out) {
    out.push_back(syn);
    out.push_back(dle);
    out.push_back(stx);
    for (uint8_t b : payload) {
        if (b == dle) {
            out.push_back(dle);
            out.push_back(dle);
        } else if (b == etx && epoc) {
            out.push_back(dle);
            out.push_back(eot);
        } else {
            out.push_back(b);
        }
    }
    out.push_back(dle);
    out.push_back(etx);
    uint16_t crc = Crc16(payload.data(), payload.size());
    out.push_back(uint8_t(crc >> 8));
    out.push_back(uint8_t(crc));
}

bool FrameDecoder::Feed(uint8_t b) {
    switch (state) {
        case State::hunt:
            if (b == syn) state = State::dle;
            return false;
        case State::dle:
            state = b == dle ? State::stx : (b == syn ? State::dle : State::hunt);
            return false;
        case State::stx:
            if (b == stx) {
                frame.clear();
                state = State::body;
            } else {
                state = b == syn ? State::dle : State::hunt;
            }
            return false;
        case State::body:
            if (b == dle) {
                state = State::bodyDle;
            } else if (frame.size() >= maxFrame) {
                bad++;
                state = b == syn ? State::dle : State::hunt;
            } else {
                frame.push_back(b);
            }
            return false;
        case State::bodyDle:
            if ((b == dle || b == eot) && frame.size() >= maxFrame) {
                bad++;
                state = State::hunt;
            } else if (b == dle) {
                frame.push_back(dle);
                state = State::body;
            } else if (b == eot) {
                frame.push_back(etx);
                state = State::body;
            } else if (b == etx) {
                state = State::crcHigh;
            } else if (b == stx && !frame.empty() && frame.back() == syn) {
                // SYN DLE STX: the frame was cut short and a new one starts.
                bad++;
                frame.clear();
                state = State::body;
            } else {
                // Not a valid escape: the frame is broken.
                bad++;
                state = b == syn ? State::dle : State::hunt;
            }
            return false;
        case State::crcHigh:
            received = uint16_t(b) << 8;
            state = State::crcLow;
            return false;
        case State::crcLow:
            received |= b;
            state = State::hunt;
            if (received == Crc16(frame.data(), frame.size())) return true;
            bad++;
            return false;
    }
    return false;
}

void Link::Start(uint64_t now) {
    clock = now;
    waiting.clear();
    decoder.Reset();
    txSeq = 1;
    rxSeq = 0;
    state = State::connecting;
    connectAt = now;
    Service(now);
}

void Link::Stop() {
    if (state == State::up || state == State::connecting) {
        Bytes p;
        PutHeader(p, typeDisconnect, 0);
        Frame(p);
    }
    Down();
}

void Link::Down() {
    bool was = state == State::up;
    state = State::down;
    waiting.clear();
    queued.clear();
    if (was && changed) changed(false);
}

void Link::Frame(const Bytes& payload) {
    if (trace) trace(false, payload);
    Bytes out;
    EncodeFrame(payload, true, out);
    wire.insert(wire.end(), out.begin(), out.end());
    counters.framesOut++;
}

void Link::SendAck(uint16_t seq) {
    Bytes p;
    PutHeader(p, typeAck, seq);
    Frame(p);
}

void Link::SendData(uint16_t seq, const Bytes& data, uint64_t) {
    Bytes p;
    PutHeader(p, typeData, seq);
    p.insert(p.end(), data.begin(), data.end());
    Frame(p);
}

bool Link::NextByte(uint8_t& out) {
    if (wire.empty()) return false;
    out = wire.front();
    wire.pop_front();
    return true;
}

void Link::Receive(uint8_t byte, uint64_t now) {
    clock = now;
    if (decoder.Feed(byte)) {
        Bytes frame = decoder.Frame();
        counters.framesIn++;
        if (trace) trace(true, frame);
        Handle(frame, now);
    }
}

void Link::Handle(const Bytes& frame, uint64_t now) {
    if (frame.empty()) return;
    uint8_t type = frame[0] & 0xf0;
    uint16_t seq = frame[0] & 0x07;
    size_t body = 1;
    if (frame[0] & 0x08) {
        if (frame.size() < 2) return;
        seq |= uint16_t(frame[1]) << 3;
        body = 2;
    }
    switch (type) {
        case typeConnect:
            if (seq > 3) {
                // EPOC's answer to our connect: ack it and the link is up.
                SendAck(0);
                if (state != State::up) {
                    state = State::up;
                    txSeq = 1;
                    rxSeq = 0;
                    waiting.clear();
                    if (changed) changed(true);
                }
            } else {
                // EPOC asking to connect: answer with our own magic, it acks with 0. While up, EPOC has
                // started its link again: what was waiting or still on the wire is lost and NCP goes down,
                // then up on the ack.
                if (state == State::up) {
                    Down();
                    wire.clear();
                }
                Bytes p;
                PutHeader(p, typeConnect, 4);
                p.insert(p.end(), {0x46, 0x52, 0x4f, 0x4e});
                Frame(p);
                state = State::connecting;
                txSeq = 1;
                rxSeq = 0;
            }
            break;
        case typeAck:
            if (state == State::connecting && seq == 0) {
                // The ack for our answer to EPOC's connect.
                state = State::up;
                if (changed) changed(true);
                break;
            }
            {
                bool found = false;
                while (!waiting.empty()) {
                    // Acks cover every frame up to theirs.
                    uint16_t front = waiting.front().seq;
                    uint16_t ahead = uint16_t((seq - front) & seqMask);
                    if (ahead >= window) break;
                    waiting.pop_front();
                    found = true;
                }
                if (!found && !waiting.empty()) {
                    // An ack for an older frame: the next one went missing, so send it again now.
                    Waiting& w = waiting.front();
                    if (uint16_t((w.seq - seq) & seqMask) == 1) {
                        SendData(w.seq, w.payload, now);
                        w.sentAt = now;
                        counters.resends++;
                    }
                }
            }
            Pump(now);
            break;
        case typeData: {
            if (state != State::up) break;
            uint16_t next = uint16_t((rxSeq + 1) & seqMask);
            if (seq == next) {
                rxSeq = seq;
                SendAck(rxSeq);
                Bytes data(frame.begin() + body, frame.end());
                if (deliver) deliver(data);
            } else {
                counters.duplicates++;
                SendAck(rxSeq);
            }
            break;
        }
        case typeDisconnect:
            Down();
            break;
        default:
            break;
    }
}

void Link::Send(const Bytes& payload, uint64_t now) {
    clock = now;
    queued.push_back(payload);
    Pump(now);
}

void Link::Pump(uint64_t now) {
    if (state != State::up) return;
    while (!queued.empty() && waiting.size() < window) {
        Waiting w{txSeq, std::move(queued.front()), now, 1};
        queued.pop_front();
        txSeq = uint16_t((txSeq + 1) & seqMask);
        SendData(w.seq, w.payload, now);
        waiting.push_back(std::move(w));
    }
}

void Link::Service(uint64_t now) {
    clock = now;
    if (state == State::connecting && now >= connectAt) {
        Bytes p;
        PutHeader(p, typeConnect, 1);
        Frame(p);
        connectAt = now + options.connectEveryNs;
        return;
    }
    if (state != State::up) return;
    if (!waiting.empty() && now >= waiting.front().sentAt + options.resendNs) {
        if (waiting.front().tries >= options.retries) {
            Down();
            return;
        }
        // Go back: every frame not acked goes again, in order.
        for (Waiting& w : waiting) {
            SendData(w.seq, w.payload, now);
            w.sentAt = now;
            w.tries++;
            counters.resends++;
        }
    }
    Pump(now);
}

uint64_t Link::NextServiceNs() const {
    if (state == State::connecting) return connectAt;
    if (state == State::up && !waiting.empty()) return waiting.front().sentAt + options.resendNs;
    return UINT64_MAX;
}

Link::Counters Link::GetCounters() const {
    Counters c = counters;
    c.badFrames = decoder.BadFrames();
    return c;
}

}  // namespace frondPlp
