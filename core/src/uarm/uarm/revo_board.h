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
    // Board inputs on ports A to E where the pin isn't driven. ASSUMPTION "Revo idle pins": all low
    // (no key, no dock, no DC) until M3 and M6 read what each pin means, but PD7, the HDQ line to the
    // BQ2018 fuel gauge, which idles high (pulled up).
    uint8_t pinLevels[5] = {0, 0, 0, 0x80, 0};
    // ADC inputs, 12 bits. ASSUMPTION "Revo ADC battery levels": channels 2 and 6 (EKern reads 6 at boot)
    // at 3000, a battery that is neither flat nor full, until M6 finds the scale.
    uint16_t adc[8] = {0, 0, 3000, 0, 0, 0, 3000, 0};
    // RTC seconds at power on.
    uint32_t rtcStart = 0;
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

inline WindermereOptions revo(uint32_t rtcStart) {
    WindermereOptions o;
    o.rtcStart = rtcStart;
    return o;
}
}

#endif
