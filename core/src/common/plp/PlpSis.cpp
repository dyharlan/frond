#include "PlpSis.h"

#include <algorithm>

namespace frondPlp {

namespace {
constexpr uint32_t uidInstallApp = 0x1000006d, uidSis = 0x10000419;
constexpr size_t headerSize = 0x44;

struct Reader {
    const std::vector<uint8_t>& d;
    bool ok{true};
    uint32_t U32(size_t at) {
        if (at + 4 > d.size()) return ok = false, 0;
        return uint32_t(d[at]) | uint32_t(d[at + 1]) << 8 | uint32_t(d[at + 2]) << 16 | uint32_t(d[at + 3]) << 24;
    }
    uint16_t U16(size_t at) {
        if (at + 2 > d.size()) return ok = false, 0;
        return uint16_t(d[at] | d[at + 1] << 8);
    }
    // 8-bit names; Unicode .sis files (options bit 0) aren't taken.
    std::string Text(uint32_t length, uint32_t at) {
        if (uint64_t(at) + length > d.size()) return ok = false, std::string();
        return std::string(d.begin() + at, d.begin() + at + length);
    }
};

void Put32(std::vector<uint8_t>& d, size_t at, uint32_t v) {
    for (int i = 0; i < 4; i++) d[at + i] = uint8_t(v >> 8 * i);
}
}  // namespace

bool Sis::Parse(const std::vector<uint8_t>& data, std::string& error, uint16_t preferred) {
    *this = {};
    Reader r{data};
    if (data.size() < headerSize || r.U32(8) != uidSis || r.U32(4) != uidInstallApp) {
        error = "This isn't an EPOC install file (.sis) for the Psion's EPOC Release 5.";
        return false;
    }
    uid1 = r.U32(0);
    languages = r.U16(18);
    const uint16_t fileCount = r.U16(20), requisiteCount = r.U16(22);
    installer = r.U32(32);
    options = r.U16(36);
    type = r.U16(38);
    major = r.U16(40);
    minor = r.U16(42);
    if (installer >= 200) {
        error = "This .sis is for EPOC Release 6 (Symbian), which the Psion can't install.";
        return false;
    }
    if (options & 1) {
        error = "This .sis has Unicode names, which EPOC Release 5 doesn't use.";
        return false;
    }
    if (!languages) {
        error = "This .sis has no languages.";
        return false;
    }
    const uint32_t languagesAt = r.U32(48), filesAt = r.U32(52), requisitesAt = r.U32(56), nameAt = r.U32(64);
    for (uint16_t i = 0; i < languages; i++) languageCodes.push_back(r.U16(languagesAt + 2 * i));
    const auto found = std::find(languageCodes.begin(), languageCodes.end(), preferred);
    language = found == languageCodes.end() ? 0 : size_t(found - languageCodes.begin());
    name = r.Text(r.U32(nameAt + 4 * language), r.U32(nameAt + 4 * (languages + language)));
    size_t at = filesAt;
    for (uint16_t i = 0; i < fileCount && r.ok; i++) {
        const uint32_t record = r.U32(at);
        if (record > 1) {
            error = "This .sis has install options or conditions, which Frond can't install yet.";
            return false;
        }
        SisFile f;
        f.type = r.U32(at + 4);
        f.details = r.U32(at + 8);
        f.source = r.Text(r.U32(at + 12), r.U32(at + 16));
        f.destination = r.Text(r.U32(at + 20), r.U32(at + 24));
        if (record == 0) {
            f.length = r.U32(at + 28);
            f.offset = r.U32(at + 32);
            at += 36;
        } else {
            f.length = r.U32(at + 28 + 4 * language);
            f.offset = r.U32(at + 28 + 4 * (languages + language));
            at += 28 + 8 * size_t(languages);
        }
        if (f.type > SisFile::mime) {
            error = "This .sis has a file of a kind Frond doesn't know.";
            return false;
        }
        files.push_back(std::move(f));
    }
    at = requisitesAt;
    for (uint16_t i = 0; i < requisiteCount && r.ok; i++) {
        Requisite q;
        q.uid = r.U32(at);
        q.major = r.U16(at + 4);
        q.minor = r.U16(at + 6);
        q.name = r.Text(r.U32(at + 12 + 4 * language), r.U32(at + 12 + 4 * (languages + language)));
        at += 12 + 8 * size_t(languages);
        requisites.push_back(std::move(q));
    }
    if (!r.ok) {
        error = "This .sis is cut short or damaged.";
        return false;
    }
    for (auto& f : files) {
        if (uint64_t(f.offset) + f.length <= data.size()) continue;
        // A null record only names a file; its length and pointer aren't used, so a bad pair is dropped.
        if (f.type == SisFile::null) {
            f.length = f.offset = 0;
            continue;
        }
        error = "This .sis is cut short: " + f.source + " is missing.";
        return false;
    }
    return true;
}

std::string Sis::Destination(const SisFile& file, char drive) {
    std::string out = file.destination;
    if (out.size() >= 2 && out[0] == '!' && out[1] == ':') out[0] = drive;
    return out;
}

std::vector<uint8_t> Sis::Residual(const std::vector<uint8_t>& data, char drive, uint16_t installed) const {
    // The data must sit after everything else, as makesis lays it out: then it's cut off and each file's
    // pointer points at the end, as in the ROM's own. Null records carry no data and don't count.
    Reader r{data};
    uint32_t start = uint32_t(data.size());
    for (const auto& f : files)
        if (f.type != SisFile::null && f.length) start = std::min(start, f.offset);
    if (start < headerSize || start > data.size()) return {};
    const uint16_t fileCount = r.U16(20);
    const uint32_t languagesAt = r.U32(48), filesAt = r.U32(52), nameAt = r.U32(64);
    auto below = [start](uint64_t at, uint64_t length) { return at + length <= start; };
    if (!r.ok || filesAt < headerSize || !below(languagesAt, 2 * uint64_t(languages)) ||
        !below(nameAt, 8 * uint64_t(languages)))
        return {};
    std::vector<uint8_t> out(data.begin(), data.begin() + start);
    uint64_t at = filesAt;
    for (uint16_t i = 0; i < fileCount; i++) {
        if (!below(at, 4)) return {};
        const uint32_t record = r.U32(size_t(at));
        const uint64_t size = record == 0 ? 36 : record == 1 ? 28 + 8 * uint64_t(languages) : 0;
        // Every record and its names must sit before the data, or the cut would leave them dangling.
        if (!size || !below(at, size) || !below(r.U32(size_t(at + 16)), r.U32(size_t(at + 12))) ||
            !below(r.U32(size_t(at + 24)), r.U32(size_t(at + 20))))
            return {};
        if (record == 0) {
            Put32(out, size_t(at + 32), start);
        } else {
            for (uint16_t l = 0; l < languages; l++) Put32(out, size_t(at + 28 + 4 * (languages + l)), start);
        }
        at += size;
    }
    out[24] = uint8_t(LanguageCode());
    out[25] = uint8_t(LanguageCode() >> 8);
    out[26] = uint8_t(installed);
    out[27] = uint8_t(installed >> 8);
    Put32(out, 28, uint8_t(drive));
    return out;
}

}  // namespace frondPlp
