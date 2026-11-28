// Windermere SSP and the ADS7843-type ADC behind it.

#include "soc_Windermere.h"

void WinSsp::write(uint32_t value) {
    const uint8_t out = uint8_t(value >> 8);
    uint8_t in = 0;
    // Frames after a command clock its result out: busy (0) and D11-D5, then D4-D0 and three zeros.
    if (phase == 1) in = uint8_t((result >> 5) & 0x7f);
    else if (phase == 2) in = uint8_t((result & 0x1f) << 3);
    ++phase;
    if (out & 0x80) {
        result = channel[(out >> 4) & 7] & 0xfff;
        ++conversions;
        ++channelConversions[(out >> 4) & 7];
        phase = 1;
    }
    if (rxCount < sizeof rx) {
        rx[(rxHead + rxCount) % sizeof rx] = in;
        ++rxCount;
    }
}

uint32_t WinSsp::read() {
    if (!rxCount) return 0;
    const uint8_t v = rx[rxHead];
    rxHead = (rxHead + 1) % sizeof rx;
    --rxCount;
    return v;
}
