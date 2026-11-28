#ifndef FROND_REVO_BOARD_H
#define FROND_REVO_BOARD_H

// The Psion Revo board around the Windermere: ROM split over CS0 and CS1, DRAM size, the board's pin levels,
// the ADC inputs and the EEPROM. Only options; the machine is windermere_machine.h.

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "revo_eeprom.h"

struct WindermereOptions {
    // Bytes of ROM on each of CS0 and CS1: the image's first half goes on CS0 (0x00000000), the second on
    // CS1 (0x10000000), each repeating through its 256 MiB.
    uint32_t romChipBytes = 4u << 20;
    // DRAM on the first bank (0xc0000000), repeating through its 256 MiB; the other three banks are empty.
    uint32_t ramBytes = 8u << 20;
    // Board inputs on ports A to E where the pin isn't driven (keys come in through keyboardRows).
    // ASSUMPTION "Revo idle pins": all low (no dock, no DC) until M6 reads what each pin means, but PD7,
    // the HDQ line to the BQ2018 fuel gauge, which idles high (pulled up).
    uint8_t pinLevels[5] = {0, 0, 0, 0x80, 0};
    // ADC inputs, 12 bits. EKern (0x50004130, 0x50004224) takes each as n * 3600 / 4096 and the battery as
    // channel 2 * 1300 / channel 6, in mV, then a percentage from a table over 2050 to 3300 mV; at 0 % with
    // no DC power it shows Recharge! and switches off. ASSUMPTION "Revo ADC battery levels": channel 6 is a
    // 1300 mV reference (1479) and channel 2 a battery at 3000 mV (3413), which boots to the desktop;
    // 2500 mV still switches off. M6 finds the real scale.
    uint16_t adc[8] = {0, 0, 3413, 0, 0, 0, 1479, 0};
    // RTC seconds at power on, from 2000-01-01 00:00: EPOC keeps the RTC as seconds from that TTime (EKern's
    // base at 0x80000c90, used by 0x5000c5e0 and 0x5000c628).
    uint32_t rtcStart = 0;
    // EPOC's cold start always sets its default time (10:10 on 1 Jan of the ROM's year) over the RTC. Frond
    // drops that one setting so a new or hard reset Revo keeps the RTC's time, as a Palm keeps its clock.
    // Off, the guest's default time stands, as on the real Revo.
    bool keepClockOnColdStart = true;
    RevoEepromContents eeprom = revoEeprom::make(8u << 20, "FROND0000000001", 0);
};

namespace revoBoard {
constexpr uint32_t romBase = 0x50000000;
constexpr uint32_t hardwareVariant = 0x07060001;

inline uint32_t word(const std::vector<uint8_t>& rom, size_t at) {
    uint32_t v = 0;
    if (at + 4 <= rom.size()) std::memcpy(&v, rom.data() + at, 4);
    return v;
}

// A Revo-family ROM image: 8 or 16 MiB, the reset and undefined branches, ROM base 0x50000000 at 0x8c and
// the image size at 0x90. Empty when it is one, else why not.
inline std::string checkRom(const std::vector<uint8_t>& rom) {
    if (rom.size() != (8u << 20) && rom.size() != (16u << 20)) return "not an 8 or 16 MiB image";
    if (word(rom, 0) != 0xea00003e || word(rom, 4) != 0xea0003cc) return "no EPOC reset branches at 0";
    if (word(rom, 0x8c) != romBase) return "ROM base at 0x8c isn't 0x50000000";
    if (word(rom, 0x90) != rom.size()) return "ROM size at 0x90 doesn't match the file";
    return {};
}

// The keyboard: 8 columns, KSCAN picks which are driven high, and 7 rows on PA0-6 that read high where a key
// down joins them to a driven column. EKeyb (0x500814b4) scans column n with KSCAN 8 + n and takes index
// n * 7 + row into its scancode table at 0x50081a2c; this table is that one, named by EPOC scancode.
// Letters and digits are their own scancodes; names starting "sc" are scancodes not named yet.
// ASSUMPTION "Revo keyboard diodes": no ghost keys, any number of keys down read as they are (EKeyb
// itself drops chords of more than two non-modifier keys).
struct RevoKey {
    const char* name;
    uint8_t column, row, scancode;
};
inline constexpr RevoKey revoKeys[] = {
    {"6", 0, 0, 0x36}, {"5", 0, 1, 0x35}, {"4", 0, 2, 0x34}, {"3", 0, 3, 0x33}, {"2", 0, 4, 0x32}, {"1", 0, 5, 0x31},
    {"sc9e", 0, 6, 0x9e},
    {"sc7e", 1, 0, 0x7e}, {"backspace", 1, 1, 0x01}, {"0", 1, 2, 0x30}, {"9", 1, 3, 0x39}, {"8", 1, 4, 0x38},
    {"7", 1, 5, 0x37}, {"sc9c", 1, 6, 0x9c},
    {"y", 2, 0, 0x59}, {"t", 2, 1, 0x54}, {"r", 2, 2, 0x52}, {"e", 2, 3, 0x45}, {"w", 2, 4, 0x57}, {"q", 2, 5, 0x51},
    {"esc", 2, 6, 0x04},
    {"enter", 3, 0, 0x03}, {"l", 3, 1, 0x4c}, {"p", 3, 2, 0x50}, {"o", 3, 3, 0x4f}, {"i", 3, 4, 0x49}, {"u", 3, 5, 0x55},
    {"menu", 3, 6, 0x94},
    {"g", 4, 0, 0x47}, {"f", 4, 1, 0x46}, {"d", 4, 2, 0x44}, {"s", 4, 3, 0x53}, {"a", 4, 4, 0x41}, {"tab", 4, 5, 0x02},
    {"ctrl", 4, 6, 0x16},
    {"down", 5, 0, 0x11}, {"sc7a", 5, 1, 0x7a}, {"m", 5, 2, 0x4d}, {"k", 5, 3, 0x4b}, {"j", 5, 4, 0x4a}, {"h", 5, 5, 0x48},
    {"fn", 5, 6, 0x18},
    {"n", 6, 0, 0x4e}, {"b", 6, 1, 0x42}, {"v", 6, 2, 0x56}, {"c", 6, 3, 0x43}, {"x", 6, 4, 0x58}, {"z", 6, 5, 0x5a},
    {"rshift", 6, 6, 0x13},
    {"right", 7, 0, 0x0f}, {"left", 7, 1, 0x0e}, {"sc79", 7, 2, 0x79}, {"up", 7, 3, 0x10}, {"space", 7, 4, 0x05},
    {"sc9d", 7, 5, 0x9d}, {"lshift", 7, 6, 0x12},
};
// Esc is also the On key: it drives the Windermere's wake-up pin as well as its matrix spot.
// ASSUMPTION "Revo On key": one switch on both, as the Esc keycap carries On.
constexpr uint8_t onColumn = 2, onRow = 6;

inline const RevoKey* findKey(const std::string& name) {
    for (const RevoKey& k : revoKeys)
        if (name == k.name) return &k;
    return nullptr;
}

// The touch panel's ADC readings for a point in LCD pixels (outside 0-479, 0-159 for the panel around the
// LCD). Exyin turns readings into pixels with x' = 4095 - rawX:
//   X = (a x' + b rawY + c) >> 16, Y = (d x' + e rawY + f) >> 16  (0x50082574),
// and with EEPROM bytes 4-7 at 0 (the four signed calibration trims Exyin applies at 0x500825d0) the six
// words come out as below. The panel is modelled as exactly that, so the factory calibration is the zero one.
// Readings clamp to 12 bits: X spans about -46 to 512 and Y -18 to 210.
// ASSUMPTION "Revo ADC touch channels": X on channel 5 and Y on channel 1, the ADS7843's X+ and Y+ inputs.
constexpr unsigned touchXChannel = 5, touchYChannel = 1;
namespace touch {
constexpr int64_t a = -8952, b = -11, c = 0x0200e02f, d = -3, e = -3655, f = 0x00d21228;
}
inline void touchReading(int x, int y, uint16_t& rawX, uint16_t& rawY) {
    // Solve a x' + b r = (x << 16) + 0x8000 - c and d x' + e r = (y << 16) + 0x8000 - f for the centre
    // of the pixel.
    const double px = double(int64_t(x) * 65536 + 0x8000 - touch::c), py = double(int64_t(y) * 65536 + 0x8000 - touch::f);
    const double det = double(touch::a * touch::e - touch::b * touch::d);
    const double xp = (px * touch::e - touch::b * py) / det, r = (touch::a * py - touch::d * px) / det;
    auto clamp = [](double v) { return uint16_t(v < 0 ? 0 : v > 4095 ? 4095 : int(v + 0.5)); };
    rawX = clamp(4095 - xp);
    rawY = clamp(r);
}
// What Exyin makes of a reading, for tests.
inline void touchPoint(uint16_t rawX, uint16_t rawY, int& x, int& y) {
    const int64_t xp = 4095 - int64_t(rawX);
    x = int((touch::a * xp + touch::b * rawY + touch::c) >> 16);
    y = int((touch::d * xp + touch::e * rawY + touch::f) >> 16);
}

// Screen contrast as ECust sets it (0x5007fb38, 0 to 31, 10 after a cold start): the inverse of the
// setting on PB2-5 (bits 0-3) and PD5 (bit 4).
inline unsigned contrast(uint8_t portB, uint8_t portD) {
    return ~(((portB >> 2) & 0xf) | ((portD >> 5) & 1) << 4) & 0x1f;
}
constexpr unsigned defaultContrast = 10;

// A pixel's grey (0 black to 255 clear) for its palette level (0 to 15) at a contrast (0 to 31).
// ASSUMPTION "Revo contrast response": the default 10 shows the levels evenly from clear to black, each step
// up darkens set pixels by 4.5 % of full, and past 20 the clear ones start to grey too. A look, not a
// measurement of the panel.
inline uint8_t shade(uint8_t level, unsigned contrast) {
    const double gain = 0.55 + 0.045 * contrast, floor = contrast > 20 ? (contrast - 20) * 0.02 : 0.0;
    double dark = floor + level / 15.0 * gain;
    if (dark > 1) dark = 1;
    return uint8_t(255 - int(dark * 255 + 0.5));
}

// Seconds from 2000-01-01 00:00 to a calendar date and time (proleptic Gregorian), as the RTC counts them;
// negative before 2000.
inline int64_t secondsFrom2000(int year, int month, int day, int hour, int minute, int second) {
    const int64_t y = year - (month <= 2);
    const int64_t era = (y >= 0 ? y : y - 399) / 400;
    const int64_t yoe = y - era * 400;
    const int64_t doy = (153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1;
    const int64_t days = era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 730425;
    return ((days * 24 + hour) * 60 + minute) * 60 + second;
}

inline WindermereOptions revo(uint32_t rtcStart) {
    WindermereOptions o;
    o.rtcStart = rtcStart;
    return o;
}

// The Revo family Frond runs. The Revo Plus is the Revo board with 16 MiB of DRAM; the Diamond Mako is a
// Revo Plus with the US locale in its EEPROM. The 618c has a 16 MiB ROM, 8 MiB on each chip select.
enum class RevoModel : uint8_t { revo, revoPlus, mako, r618c };

constexpr uint32_t romBytes(RevoModel model) { return model == RevoModel::r618c ? 16u << 20 : 8u << 20; }

inline WindermereOptions options(RevoModel model, uint32_t rtcStart) {
    WindermereOptions o = revo(rtcStart);
    o.romChipBytes = romBytes(model) / 2;
    o.ramBytes = model == RevoModel::revo ? 8u << 20 : 16u << 20;
    o.eeprom = revoEeprom::make(o.ramBytes, "FROND0000000001", model == RevoModel::mako ? 2 : 0);
    return o;
}
}

#endif
