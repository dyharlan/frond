#include "ZaurusPcLinkFiles.h"

#include <algorithm>
#include <cassert>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace {
using Bytes = std::vector<uint8_t>;
using zaurusPcLink::Entry;

void put16(Bytes& bytes, size_t offset, uint16_t value) {
    bytes.at(offset) = uint8_t(value);
    bytes.at(offset + 1) = uint8_t(value >> 8);
}

void put32(Bytes& bytes, size_t offset, uint32_t value) {
    put16(bytes, offset, value);
    put16(bytes, offset + 2, value >> 16);
}

class SambaListing : public zaurusPcLink::Stream {
   public:
    std::string_view pathname;
    std::vector<Entry> listing;

    void Send(const uint8_t* bytes, size_t size) override {
        assert(pending.empty() && size >= 4);
        if (bytes[0] == 0x81) {
            pending = {0x82, 0, 0, 0};
            return;
        }
        assert(bytes[0] == 0 && size >= 39);
        const auto* request = bytes + 4;
        switch (request[4]) {
            case 0x72: {
                Bytes words(34);
                put32(words, 7, 16384);
                put32(words, 19, 0x0018);
                Reply(request, words, {});
                return;
            }
            case 0x73:
            case 0x75:
                Reply(request, {}, {});
                return;
            case 0x32: {
                const size_t parameterOffset = request[53] | uint16_t(request[54]) << 8;
                const size_t pathOffset = parameterOffset + 12;
                assert(size == 4 + pathOffset + pathname.size() + 1);
                const std::string_view path(reinterpret_cast<const char*>(request + pathOffset), pathname.size());
                assert(path == pathname && request[pathOffset + pathname.size()] == 0);
                DirectoryReply(request);
                return;
            }
        }
        assert(false);
    }

    void Receive(uint8_t* bytes, size_t size) override {
        assert(size <= pending.size() - position);
        std::copy_n(pending.data() + position, size, bytes);
        position += size;
        if (position == pending.size()) {
            pending.clear();
            position = 0;
        }
    }

   private:
    void Reply(const uint8_t* request, const Bytes& words, const Bytes& data) {
        Bytes message(35 + words.size());
        std::copy_n(request, 5, message.begin());
        message[9] = 0x80;
        message[30] = request[30];
        message[31] = request[31];
        message[32] = words.size() / 2;
        std::copy(words.begin(), words.end(), message.begin() + 33);
        put16(message, message.size() - 2, data.size());
        message.insert(message.end(), data.begin(), data.end());
        pending = {0, 0, uint8_t(message.size() >> 8), uint8_t(message.size())};
        pending.insert(pending.end(), message.begin(), message.end());
    }

    void DirectoryReply(const uint8_t* request) {
        constexpr size_t dataStart = 55, directoryStart = 10;
        Bytes data(directoryStart);
        put16(data, 2, listing.size());
        put16(data, 4, 1);  // End of this search.
        for (const auto& [name, directory] : listing) {
            const size_t offset = data.size();
            const size_t span = 64 + name.size();
            data.resize(offset + span);
            put32(data, offset, span);
            put32(data, offset + 56, directory ? 0x10 : 0);
            put32(data, offset + 60, name.size());
            std::copy(name.begin(), name.end(), data.begin() + offset + 64);
        }

        Bytes words(20);
        put16(words, 0, 10);  // FIND_FIRST2 response parameters.
        put16(words, 2, data.size() - directoryStart);
        put16(words, 6, 10);
        put16(words, 8, dataStart);
        put16(words, 12, data.size() - directoryStart);
        put16(words, 14, dataStart + directoryStart);
        Reply(request, words, data);
    }

    Bytes pending;
    size_t position = 0;
};
}  // namespace

int main() {
    SambaListing guest;
    zaurusPcLink::Client disk(guest);
    guest.pathname = R"(\Internal_Disk\*)";
    guest.listing = {{"Text_Files", true}};
    auto entries = disk.List("");
    assert(entries.size() == 1 && entries[0].name == "Text_Files");

    zaurusPcLink::Client cards(guest, zaurusPcLink::RemovableVolumes{true, false});
    guest.pathname = R"(\*)";
    guest.listing = {{"sd_card", true}, {"CF_CARD", true}, {"Internal_Disk", true}, {"Other", false}};
    entries = cards.List("");
    assert(entries.size() == 1 && entries[0].name == "SD_Card" && entries[0].directory);

    guest.pathname = R"(\SD_Card\Text_Files\*)";
    guest.listing = {{"test.txt", false}};
    entries = cards.List("SD_Card/Text_Files");
    assert(entries.size() == 1 && entries[0].name == "test.txt" && !entries[0].directory);

    zaurusPcLink::Client cf(guest, zaurusPcLink::RemovableVolumes{false, true});
    guest.pathname = R"(\CF_Card\*)";
    assert(cf.List("CF_Card").size() == 1);
    for (const auto* path : {"SD_Card/test.txt", "Internal_Disk/test.txt", "CF_Card", "CF_Card/../test.txt"}) {
        try {
            cf.Receive(path, nullptr);
            assert(false);
        } catch (const std::runtime_error&) {}
    }
    puts("PASS: Zaurus PC Link Internal Disk and removable-card paths");
}
