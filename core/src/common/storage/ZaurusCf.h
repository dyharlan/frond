#ifndef FROND_STORAGE_ZAURUS_CF_H
#define FROND_STORAGE_ZAURUS_CF_H

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Builds a Zaurus internal CF with the stock ext3, ext3 and FAT32 partition layout.
namespace frondZaurusCf {

constexpr uint64_t sectorBytes = 512;
constexpr uint64_t stockSectors = 7'999'488;
constexpr uint64_t hdd1Start = 63, hdd2Start = 205'632, hdd3Start = 1'028'160;

enum class Model { slc3000, slc3100, slc3200 };

std::optional<Model> modelFromDevice(std::string_view device);
int defaultSizeGb(Model model);

// The minimum size uses the stock sector count. Larger sizes are decimal GB, up to 32.
uint64_t imageSectors(int sizeGb);
uint64_t imageSectors(int sizeGb, Model model);

// Writes `size` bytes at `offset`. Never called for all-zero ranges: the output must read as
// zeros wherever nothing was written. Throws frondStorage::Error to stop.
using WriteFn = std::function<void(uint64_t offset, const uint8_t* data, size_t size)>;

struct Request {
    int hdd1Fd{-1};        // a Sharp HDD1 tar or, for the later models, a TRIsoft SYSPART ZIP
    int64_t hdd1Size{-1};  // its size for progress, or -1
    int fontRomFd{-1};     // optional 8 MiB SL-C3000 CS0 dump for the empty LC Font files
    bool requireFonts{};   // fail unless every LC Font file ends up filled
    int sizeGb{};  // 0 chooses the model's stock size
    // Input bytes read so far against hdd1Size (or 0); called often, from the builder's thread.
    std::function<void(uint64_t done, uint64_t total)> progress;
    // Polled as it runs; true stops it with frondStorage::Cancelled.
    std::function<bool()> cancelled;
    Model model{Model::slc3000};
};

// Builds into `write`. Throws frondStorage::Error with a message for the user (Cancelled when
// stopped); what was written by then is incomplete and should be deleted.
void build(const Request& request, const WriteFn& write);

// Builds into an empty file descriptor, sets its size and leaves the zero ranges as holes.
void buildToFd(const Request& request, int outFd);

// frond --zaurus-cf --hdd1 FILE [--device MODEL] [--size-gb N] --output FILE.
// The output must not exist. Prints the error and returns 1 on failure.
int cliMain(const std::vector<std::string>& args);

}  // namespace frondZaurusCf

#endif
