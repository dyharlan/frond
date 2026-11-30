#ifndef FROND_SPITZ_FONT_ROM_H
#define FROND_SPITZ_FONT_ROM_H

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace frondZaurusFontRom {

inline constexpr size_t directoryOffset = 0x80000;

inline void store32(uint8_t* dest, uint32_t value) {
    for (unsigned i = 0; i < 4; ++i) dest[i] = value >> (8 * i);
}

// Each QPF contains a replacement box and a space. Stock Qt supplies the other fonts.
inline unsigned writePlaceholderQpf(uint8_t* qpf, uint8_t size) {
    const uint8_t width = size / 2;
    const uint8_t height = size - 2;
    const uint8_t stride = (width + 7) / 8;
    const uint8_t advance = width + 1;
    const uint8_t header[] = {
        size, 0, 0, 0, advance, 1, 0, 1, 1, 0,  // ascent through QPF flags
        0xff, 0xfd, 0xff, 0xfd, 1,               // replacement glyph with a left child
        0, 0x20, 0, 0x20, 0,                    // space
        stride, width, height, 0, 0, advance, height, 0,
        0, 0, 0, 0, 0, width, 0, 0,
    };
    std::memcpy(qpf, header, sizeof header);
    auto* bitmap = qpf + sizeof header;
    std::memset(bitmap, 0, stride * height);
    for (unsigned row = 0; row < height; ++row) {
        for (unsigned col = 0; col < width; ++col) {
            if (row == 0 || row + 1 == height || col == 0 || col + 1 == width)
                bitmap[row * stride + col / 8] |= 0x80 >> (col % 8);
        }
    }
    return sizeof header + stride * height;
}

// Sharp stores aligned offsets relative to the end of each resource table.
inline bool fillFallback(uint8_t* cs0, size_t size) {
    constexpr uint8_t fontSizes[] = {10, 12, 16, 18, 20, 24, 36};
    constexpr unsigned reserve = 4096;
    if (!cs0 || size != (8u << 20)) return false;
    auto* directory = cs0 + directoryOffset;
    if (!std::all_of(directory, directory + reserve, [](uint8_t byte) { return byte == 0xff; }))
        return false;

    std::memcpy(directory, "ROM_DATA_BLOCK\0", 16);
    store32(directory + 16, 1);
    store32(directory + 20, 0);

    auto* resource = directory + 24;
    auto* qpf = resource + 4;
    std::memcpy(qpf, "C700_QPF_DATA\0\0", 16);
    store32(qpf + 16, sizeof fontSizes);

    auto* records = qpf + 20 + 4 * sizeof fontSizes;
    unsigned offset = 0;
    for (unsigned i = 0; i < sizeof fontSizes; ++i) {
        store32(qpf + 20 + i * 4, offset);
        const unsigned length = writePlaceholderQpf(records + offset + 4, fontSizes[i]);
        store32(records + offset, length);
        offset += (4 + length + 3) & ~3u;
    }
    store32(resource, records - qpf + offset);
    return true;
}

}  // namespace frondZaurusFontRom

#endif
