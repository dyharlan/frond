#include "spitz_nand.h"

#include <cstring>

#include "mem.h"
#include "nand.h"
#include "savestate/savestateAll.h"

namespace {
    constexpr uint32_t base = 0x0c000000;
    constexpr uint32_t regionSize = 0x1000;
    constexpr uint8_t chipDisable = 0x01;
    constexpr uint8_t commandLatch = 0x02;
    constexpr uint8_t addressLatch = 0x04;
    constexpr uint8_t writeEnable = 0x08;
    constexpr uint8_t unusedChipDisable = 0x10;
    constexpr uint8_t ready = 0x20;
    constexpr uint8_t statusCommand = 0x70;
    constexpr uint8_t resetCommand = 0xff;
}

struct SpitzNand {
    ArmMem* mem{};
    NAND* flash{};
    uint8_t control{chipDisable | unusedChipDisable};
    uint8_t command{};
    uint8_t eccCount{};
    uint8_t eccColumns{};
    uint16_t eccLines{};
    bool protectedOp{};
    bool largePage{};

    template <typename T>
    void DoSaveLoad(T& helper) {
        helper.Do(typename T::Pack8() << control << command << eccCount << eccColumns)
            .Do16(eccLines)
            .DoBool(protectedOp);
    }

    void AddEccByte(uint8_t value) {
        eccColumns ^= value;
        if (__builtin_parity(value))
            for (unsigned bit = 0; bit < 8; ++bit)
                eccLines ^= 1u << (2 * bit + ((eccCount >> bit) & 1));
        ++eccCount;  // A 256-byte ECC step wraps the counter to zero.
    }

    uint8_t ColumnParity() const {
        constexpr uint8_t masks[] = {0x55, 0xaa, 0x33, 0xcc, 0x0f, 0xf0};
        uint8_t parity = 0;
        for (unsigned bit = 0; bit < 6; ++bit)
            parity |= __builtin_parity(eccColumns & masks[bit]) << bit;
        return parity;
    }

    void WriteFlash(uint8_t value) {
        if (control & chipDisable) return;
        const bool cle = control & commandLatch;
        const bool ale = control & addressLatch;
        if (cle && !ale) {
            // A large-page read confirm follows the final address without an intervening poll.
            const bool readConfirm = largePage && value == 0x30;
            if (!nandIsReady(flash) && value != statusCommand && value != resetCommand && !readConfirm)
                return;
            switch (value) {
                case 0x10:
                case 0xd0:
                    if (!(control & writeEnable)) {
                        protectedOp = true;
                        nandWrite(flash, true, false, resetCommand);
                        return;
                    }
                    break;
                case 0x60:
                case 0x80:
                case resetCommand:
                    protectedOp = false;
                    break;
                case 0x00:
                case 0x01:
                case 0x50:
                    break;
                case 0x30:
                    if (!readConfirm) return;
                    break;
                case statusCommand:
                case 0x90:
                    break;
                default:
                    return;
            }
            command = value;
        } else if (!nandIsReady(flash)) {
            return;
        } else if (!cle && !ale) {
            AddEccByte(value);
        }
        nandWrite(flash, cle, ale, value);
    }

    uint8_t ReadFlash() {
        if (control & chipDisable) return 0xff;
        uint8_t value;
        if (!nandRead(flash, control & commandLatch, control & addressLatch, &value)) return 0xff;
        if (command == statusCommand) {
            if (control & writeEnable) value |= 0x80;
            if (protectedOp) value |= 0x01;
        } else {
            AddEccByte(value);
        }
        return value;
    }
};

static bool spitzNandAccess(void* context, uint32_t pa, uint_fast8_t size, bool write, void* buffer) {
    if (size != 1 && size != 2 && size != 4) return false;
    auto& nand = *static_cast<SpitzNand*>(context);
    auto* bytes = static_cast<uint8_t*>(buffer);
    const uint32_t reg = pa - base;
    if (write) {
        switch (reg) {
            case 0x10:
                nand.eccLines = nand.eccColumns = nand.eccCount = 0;
                break;
            case 0x14:
                nand.WriteFlash(bytes[0]);
                break;
            case 0x18:
                nand.control = bytes[0] & 0x1f;
                break;
        }
        return true;
    }

    uint8_t value = 0;
    switch (reg) {
        case 0x00: value = nand.eccLines; break;
        case 0x04: value = nand.eccLines >> 8; break;
        case 0x08: value = nand.ColumnParity(); break;
        case 0x0c: value = nand.eccCount; break;
        case 0x14: value = nand.ReadFlash(); break;
        case 0x18: value = nand.control | (nandIsReady(nand.flash) ? ready : 0); break;
    }
    std::memset(bytes, 0, size);
    bytes[0] = value;
    // A large-page word read takes one NAND byte on each 16-bit bus beat.
    if (reg == 0x14 && size == 4 && nand.largePage) bytes[2] = nand.ReadFlash();
    return true;
}

SpitzNand* spitzNandInit(ArmMem* mem, Reschedule reschedule, uint8_t* raw, size_t size,
                         const MemoryBuffer* pageBuffer) {
    if (size != spitzNandRawSize && size != spitzLargeNandRawSize) return nullptr;

    auto* controller = new SpitzNand;
    if (!memRegionAdd(mem, base, regionSize, spitzNandAccess, controller)) {
        delete controller;
        return nullptr;
    }
    constexpr NandSpecs smallSpecs{528, 1024, 5, NAND_FLAG_SAMSUNG_ADDRESSED_VIA_AREAS,
                                   2, {0xec, 0x73}};
    constexpr NandSpecs largeSpecs{2112, 1024, 6, NAND_HAS_SECOND_READ_CMD,
                                   5, {0xec, 0xf1, 0x00, 0x95, 0x40}};
    controller->mem = mem;
    controller->largePage = size == spitzLargeNandRawSize;
    const auto* specs = controller->largePage ? &largeSpecs : &smallSpecs;
    controller->flash = nandInit(raw, pageBuffer, reschedule, size, specs, nullptr, nullptr);
    return controller;
}

void spitzNandDestroy(SpitzNand* controller) {
    if (!controller) return;
    memRegionRemove(controller->mem, base, regionSize, controller);
    nandDestroy(controller->flash);
    delete controller;
}

NAND* spitzNandGetNand(SpitzNand* controller) { return controller->flash; }

template <typename T>
void spitzNandSave(SpitzNand* controller, T& savestate) {
    auto chunk = savestate.GetChunk(ChunkType::spitzNand, 0);
    if (!chunk) std::abort();
    SaveChunkHelper helper(*chunk);
    controller->DoSaveLoad(helper);
    nandSave(controller->flash, savestate);
}

template <typename T>
void spitzNandLoad(SpitzNand* controller, T& loader) {
    auto chunk = loader.GetChunkOrFail(ChunkType::spitzNand, 0, "Spitz NAND");
    if (!chunk) return;
    LoadChunkHelper helper(*chunk);
    controller->DoSaveLoad(helper);
    nandLoad(controller->flash, loader);
}

template void spitzNandSave(SpitzNand*, Savestate<ChunkType>&);
template void spitzNandSave(SpitzNand*, SavestateProbe<ChunkType>&);
template void spitzNandLoad(SpitzNand*, SavestateLoader<ChunkType>&);
