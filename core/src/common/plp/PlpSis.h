#ifndef FROND_PLP_SIS_H
#define FROND_PLP_SIS_H

// EPOC Release 3 and 5 install files (.sis), read on the host so their files can be copied to the Psion over
// the link, as plptools' sisinstall does. Facts from the residual .sis files in the Revo's ROM
// (Z:\System\Install) and the published SIS layout.
//
// Header, little-endian: UIDs 1-4 (UID 2 0x1000006d, UID 3 0x10000419), the CRC-16 word, then words for
// languages, files and requisites, the installed language and file count, the installed drive (dword), the
// installer version (dword, 100 on EPOC Release 5, 200 and up is EPOC Release 6 with compressed files, not
// taken), words for options, type, major and minor version, the variant, and dword pointers to languages,
// files, requisites, certificates and the component name.
//
// File records, 36 bytes for a simple one: record type 0, file type (0 a file, 1 text shown at install, 2 an
// embedded .sis, 3 a program run at install, 4 a file that only says where one will be, 5 opened with its MIME
// type), details, source name length and pointer, destination name length and pointer, then the file's length
// and pointer. Record type 1 carries a length and a pointer per language after the names. Record types 2 to 6
// are options and conditions, which this reader refuses.

#include <cstdint>
#include <string>
#include <vector>

namespace frondPlp {

struct SisFile {
    enum Type : uint32_t { standard = 0, text = 1, component = 2, run = 3, null = 4, mime = 5 };
    uint32_t type{standard};
    uint32_t details{0};
    std::string source, destination;  // destination as written, "!:" for the drive picked at install
    uint32_t length{0}, offset{0};    // in the language picked
};

struct Sis {
    uint32_t uid1{0};
    uint16_t languages{0}, major{0}, minor{0}, type{0}, options{0};
    uint32_t installer{0};
    std::vector<uint16_t> languageCodes;
    std::string name;  // the component name in the language picked
    // In record order.
    std::vector<SisFile> files;
    struct Requisite {
        uint32_t uid{0};
        uint16_t major{0}, minor{0};
        std::string name;
    };
    std::vector<Requisite> requisites;
    size_t language{0};  // index of the language picked
    uint16_t LanguageCode() const { return language < languageCodes.size() ? languageCodes[language] : 0; }

    // Reads data in the language with code preferred (1 UK English, 10 US English), else its first one. False
    // with the reason in error.
    bool Parse(const std::vector<uint8_t>& data, std::string& error, uint16_t preferred = 1);
    // Where a file goes with !: on drive.
    static std::string Destination(const SisFile& file, char drive);
    // What the installer leaves in C:\System\Install for Add/remove: the .sis without the files' data, with
    // the installed language, file count and drive filled in. Empty when the layout keeps data among the
    // records (then nothing is left there).
    std::vector<uint8_t> Residual(const std::vector<uint8_t>& data, char drive, uint16_t installed) const;
};

}  // namespace frondPlp

#endif
