// Boots a Psion Revo ROM on the Windermere machine and reports how far it gets.
//
//   revo-boot-probe --rom ROM.bin [--model revo|revo-plus|mako|618c] [--ram MIB] [--locale N] [--engine exact|fast] [--seconds S] [--ticks N] [--mmio-trace N]
//                   [--trace FILE] [--history N] [--history-from S] [--break PC] [--digest] [--every N]
//                   [--any-rom] [--peek VA]... [--adc CH,VALUE]... [--screenshot PNG] [--shot T,PNG]...
//                   [--key T,NAME[,MS]]... [--tap T,X,Y[,MS]]... [--contrast N]
//                   [--save STATE] [--load STATE] [--forward S] [--reset T,soft|hard]...
//                   [--rtc SECONDS] [--guest-clock] [--repeat FROM,PERIOD,COUNT] [--stretch S[,FROM]]
//                   [--battery SPEC] [--battery-at T,SPEC]... [--plp T,LOG [--plp-read PATH] [--plp-clip OUT] [--plp-paste TEXT] [--plp-print OUT]] [--modem] [--serial-printer OUT]
//                   [--pcm FILE]
//
// --model picks the board (revoBoard::RevoModel; the Revo for an 8 MiB image, the 618c for 16 MiB), --ram
// sets its DRAM in MiB and --locale the EEPROM's locale nibble (0 UK, 2 US), also over a --load, for trying
// other boards.
// The ROM is read from where it is and never copied. --seconds stops at that guest time (2 by default),
// --ticks once EKern has taken that many 64 Hz ticks (TEOI writes). Every N ticks taken (--every, 16 by
// default) a line gives the guest time, ticks raised and taken, the pc and the mode. --mmio-trace keeps the
// first N register accesses, in FILE with --trace or on stdout. --history keeps the last N pcs for the stop
// report, from guest time S with --history-from (it steps one instruction at a time while on); --break stops
// when the pc reaches PC, with the history kept (64 pcs unless --history says). --digest prints the
// registers and hashes of DRAM and the block state, to compare engines. UART output goes to stdout a line at
// a time. The last line says why the run stopped.
//
// --adc sets an ADC input (12 bits) in place of the board's. --shot saves the screen as a grey PNG at guest
// time T, --screenshot when the run stops. Input is scripted in guest seconds: --key holds a key
// (revoBoard::revoKeys names such as esc, enter, down, a, or COLUMN:ROW) from T for MS milliseconds (100),
// --tap puts the pen on LCD pixel X, Y (outside the LCD for the panel around it) from T for MS (100).
// Esc is also the On key, which wakes the Revo from standby. --contrast adds N to the guest's contrast
// setting, as the user's control would. --save writes the machine's state (saveState) when the run stops,
// --load starts from one: the run carries on from the time it was saved, and all times stay from power on.
// --forward moves the RTC on by S seconds after the load, as the runner does for the time a session was
// closed. --reset presses the reset button (soft, DRAM and RTC kept) or cold starts (hard, DRAM cleared, the
// RTC kept) at T. --rtc sets the RTC at power on in seconds from 2000-01-01 (2026-01-01 00:00 by default);
// --guest-clock lets EPOC's cold start set its own default time over it, as the real Revo does.
// --no-skip turns the poll skip off (WindermereMachine::pollSkip). --speed N/D runs the CPU at N / D times
// its clock, guest time and the timers as at it.
// --profile S,FILE counts the instructions run from guest time S, one at a time, and writes the most run pcs
// to FILE with their counts and the busy clocks each took.
// --repeat FROM,PERIOD,COUNT plays the --key and --tap presses that start from FROM to FROM + PERIOD COUNT
// times in all, each PERIOD seconds after the last, for a repeatable busy loop. --stretch S,FROM times each S
// guest seconds from FROM (0 by default, to leave the warm-up out): a line each with the host's wall and
// process CPU milliseconds, guest seconds per host second, the busy fraction and busy clocks, the guest MIPS
// (Fast's count, or busy clocks / 3.5 in Exact) and, at the end, the totals and the slowest stretch.
// --plp plugs the PC end of the Psion link into the dock serial port at guest time T (UART2, with CTS, DSR
// and DCD up), connects, lists the drives and C:\ through RFSV32, reads a small file (--plp-read PATH, or the
// first file under 8 KB in C:\ and its folders) and asks RPCS for the machine information. Every frame goes to
// LOG with its guest time and direction. --plp-clip opens the clipboard channel instead of listing and, each
// time the Psion's clipboard changes, reads C:\System\Data\Clpboard.cbd into OUT.N (1, 2, ...), with its
// text. The channel needs PsiWin's ClipSvr.rsy on the Psion; without it the file is read once.
// --plp-print opens SYS$WPRT (EPOC's Printer via PC) instead and saves each job's packets, as they come, to
// OUT.N.
// --plp-paste writes TEXT into the Psion's clipboard file first (and notifies the clipboard channel when open).
// --plp-do ACTION (repeatable) runs Frond's Psion jobs in order instead of the listing, each inside a checkpoint:
// install:SIS, launch:APP, backup:FOLDER, restore:FOLDER, put:HOST>EPOC, get:EPOC>HOST or list:EPOCFOLDER. A
// failed one loads the state from before it (the rollback) and the rest are dropped.
// --battery sets the battery as the runner's battery setting does (BatteryPower: "max", "level N" or
// "host N", then "charging" or "battery"; the charger by default) from power on or the load, --battery-at
// from guest time T. Without either the board's ADC levels stand, with no mains. The run's end prints the
// gauge's counts and the RAM bytes EPOC keeps there.
// Infrared: --ir-phone puts the core's IR phone (HostInfrared's phone mode, PPP to slirp) in front of UART1.
// --peer-load STATE runs a second Revo from a saved state beside this one, UART1 to UART1 over the air, each
// byte landing at the far end at the time its last bit went out; --peer-key, --peer-tap and --peer-shot
// script it in this machine's guest time. --ir-log FILE writes each IrLAP frame on the air with its time,
// direction and bytes. Both run the machines in slices of a millisecond at most.
// --modem puts the core's Hayes modem (SerialModem, PPP to slirp) on the dock serial port, as an external
// modem on the cable; the run's end prints its state and PPP's.
// --serial-printer puts Frond Printer (SerialPrinter) on the dock serial port and saves its held output to OUT
// at the end, with each job's end logged.
// --pcm FILE writes the speaker's frames (revo_sound.h: the codec and the buzzer, 44100 Hz stereo signed 16-bit,
// raw) as they're made; the run's end gives their count and peak. The codec's counts are printed either way.

#include <algorithm>
#include <chrono>
#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <fstream>
#include <functional>
#include <iterator>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include <time.h>
#include <zlib.h>

#include "CPU.h"
#include "HostInfrared.h"
#include "ir/Sir.h"
#include "plp/PlpServices.h"
#include "sync/PsionBackup.h"
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-parameter"
#include "SerialModem.h"
#pragma GCC diagnostic pop
#include "SerialPrinter.h"
#include "revo_board.h"
#include "revo_sound.h"
#include "windermere_machine.h"

namespace {
// One end of the air between two Revos (--peer-load), or the Revo's side in front of the IR phone.
struct IrEnd {
    WindermereMachine* m = nullptr;
    IrEnd* far = nullptr;
    uint64_t start = 0;
    const char* name = "";
    // Bytes on their way in, each with the time (this machine's) its last bit arrives.
    std::deque<std::pair<uint64_t, uint8_t>> in;
    frondIr::SirUnwrapper unwrap;
    FILE* log = nullptr;
    uint64_t frames = 0;
};

// A byte this end sent: whole frames go to the log, with the time from the run's start.
void logIr(IrEnd& e, uint8_t byte) {
    if (!e.m || !e.unwrap.Feed(byte)) return;
    ++e.frames;
    if (!e.log) return;
    std::fprintf(e.log, "%.6f %s:", (e.m->nanoseconds() - e.start) / 1e9, e.name);
    for (uint8_t b : e.unwrap.Frame()) std::fprintf(e.log, " %02x", b);
    std::fprintf(e.log, "\n");
}

constexpr uint32_t ekernStart = 0x50003100, ekernEnd = 0x50003100 + 0x27b04;

const char* modeName(uint32_t cpsr) {
    switch (cpsr & 31) {
        case 0x10: return "usr";
        case 0x11: return "fiq";
        case 0x12: return "irq";
        case 0x13: return "svc";
        case 0x17: return "abt";
        case 0x1b: return "und";
        case 0x1f: return "sys";
    }
    return "?";
}

void put32(std::string& s, uint32_t v) {
    for (int b = 24; b >= 0; b -= 8) s += char(v >> b);
}

// An 8-bit grey PNG.
bool writePng(const std::string& path, unsigned w, unsigned h, const std::vector<uint8_t>& grey) {
    std::vector<uint8_t> raw;
    raw.reserve(size_t(w + 1) * h);
    for (unsigned y = 0; y < h; ++y) {
        raw.push_back(0);
        raw.insert(raw.end(), grey.begin() + size_t(y) * w, grey.begin() + size_t(y + 1) * w);
    }
    uLongf packedSize = compressBound(raw.size());
    std::vector<uint8_t> packed(packedSize);
    if (compress2(packed.data(), &packedSize, raw.data(), raw.size(), 9) != Z_OK) return false;
    std::string png = "\x89PNG\r\n\x1a\n";
    auto chunk = [&](const char* type, const std::string& body) {
        put32(png, uint32_t(body.size()));
        const std::string typed = std::string(type, 4) + body;
        png += typed;
        put32(png, uint32_t(crc32(0, reinterpret_cast<const Bytef*>(typed.data()), uInt(typed.size()))));
    };
    std::string ihdr;
    put32(ihdr, w);
    put32(ihdr, h);
    ihdr += std::string("\x08\x00\x00\x00\x00", 5);
    chunk("IHDR", ihdr);
    chunk("IDAT", std::string(reinterpret_cast<const char*>(packed.data()), packedSize));
    chunk("IEND", "");
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    const bool ok = std::fwrite(png.data(), 1, png.size(), f) == png.size();
    return std::fclose(f) == 0 && ok;
}

uint64_t fnv(const void* data, size_t n, uint64_t h = 1469598103934665603ull) {
    const uint8_t* p = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < n; ++i) h = (h ^ p[i]) * 1099511628211ull;
    return h;
}
}

int main(int argc, char** argv) {
    std::string romPath, tracePath;
    bool fast = false, digest = false, anyRom = false;
    double seconds = 2;
    uint64_t ticksWanted = 0, traceLimit = 0, every = 16;
    size_t historyLength = 0;
    double profileFrom = 0;
    bool noSkip = false;
    uint64_t speedNum = 1, speedDen = 1;
    std::string profilePath;
    double historyFrom = 0;
    bool breakSet = false;
    uint32_t breakPc = 0;
    std::vector<uint32_t> peeks;
    std::string screenshotPath, savePath, loadPath;
    // 2026-01-01 00:00:00 in seconds from 2000-01-01, fixed so runs repeat.
    uint32_t rtcStart = 820540800u;
    uint64_t forwardSeconds = 0;
    bool guestClock = false;
    std::vector<std::pair<unsigned, uint16_t>> adcSet;
    // Scripted input: each key press and tap gives a down and an up event.
    struct Input {
        double at, pressAt;
        bool pen, down;
        unsigned column, row;
        int x, y;
        std::string what;
    };
    std::vector<Input> inputsAll;
    double repeatFrom = 0, repeatPeriod = 0, stretchSeconds = 0, stretchFrom = 0;
    unsigned repeatCount = 0;
    int userContrast = 0;
    struct Shot { double at; std::string path; };
    std::vector<Shot> shotsAll;
    struct Reset { double at; bool hard; };
    std::vector<Reset> resets;
    struct Battery { double at; BatteryPower spec; };
    std::vector<Battery> batteries;
    bool irPhone = false;
    bool dockModem = false;
    std::string printerPath, pcmPath;
    std::string peerLoadPath, irLogPath;
    std::vector<Input> peerInputs;
    std::vector<Shot> peerShots;
    double plpAt = -1;
    std::string plpLogPath, plpReadPath, plpClipPath, plpPaste, plpPrintPath;
    int plpPrintJob = 0;
    std::function<void()> plpPrintNext;
    std::deque<std::string> plpActions;
    std::string modelName;
    uint32_t ramMib = 0;
    int localeSet = -1;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        // --peer-key, --peer-tap and --peer-shot parse as --key, --tap and --shot into the peer's lists.
        const bool peerArg = a == "--peer-key" || a == "--peer-tap" || a == "--peer-shot";
        if (peerArg) a = "--" + a.substr(7);
        auto& inputs = peerArg ? peerInputs : inputsAll;
        auto& shots = peerArg ? peerShots : shotsAll;
        auto next = [&]() -> const char* {
            if (i + 1 >= argc) { std::fprintf(stderr, "%s needs a value\n", a.c_str()); std::exit(2); }
            return argv[++i];
        };
        if (a == "--rom") romPath = next();
        else if (a == "--model") modelName = next();
        else if (a == "--ram") ramMib = uint32_t(std::strtoul(next(), nullptr, 0));
        else if (a == "--locale") localeSet = int(std::strtol(next(), nullptr, 0));
        else if (a == "--engine") {
            const std::string e = next();
            if (e != "exact" && e != "fast") { std::fprintf(stderr, "--engine is exact or fast\n"); return 2; }
            fast = e == "fast";
        } else if (a == "--seconds") seconds = std::strtod(next(), nullptr);
        else if (a == "--ticks") ticksWanted = std::strtoull(next(), nullptr, 0);
        else if (a == "--mmio-trace") traceLimit = std::strtoull(next(), nullptr, 0);
        else if (a == "--trace") tracePath = next();
        else if (a == "--history") historyLength = std::strtoull(next(), nullptr, 0);
        else if (a == "--history-from") historyFrom = std::strtod(next(), nullptr);
        else if (a == "--break") { breakPc = uint32_t(std::strtoul(next(), nullptr, 0)); breakSet = true; }
        else if (a == "--every") every = std::strtoull(next(), nullptr, 0);
        else if (a == "--digest") digest = true;
        else if (a == "--any-rom") anyRom = true;
        else if (a == "--adc") {
            const std::string v = next();
            const unsigned ch = unsigned(std::strtoul(v.c_str(), nullptr, 0));
            const size_t comma = v.find(',');
            if (ch > 7 || comma == std::string::npos) { std::fprintf(stderr, "--adc CH,VALUE with CH 0 to 7\n"); return 2; }
            adcSet.push_back({ch, uint16_t(std::strtoul(v.c_str() + comma + 1, nullptr, 0) & 0xfff)});
        }
        else if (a == "--key") {
            // T,NAME[,MS], NAME from revoBoard::revoKeys or COLUMN:ROW.
            const std::string v = next();
            const size_t c1 = v.find(','), c2 = v.find(',', c1 == std::string::npos ? c1 : c1 + 1);
            if (c1 == std::string::npos) { std::fprintf(stderr, "--key T,NAME[,MS]\n"); return 2; }
            const double at = std::strtod(v.c_str(), nullptr);
            const std::string name = v.substr(c1 + 1, c2 == std::string::npos ? std::string::npos : c2 - c1 - 1);
            const double ms = c2 == std::string::npos ? 100 : std::strtod(v.c_str() + c2 + 1, nullptr);
            unsigned column = 0, row = 0;
            if (const revoBoard::RevoKey* k = revoBoard::findKey(name)) {
                column = k->column;
                row = k->row;
            } else if (std::sscanf(name.c_str(), "%u:%u", &column, &row) != 2 || column > 7 || row > 6) {
                std::fprintf(stderr, "--key: unknown key %s\n", name.c_str());
                return 2;
            }
            inputs.push_back({at, at, false, true, column, row, 0, 0, "key " + name});
            inputs.push_back({at + ms / 1000, at, false, false, column, row, 0, 0, "key " + name});
        } else if (a == "--tap") {
            // T,X,Y[,MS] in LCD pixels.
            const std::string v = next();
            double at = 0, ms = 100;
            int x = 0, y = 0;
            if (std::sscanf(v.c_str(), "%lf,%d,%d,%lf", &at, &x, &y, &ms) < 3) { std::fprintf(stderr, "--tap T,X,Y[,MS]\n"); return 2; }
            const std::string what = "tap " + std::to_string(x) + "," + std::to_string(y);
            inputs.push_back({at, at, true, true, 0, 0, x, y, what});
            inputs.push_back({at + ms / 1000, at, true, false, 0, 0, x, y, what});
        } else if (a == "--contrast") userContrast = int(std::strtol(next(), nullptr, 0));
        else if (a == "--screenshot") screenshotPath = next();
        else if (a == "--shot") {
            const std::string v = next();
            const size_t comma = v.find(',');
            if (comma == std::string::npos) { std::fprintf(stderr, "--shot T,PATH\n"); return 2; }
            shots.push_back({std::strtod(v.c_str(), nullptr), v.substr(comma + 1)});
        }
        else if (a == "--save") savePath = next();
        else if (a == "--load") loadPath = next();
        else if (a == "--forward") forwardSeconds = std::strtoull(next(), nullptr, 0);
        else if (a == "--rtc") rtcStart = uint32_t(std::strtoul(next(), nullptr, 0));
        else if (a == "--guest-clock") guestClock = true;
        else if (a == "--reset") {
            const std::string v = next();
            const size_t comma = v.find(',');
            const std::string kind = comma == std::string::npos ? "" : v.substr(comma + 1);
            if (kind != "soft" && kind != "hard") { std::fprintf(stderr, "--reset T,soft|hard\n"); return 2; }
            resets.push_back({std::strtod(v.c_str(), nullptr), kind == "hard"});
        }
        else if (a == "--battery" || a == "--battery-at") {
            std::string v = next();
            double at = -1;
            if (a == "--battery-at") {
                const size_t comma = v.find(',');
                if (comma == std::string::npos) { std::fprintf(stderr, "--battery-at T,SPEC\n"); return 2; }
                at = std::strtod(v.c_str(), nullptr);
                v = v.substr(comma + 1);
            }
            BatteryPower b;
            if (!BatteryPower::Parse(v, b)) { std::fprintf(stderr, "%s: max, level N or host N, then charging or battery\n", a.c_str()); return 2; }
            batteries.push_back({at, b});
        }
        else if (a == "--no-skip") noSkip = true;
        else if (a == "--ir-phone") irPhone = true;
        else if (a == "--modem") dockModem = true;
        else if (a == "--serial-printer") printerPath = next();
        else if (a == "--plp") {
            const std::string v = next();
            const size_t comma = v.find(',');
            if (comma == std::string::npos) { std::fprintf(stderr, "--plp T,LOG\n"); return 2; }
            plpAt = std::strtod(v.c_str(), nullptr);
            plpLogPath = v.substr(comma + 1);
        } else if (a == "--plp-read") plpReadPath = next();
        else if (a == "--plp-clip") plpClipPath = next();
        else if (a == "--plp-paste") plpPaste = next();
        else if (a == "--plp-print") plpPrintPath = next();
        else if (a == "--plp-do") plpActions.push_back(next());
        else if (a == "--pcm") pcmPath = next();
        else if (a == "--peer-load") peerLoadPath = next();
        else if (a == "--ir-log") irLogPath = next();
        else if (a == "--speed") {
            if (std::sscanf(next(), "%" SCNu64 "/%" SCNu64, &speedNum, &speedDen) != 2 || !speedNum || !speedDen) {
                std::fprintf(stderr, "--speed N/D\n");
                return 2;
            }
        } else if (a == "--profile") {
            const std::string v = next();
            const size_t comma = v.find(',');
            if (comma == std::string::npos) { std::fprintf(stderr, "--profile S,FILE\n"); return 2; }
            profileFrom = std::strtod(v.c_str(), nullptr);
            profilePath = v.substr(comma + 1);
        } else if (a == "--repeat") {
            if (std::sscanf(next(), "%lf,%lf,%u", &repeatFrom, &repeatPeriod, &repeatCount) != 3 || repeatPeriod <= 0) {
                std::fprintf(stderr, "--repeat FROM,PERIOD,COUNT\n");
                return 2;
            }
        } else if (a == "--stretch") {
            if (std::sscanf(next(), "%lf,%lf", &stretchSeconds, &stretchFrom) < 1 || stretchSeconds <= 0) {
                std::fprintf(stderr, "--stretch S[,FROM]\n");
                return 2;
            }
        } else if (a == "--peek") peeks.push_back(uint32_t(std::strtoul(next(), nullptr, 0)));
        else { std::fprintf(stderr, "unknown option %s\n", a.c_str()); return 2; }
    }
    auto& inputs = inputsAll;
    auto& shots = shotsAll;
    if (irPhone && !peerLoadPath.empty()) { std::fprintf(stderr, "--ir-phone and --peer-load: one or the other\n"); return 2; }
    if (romPath.empty()) { std::fprintf(stderr, "--rom ROM.bin is needed\n"); return 2; }
    if (repeatCount > 1) {
        std::vector<Input> once;
        for (const Input& in : inputs)
            if (in.pressAt >= repeatFrom && in.pressAt < repeatFrom + repeatPeriod) once.push_back(in);
        for (unsigned k = 1; k < repeatCount; ++k)
            for (Input in : once) {
                in.at += k * repeatPeriod;
                in.pressAt += k * repeatPeriod;
                inputs.push_back(in);
            }
    }
    std::ifstream in(romPath, std::ios::binary);
    std::vector<uint8_t> rom((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (rom.empty()) { std::fprintf(stderr, "%s: can't read it\n", romPath.c_str()); return 1; }
    if (const std::string why = revoBoard::checkRom(rom); !why.empty() && !anyRom) {
        std::fprintf(stderr, "%s: %s\n", romPath.c_str(), why.c_str());
        return 1;
    }

    // The model: --model, else the Revo for an 8 MiB image and the 618c for a 16 MiB one.
    revoBoard::RevoModel model = rom.size() == (16u << 20) ? revoBoard::RevoModel::r618c : revoBoard::RevoModel::revo;
    if (modelName == "revo") model = revoBoard::RevoModel::revo;
    else if (modelName == "revo-plus") model = revoBoard::RevoModel::revoPlus;
    else if (modelName == "mako") model = revoBoard::RevoModel::mako;
    else if (modelName == "618c") model = revoBoard::RevoModel::r618c;
    else if (!modelName.empty()) { std::fprintf(stderr, "--model is revo, revo-plus, mako or 618c\n"); return 2; }
    if (!anyRom && rom.size() != revoBoard::romBytes(model)) {
        std::fprintf(stderr, "%s: the wrong ROM size for --model %s\n", romPath.c_str(), modelName.c_str());
        return 1;
    }
    WindermereOptions options = revoBoard::options(model, rtcStart);
    if (ramMib) options.ramBytes = ramMib << 20;
    if (ramMib || localeSet >= 0) {
        const uint8_t locale = localeSet >= 0 ? uint8_t(localeSet) : uint8_t(options.eeprom.bytes[0x3a] & 0xf);
        options.eeprom = revoEeprom::make(options.ramBytes, "FROND0000000001", locale);
    }
    options.keepClockOnColdStart = !guestClock;
    for (const auto& [ch, v] : adcSet) options.adc[ch] = v;
    std::string error;
    auto machine = WindermereMachine::create(options, rom, fast, error);
    if (!machine) { std::fprintf(stderr, "machine: %s\n", error.c_str()); return 1; }
    machine->userContrast = userContrast;
    if (noSkip) machine->pollSkip = false;
    machine->setClockMultiplier(speedNum, speedDen);
    // A state saved by --save: the run carries on from its time, and times given are still from power on.
    if (!loadPath.empty()) {
        std::ifstream state(loadPath, std::ios::binary);
        const std::vector<uint8_t> data((std::istreambuf_iterator<char>(state)), std::istreambuf_iterator<char>());
        std::string why;
        if (data.empty() || !machine->loadState(data.data(), data.size(), why)) {
            std::fprintf(stderr, "%s: not loaded, %s\n", loadPath.c_str(), data.empty() ? "can't read it" : why.c_str());
            return 1;
        }
        std::printf("%.6f s: state loaded from %s\n", machine->nanoseconds() / 1e9, loadPath.c_str());
        if (forwardSeconds) machine->forwardClock(forwardSeconds);
        // --locale over a loaded state: the EEPROM's locale changes, as the runner's --psion-model does.
        if (localeSet >= 0) {
            RevoEepromContents c = machine->eeprom.contents();
            revoEeprom::setLocale(c, uint8_t(localeSet));
            machine->eeprom.load(c);
        }
    }
    // --pcm: the speaker's frames to a raw file, with the count and peak for the end.
    RevoSpeaker speaker;
    FILE* pcm = nullptr;
    uint64_t pcmFrames = 0, pcmLoud = 0;
    unsigned pcmPeak = 0;
    if (!pcmPath.empty()) {
        if (!(pcm = std::fopen(pcmPath.c_str(), "wb"))) { std::fprintf(stderr, "%s: can't write it\n", pcmPath.c_str()); return 1; }
        speaker.out = [&](uint32_t frame) {
            std::fwrite(&frame, 4, 1, pcm);
            ++pcmFrames;
            const unsigned peak = unsigned(std::abs(int(int16_t(frame))));
            if (peak) ++pcmLoud;
            pcmPeak = std::max(pcmPeak, peak);
        };
        speaker.attach(machine->soc);
        speaker.restart(machine->soc);
    }
    // The second Revo for --peer-load, and the air between the two UART1s.
    std::unique_ptr<WindermereMachine> peer;
    FILE* irLog = nullptr;
    if (!irLogPath.empty() && !(irLog = std::fopen(irLogPath.c_str(), "w"))) {
        std::fprintf(stderr, "%s: can't write it\n", irLogPath.c_str());
        return 1;
    }
    IrEnd ends[2];
    if (!peerLoadPath.empty()) {
        std::ifstream state(peerLoadPath, std::ios::binary);
        const std::vector<uint8_t> data((std::istreambuf_iterator<char>(state)), std::istreambuf_iterator<char>());
        std::string why;
        peer = WindermereMachine::create(options, rom, fast, error);
        if (!peer || data.empty() || !peer->loadState(data.data(), data.size(), why)) {
            std::fprintf(stderr, "%s: not loaded, %s\n", peerLoadPath.c_str(), !peer ? error.c_str() : data.empty() ? "can't read it" : why.c_str());
            return 1;
        }
        peer->setClockMultiplier(speedNum, speedDen);
        if (noSkip) peer->pollSkip = false;
        std::printf("peer: state loaded from %s at %.6f s\n", peerLoadPath.c_str(), peer->nanoseconds() / 1e9);
        ends[0] = {machine.get(), &ends[1], machine->nanoseconds(), "A>B", {}, {}, irLog, 0};
        ends[1] = {peer.get(), &ends[0], peer->nanoseconds(), "B>A", {}, {}, irLog, 0};
        for (IrEnd& e : ends) {
            SerialHostHooks hooks{};
            hooks.context = &e;
            hooks.write = [](uint_fast16_t value, void* c) {
                IrEnd& self = *static_cast<IrEnd*>(c);
                const uint8_t byte = uint8_t(value);
                self.far->in.push_back({self.m->nanoseconds() - self.start + self.far->start, byte});
                logIr(self, byte);
            };
            hooks.pending = [](void* c) {
                IrEnd& self = *static_cast<IrEnd*>(c);
                return !self.in.empty() && self.in.front().first <= self.m->nanoseconds();
            };
            hooks.read = [](void* c) -> uint_fast16_t {
                IrEnd& self = *static_cast<IrEnd*>(c);
                if (self.in.empty()) return hostUartNone;
                const uint8_t b = self.in.front().second;
                self.in.pop_front();
                return b;
            };
            e.m->infraredPort()->SetHooks(&hooks);
        }
    }
    SerialModem modem;
    if (dockModem) {
        std::string why;
        if (!modem.Start(machine->serialPort(), why)) { std::fprintf(stderr, "modem: %s\n", why.c_str()); return 1; }
    }
    SerialPrinter printer;
    unsigned printerJobs = 0;
    if (!printerPath.empty()) {
        std::string why;
        if (!printer.Start(machine->serialPort(), why)) { std::fprintf(stderr, "printer: %s\n", why.c_str()); return 1; }
    }
    HostInfrared phone;
    if (irPhone) {
        std::string why;
        if (!phone.StartPhone(machine->infraredPort(), why)) { std::fprintf(stderr, "ir phone: %s\n", why.c_str()); return 1; }
        ends[0] = {machine.get(), nullptr, machine->nanoseconds(), "Revo>phone", {}, {}, irLog, 0};
        ends[1] = {machine.get(), nullptr, machine->nanoseconds(), "phone>Revo", {}, {}, irLog, 0};
        // Log what the Revo takes from the phone too.
        auto take = machine->soc.uarts[0].take;
        machine->soc.uarts[0].take = [take, &ends](uint8_t& byte, uint64_t at) {
            if (!take(byte, at)) return false;
            logIr(ends[1], byte);
            return true;
        };
    }
    if (breakSet && !historyLength) historyLength = 64;
    bool historyOn = false, hitBreak = false;
    auto historyCheck = [&] {
        if (historyOn || !historyLength || machine->nanoseconds() < uint64_t(historyFrom * 1e9)) return;
        machine->keepHistory(historyLength);
        historyOn = true;
    };
    historyCheck();

    // pc -> instructions run there and the clocks that passed from it to the next.
    std::unordered_map<uint32_t, std::pair<uint64_t, uint64_t>> profile;
    uint64_t profiled = 0, profileClocks = 0, lastClocks = 0;
    bool profileOn = false;
    auto profileCheck = [&] {
        if (profileOn || profilePath.empty() || machine->nanoseconds() < uint64_t(profileFrom * 1e9)) return;
        if (!historyOn) machine->keepHistory(1);
        profileOn = true;
        lastClocks = machine->cycles() - machine->idleCycles();
        machine->stepHook = [&](uint32_t pc) {
            const uint64_t now = machine->cycles() - machine->idleCycles();
            auto& row = profile[pc];
            ++row.first;
            row.second += now - lastClocks;
            ++profiled;
            lastClocks = now;
        };
    };
    profileCheck();

    FILE* trace = stdout;
    if (!tracePath.empty()) {
        trace = std::fopen(tracePath.c_str(), "w");
        if (!trace) { std::fprintf(stderr, "%s: can't write it\n", tracePath.c_str()); return 1; }
    }
    uint64_t traced = 0;
    if (traceLimit) {
        machine->mmioTrace = [&](uint32_t pc, uint32_t pa, unsigned size, bool write, uint32_t value) {
            if (traced >= traceLimit) return;
            ++traced;
            std::fprintf(trace, "%.6f pc %08x %s%u %08x = %08x\n", machine->nanoseconds() / 1e9, pc, write ? "W" : "R",
                         size, pa, value);
        };
    }
    // --plp: the PC end of the Psion link on the dock serial port, scripted to connect, list and read.
    std::unique_ptr<frondPlp::Host> plp;
    FILE* plpLog = nullptr;
    bool plpDone = false;
    auto say = [&](const std::string& text) {
        std::printf("%.6f s: plp: %s\n", machine->uartTimeNs() / 1e9, text.c_str());
        if (plpLog) std::fprintf(plpLog, "%.6f note %s\n", machine->uartTimeNs() / 1e9, text.c_str());
    };
    auto hex = [](const frondPlp::Bytes& b, size_t most) {
        std::string s;
        char t[4];
        for (size_t i = 0; i < b.size() && i < most; ++i) {
            std::snprintf(t, sizeof t, "%02x", b[i]);
            s += t;
        }
        if (b.size() > most) s += "...";
        return s;
    };
    std::deque<std::string> plpDirs;
    std::string plpFound = plpReadPath;
    std::function<void()> plpFind, plpMachine;
    plpMachine = [&] {
        plp->rpcs.Open([&](bool ok) {
            if (!ok) { say("SYS$RPCS didn't open"); plpDone = true; return; }
            plp->rpcs.GetMachineInfo([&](int32_t s, frondPlp::Rpcs::MachineInfo mi) {
                char t[200];
                std::snprintf(t, sizeof t, "machine info %d: type %u \"%s\" ROM %u.%02u(%u) RAM %u ROM size %u uid %016" PRIx64,
                              s, mi.type, mi.name.c_str(), mi.romMajor, mi.romMinor, mi.romBuild, mi.ramSize, mi.romSize, mi.uid);
                say(t);
                plp->rpcs.GetOwnerInfo([&](int32_t s2, std::vector<std::string> lines) {
                    std::string o = "owner " + std::to_string(s2) + ":";
                    for (auto& l : lines) o += " [" + l + "]";
                    say(o);
                    plpDone = true;
                });
            });
        });
    };
    plpFind = [&] {
        if (!plpFound.empty()) {
            const std::string path = plpFound;
            plp->rfsv.ReadFile(path, [&, path](int32_t s, frondPlp::Bytes d) {
                std::string text;
                for (uint8_t c : d) text += c >= 32 && c < 127 ? char(c) : '.';
                if (text.size() > 120) text.resize(120);
                say("read " + path + ": status " + std::to_string(s) + ", " + std::to_string(d.size()) + " bytes " +
                    hex(d, 48) + " \"" + text + "\"");
                plpMachine();
            });
            return;
        }
        if (plpDirs.empty()) { say("no small file found"); plpMachine(); return; }
        const std::string dir = plpDirs.front();
        plpDirs.pop_front();
        plp->rfsv.Dir(dir, [&, dir](int32_t s, std::vector<frondPlp::DirEntry> entries) {
            say("dir " + dir + ": status " + std::to_string(s) + ", " + std::to_string(entries.size()) + " entries");
            for (const auto& e : entries) {
                char t[300];
                std::snprintf(t, sizeof t, "  %-32s %08x %8u uid %08x %08x %08x", e.name.c_str(), e.attributes, e.size,
                              e.uid[0], e.uid[1], e.uid[2]);
                say(t);
                if (e.attributes & frondPlp::Rfsv32::directory) {
                    if (std::count(dir.begin(), dir.end(), '\\') < 3) plpDirs.push_back(dir + e.name + "\\");
                } else if (plpFound.empty() && e.size > 0 && e.size < 8192) {
                    plpFound = dir + e.name;
                }
            }
            plpFind();
        });
    };
    // --plp-do: one job at a time, each after a checkpoint; a failure loads it back and stops.
    std::unique_ptr<frondPlp::HostRemote> plpRemote;
    std::vector<uint8_t> plpCheckpoint;
    bool plpRollback = false;
    std::function<void()> plpNextAction = [&] {
        if (plpActions.empty()) {
            say("jobs done");
            plpDone = true;
            return;
        }
        const std::string action = plpActions.front();
        plpActions.pop_front();
        std::string why;
        plpCheckpoint.clear();
        if (!machine->saveState(plpCheckpoint, why)) say("checkpoint failed: " + why);
        const auto colon = action.find(':');
        const std::string kind = action.substr(0, colon), arg = colon == std::string::npos ? "" : action.substr(colon + 1);
        say("job " + action);
        auto finished = [&, action](frondPlp::JobResult r) {
            say(std::string(r.ok() ? "job ok: " : "job FAILED: ") + action + ": " + r.message);
            if (!r.ok()) {
                plpActions.clear();
                plpRollback = true;
                return;
            }
            plpNextAction();
        };
        auto& remote = *plpRemote;
        auto readHost = [](const std::string& path, frondPlp::Bytes& out) {
            std::ifstream in(path, std::ios::binary);
            if (!in) return false;
            out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
            return true;
        };
        if (kind == "install") {
            frondPlp::Bytes data;
            if (!readHost(arg, data)) return finished({-1, "can't read " + arg});
            const auto slash = arg.find_last_of('/');
            frondPlp::InstallSis(remote, data, slash == std::string::npos ? arg : arg.substr(slash + 1), 'C', finished);
        } else if (kind == "launch") {
            frondPlp::LaunchApp(remote, arg, finished);
        } else if (kind == "backup") {
            frondPlp::BackupDrive(remote, 'C', arg, finished);
        } else if (kind == "restore") {
            frondPlp::RestoreDrive(remote, arg, finished);
        } else if (kind == "put" || kind == "get") {
            const auto arrow = arg.find('>');
            const std::string from = arg.substr(0, arrow), to = arrow == std::string::npos ? "" : arg.substr(arrow + 1);
            if (kind == "put") {
                frondPlp::Bytes data;
                if (!readHost(from, data)) return finished({-1, "can't read " + from});
                remote.Write(frondPlp::Utf8ToLatin1(to), data, [finished, n = data.size()](int32_t st) {
                    finished({st, st ? frondPlp::ErrorText(st) : std::to_string(n) + " bytes written"});
                });
            } else {
                remote.Read(frondPlp::Utf8ToLatin1(from), [finished, to](int32_t st, frondPlp::Bytes d) {
                    if (st) return finished({st, frondPlp::ErrorText(st)});
                    std::ofstream(to, std::ios::binary).write(reinterpret_cast<const char*>(d.data()), std::streamsize(d.size()));
                    finished({0, std::to_string(d.size()) + " bytes read"});
                });
            }
        } else if (kind == "list") {
            remote.Dir(frondPlp::Utf8ToLatin1(arg), [finished](int32_t st, std::vector<frondPlp::DirEntry> entries) {
                std::string text = std::to_string(entries.size()) + " entries";
                for (const auto& e : entries)
                    text += "\n  " + std::string(e.attributes & frondPlp::Rfsv32::directory ? "d " : "f ") +
                            frondPlp::Latin1ToUtf8(e.name) + " " + std::to_string(e.size);
                finished({st, text});
            });
        } else {
            finished({-1, "unknown job"});
        }
    };
    auto plpStart = [&] {
        plpLog = std::fopen(plpLogPath.c_str(), "w");
        if (!plpLog) { std::fprintf(stderr, "%s: can't write it\n", plpLogPath.c_str()); return false; }
        plp = std::make_unique<frondPlp::Host>([&] { return machine->uartTimeNs(); });
        plp->ncp.hostTime = [] { return uint32_t(1767225600u); };  // 2026-01-01, fixed so runs repeat
        plp->link.trace = [&](bool fromPsion, const frondPlp::Bytes& f) {
            std::fprintf(plpLog, "%.6f %s %s\n", machine->uartTimeNs() / 1e9, fromPsion ? "psion" : "pc", hex(f, 4096).c_str());
        };
        plp->link.changed = [&, inner = plp->link.changed](bool up) {
            say(up ? "link up" : "link down");
            if (inner) inner(up);
        };
        plp->ncp.traceControl = [&](bool fromPsion, uint8_t type, const frondPlp::Bytes& body) {
            say(std::string(fromPsion ? "ncp << " : "ncp >> ") + std::to_string(type) + " " + hex(body, 64));
        };
        plp->ncp.ready = [&] {
            say("ncp ready, Psion NCP version " + std::to_string(plp->ncp.PsionVersion()));
            if (!plpActions.empty()) {
                plpRemote = std::make_unique<frondPlp::HostRemote>(*plp);
                plpNextAction();
                return;
            }
            plp->rfsv.Open([&](bool ok) {
                if (!ok) { say("SYS$RFSV didn't open"); plpDone = true; return; }
                if (!plpPrintPath.empty()) {
                    plpPrintNext = [&] {
                        plp->wprt.Get([&](int32_t s, const frondPlp::Bytes& d) {
                            if (s != frondPlp::errNone) { say("print get " + std::to_string(s)); return; }
                            const bool cancelled = frondPlp::Wprt::Cancelled(d);
                            const bool last = !d.empty() && d[0] == frondPlp::Wprt::lastPacket;
                            if (!cancelled) {
                                const std::string out = plpPrintPath + "." + std::to_string(plpPrintJob + 1);
                                if (FILE* f = std::fopen(out.c_str(), "ab")) {
                                    std::fwrite(d.data(), 1, d.size(), f);
                                    std::fclose(f);
                                }
                            }
                            say("print packet " + std::to_string(d.size()) + " bytes, " + hex(d, 24) +
                                (cancelled ? " (cancelled)" : last ? " (job's last)" : ""));
                            if (last) ++plpPrintJob;
                            plpPrintNext();
                        });
                    };
                    plp->wprt.Open([&](bool ok2) {
                        if (!ok2) { say("SYS$WPRT didn't open"); return; }
                        plp->wprt.Init([&](bool ok3) {
                            say(ok3 ? "print server ready" : "print init failed");
                            if (ok3) plpPrintNext();
                        });
                    });
                    return;
                }
                if (!plpClipPath.empty()) {
                    plp->rclip.changed = [&] {
                        say("clipboard changed");
                        plp->rfsv.ReadFile(frondPlp::Rclip::clipboardFile, [&](int32_t s, frondPlp::Bytes d) {
                            static int n = 0;
                            const std::string out = plpClipPath + "." + std::to_string(++n);
                            if (FILE* f = std::fopen(out.c_str(), "wb")) {
                                std::fwrite(d.data(), 1, d.size(), f);
                                std::fclose(f);
                            }
                            say("clipboard read " + std::to_string(s) + ", " + std::to_string(d.size()) + " bytes to " + out +
                                ", text \"" + frondPlp::ClipboardText(d).substr(0, 200) + "\"");
                        });
                    };
                    // Without PsiWin's ClipSvr.rsy on the Psion the channel won't open: read the file once.
                    auto open = [&] {
                        plp->rclip.Open([&](bool ok2) {
                            say(ok2 ? "clipboard open" : "clipboard didn't open, reading the file once");
                            if (!ok2) plp->rclip.changed();
                        });
                    };
                    if (plpPaste.empty()) {
                        open();
                    } else {
                        plp->rfsv.WriteFile(frondPlp::Rclip::clipboardFile, frondPlp::ClipboardFile(plpPaste),
                                            [&, open](int32_t s) {
                                                say("clipboard written " + std::to_string(s));
                                                open();
                                            });
                    }
                    return;
                }
                plp->rfsv.DriveList([&](int32_t s, uint32_t bits) {
                    std::string d;
                    for (int i = 0; i < 26; ++i)
                        if (bits >> i & 1) d += char('A' + i);
                    say("drives " + std::to_string(s) + ": " + d);
                    plpDirs.push_back("C:\\");
                    plpFind();
                });
            });
        };
        HostUartPort* port = machine->serialPort();
        if (!port->Attach(frondPlp::Host::ReadByte, frondPlp::Host::WriteByte, frondPlp::Host::HasBytes,
                          [](void*) { std::printf("plp: serial port taken off\n"); }, plp.get())) {
            std::fprintf(stderr, "plp: the serial port won't take a peer\n");
            return false;
        }
        port->SetInputs(hostUartCts | hostUartDsr | hostUartDcd);
        say("attached, UART2 " + std::to_string(port->Mode().baud) + " baud, receiver " +
            (port->ReceiverEnabled() ? "on" : "off"));
        plp->Start();
        return true;
    };
    std::string lines[2];
    machine->uartSink = [&](unsigned n, uint8_t byte) {
        // UART1 on the air is IrLAP frames, logged with --ir-log.
        if (n == 0 && machine->infraredOn()) {
            if (!peer) logIr(ends[0], byte);
            return;
        }
        if (n == 1 && plp) return;
        // To the modem: AT commands end in CR; once PPP starts (its 0x7e flags) the bytes aren't logged.
        if (n == 1 && dockModem) {
            static bool ppp = false;
            if (byte == 0x7e && !ppp) {
                ppp = true;
                std::printf("%.6f s: uart2: PPP starts\n", machine->nanoseconds() / 1e9);
            }
            if (ppp) return;
            if (byte == '\r' || byte == '\n') {
                if (!lines[1].empty()) std::printf("%.6f s: uart2: %s\n", machine->nanoseconds() / 1e9, lines[1].c_str());
                lines[1].clear();
            } else if (lines[1].size() < 200) {
                lines[1] += byte >= 32 && byte < 127 ? char(byte) : '.';
            }
            return;
        }
        if (byte == '\n' || lines[n].size() > 200) {
            std::printf("uart%u: %s\n", n + 1, lines[n].c_str());
            lines[n].clear();
        } else if (byte != '\r') {
            lines[n] += char(byte);
        }
    };

    auto shootOf = [&](WindermereMachine* machine, const std::string& path) {
        WinFrame frame;
        std::vector<uint8_t> grey;
        unsigned w = 0, h = 0;
        if (!machine->screen(frame) || !machine->screenGrey(grey, w, h)) {
            std::printf("%.6f s: no screen to save for %s (DBAR1 %08x)\n", machine->nanoseconds() / 1e9, path.c_str(),
                        machine->soc.lcd.frame());
            return;
        }
        if (!writePng(path, w, h, grey)) {
            std::fprintf(stderr, "%s: can't write it\n", path.c_str());
            return;
        }
        std::printf("%.6f s: screen %ux%u at %u bpp, contrast %u%s saved to %s\n", machine->nanoseconds() / 1e9, w, h,
                    frame.bpp, machine->contrast(), machine->soc.lcd.on() ? "" : " (panel off)", path.c_str());
    };
    auto shoot = [&](const std::string& path) { shootOf(machine.get(), path); };
    size_t nextShot = 0;
    std::sort(shots.begin(), shots.end(), [](const Shot& x, const Shot& y) { return x.at < y.at; });
    auto shotsDue = [&] {
        while (nextShot < shots.size() && machine->nanoseconds() >= uint64_t(shots[nextShot].at * 1e9))
            shoot(shots[nextShot++].path);
    };

    std::stable_sort(inputs.begin(), inputs.end(), [](const Input& x, const Input& y) { return x.at < y.at; });
    std::stable_sort(peerInputs.begin(), peerInputs.end(), [](const Input& x, const Input& y) { return x.at < y.at; });
    std::sort(peerShots.begin(), peerShots.end(), [](const Shot& x, const Shot& y) { return x.at < y.at; });
    size_t nextPeerInput = 0, nextPeerShot = 0;
    // The peer runs to this machine's time (both from the run's start), with its input and shots on the way.
    auto peerCatchUp = [&] {
        if (!peer) return;
        const uint64_t target = machine->nanoseconds() - ends[0].start + ends[1].start;
        for (;;) {
            const uint64_t mine = peer->nanoseconds() - ends[1].start + ends[0].start;
            while (nextPeerInput < peerInputs.size() && mine >= uint64_t(peerInputs[nextPeerInput].at * 1e9)) {
                const Input& in = peerInputs[nextPeerInput++];
                if (in.pen) peer->setPen(in.down, in.x, in.y);
                else peer->setKey(in.column, in.row, in.down);
                std::printf("%.6f s: peer %s %s%s\n", mine / 1e9, in.what.c_str(), in.down ? "down" : "up",
                            peer->inStandby() ? " (in standby)" : "");
            }
            while (nextPeerShot < peerShots.size() && mine >= uint64_t(peerShots[nextPeerShot].at * 1e9)) {
                std::printf("peer: ");
                shootOf(peer.get(), peerShots[nextPeerShot++].path);
            }
            if (peer->nanoseconds() >= target) break;
            const uint64_t ns = std::min<uint64_t>(target - peer->nanoseconds(), 250000);
            if (peer->run(std::max<uint64_t>(1, ns * peer->runHz() / 1000000000)) != WinStop::budget) {
                std::printf("peer stopped: %s\n", peer->stopText().c_str());
                peer.reset();
                return;
            }
        }
    };
    size_t nextInput = 0;
    auto inputsDue = [&] {
        while (nextInput < inputs.size() && machine->nanoseconds() >= uint64_t(inputs[nextInput].at * 1e9)) {
            const Input& in = inputs[nextInput++];
            if (in.pen) machine->setPen(in.down, in.x, in.y);
            else machine->setKey(in.column, in.row, in.down);
            std::printf("%.6f s: %s %s%s\n", machine->nanoseconds() / 1e9, in.what.c_str(), in.down ? "down" : "up",
                        machine->inStandby() ? " (in standby)" : "");
        }
    };
    std::sort(resets.begin(), resets.end(), [](const Reset& x, const Reset& y) { return x.at < y.at; });
    size_t nextReset = 0;
    std::stable_sort(batteries.begin(), batteries.end(), [](const Battery& x, const Battery& y) { return x.at < y.at; });
    size_t nextBattery = 0;
    auto batteriesDue = [&] {
        while (nextBattery < batteries.size() && machine->nanoseconds() >= uint64_t(std::max(0.0, batteries[nextBattery].at) * 1e9)) {
            const BatteryPower& b = batteries[nextBattery++].spec;
            machine->setPower(revoPower::inputs(b));
            std::printf("%.6f s: battery %s, channel 2 %u\n", machine->nanoseconds() / 1e9, b.Describe().c_str(),
                        unsigned(machine->power().battery));
        }
    };
    batteriesDue();
    auto resetsDue = [&] {
        while (nextReset < resets.size() && machine->nanoseconds() >= uint64_t(resets[nextReset].at * 1e9)) {
            const bool hard = resets[nextReset++].hard;
            if (hard) machine->hardReset(machine->soc.rtc.seconds);
            else machine->softReset();
            if (pcm) speaker.restart(machine->soc);
            std::printf("%.6f s: %s reset\n", machine->nanoseconds() / 1e9, hard ? "hard" : "soft");
        }
    };
    // CPU clocks to the next input, shot or reset, at least 1.
    auto clocksToNext = [&](uint64_t most) {
        uint64_t next = UINT64_MAX;
        if (nextInput < inputs.size()) next = uint64_t(inputs[nextInput].at * 1e9);
        if (nextShot < shots.size()) next = std::min(next, uint64_t(shots[nextShot].at * 1e9));
        if (nextReset < resets.size()) next = std::min(next, uint64_t(resets[nextReset].at * 1e9));
        if (nextBattery < batteries.size()) next = std::min(next, uint64_t(std::max(0.0, batteries[nextBattery].at) * 1e9));
        if (next == UINT64_MAX) return most;
        const uint64_t now = machine->nanoseconds();
        if (next <= now) return uint64_t(1);
        return std::max<uint64_t>(1, std::min<uint64_t>(most, (next - now) * machine->runHz() / 1000000000 + 1));
    };

    const uint64_t limitNs = uint64_t(seconds * 1e9);
    uint64_t reported = 0;

    // --stretch: host wall and process CPU time against guest time, busy clocks and instructions.
    struct Mark {
        uint64_t ns = 0, clocks = 0, idle = 0, instructions = 0;
        double wall = 0, cpu = 0;
    };
    auto markNow = [&] {
        Mark m;
        m.ns = machine->nanoseconds();
        m.clocks = machine->cycles();
        m.idle = machine->idleCycles();
        m.instructions = machine->jitRetired() + machine->leanRetired() + machine->stepRetired();
        m.wall = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
        timespec t{};
        clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &t);
        m.cpu = t.tv_sec + t.tv_nsec / 1e9;
        return m;
    };
    struct Stretch {
        double from, to, wall, cpu, busy, mips;
        uint64_t busyClocks;
    };
    std::vector<Stretch> stretches;
    bool stretchOn = false;
    Mark stretchStart{}, stretchesStart{};
    auto stretchOf = [&](const Mark& a, const Mark& b) {
        Stretch st;
        st.from = a.ns / 1e9;
        st.to = b.ns / 1e9;
        st.wall = b.wall - a.wall;
        st.cpu = b.cpu - a.cpu;
        const uint64_t clocks = b.clocks - a.clocks;
        st.busyClocks = clocks - (b.idle - a.idle);
        st.busy = clocks ? double(st.busyClocks) / double(clocks) : 0;
        // Fast counts its instructions; Exact's are estimated at its boot average of 3.5 clocks each.
        const double instructions =
            machine->fastEngine() ? double(b.instructions - a.instructions) : double(st.busyClocks) / 3.5;
        st.mips = st.wall > 0 ? instructions / st.wall / 1e6 : 0;
        return st;
    };
    auto printStretch = [&](const char* what, const Stretch& st) {
        std::printf("%s %.3f-%.3f s: host %.1f ms wall %.1f ms cpu, %.2fx real time, busy %.1f%% (%" PRIu64
                    " clocks), %.1f guest MIPS\n",
                    what, st.from, st.to, st.wall * 1e3, st.cpu * 1e3, st.wall > 0 ? (st.to - st.from) / st.wall : 0,
                    st.busy * 100, st.busyClocks, st.mips);
    };
    auto stretchCheck = [&] {
        if (stretchSeconds <= 0) return;
        const uint64_t now = machine->nanoseconds();
        if (!stretchOn) {
            if (now < uint64_t(stretchFrom * 1e9)) return;
            stretchOn = true;
            stretchStart = stretchesStart = markNow();
            return;
        }
        if (now - stretchStart.ns < uint64_t(stretchSeconds * 1e9)) return;
        const Mark m = markNow();
        stretches.push_back(stretchOf(stretchStart, m));
        printStretch("stretch", stretches.back());
        stretchStart = m;
    };
    stretchCheck();
    bool mmuSeen = false;
    // A slice of 1/256 s at the fast clock, so ticks show up as they're taken.
    const uint64_t slice = 36864000 / 256 * speedNum / speedDen;
    while (machine->nanoseconds() < limitNs && !hitBreak) {
        historyCheck();
        profileCheck();
        resetsDue();
        batteriesDue();
        inputsDue();
        if (historyOn && breakSet) {
            // One instruction at a time to the break.
            WinStop stop = WinStop::budget;
            for (uint64_t start = machine->cycles(); machine->cycles() - start < slice; ) {
                stop = machine->run(1);
                if (stop != WinStop::budget) break;
                if (machine->pc() == breakPc) { hitBreak = true; break; }
            }
            if (stop != WinStop::budget) break;
        } else if (machine->run(clocksToNext(peer || irPhone || plp || dockModem || printer.Active() ? machine->runHz() / 4000 : slice)) != WinStop::budget) break;
        if (pcm) speaker.advanceTo(machine->nanoseconds());
        if (!plp && plpAt >= 0 && machine->nanoseconds() >= uint64_t(plpAt * 1e9) && !plpStart()) return 1;
        if (plp) plp->Service();
        if (plpRollback) {
            plpRollback = false;
            std::string why;
            if (plpCheckpoint.empty() || !machine->loadState(plpCheckpoint.data(), plpCheckpoint.size(), why))
                say("rollback failed: " + why);
            else
                say("rolled back to the checkpoint");
            if (pcm) speaker.restart(machine->soc);
            plpDone = true;
        }
        peerCatchUp();
        if (irPhone) phone.Service();
        if (dockModem) modem.Service();
        if (printer.Active()) {
            static uint32_t seenDrops = 0, seenRises = 0;
            uint32_t drops = 0, rises = 0;
            if (machine->serialPort()->DtrEdges(drops, rises) && (drops != seenDrops || rises != seenRises)) {
                std::printf("%.6f s: printer: DTR %s (%u drops, %u rises)\n", machine->nanoseconds() / 1e9,
                            drops != seenDrops && rises != seenRises ? "blip" : drops != seenDrops ? "down" : "up",
                            drops, rises);
                seenDrops = drops;
                seenRises = rises;
            }
            printer.Service();
            if (printer.HeldJobs() != printerJobs) {
                printerJobs = printer.HeldJobs();
                std::printf("%.6f s: printer: job %u ended, %zu bytes held\n", machine->nanoseconds() / 1e9, printerJobs,
                            printer.HeldBytes());
            }
        }
        shotsDue();
        stretchCheck();
        const uint32_t pc = machine->pc();
        if (!mmuSeen && pc >= 0x50000000 && pc < 0x51000000) {
            mmuSeen = true;
            std::printf("%.6f s: running from virtual ROM, pc %08x\n", machine->nanoseconds() / 1e9, pc);
        }
        const uint64_t acks = machine->soc.tickAcks;
        if (every && acks / every != reported / every) {
            const uint32_t cpsr = cpuGetRegExternal(machine->cpu(), ARM_REG_NUM_CPSR);
            std::printf("%.6f s: ticks %" PRIu64 " raised, %" PRIu64 " taken, pc %08x%s %s, INTENS %04x%s\n",
                        machine->nanoseconds() / 1e9, machine->soc.rtc.ticks, acks, pc,
                        pc >= ekernStart && pc < ekernEnd ? " (EKern)" : "", modeName(cpsr), machine->soc.intc.enabled,
                        machine->inStandby() ? " standby" : machine->halted() ? " halted" : "");
        }
        reported = acks;
        if (ticksWanted && acks >= ticksWanted) break;
    }
    if (stretchOn && !stretches.empty()) {
        printStretch("stretches all", stretchOf(stretchesStart, stretchStart));
        const Stretch* slowest = &stretches[0];
        for (const Stretch& st : stretches)
            if ((st.to - st.from) / st.wall < (slowest->to - slowest->from) / slowest->wall) slowest = &st;
        printStretch("stretch slowest", *slowest);
    }
    if (!screenshotPath.empty()) shoot(screenshotPath);
    if (profileOn) {
        machine->stepHook = nullptr;
        std::vector<std::pair<uint32_t, std::pair<uint64_t, uint64_t>>> rows(profile.begin(), profile.end());
        std::sort(rows.begin(), rows.end(), [](const auto& a, const auto& b) { return a.second.first > b.second.first; });
        for (const auto& row : rows) profileClocks += row.second.second;
        FILE* out = std::fopen(profilePath.c_str(), "w");
        if (!out) { std::fprintf(stderr, "%s: can't write it\n", profilePath.c_str()); return 1; }
        std::fprintf(out, "instructions %" PRIu64 " busy clocks %" PRIu64 " from %.3f s to %.3f s\n", profiled, profileClocks,
                     profileFrom, machine->nanoseconds() / 1e9);
        for (size_t i = 0; i < rows.size() && i < 2000; ++i)
            std::fprintf(out, "%08x %" PRIu64 " %" PRIu64 "\n", rows[i].first, rows[i].second.first, rows[i].second.second);
        std::fclose(out);
        std::printf("profile: %" PRIu64 " instructions, %" PRIu64 " busy clocks\n", profiled, profileClocks);
    }
    if (!savePath.empty()) {
        std::vector<uint8_t> data;
        std::string why;
        std::ofstream state(savePath, std::ios::binary);
        if (!machine->saveState(data, why) || !state.write(reinterpret_cast<const char*>(data.data()), std::streamsize(data.size()))) {
            std::fprintf(stderr, "%s: not saved, %s\n", savePath.c_str(), why.empty() ? "can't write it" : why.c_str());
            return 1;
        }
        std::printf("%.6f s: state saved to %s, %zu bytes\n", machine->nanoseconds() / 1e9, savePath.c_str(), data.size());
    }
    for (unsigned n = 0; n < 2; ++n)
        if (!lines[n].empty()) std::printf("uart%u: %s\n", n + 1, lines[n].c_str());

    const uint32_t* r = cpuGetRegisters(machine->cpu());
    const uint32_t cpsr = cpuGetRegExternal(machine->cpu(), ARM_REG_NUM_CPSR);
    std::printf("time %.6f s, %" PRIu64 " clocks (%" PRIu64 " halted), CPU at %u Hz\n", machine->nanoseconds() / 1e9,
                machine->cycles(), machine->idleCycles(), machine->soc.cpuHz());
    std::printf("poll skips %" PRIu64 ", %" PRIu64 " clocks\n", machine->pollSkips(), machine->pollSkipClocks());
    if (machine->fastEngine())
        std::printf("engine fast: %" PRIu64 " instructions translated, %" PRIu64 " lean, %" PRIu64 " stepped\n",
                    machine->jitRetired(), machine->leanRetired(), machine->stepRetired());
    else
        std::printf("engine exact%s\n", fast ? " (Fast isn't in this build)" : "");
    std::printf("ticks %" PRIu64 " raised, %" PRIu64 " taken, %" PRIu64 " watchdog; HALT %u, INTENS %04x, INTSR raw %04x\n",
                machine->soc.rtc.ticks, machine->soc.tickAcks, machine->soc.rtc.watchdogs, machine->soc.power.halts,
                machine->soc.intc.enabled, machine->soc.intc.raw);
    std::printf("TC1 ctrl %02x load %04x, TC2 ctrl %02x load %04x; RTC %08x; DRAMCFG %08x MEMCFG1 %08x; ADC %" PRIu64
                " conversions; UART1 %" PRIu64 " bytes, UART2 %" PRIu64 "; empty bank accesses %" PRIu64 "\n",
                machine->soc.timers[0].ctrl, machine->soc.timers[0].load, machine->soc.timers[1].ctrl,
                machine->soc.timers[1].load, machine->soc.rtc.seconds, machine->soc.dramcfg, machine->soc.memcfg1,
                machine->soc.ssp.conversions, machine->soc.uarts[0].sent, machine->soc.uarts[1].sent,
                machine->emptyBankAccesses);
    std::printf("regs:");
    for (unsigned i = 0; i < 16; ++i) std::printf(" r%u=%08x", i, r[i]);
    std::printf(" cpsr=%08x (%s)\n", cpsr, modeName(cpsr));
    {
        const Windermere& s = machine->soc;
        std::printf("lcd:");
        for (unsigned i = 0; i < 12; ++i) std::printf(" %03x=%08x", 0x200 + 4 * i, s.lcd.reg[i]);
        std::printf(" pumpcon=%08x lcdmux=%02x\n", s.pumpcon, s.gpio.lcdmux);
        std::printf("adc conversions by channel:");
        for (unsigned c = 0; c < 8; ++c) std::printf(" %" PRIu64, s.ssp.channelConversions[c]);
        std::printf("\n");
    }
    {
        const RevoGauge& g = machine->gauge;
        std::printf("gauge: discharge %u charge %u self %u, ram 6c %02x%02x%02x%02x 70 %02x%02x 72 %02x, %" PRIu64 " reads answered\n",
                    g.dcr, g.ccr, g.scr, g.ram[0x6f], g.ram[0x6e], g.ram[0x6d], g.ram[0x6c], g.ram[0x71], g.ram[0x70],
                    g.ram[0x72], g.replies);
    }
    if (peer || irPhone) {
        std::printf("ir: %s %" PRIu64 " frames", ends[0].name, ends[0].frames);
        if (peer) std::printf(", %s %" PRIu64 " frames, peer at %.6f s", ends[1].name, ends[1].frames, peer->nanoseconds() / 1e9);
        if (irPhone) std::printf(", phone %s", phone.PhoneStats().c_str());
        std::printf("; UART1 overruns %" PRIu64 "%s\n", machine->soc.uarts[0].overruns,
                    peer ? (", peer " + std::to_string(peer->soc.uarts[0].overruns)).c_str() : "");
    }
    if (irLog) std::fclose(irLog);
    if (printer.Active()) {
        std::printf("printer: %s, %u dropped\n", printer.Describe().c_str(), printer.Dropped());
        struct Out {
            static RawPrintJob::Publication Write(void* path, const uint8_t* d, size_t n) {
                FILE* f = std::fopen(static_cast<std::string*>(path)->c_str(), "wb");
                if (!f) return RawPrintJob::Publication::rejected;
                const bool ok = std::fwrite(d, 1, n, f) == n;
                return std::fclose(f) == 0 && ok ? RawPrintJob::Publication::published : RawPrintJob::Publication::rejected;
            }
        };
        if (printer.HeldBytes()) printer.Save(Out::Write, &printerPath);
    }
    if (dockModem) {
        const auto* ppp = modem.Ppp();
        std::printf("modem: %s, ppp lcp %s ipcp %s, %u bad frames; UART2 overruns %" PRIu64 "\n", modem.Describe().c_str(),
                    ppp->LcpOpen() ? "open" : "closed", ppp->IpcpOpen() ? "open" : "closed", ppp->BadFrames(),
                    machine->soc.uarts[1].overruns);
    }
    if (plp) {
        const auto c = plp->link.GetCounters();
        std::printf("plp: %s, frames in %" PRIu64 " out %" PRIu64 ", resends %" PRIu64 ", duplicates %" PRIu64
                    ", bad frames %" PRIu64 "; UART2 overruns %" PRIu64 "\n",
                    plpDone ? "script done" : "script not done", c.framesIn, c.framesOut, c.resends, c.duplicates,
                    c.badFrames, machine->soc.uarts[1].overruns);
        machine->serialPort()->Detach();
        plp.reset();
    }
    if (plpLog) std::fclose(plpLog);
    {
        const WinCodec& c = machine->soc.codec;
        std::printf("codec: CONFG %02x, %" PRIu64 " bytes written, %" PRIu64 " sent, %" PRIu64 " underruns, %" PRIu64
                    " overruns; BZCONT %02x\n", c.confg, c.samples, c.played, c.underruns, c.overruns, machine->soc.bzcont);
    }
    if (pcm) {
        speaker.advanceTo(machine->nanoseconds());
        std::fclose(pcm);
        std::printf("pcm: %" PRIu64 " frames, %" PRIu64 " not silent, peak %u, to %s\n", pcmFrames, pcmLoud, pcmPeak,
                    pcmPath.c_str());
    }
    for (const uint32_t va : peeks) {
        uint32_t word = 0;
        if (cpuInspectRead(machine->cpu(), va, &word, 4)) std::printf("peek %08x: %08x\n", va, word);
        else std::printf("peek %08x: not mapped\n", va);
    }
    if (digest) {
        // FNV-1a over DRAM and the blocks' registers that hold state.
        const Windermere& s = machine->soc;
        std::vector<uint32_t> blocks = {s.intc.raw, s.intc.enabled, s.rtc.seconds, s.rtc.match, s.rtc.sub,
                                        s.power.pwrcnt, s.memcfg1, s.memcfg2, s.dramcfg, s.pumpcon, s.bzcont};
        for (const auto& t : s.timers) blocks.insert(blocks.end(), {t.load, t.value, t.ctrl});
        for (unsigned p = 0; p < WinGpio::count; ++p) blocks.insert(blocks.end(), {s.gpio.data[p], s.gpio.ddr[p]});
        for (uint32_t v : s.lcd.reg) blocks.push_back(v);
        std::vector<uint32_t> regs(r, r + 16);
        regs.push_back(cpsr);
        std::printf("digest: clocks %" PRIu64 " idle %" PRIu64 " dram %016" PRIx64 " blocks %016" PRIx64 " regs %016" PRIx64 "\n",
                    machine->cycles(), machine->idleCycles(), fnv(machine->dram(), machine->dramBytes()),
                    fnv(blocks.data(), blocks.size() * 4), fnv(regs.data(), regs.size() * 4));
    }
    if (historyOn) {
        std::printf("last pcs:");
        for (const uint32_t pc : machine->recentPcs()) std::printf(" %08x", pc);
        std::printf("\n");
    }
    const WinStop stop = machine->stopInfo().stop;
    if (hitBreak) {
        std::printf("stopped: break at %08x\n", breakPc);
    } else if (stop == WinStop::running || stop == WinStop::budget) {
        if (ticksWanted && machine->soc.tickAcks >= ticksWanted) std::printf("stopped: %" PRIu64 " ticks taken\n", machine->soc.tickAcks);
        else std::printf("stopped: guest time limit\n");
    } else {
        std::printf("stopped: %s\n", machine->stopText().c_str());
    }
    if (trace != stdout) std::fclose(trace);
    return stop == WinStop::running || stop == WinStop::budget ? 0 : 3;
}
