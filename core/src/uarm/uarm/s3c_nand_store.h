#ifndef FROND_S3C_NAND_STORE_H
#define FROND_S3C_NAND_STORE_H

#include <cstring>

#include "nand.h"
#include "s3c2442_nand.h"

// The Samsung controller uses the session's NAND store. Dirty units are eight raw pages.
class S3cNandFileStore final : public S3cNand::Store {
   public:
    explicit S3cNandFileStore(NAND* chip) : chip(chip) {}

    bool readPage(uint32_t page, uint8_t* out) override { return nandReadRawPage(chip, page, out); }
    bool writePage(uint32_t page, const uint8_t* in) override {
        if (!nandWriteRawPage(chip, page, in)) return false;
        markDirty(page, 1);
        return true;
    }
    bool eraseBlock(uint32_t firstPage, uint32_t count) override {
        uint8_t ones[S3cNand::pageSize];
        std::memset(ones, 0xff, sizeof ones);
        uint32_t written = 0;
        while (written < count && nandWriteRawPage(chip, firstPage + written, ones)) ++written;
        if (written) markDirty(firstPage, written);
        return written == count;
    }

   private:
    void markDirty(uint32_t firstPage, uint32_t count) {
        const Buffer bits = nandGetDirtyPages(chip);
        auto* words = static_cast<uint32_t*>(bits.data);
        const auto first = firstPage / 8;
        const auto last = (firstPage + count - 1) / 8;
        for (auto unit = first; unit <= last && unit / 32 < bits.size / sizeof(*words); ++unit)
            words[unit / 32] |= 1u << (unit % 32);
        nandSetDirty(chip, true);
    }

    NAND* chip;
};

#endif
