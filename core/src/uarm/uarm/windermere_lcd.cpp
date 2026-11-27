// Windermere LCD: the frame buffer and its palette.

#include "soc_Windermere.h"

bool winLcdDecode(const WinLcd& lcd, const std::function<bool(uint32_t, void*, size_t)>& read, WinFrame& out) {
    out.width = lcd.width();
    out.height = lcd.height();
    const size_t pixels = size_t(out.width) * out.height;
    out.level.assign(pixels, 0);
    uint8_t head[32];
    if (!read(lcd.frame(), head, sizeof head)) return false;
    for (unsigned i = 0; i < 16; ++i) out.palette[i] = uint16_t(head[2 * i] | head[2 * i + 1] << 8);
    const unsigned depth = (out.palette[0] >> 12) & 3;
    if (depth == 3) return false;
    out.bpp = 1u << depth;
    if (!lcd.on()) return true;
    const size_t bytes = pixels * out.bpp / 8;
    std::vector<uint8_t> data(bytes);
    if (!read(lcd.frame() + sizeof head, data.data(), bytes)) return false;
    const unsigned perByte = 8 / out.bpp, mask = (1u << out.bpp) - 1;
    for (size_t p = 0; p < pixels; ++p) {
        const unsigned v = (data[p / perByte] >> (out.bpp * (p % perByte))) & mask;
        out.level[p] = uint8_t(out.palette[v] & 0xf);
    }
    return true;
}
