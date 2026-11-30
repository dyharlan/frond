#include "spitz_font_rom.h"
#include "spitz_nand.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <vector>

#include "mem.h"
#include "memory_buffer.h"
#include "nand.h"

namespace {
constexpr uint32_t base = 0x0c000000;
constexpr uint32_t bootSize = 7 * 1024 * 1024;
constexpr uint32_t kernelOffset = 0xe0000;
constexpr size_t dbkHeaderSize = 16;

void store32(uint8_t* out, uint32_t value) {
    for (unsigned i = 0; i < 4; ++i) out[i] = value >> (i * 8);
}

struct Backup {
    Backup(bool large)
        : pageBytes(large ? 2048 : 512), spareBytes(pageBytes / 32),
          pagesPerBlock(large ? 64 : 32), blockBytes(pagesPerBlock * pageBytes),
          recordBytes(dbkHeaderSize + pagesPerBlock * (pageBytes + spareBytes)),
          bytes(large ? spitzLargeNandDbkSize : spitzNandDbkSize, 0xff) {
        std::memcpy(bytes.data(), "[I]JFFS2TOP:", 12);
        store32(bytes.data() + 12, large ? 0x680000 : 0x6a0000);
        for (unsigned block = 0; block < 1024; ++block) {
            store32(Record(block), block * blockBytes);
            std::memcpy(Record(block) + 4, "[GP]", 4);
        }
    }

    uint8_t* Record(unsigned physical) {
        return bytes.data() + dbkHeaderSize + physical * recordBytes;
    }

    uint8_t* Spare(unsigned physical) {
        return Record(physical) + dbkHeaderSize + blockBytes;
    }

    unsigned Physical(unsigned logical) const { return bootSize / blockBytes - 1 - logical; }

    void Tag(unsigned physical, unsigned logical) {
        std::memcpy(Record(physical) + 4, "[GL]", 4);
        auto* spare = Spare(physical);
        if (pageBytes == 2048) spare[4] = 0x7f;  // This is part of the bad-block marker only on small pages.
        const uint16_t base = 0x1000 | (logical << 1);
        const uint16_t tag = base | __builtin_parity(base);
        for (unsigned i = 8; i < 14; i += 2) {
            spare[i] = tag;
            spare[i + 1] = tag >> 8;
        }
    }

    void WriteLogical(unsigned offset, const uint8_t* data, size_t size) {
        while (size) {
            const unsigned logical = offset / blockBytes;
            const unsigned column = offset % blockBytes;
            const size_t count = std::min<size_t>(size, blockBytes - column);
            const unsigned physical = Physical(logical);
            Tag(physical, logical);
            std::memcpy(Record(physical) + dbkHeaderSize + column, data, count);
            data += count;
            size -= count;
            offset += count;
        }
    }

    void WriteParts(unsigned offset, uint32_t rootSize) {
        std::array<uint8_t, 48> table{};
        const uint32_t diskSize = blockBytes * 1024;
        const uint32_t rootEnd = bootSize + rootSize;
        store32(table.data() + 4, bootSize);
        std::memcpy(table.data() + 8, "BOOT", 4);
        store32(table.data() + 16, bootSize);
        store32(table.data() + 20, rootEnd);
        std::memcpy(table.data() + 24, "FSRO", 4);
        store32(table.data() + 32, rootEnd);
        store32(table.data() + 36, diskSize);
        std::memcpy(table.data() + 40, "FSRW", 4);
        WriteLogical(offset, table.data(), table.size());
    }

    const unsigned pageBytes, spareBytes, pagesPerBlock, blockBytes, recordBytes;
    std::vector<uint8_t> bytes;
};

void checkInfo(const SpitzNandInfo& info, const Backup& backup, SpitzNandModel model, unsigned rootSize) {
    assert(info.model == model && info.bootBytes == bootSize && info.rootBytes == rootSize);
    assert(info.homeBytes == 1024 * backup.blockBytes - bootSize - rootSize);
}

void controllerTest(std::vector<uint8_t>& raw) {
    auto* mem = memInit();
    MemoryBuffer buffer{};
    assert(memoryBufferAllocate(&buffer, MEMORY_BUFFER_GRANULARITY));
    Reschedule schedule{[](void*, uint32_t) {}, nullptr};
    auto* controller = spitzNandInit(mem, schedule, raw.data(), raw.size(), &buffer);
    assert(controller);
    auto* flash = spitzNandGetNand(controller);
    assert(nandPageBytes(flash) == 2112 && nandRawBytes(flash) == raw.size());

    const auto write = [&](unsigned address, uint8_t value) {
        assert(memAccess(mem, base + address, 1, true, &value));
    };
    const auto read = [&](unsigned address) {
        uint8_t value;
        assert(memAccess(mem, base + address, 1, false, &value));
        return value;
    };
    const auto readWide = [&](unsigned size) {
        std::array<uint8_t, 4> value{};
        assert(memAccess(mem, base + 0x14, size, false, value.data()));
        return value;
    };
    const auto command = [&](uint8_t value) {
        write(0x18, 0x1a);
        write(0x14, value);
    };
    const auto address = [&](std::initializer_list<uint8_t> bytes) {
        write(0x18, 0x1c);
        for (auto byte : bytes) write(0x14, byte);
        write(0x18, 0x18);
    };
    const auto drainBusy = [&]() {
        for (unsigned i = 0; i < 100 && !(read(0x18) & 0x20); ++i) nandPeriodic(flash);
        assert(read(0x18) & 0x20);
    };
    const auto readPage = [&](uint16_t column) {
        command(0x00);
        address({uint8_t(column), uint8_t(column >> 8), 0xff, 0xff});
        command(0x30);
        write(0x18, 0x18);
        drainBusy();
    };

    drainBusy();
    command(0x90);
    address({0});
    assert(read(0x14) == 0xec && read(0x14) == 0xf1);

    std::array<uint8_t, 2112> page;
    page.fill(0xff);
    for (unsigned step = 0; step < 8; ++step) page[256 * step + 3 + 25 * step] = 0xfe;
    page[2048 + 4] = 0x7f;
    page[2048 + 5] = 0x6a;
    command(0x80);
    address({0, 0, 0xff, 0xff});
    for (auto byte : page) write(0x14, byte);
    command(0x10);
    drainBusy();

    const auto checkEcc = [&](unsigned step) {
        const unsigned position = 3 + 25 * step;
        uint16_t rows = 0;
        for (unsigned bit = 0; bit < 8; ++bit)
            rows |= (1u << ((position >> bit) & 1)) << (2 * bit);
        assert(read(0x00) == (rows & 0xff) && read(0x04) == (rows >> 8));
        assert(read(0x08) == 0x15 && read(0x0c) == 0);
    };

    readPage(0);
    for (unsigned step = 0; step < 8; ++step) {
        write(0x10, 0);
        for (unsigned i = 0; i < 256; ++i) assert(read(0x14) == page[256 * step + i]);
        checkEcc(step);
    }
    const auto load32 = [&]() {
        const auto value = readWide(4);
        return uint32_t(value[0]) | uint32_t(value[1]) << 8 |
               uint32_t(value[2]) << 16 | uint32_t(value[3]) << 24;
    };
    const auto checkTerrierWord = [&](unsigned offset) {
        const uint32_t first = load32(), second = load32();
        // The Sharp driver takes bits 0–7 and 16–23 from each word.
        const uint32_t word = (first & 0xff) | ((first >> 8) & 0xff00) |
                              ((second << 16) & 0xff0000) | ((second << 8) & 0xff000000);
        for (unsigned i = 0; i < 4; ++i) assert(uint8_t(word >> (8 * i)) == page[offset + i]);
    };

    readPage(0);
    for (unsigned step = 0; step < 8; ++step) {
        write(0x10, 0);
        for (unsigned i = 0; i < 256; i += 4) checkTerrierWord(256 * step + i);
        checkEcc(step);
    }

    readPage(2048);
    for (unsigned i = 2048; i < page.size(); i += 4) checkTerrierWord(i);

    readPage(2048 + 4);
    const auto spare = readWide(2);
    assert(spare[0] == 0x7f && spare[1] == 0);
    assert(read(0x14) == 0x6a);

    command(0x60);
    address({0xff, 0xff});
    command(0xd0);
    drainBusy();
    readPage(2048 + 4);
    assert(read(0x14) == 0xff);

    spitzNandDestroy(controller);
    memoryBufferRelease(&buffer);
    memDeinit(mem);
    free(mem);
}

void fallbackFontTest() {
    std::vector<uint8_t> cs0(8u << 20, 0xff);
    assert(!frondZaurusFontRom::fillFallback(cs0.data(), cs0.size() - 1));
    assert(frondZaurusFontRom::fillFallback(cs0.data(), cs0.size()));
    assert(!frondZaurusFontRom::fillFallback(cs0.data(), cs0.size()));
    const auto read32 = [](const uint8_t* src) {
        return uint32_t(src[0]) | uint32_t(src[1]) << 8 | uint32_t(src[2]) << 16 | uint32_t(src[3]) << 24;
    };
    const auto* directory = cs0.data() + 0x80000;
    assert(std::memcmp(directory, "ROM_DATA_BLOCK", 15) == 0);
    assert(read32(directory + 16) == 1 && read32(directory + 20) == 0);
    const auto* qpf = directory + 28;
    const auto* end = qpf + read32(qpf - 4);
    assert(end < directory + 4096 && std::memcmp(qpf, "C700_QPF_DATA", 14) == 0);
    assert(read32(qpf + 16) == 7);
    const auto* records = qpf + 48;
    const uint8_t fontSizes[] = {10, 12, 16, 18, 20, 24, 36};
    for (unsigned i = 0; i < 7; ++i) {
        const auto recordOffset = read32(qpf + 20 + i * 4);
        assert(recordOffset % 4 == 0 && records + recordOffset + 4 < end);
        const auto* record = records + recordOffset;
        const auto* body = record + 4;
        const size_t bitmapBytes = body[20] * body[22];
        assert(body[0] == fontSizes[i] && body[10] == 0xff && body[11] == 0xfd && body[15] == 0);
        assert(body[1] == 0 && body[20] == (body[21] + 7) / 8);
        assert(read32(record) == 36 + bitmapBytes && body + 36 + bitmapBytes <= end);
        if (i == 0) assert(body[36] == 0xf8 && body[37] == 0x88);
    }
    assert(cs0[0] == 0xff && cs0[0x7ec000] == 0xff);
}

void imageTest(bool large) {
    Backup backup(large);
    const uint32_t rootSize = (large ? 32 : 5) * 1024 * 1024;
    const auto model = large ? SpitzNandModel::slC3100 : SpitzNandModel::slC3000;
    const uint32_t dbkSize = backup.bytes.size();
    const auto* dbk = backup.bytes.data();
    backup.WriteParts(0x60000, rootSize);
    backup.WriteParts(0x64000, rootSize);
    std::array<uint8_t, 0x40> param{};
    std::memcpy(param.data(), "SHARP SL-series ", 16);
    std::memcpy(param.data() + 0x30, large ? "SL-C3100" : "SL-C3000", 9);
    backup.WriteLogical(0x68000, param.data(), param.size());

    std::vector<uint8_t> expected(backup.blockBytes * 2 + 13);
    for (size_t i = 0; i < expected.size(); ++i) expected[i] = (i / 313) % 251;
    store32(expected.data() + 0x24, 0x016f2818);
    store32(expected.data() + 0x28, 0x1000);
    store32(expected.data() + 0x2c, 0x1000 + expected.size());
    backup.WriteLogical(kernelOffset, expected.data(), expected.size());
    // The kernel spans several remapped blocks. A third damaged tag copy is harmless.
    const unsigned kernelBlock = kernelOffset / backup.blockBytes;
    backup.Spare(backup.Physical(kernelBlock))[12] ^= 0x20;
    // A physical bad block with the same tag must not hide the good block.
    backup.Tag(0, kernelBlock);
    backup.Spare(0)[large ? 0 : 4] = 0;

    const size_t prefixSize = spitzNandBootPrefixSize(dbkSize);
    assert(prefixSize > 0 && prefixSize < dbkSize);
    SpitzNandInfo info;
    assert(!spitzReadNandInfoFromPrefix(dbk, prefixSize - 1, dbkSize, info));
    assert(spitzReadNandInfoFromPrefix(dbk, prefixSize, dbkSize, info));
    checkInfo(info, backup, model, rootSize);

    // Distinguish boot metadata reads from validating a complete DBK.
    auto* lateRecord = backup.Record(1000) + 4;
    lateRecord[0] = 0;
    std::vector<uint8_t> raw{0x7a};
    assert(!spitzImportDbk(dbk, dbkSize, raw) && raw.size() == 1 && raw[0] == 0x7a);
    std::memcpy(lateRecord, "[E] ", 4);
    backup.Spare(1000)[3] = 0x5a;
    assert(spitzImportDbk(dbk, dbkSize, raw));
    const size_t rawBlockBytes = backup.pagesPerBlock * (backup.pageBytes + backup.spareBytes);
    assert(raw[1000 * rawBlockBytes + backup.pageBytes + 3] == 0x5a);
    assert(spitzReadNandInfo(raw.data(), raw.size(), info));
    checkInfo(info, backup, model, rootSize);

    std::vector<uint8_t> kernel;
    assert(spitzExtractKernel(raw.data(), raw.size(), kernel) && kernel == expected);
    // A good duplicate of one partition table can cover a missing copy.
    const uint8_t invalid = 'X';
    backup.WriteLogical(0x60008, &invalid, 1);
    assert(spitzReadNandInfo(dbk, dbkSize, info));
    checkInfo(info, backup, model, rootSize);
    // Two usable but conflicting tables cannot both describe this disk.
    backup.WriteParts(0x60000, rootSize + backup.blockBytes);
    assert(!spitzReadNandInfo(dbk, dbkSize, info));
    // Valid duplicate FTL claims for the kernel are ambiguous.
    backup.Tag(1, kernelBlock);
    assert(spitzImportDbk(dbk, dbkSize, raw));
    assert(!spitzExtractKernel(raw.data(), raw.size(), kernel) && kernel == expected);

    if (large) controllerTest(raw);
}
}  // namespace

int main() {
    fallbackFontTest();
    imageTest(false);
    imageTest(true);
    puts("Sharp NAND backup, FTL, partition and large-page controller tests passed.");
}
