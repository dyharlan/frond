// The Psion link stack (core/src/common/plp): frames and their CRC, the link's acks, resends and window,
// NCP's split messages, and a whole session replayed against the Psion's side as the Revo's ROM answered it
// (recorded with revo-boot-probe --plp on Revo 1.06(390), Fast at 31 s).

#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <sstream>
#include <string>
#include <vector>

#include "PlpServices.h"

using namespace frondPlp;

namespace {

Bytes Hex(const std::string& s) {
    Bytes b;
    for (size_t i = 0; i + 1 < s.size(); i += 2) b.push_back(uint8_t(std::strtoul(s.substr(i, 2).c_str(), nullptr, 16)));
    return b;
}

std::string ToHex(const Bytes& b) {
    std::string s;
    char t[3];
    for (uint8_t c : b) {
        std::snprintf(t, sizeof t, "%02x", c);
        s += t;
    }
    return s;
}

// The frames a link has queued for the wire.
std::vector<Bytes> Drain(Link& link) {
    std::vector<Bytes> out;
    FrameDecoder d;
    uint8_t b;
    while (link.NextByte(b))
        if (d.Feed(b)) out.push_back(d.Frame());
    assert(d.BadFrames() == 0);
    return out;
}

void Feed(Link& link, const Bytes& payload, uint64_t now) {
    Bytes wire;
    EncodeFrame(payload, true, wire);
    for (uint8_t b : wire) link.Receive(b, now);
}

void TestFrames() {
    const char* check = "123456789";
    assert(Crc16(reinterpret_cast<const uint8_t*>(check), 9) == 0x31c3);
    Bytes payload{0x30, 0x10, 0x03, 0x16, 0x02, 0x10, 0x10, 0x04};
    Bytes wire;
    EncodeFrame(payload, true, wire);
    // DLE doubled, ETX as DLE EOT.
    assert(ToHex(wire).substr(0, 6) == "161002");
    assert(ToHex(wire).find("301010100416021010101004") != std::string::npos);
    FrameDecoder d;
    // Noise first, then the frame, then the same frame with a bit flipped.
    unsigned frames = 0;
    for (uint8_t b : Bytes{0x00, 0x16, 0x41}) frames += d.Feed(b);
    for (uint8_t b : wire) frames += d.Feed(b);
    assert(frames == 1 && d.Frame() == payload);
    wire[wire.size() - 1] ^= 1;
    for (uint8_t b : wire) frames += d.Feed(b);
    assert(frames == 1 && d.BadFrames() == 1);
}

void TestLink() {
    Link::Options o;
    o.resendNs = 1000;
    o.retries = 3;
    Link link(o);
    std::vector<Bytes> got;
    link.deliver = [&](const Bytes& b) { got.push_back(b); };
    bool up = false;
    link.changed = [&](bool u) { up = u; };
    link.Start(0);
    auto f = Drain(link);
    assert(f.size() == 1 && ToHex(f[0]) == "21");
    // The connect goes again until EPOC answers.
    link.Service(o.connectEveryNs);
    assert(Drain(link).size() == 1);
    Feed(link, Hex("2400001234"), 10);
    f = Drain(link);
    assert(up && f.size() == 1 && ToHex(f[0]) == "00");

    // Ten frames: 8 go, 2 wait for room; past 7 the sequence takes a second byte.
    for (int i = 0; i < 10; i++) link.Send({uint8_t(i)}, 20);
    f = Drain(link);
    assert(f.size() == 8 && ToHex(f[0]) == "3100" && ToHex(f[6]) == "3706" && ToHex(f[7]) == "380107");
    Feed(link, Hex("03"), 30);  // acks 1-3
    f = Drain(link);
    assert(f.size() == 2 && ToHex(f[0]) == "390108" && ToHex(f[1]) == "3a0109");
    // No ack for the rest: all of them go again, in order.
    link.Service(30 + o.resendNs);
    f = Drain(link);
    assert(f.size() == 7 && ToHex(f[0]) == "3403");
    Feed(link, Hex("0a01"), 40);
    assert(link.NextServiceNs() == UINT64_MAX);

    // Data from the Psion: delivered once, acked, a repeat acked again and dropped.
    Feed(link, Hex("31aa"), 50);
    Feed(link, Hex("31aa"), 51);
    Feed(link, Hex("33cc"), 52);  // out of order
    f = Drain(link);
    assert(got.size() == 1 && ToHex(got[0]) == "aa");
    assert(f.size() == 3 && ToHex(f[0]) == "01" && ToHex(f[1]) == "01" && ToHex(f[2]) == "01");
    assert(link.GetCounters().duplicates == 2);

    // Unanswered past the retries: the link goes down.
    link.Send({1}, 100);
    Drain(link);
    for (uint64_t t = 100 + o.resendNs; t < 100 + 10 * o.resendNs; t += o.resendNs) link.Service(t);
    assert(!up && link.GetState() == Link::State::down);
}

// The recorded session, one line a frame: guest time, who sent it, the payload.
const char* const revoSession =
    "31.001563 pc 21\n"
    "31.004551 psion 21\n"
    "31.004551 pc 2446524f4e\n"
    "31.006389 psion 240000b960\n"
    "31.006389 pc 00\n"
    "31.007363 psion 00\n"
    "31.009631 psion 310000060616611d3a\n"
    "31.009631 pc 01\n"
    "31.009631 pc 310000060600b95569\n"
    "31.011193 psion 320001034c494e4b2e2a00\n"
    "31.011193 pc 02\n"
    "31.011193 pc 320001040100\n"
    "31.011193 pc 330001034c494e4b2e2a00\n"
    "31.016717 psion 03\n"
    "31.017984 psion 330001040100\n"
    "31.017984 pc 03\n"
    "31.017984 pc 3400020353595324524653562e2a00\n"
    "31.022198 psion 04\n"
    "31.023561 psion 340002040200\n"
    "31.023561 pc 04\n"
    "31.023561 pc 3502020113000000\n"
    "31.026933 psion 05\n"
    "31.038307 psion 3502020111000000000000000000110000000000000000000000000000000000000000000012\n"
    "31.038307 pc 05\n"
    "31.038307 pc 3602020110000100160000100300433a5c\n"
    "31.042865 psion 06\n"
    "31.046740 psion 36020201110001000000000001040000\n"
    "31.046740 pc 06\n"
    "31.046740 pc 370202011200020001040000\n"
    "31.050541 psion 07\n"
    "31.066042 psion 37020201110002000000000000000000100000000000000000c04f55fb24e3000000000000000000000000000600000053797374656d000008000000100000000000000080446e55fb24e30000000000000000000000000009000000446f63756d656e7473e30550444f43554d454e54\n"
    "31.066042 pc 07\n"
    "31.066042 pc 38010202011200030001040000\n"
    "31.070204 psion 0801\n"
    "31.072602 psion 380102020111000300e7ffffff\n"
    "31.072602 pc 0801\n"
    "31.072602 pc 39010202010100040001040000\n"
    "31.076806 psion 0901\n"
    "31.079213 psion 39010202011100040000000000\n"
    "31.079213 pc 0901\n"
    "31.079213 pc 3a0102020110000500160000100a00433a5c53797374656d5c\n"
    "31.084558 psion 0a01\n"
    "31.088634 psion 3a01020201110005000000000001080000\n"
    "31.088634 pc 0a01\n"
    "31.088634 pc 3b010202011200060001080000\n"
    "31.096428 psion 0b01\n"
    "31.130395 psion 3b01020201110006000000000000000000100000000000000000c04f55fb24e300000000000000000000000000040000004461746100000000100000000000000000c04f55fb24e30000000000000000000000000004000000417070730000000020000000af00000000db0656fb24e30050000010e40000100c0100100a00000053797374656d2e696e69055000000000100000000000000000d2c955fb24e300000000000000000000000000030000004d746d0000000000100000000000000000d2c955fb24e300000000000000000000000000040000004d61696c\n"
    "31.130395 pc 0b01\n"
    "31.130395 pc 3c010202011200070001080000\n"
    "31.134619 psion 0c01\n"
    "31.137025 psion 3c0102020111000700e7ffffff\n"
    "31.137025 pc 0c01\n"
    "31.137025 pc 3d010202010100080001080000\n"
    "31.141215 psion 0d01\n"
    "31.143663 psion 3d010202011100080000000000\n"
    "31.143663 pc 0d01\n"
    "31.143663 pc 3e0102020116000900010000001400433a5c53797374656d5c53797374656d2e696e69\n"
    "31.149562 psion 0e01\n"
    "31.156899 psion 3e010202011100090000000000010c0000\n"
    "31.156899 pc 0e01\n"
    "31.156899 pc 3f0102020118000a00010c0000d0070000\n"
    "31.161250 psion 0f01\n"
    "31.180411 psion 3f0102020111000a000000000050000010e40000100c010010e27b396662010000000000007b00000045790440020000000e00000000cf010010030000000100002140827a3a5c53797374656d5c417070735c5265636f72645c7265636f72642e617070194062433a5c446f63756d656e74735c566f696365206e6f7465731940061701001002000000cf01001003000000e63d00100400000020800100000000000000040000000054000000001600000000390000000000000000\n"
    "31.180411 pc 0f01\n"
    "31.180411 pc 380202020118000b00010c0000d0070000\n"
    "31.184745 psion 0802\n"
    "31.187107 psion 380202020111000b0000000000\n"
    "31.187107 pc 0802\n"
    "31.187107 pc 390202020101000c00010c0000\n"
    "31.187107 pc 3a02010101003412535953245250435300\n"
    "31.191469 psion 0902\n"
    "31.193514 psion 0a02\n"
    "31.267158 psion 39020101010134120000010053595324525043532e2a00\n"
    "31.267158 pc 0902\n"
    "31.267158 pc 3b0200030353595324525043532e2a00\n"
    "31.268894 psion 3a0202020111000c0000000000\n"
    "31.268894 pc 0a02\n"
    "31.272508 psion 0b02\n"
    "31.273815 psion 3b0200fb040300\n"
    "31.273815 pc 0b02\n"
    "31.273815 pc 3c02fb030164\n"
    "31.277501 psion 0c02\n"
    "31.304702 psion 3c0203fb010020000000010686010f0000301000000046524f4e443030303030303030303100e0010000a0000000000000008a11001079743457fb24e30000000000000000000000000001000000e69f5c55fb24e3000300000093d4d70100000000290000002e030000640000006400000003000000e8030000e8030000000000000000000000000000000000000000800000008000000080000080690000b801000010000001000000010000004b0069011a000000c81c7083bc1c708388317083010000000c160450000011009caa4081bc1c708303000000bc1c7083030000009415045000000000883170830418045000080100080000000400000000000300a8287083\n"
    "31.304702 pc 0c02\n"
    "31.304702 pc 3d02fb030108\n"
    "31.308207 psion 0d02\n"
    "31.321848 psion 3d0203fb0100\n"
    "31.321848 pc 0d02\n";

struct Event {
    uint64_t at;
    bool psion;
    Bytes payload;
};

void TestRevoSession() {
    std::vector<Event> events;
    std::istringstream in(revoSession);
    std::string t, who, hex;
    while (in >> t >> who >> hex) events.push_back({uint64_t(std::stod(t) * 1e9 + 0.5), who == "psion", Hex(hex)});
    assert(events.size() == 88);

    uint64_t now = events[0].at;
    Host host([&] { return now; });
    host.ncp.hostTime = [] { return uint32_t(1767225600u); };
    std::string drives, file;
    std::vector<std::string> names;
    Rpcs::MachineInfo machine;
    bool done = false;
    host.ncp.ready = [&] {
        host.rfsv.Open([&](bool ok) {
            assert(ok);
            host.rfsv.DriveList([&](int32_t s, uint32_t bits) {
                assert(s == errNone);
                for (int i = 0; i < 26; i++)
                    if (bits >> i & 1) drives += char('A' + i);
                host.rfsv.Dir("C:\\", [&](int32_t s1, std::vector<DirEntry> root) {
                    assert(s1 == errNone);
                    for (auto& e : root) names.push_back(e.name);
                    host.rfsv.Dir("C:\\System\\", [&](int32_t s2, std::vector<DirEntry> system) {
                        assert(s2 == errNone && system.size() == 5);
                        assert(system[2].name == "System.ini" && system[2].size == 175 && system[2].uid[0] == 0x10000050);
                        host.rfsv.ReadFile("C:\\System\\System.ini", [&](int32_t s3, Bytes data) {
                            assert(s3 == errNone && data.size() == 175);
                            file.assign(data.begin(), data.end());
                            host.rpcs.Open([&](bool ok2) {
                                assert(ok2);
                                host.rpcs.GetMachineInfo([&](int32_t s4, Rpcs::MachineInfo mi) {
                                    assert(s4 == errNone);
                                    machine = mi;
                                    host.rpcs.GetOwnerInfo([&](int32_t s5, std::vector<std::string>) {
                                        assert(s5 == errNone);
                                        done = true;
                                    });
                                });
                            });
                        });
                    });
                });
            });
        });
    };
    host.Start();
    std::vector<Bytes> sent;
    size_t matched = 0;
    for (const Event& e : events) {
        now = e.at;
        if (e.psion) {
            Feed(host.link, e.payload, now);
            continue;
        }
        // The PC's frames come out in the recorded order with the recorded bytes.
        if (sent.empty()) sent = Drain(host.link);
        if (sent.empty() || sent.front() != e.payload) {
            std::fprintf(stderr, "frame %zu: expected %s, got %s\n", matched, ToHex(e.payload).c_str(),
                         sent.empty() ? "nothing" : ToHex(sent.front()).c_str());
            std::abort();
        }
        sent.erase(sent.begin());
        matched++;
        host.Service();
    }
    assert(sent.empty() && Drain(host.link).empty());
    assert(matched == 45 && done);
    assert(drives == "CZ");
    assert(names.size() == 2 && names[0] == "System" && names[1] == "Documents");
    assert(file.find("C:\\Documents\\Voice notes") != std::string::npos);
    assert(machine.type == 32 && machine.romMajor == 1 && machine.romMinor == 6 && machine.romBuild == 390);
    assert(machine.ramSize == 8u << 20);
    assert(host.link.GetCounters().resends == 0);
}

// A long message goes in frames of 250 bytes, all but the last marked as more to come.
void TestSplit() {
    uint64_t now = 0;
    Host host([&] { return now; });
    host.Start();
    Drain(host.link);
    Feed(host.link, Hex("2400001234"), 1);
    Drain(host.link);
    Feed(host.link, Hex("310000060600000000"), 2);
    Feed(host.link, Hex("320001034c494e4b2e2a00"), 3);
    Feed(host.link, Hex("330001040100"), 4);
    assert(host.ncp.Ready());
    Drain(host.link);
    host.rfsv.Open(nullptr);
    Feed(host.link, Hex("01"), 5);
    Feed(host.link, Hex("340002040200"), 6);
    assert(host.rfsv.IsOpen());
    Drain(host.link);
    host.rfsv.Request(Rfsv32::writeFile, Bytes(600, 0x5a), nullptr);
    auto f = Drain(host.link);
    assert(f.size() == 3);
    assert(f[0].size() == 1 + 3 + 250 && f[0][3] == 2);
    assert(f[1][3] == 2 && f[2][3] == 1 && f[2].size() == 1 + 3 + 604 - 500);
}


// The link's data frame with sequence seq (1-7) carrying hex.
Bytes Data(int seq, const std::string& hex) {
    Bytes b{uint8_t(0x30 | seq)};
    Bytes h = Hex(hex);
    b.insert(b.end(), h.begin(), h.end());
    return b;
}

// From connect to RFSV open, as TestSplit: the link channel is ours 1, the Psion's 1; RFSV ours 2, theirs 2.
void BringUp(Host& host, uint64_t& now) {
    host.Start();
    Drain(host.link);
    Feed(host.link, Hex("2400001234"), ++now);
    Feed(host.link, Data(1, "0000060600000000"), ++now);
    Feed(host.link, Data(2, "0001034c494e4b2e2a00"), ++now);
    Feed(host.link, Data(3, "0001040100"), ++now);
    assert(host.ncp.Ready());
    host.rfsv.Open(nullptr);
    Feed(host.link, Hex("01"), ++now);
    Feed(host.link, Data(4, "0002040200"), ++now);
    assert(host.rfsv.IsOpen());
    Drain(host.link);
}

const std::string driveReply = "0202011100" "%s" "00000000" "00000000000000000000000000000000000000000000000000ff";

std::string DriveReply(const char* op) {
    char b[200];
    std::snprintf(b, sizeof b, driveReply.c_str(), op);
    return b;
}

// Frames too long are dropped; a frame cut short by a new SYN DLE STX gives way to it.
void TestDecoderLimits() {
    FrameDecoder d;
    Bytes good{0x31, 0xaa};
    Bytes wire;
    EncodeFrame(Bytes(FrameDecoder::maxFrame + 10, 0x41), true, wire);
    unsigned frames = 0;
    for (uint8_t b : wire) frames += d.Feed(b);
    assert(frames == 0 && d.BadFrames() == 1);
    wire.clear();
    EncodeFrame(good, true, wire);
    for (uint8_t b : wire) frames += d.Feed(b);
    assert(frames == 1 && d.Frame() == good);
    // Half a frame, then a whole one straight after.
    for (uint8_t b : Bytes{0x16, 0x10, 0x02, 0x30, 0x55, 0x66}) frames += d.Feed(b);
    for (uint8_t b : wire) frames += d.Feed(b);
    assert(frames == 2 && d.Frame() == good && d.BadFrames() == 2);
    // SYN as data inside a frame is still data.
    Bytes withSyn{0x31, 0x16, 0x02, 0x16};
    wire.clear();
    EncodeFrame(withSyn, true, wire);
    for (uint8_t b : wire) frames += d.Feed(b);
    assert(frames == 3 && d.Frame() == withSyn);
    // Escaped bytes count against the cap too: a frame of DLEs only, past the cap, is dropped.
    wire.clear();
    EncodeFrame(Bytes(FrameDecoder::maxFrame + 10, 0x10), true, wire);
    uint64_t badBefore = d.BadFrames();
    for (uint8_t b : wire) frames += d.Feed(b);
    assert(frames == 3 && d.BadFrames() == badBefore + 1);
    wire.clear();
    EncodeFrame(Bytes(FrameDecoder::maxFrame + 10, 0x03), true, wire);
    for (uint8_t b : wire) frames += d.Feed(b);
    assert(frames == 3 && d.BadFrames() == badBefore + 2);
    // A frame of exactly the cap in escaped bytes still gets through.
    Bytes full(FrameDecoder::maxFrame, 0x10);
    wire.clear();
    EncodeFrame(full, true, wire);
    for (uint8_t b : wire) frames += d.Feed(b);
    assert(frames == 4 && d.Frame() == full);
}

// A reply carrying another request's operation id is dropped; the right one answers.
void TestOperationId() {
    uint64_t now = 0;
    Host host([&] { return now; });
    BringUp(host, now);
    int32_t status = 1;
    uint32_t bits = 0;
    host.rfsv.DriveList([&](int32_t s, uint32_t b) {
        status = s;
        bits = b;
    });
    Drain(host.link);
    Feed(host.link, Data(5, DriveReply("0700")), ++now);
    assert(status == 1);
    Feed(host.link, Data(6, DriveReply("0000")), ++now);
    assert(status == errNone && bits == 1u << 25);
}

// The link drops with a request waiting: it fails, and once EPOC connects again RFSV opens and answers.
void TestReconnect() {
    uint64_t now = 0;
    Host host([&] { return now; });
    BringUp(host, now);
    int32_t status = 1;
    host.rfsv.DriveList([&](int32_t s, uint32_t) { status = s; });
    // EPOC asks for another request before the drop's reply: it fails as well.
    int32_t second = 1;
    host.rfsv.DriveList([&](int32_t s, uint32_t) { second = s; });
    Drain(host.link);
    Feed(host.link, Hex("10"), ++now);
    assert(status == errDisconnected && second == errDisconnected && !host.rfsv.IsOpen() && !host.ncp.Ready());
    // EPOC connects again.
    bool ready = false;
    host.ncp.ready = [&] { ready = true; };
    Feed(host.link, Hex("21"), ++now);
    auto f = Drain(host.link);
    assert(f.size() == 1 && f[0][0] == 0x24);
    Feed(host.link, Hex("00"), ++now);
    assert(host.link.Up());
    Feed(host.link, Data(1, "0000060600000000"), ++now);
    Feed(host.link, Data(2, "0001034c494e4b2e2a00"), ++now);
    Feed(host.link, Data(3, "0001040100"), ++now);
    assert(ready);
    host.rfsv.Open(nullptr);
    Feed(host.link, Hex("01"), ++now);
    Feed(host.link, Data(4, "0002040200"), ++now);
    assert(host.rfsv.IsOpen());
    Drain(host.link);
    uint32_t bits = 0;
    status = 1;
    // Our data runs from sequence 1 again (NCP's four took 1-4); operation ids run on, the failed ones were 0 and 1.
    host.rfsv.DriveList([&](int32_t s, uint32_t b) {
        status = s;
        bits = b;
    });
    f = Drain(host.link);
    assert(f.size() == 1 && ToHex(f[0]) == "3502020113000200");
    Feed(host.link, Data(5, DriveReply("0200")), ++now);
    assert(status == errNone && bits == 1u << 25);
}

// EPOC connecting while the link is up restarts it: waiting and queued frames go, NCP goes down and comes up
// again on the ack.
void TestLinkRestart() {
    Link::Options o;
    o.resendNs = 1000;
    Link link(o);
    std::vector<bool> changes;
    link.changed = [&](bool up) { changes.push_back(up); };
    link.Start(0);
    Feed(link, Hex("2400001234"), 1);
    for (int i = 0; i < 10; i++) link.Send({uint8_t(i)}, 2);
    // Frames still on the wire when EPOC restarts never reach the new link.
    Feed(link, Hex("21"), 3);
    auto f = Drain(link);
    assert(f.size() == 1 && f[0][0] == 0x24);
    assert(changes == std::vector<bool>({true, false}));
    Feed(link, Hex("00"), 4);
    assert(link.Up() && changes == std::vector<bool>({true, false, true}) && link.NextServiceNs() == UINT64_MAX);
    // Nothing from before goes out, and data starts again from sequence 1.
    link.Service(4 + 10 * o.resendNs);
    assert(Drain(link).empty());
    link.Send({0x77}, 5);
    f = Drain(link);
    assert(f.size() == 1 && ToHex(f[0]) == "3177");
}


// The clipboard channel: registered through the link channel, init, then listen; a change answers listen and
// it listens again, a notify is answered by its own byte while listen waits, and a drop closes it.
void TestClipboard() {
    uint64_t now = 0;
    Host host([&] { return now; });
    BringUp(host, now);
    int opened = -1, changes = 0, notified = -1;
    host.rclip.changed = [&] { changes++; };
    host.rclip.Open([&](bool ok) { opened = ok; });
    // Our data frames, without the acks.
    auto sent = [&] {
        std::vector<Bytes> out;
        for (auto& x : Drain(host.link))
            if ((x[0] & 0xf0) == 0x30) out.push_back(x);
        return out;
    };
    auto f = sent();
    assert(f.size() == 1 && ToHex(f[0]) == "35010101" "003412" "434c49505356522e52535900");
    Feed(host.link, Hex("05"), ++now);
    // The register answer names the server; we connect to it from channel 3.
    Feed(host.link, Data(5, "010101" "01341200000000" "434c49505356522e52535900"), ++now);
    f = sent();
    assert(f.size() == 1 && ToHex(f[0]) == "36000303434c49505356522e52535900");
    Feed(host.link, Hex("06"), ++now);
    Feed(host.link, Data(6, "0003040300"), ++now);
    f = sent();
    assert(f.size() == 1 && ToHex(f[0]) == "3703030100" "0001");
    Feed(host.link, Hex("07"), ++now);
    assert(opened == -1 && !host.rclip.IsOpen());
    Feed(host.link, Data(7, "0303010000" "01"), ++now);
    assert(opened == 1 && host.rclip.IsOpen());
    f = sent();
    assert(f.size() == 1 && ToHex(f[0]) == "380103030104");
    Feed(host.link, Hex("0801"), ++now);
    // Sequences past 7 take a second byte.
    Feed(host.link, Hex("3801" "03030100"), ++now);
    assert(changes == 1);
    f = sent();
    assert(f.size() == 1 && ToHex(f[0]) == "390103030104");
    Feed(host.link, Hex("0901"), ++now);
    assert(host.rclip.Notify([&](bool ok) { notified = ok; }) && !host.rclip.Notify(nullptr));
    f = sent();
    assert(f.size() == 1 && ToHex(f[0]) == "3a01030301" "0800");
    Feed(host.link, Hex("0a01"), ++now);
    Feed(host.link, Hex("3901" "03030108"), ++now);
    assert(notified == 1 && changes == 1);
    // The link drops: the clipboard channel closes.
    Feed(host.link, Hex("10"), ++now);
    assert(!host.rclip.IsOpen() && !host.rclip.Notify(nullptr));
}


// A Revo without PsiWin's ClipSvr.rsy answers the register with only EPOC's error (as the real ROM does): the
// clipboard doesn't open.
void TestClipboardMissing() {
    uint64_t now = 0;
    Host host([&] { return now; });
    BringUp(host, now);
    int opened = -1;
    host.rclip.Open([&](bool ok) { opened = ok; });
    Drain(host.link);
    Feed(host.link, Hex("05"), ++now);
    Feed(host.link, Data(5, "010101" "013412dfff"), ++now);
    assert(opened == 0 && !host.rclip.IsOpen());
}


// The clipboard store: the file plptools writes, read back as text; EPOC's breaks and Latin-1 come out as
// UTF-8, and a file that isn't one gives nothing.
void TestClipboardFile() {
    Bytes f = ClipboardFile("Caf\xc3\xa9 \xe2\x82\xac" "1\r\nnext\tline");
    assert(ToHex(Bytes(f.begin(), f.begin() + 0x21)) ==
           "370000103b000010000000003bd5394714000000" "02" "33000010" "1d000000" "11000000");
    assert(f.size() == 0x21 + 0x11 + 1 && f[0x21 + 3] == 0xe9 && f[0x21 + 5] == '?' && f[0x21 + 7] == 6);
    assert(ClipboardText(f) == "Caf\xc3\xa9 ?1\nnext\tline");
    // Bad UTF-8 is '?': a lone continuation byte, a cut short pair before ASCII, a cut short three at the end.
    Bytes bad = ClipboardFile("a\x80" "b\xc3" "c\xe2\x82");
    assert(std::string(bad.begin() + 0x21, bad.end() - 1) == "a?b?c?");
    // Text after the section table, as EPOC writes it, with a paragraph end and a nonbreaking space.
    Bytes e = Hex("370000103b000010000000003bd53947" "1d000000" "0500000061" "0f" "620600");
    e.insert(e.end(), {2, 0x33, 0, 0, 0x10, 0x14, 0, 0, 0});
    assert(ClipboardText(e) == "a b\n");
    e[0] = 0x38;
    assert(ClipboardText(e).empty());
}


// The print server, as the Revo's ROM answers it: registered as SYS$WPRT*, init answered with the version, and
// a get answered with a packet, without a status byte.
void TestPrint() {
    uint64_t now = 0;
    Host host([&] { return now; });
    BringUp(host, now);
    auto sent = [&] {
        std::vector<Bytes> out;
        for (auto& x : Drain(host.link))
            if ((x[0] & 0xf0) == 0x30) out.push_back(x);
        return out;
    };
    int opened = -1, ready = -1;
    Bytes packet;
    host.wprt.Open([&](bool ok) {
        opened = ok;
        host.wprt.Init([&](bool ok2) { ready = ok2; });
    });
    auto f = sent();
    assert(f.size() == 1 && ToHex(f[0]) == "35010101" "003412" "535953245750525400");
    Feed(host.link, Hex("05"), ++now);
    Feed(host.link, Data(5, "010101" "0134120000010053595324575052542a00"), ++now);
    f = sent();
    assert(f.size() == 1 && ToHex(f[0]) == "36000303" "53595324575052542a00");
    Feed(host.link, Hex("06"), ++now);
    Feed(host.link, Data(6, "00fb040300"), ++now);
    assert(opened == 1);
    f = sent();
    assert(f.size() == 1 && ToHex(f[0]) == "37fb0301" "000200");
    Feed(host.link, Hex("07"), ++now);
    Feed(host.link, Data(7, "03fb01" "000200"), ++now);
    assert(ready == 1);
    host.wprt.Get([&](int32_t s, const Bytes& d) {
        assert(s == errNone);
        packet = d;
    });
    f = sent();
    assert(f.size() == 1 && ToHex(f[0]) == "3801fb0301" "f0");
    Feed(host.link, Hex("0801"), ++now);
    Feed(host.link, Hex("3801" "03fb01" "2a2a09000000822e0000c641000000"), ++now);
    assert(Wprt::Cancelled(packet));
    packet[7] = 0x2f;
    assert(!Wprt::Cancelled(packet));
}

}  // namespace

int main() {
    TestFrames();
    TestLink();
    TestSplit();
    TestDecoderLimits();
    TestOperationId();
    TestReconnect();
    TestClipboard();
    TestClipboardMissing();
    TestClipboardFile();
    TestPrint();
    TestLinkRestart();
    TestRevoSession();
    std::printf("plp: ok\n");
    return 0;
}
