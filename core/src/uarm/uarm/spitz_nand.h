#ifndef SPITZ_NAND_H
#define SPITZ_NAND_H

#include <cstddef>
#include <cstdint>
#include <vector>

#include "device_type5.h"
#include "reschedule.h"

struct ArmMem;
struct MemoryBuffer;
struct NAND;
struct SpitzNand;

constexpr size_t spitzNandRawSize = 1024 * 32 * 528;
constexpr size_t spitzLargeNandRawSize = 1024 * 64 * 2112;
constexpr size_t spitzNandDbkSize = spitzNandRawSize + 1025 * 16;
constexpr size_t spitzLargeNandDbkSize = spitzLargeNandRawSize + 1025 * 16;

enum class SpitzNandModel { unknown, slC1000, slC3000, slC3100, slC3200 };

inline constexpr DeviceType5 spitzNandDevice(SpitzNandModel model) {
    switch (model) {
        case SpitzNandModel::slC1000: return deviceTypeAkita;
        case SpitzNandModel::slC3000: return deviceTypeSpitz;
        case SpitzNandModel::slC3100: return deviceTypeBorzoi;
        case SpitzNandModel::slC3200: return deviceTypeTerrier;
        case SpitzNandModel::unknown: return deviceTypeInvalid;
    }
    return deviceTypeInvalid;
}

struct SpitzNandInfo {
    SpitzNandModel model{};
    uint32_t bootBytes{};
    uint32_t rootBytes{};
    uint32_t homeBytes{};
};

// How many initial bytes to read for metadata, or zero for an unsupported image size.
size_t spitzNandBootPrefixSize(size_t imageSize);
// Reads the partition table and model ID from the boot area of a raw NAND or DBK.
bool spitzReadNandInfoFromPrefix(const uint8_t* data, size_t prefixSize, size_t imageSize,
                               SpitzNandInfo& info);
bool spitzReadNandInfo(const uint8_t* data, size_t size, SpitzNandInfo& info);


// Converts separate main and spare runs in a service backup to interleaved NAND pages.
bool spitzImportDbk(const uint8_t* data, size_t size, std::vector<uint8_t>& raw);
// Reads the stock Linux zImage from the Sharp logical boot partition.
bool spitzExtractKernel(const uint8_t* raw, size_t size, std::vector<uint8_t>& kernel);

SpitzNand* spitzNandInit(ArmMem* mem, Reschedule reschedule, uint8_t* raw, size_t size,
                         const MemoryBuffer* pageBuffer);
void spitzNandDestroy(SpitzNand* controller);
NAND* spitzNandGetNand(SpitzNand* controller);

template <typename T>
void spitzNandSave(SpitzNand* controller, T& savestate);

template <typename T>
void spitzNandLoad(SpitzNand* controller, T& loader);

#endif
