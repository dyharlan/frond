#include "spitz_nand.h"

#include <algorithm>
#include <array>
#include <cstring>

namespace {
    constexpr uint32_t blocks = 1024;
    constexpr uint32_t headerBytes = 16;
    constexpr uint32_t bootBytes = 0x700000;
    constexpr uint32_t kernelOffset = 0xe0000;
    constexpr uint32_t noBlock = blocks;
    constexpr uint32_t duplicateBlock = blocks + 1;

    struct Geometry {
        uint32_t pageData;
        uint32_t pageSpare;
        uint32_t pagesPerBlock;
        uint32_t logicalBytes;

        constexpr uint32_t PageBytes() const { return pageData + pageSpare; }
        constexpr uint32_t BlockData() const { return pagesPerBlock * pageData; }
        constexpr uint32_t BlockBytes() const { return pagesPerBlock * PageBytes(); }
        constexpr uint32_t DbkRecordBytes() const { return headerBytes + BlockBytes(); }
        constexpr uint32_t BootBlocks() const { return bootBytes / BlockData(); }
        constexpr uint32_t LogicalBlocks() const { return logicalBytes / BlockData(); }
        constexpr bool LargePage() const { return pageData > 512; }
    };

    constexpr Geometry smallPage{512, 16, 32, 0x6a0000};
    constexpr Geometry largePage{2048, 64, 64, 0x680000};
    static_assert(smallPage.BlockBytes() * blocks == spitzNandRawSize);
    static_assert(largePage.BlockBytes() * blocks == spitzLargeNandRawSize);

    const Geometry* rawGeometry(size_t size) {
        if (size == spitzNandRawSize) return &smallPage;
        if (size == spitzLargeNandRawSize) return &largePage;
        return nullptr;
    }

    const Geometry* dbkGeometry(size_t size) {
        if (size == spitzNandDbkSize) return &smallPage;
        if (size == spitzLargeNandDbkSize) return &largePage;
        return nullptr;
    }

    uint16_t read16(const uint8_t* bytes) {
        return uint16_t(bytes[0]) | uint16_t(bytes[1]) << 8;
    }

    uint32_t read32(const uint8_t* bytes) {
        return uint32_t(read16(bytes)) | uint32_t(read16(bytes + 2)) << 16;
    }

    bool validDbkHeader(const uint8_t* data, const Geometry& geometry) {
        return std::memcmp(data, "[I]JFFS2TOP:", 12) == 0 &&
               read32(data + 12) == geometry.logicalBytes;
    }

    const uint8_t* dbkRecord(const uint8_t* data, const Geometry& geometry, uint32_t block) {
        const auto* record = data + headerBytes + block * geometry.DbkRecordBytes();
        const auto* tag = record + 4;
        if (read32(record) != block * geometry.BlockData() ||
            (std::memcmp(tag, "[GL]", 4) && std::memcmp(tag, "[GP]", 4) &&
             std::memcmp(tag, "[E] ", 4)))
            return nullptr;
        return record + headerBytes;
    }

    class BootImage {
    public:
        BootImage(const uint8_t* data, const Geometry& geometry, bool dbk)
            : data(data), geometry(geometry), dbk(dbk) {}

        bool MapBlocks() {
            if (dbk && !validDbkHeader(data, geometry)) return false;

            physical.fill(noBlock);
            for (uint32_t block = 0; block < geometry.BootBlocks(); ++block) {
                const auto* main = Block(block);
                if (!main) return false;
                const auto* spare = main + (dbk ? geometry.BlockData() : geometry.pageData);
                if (geometry.LargePage()) {
                    const uint32_t nextPage = dbk ? geometry.pageSpare : geometry.PageBytes();
                    if (spare[0] != 0xff || spare[nextPage] != 0xff) continue;
                } else if (read16(spare + 4) != 0xffff) {
                    continue;
                }

                uint16_t tag = read16(spare + 8);
                const uint16_t second = read16(spare + 10);
                const uint16_t third = read16(spare + 12);
                if (tag != second && tag != third) {
                    if (second != third) continue;
                    tag = second;
                }
                const uint32_t logical = (tag >> 1) & 0x3ff;
                if (logical >= geometry.LogicalBlocks() || __builtin_parity(tag)) continue;
                physical[logical] = physical[logical] == noBlock ? block : duplicateBlock;
            }
            return true;
        }

        bool Read(uint32_t offset, size_t size, uint8_t* out) const {
            if (offset > geometry.logicalBytes || size > geometry.logicalBytes - offset)
                return false;
            const uint32_t stride = dbk ? geometry.pageData : geometry.PageBytes();
            while (size) {
                const uint32_t block = physical[offset / geometry.BlockData()];
                if (block >= blocks) return false;
                const uint32_t page = offset / geometry.pageData % geometry.pagesPerBlock;
                const uint32_t column = offset % geometry.pageData;
                const size_t count = std::min<size_t>(size, geometry.pageData - column);
                std::memcpy(out, Block(block) + stride * page + column, count);
                offset += count;
                out += count;
                size -= count;
            }
            return true;
        }

    private:
        const uint8_t* Block(uint32_t block) const {
            return dbk ? dbkRecord(data, geometry, block) : data + block * geometry.BlockBytes();
        }

        const uint8_t* data;
        const Geometry& geometry;
        bool dbk;
        std::array<uint16_t, smallPage.LogicalBlocks()> physical;
    };

    bool readPartitions(const BootImage& image, const Geometry& geometry, uint32_t address,
                        SpitzNandInfo& out) {
        std::array<uint8_t, 48> table;
        if (!image.Read(address, table.size(), table.data())) return false;
        const auto* boot = table.data();
        const auto* root = boot + 16;
        const auto* home = root + 16;
        const uint32_t rootEnd = read32(root + 4);
        const uint32_t flashBytes = blocks * geometry.BlockData();
        if (std::memcmp(boot + 8, "BOOT", 4) || std::memcmp(root + 8, "FSRO", 4) ||
            std::memcmp(home + 8, "FSRW", 4) || read32(boot) != 0 ||
            read32(boot + 4) != bootBytes || read32(root) != bootBytes ||
            rootEnd <= bootBytes || rootEnd >= flashBytes || rootEnd % geometry.BlockData() ||
            read32(home) != rootEnd || read32(home + 4) != flashBytes)
            return false;
        out = {SpitzNandModel::unknown, bootBytes, rootEnd - bootBytes, flashBytes - rootEnd};
        return true;
    }

    SpitzNandModel readModel(const BootImage& image) {
        std::array<uint8_t, 0x39> paramInfo;
        if (!image.Read(0x68000, paramInfo.size(), paramInfo.data()) ||
            std::memcmp(paramInfo.data(), "SHARP SL-series ", 16))
            return SpitzNandModel::unknown;
        const auto* name = paramInfo.data() + 0x30;
        if (!std::memcmp(name, "SL-C1000", 9)) return SpitzNandModel::slC1000;
        if (!std::memcmp(name, "SL-C3000", 9)) return SpitzNandModel::slC3000;
        if (!std::memcmp(name, "SL-C3100", 9)) return SpitzNandModel::slC3100;
        if (!std::memcmp(name, "SL-C3200", 9)) return SpitzNandModel::slC3200;
        return SpitzNandModel::unknown;
    }
}

size_t spitzNandBootPrefixSize(size_t imageSize) {
    if (const auto* geometry = rawGeometry(imageSize))
        return geometry->BootBlocks() * geometry->BlockBytes();
    if (const auto* geometry = dbkGeometry(imageSize))
        return headerBytes + geometry->BootBlocks() * geometry->DbkRecordBytes();
    return 0;
}

bool spitzReadNandInfoFromPrefix(const uint8_t* data, size_t prefixSize, size_t imageSize,
                               SpitzNandInfo& info) {
    const size_t required = spitzNandBootPrefixSize(imageSize);
    if (!data || !required || prefixSize < required) return false;
    const auto* dbk = dbkGeometry(imageSize);
    const auto& geometry = dbk ? *dbk : *rawGeometry(imageSize);
    BootImage image(data, geometry, dbk != nullptr);
    if (!image.MapBlocks()) return false;

    SpitzNandInfo first, second;
    const bool validFirst = readPartitions(image, geometry, 0x60000, first);
    const bool validSecond = readPartitions(image, geometry, 0x64000, second);
    if ((!validFirst && !validSecond) ||
        (validFirst && validSecond && first.rootBytes != second.rootBytes))
        return false;
    info = validFirst ? first : second;
    info.model = readModel(image);
    return true;
}

bool spitzReadNandInfo(const uint8_t* data, size_t size, SpitzNandInfo& info) {
    return spitzReadNandInfoFromPrefix(data, size, size, info);
}

bool spitzImportDbk(const uint8_t* data, size_t size, std::vector<uint8_t>& raw) {
    const auto* format = dbkGeometry(size);
    if (!data || !format || !validDbkHeader(data, *format)) return false;
    const auto& geometry = *format;
    const uint32_t pageBytes = geometry.PageBytes();
    const uint32_t blockBytes = geometry.BlockBytes();

    std::vector<uint8_t> image(blocks * blockBytes);
    for (uint32_t block = 0; block < blocks; ++block) {
        // Error records keep their spare bytes. The tag alone is no proof of a bad-block marker.
        const auto* main = dbkRecord(data, geometry, block);
        if (!main) return false;
        const auto* spare = main + geometry.BlockData();
        auto* dest = image.data() + block * blockBytes;
        for (uint32_t page = 0; page < geometry.pagesPerBlock; ++page) {
            std::memcpy(dest + page * pageBytes, main + page * geometry.pageData, geometry.pageData);
            std::memcpy(dest + page * pageBytes + geometry.pageData, spare + page * geometry.pageSpare,
                        geometry.pageSpare);
        }
    }

    raw.swap(image);
    return true;
}

bool spitzExtractKernel(const uint8_t* raw, size_t size, std::vector<uint8_t>& kernel) {
    const auto* geometry = rawGeometry(size);
    if (!raw || !geometry) return false;
    BootImage image(raw, *geometry, false);
    if (!image.MapBlocks()) return false;

    std::array<uint8_t, 0x30> header;
    if (!image.Read(kernelOffset, header.size(), header.data())) return false;
    const uint32_t start = read32(header.data() + 0x28);
    const uint32_t end = read32(header.data() + 0x2c);
    if (read32(header.data() + 0x24) != 0x016f2818 || end <= start ||
        end - start < header.size() || end - start > 0x13c000)
        return false;

    std::vector<uint8_t> extracted(end - start);
    if (!image.Read(kernelOffset, extracted.size(), extracted.data())) return false;
    kernel.swap(extracted);
    return true;
}
