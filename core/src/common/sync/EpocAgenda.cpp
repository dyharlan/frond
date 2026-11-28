#include "EpocAgenda.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <stdexcept>

#include "Sha256.h"

namespace frondSync {
namespace {

constexpr uint32_t agendaUid3 = 0x10000084, fileUid2 = 0x1000006d;
constexpr uint32_t modelIds = 0x100000f1;
constexpr uint16_t forever = 0xaca2;  // the last day Agenda takes, 2100-12-31
constexpr uint16_t noDate = 0xffff;
constexpr uint16_t lastPalmDay = 0x4bf4;  // 2031-12-31, the last date a Palm stores

// Entry flags as Agenda writes them.
constexpr uint16_t crossedOut = 0x01, repeats = 0x02, hasExceptions = 0x04, textInEntry = 0x08, alarmed = 0x10,
                   hasSymbol = 0x80, dayNote = 0x100, dateOnly = 0x200, hasExtension = 0x1000;
constexpr uint8_t appointment = 0, todo = 1, event = 2, anniversary = 3;
// Set kinds, and their slots in the current-set stream.
constexpr uint8_t todoSet = 0, repeatSet = 1, otherSet = 2;
constexpr int slotOf[3] = {1, 2, 0};

// Rich text and embedded Word document identifiers (psiconv's section ids).
constexpr uint32_t textEd = 0x1000005c, textReplacement = 0x10000063, textUnknown = 0x10000065,
                   textLayout = 0x10000066, textSection = 0x10000064, inlineObject = 0x10000051,
                   objectDisplay = 0x10000146, objectIcon = 0x1000012a, objectStart = 0x10000144,
                   wordStatus = 0x10000243, wordStyles = 0x10000104, pageLayout = 0x10000105,
                   wordText = 0x10000106, applicationId = 0x10000089, password = 0x100000cd, wordApp = 0x1000007f;
constexpr uint8_t objectChar = 0x0e, paragraphEnd = 0x06;
constexpr uint32_t iconWidth = 0x96, iconHeight = 0x78;

// The Word document's styles and page layout as Agenda's note editor writes them (the same for every note).
const uint8_t wordDefaults[] = {
    0x07, 0x00, 0x00, 0x00, 0x05, 0x00, 0x0a, 0x64, 0x00, 0x00, 0x00, 0x17, 0x00, 0x00, 0x00, 0x1c, 0xc8, 0x00, 0x00, 0x00,
    0x22, 0x10, 0x54, 0x69, 0x6d, 0x65, 0x73, 0x20, 0x4e, 0x65, 0x77, 0x20, 0x52, 0x6f, 0x6d, 0x61, 0x6e, 0x03, 0x4e, 0x00,
    0x00, 0x00, 0x03, 0x31, 0x00, 0x00, 0x00, 0x32, 0x00, 0x00, 0x00, 0x33, 0x00, 0x00, 0x00, 0x03, 0x26, 0x48, 0x65, 0x61,
    0x64, 0x69, 0x6e, 0x67, 0x20, 0x31, 0x4c, 0x00, 0x00, 0x10, 0x01, 0x00, 0x00, 0x00, 0x19, 0x00, 0x00, 0x00, 0x1c, 0x18,
    0x01, 0x00, 0x00, 0x1e, 0x01, 0x22, 0x10, 0x54, 0x69, 0x6d, 0x65, 0x73, 0x20, 0x4e, 0x65, 0x77, 0x20, 0x52, 0x6f, 0x6d,
    0x61, 0x6e, 0x03, 0x0c, 0x00, 0x00, 0x00, 0x09, 0xf0, 0x00, 0x00, 0x00, 0x0a, 0x3c, 0x00, 0x00, 0x00, 0x0c, 0x01, 0x26,
    0x48, 0x65, 0x61, 0x64, 0x69, 0x6e, 0x67, 0x20, 0x32, 0x4c, 0x00, 0x00, 0x10, 0x02, 0x00, 0x00, 0x00, 0x19, 0x00, 0x00,
    0x00, 0x1c, 0xf0, 0x00, 0x00, 0x00, 0x1e, 0x01, 0x22, 0x10, 0x54, 0x69, 0x6d, 0x65, 0x73, 0x20, 0x4e, 0x65, 0x77, 0x20,
    0x52, 0x6f, 0x6d, 0x61, 0x6e, 0x03, 0x0c, 0x00, 0x00, 0x00, 0x09, 0xf0, 0x00, 0x00, 0x00, 0x0a, 0x3c, 0x00, 0x00, 0x00,
    0x0c, 0x01, 0x26, 0x48, 0x65, 0x61, 0x64, 0x69, 0x6e, 0x67, 0x20, 0x33, 0x4c, 0x00, 0x00, 0x10, 0x03, 0x00, 0x00, 0x00,
    0x06, 0x00, 0x00, 0x00, 0x20, 0x00, 0x1d, 0x00, 0x1e, 0x01, 0x00, 0x00, 0x00, 0x00, 0xff, 0xff, 0xff, 0x01, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x01, 0x00, 0x00, 0x00, 0x11, 0x00, 0x00, 0x00, 0x16, 0x68, 0x01, 0x00,
    0x00, 0x17, 0x33, 0x10, 0x00, 0x00, 0x02, 0x17, 0x72, 0x20, 0x00, 0x00, 0x03, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00,
    0x00, 0x01, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x01, 0x01, 0x00, 0x00, 0x00, 0x11, 0x00, 0x00, 0x00, 0x16, 0x68, 0x01, 0x00, 0x00, 0x17, 0x33, 0x10, 0x00, 0x00, 0x02,
    0x17, 0x72, 0x20, 0x00, 0x00, 0x03, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01, 0x00,
    0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0xd0, 0x02, 0x00, 0x00, 0xd0, 0x02, 0x00, 0x00, 0x08, 0x07, 0x00, 0x00, 0x08,
    0x07, 0x00, 0x00, 0xa0, 0x05, 0x00, 0x00, 0xa0, 0x05, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x5c, 0x00, 0x00, 0x10, 0x63, 0x00, 0x00, 0x10, 0xeb, 0x00, 0x00, 0x00, 0x65, 0x00, 0x00, 0x10,
    0x00, 0x00, 0x00, 0x00, 0x66, 0x00, 0x00, 0x10, 0xf3, 0x00, 0x00, 0x00, 0x64, 0x00, 0x00, 0x10, 0x02, 0x06, 0x01, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x5c, 0x00, 0x00, 0x10, 0x63, 0x00, 0x00, 0x10, 0x20,
    0x01, 0x00, 0x00, 0x65, 0x00, 0x00, 0x10, 0x00, 0x00, 0x00, 0x00, 0x66, 0x00, 0x00, 0x10, 0x28, 0x01, 0x00, 0x00, 0x64,
    0x00, 0x00, 0x10, 0x02, 0x06, 0xfd, 0x00, 0x00, 0x10, 0x82, 0x2e, 0x00, 0x00, 0xc6, 0x41, 0x00, 0x00, 0x00,
};
static_assert(sizeof(wordDefaults) == 0x1ca);
constexpr size_t wordStylesSize = 0x143;

struct In {
    const Bytes& b;
    size_t at{0};
    void Need(size_t n) const {
        if (n > b.size() || at > b.size() - n) throw std::runtime_error("an entry runs past its stream");
    }
    uint32_t U8() { return Need(1), b[at++]; }
    uint32_t U16() {
        Need(2);
        const uint32_t v = b[at] | b[at + 1] << 8;
        at += 2;
        return v;
    }
    uint32_t U32() {
        Need(4);
        const uint32_t v = uint32_t(b[at]) | uint32_t(b[at + 1]) << 8 | uint32_t(b[at + 2]) << 16 | uint32_t(b[at + 3]) << 24;
        at += 4;
        return v;
    }
    uint32_t Card() {
        uint32_t v;
        if (!GetCardinality(b, at, v)) throw std::runtime_error("a count runs past its stream");
        return v;
    }
    Bytes Take(size_t n) {
        Need(n);
        Bytes out(b.begin() + long(at), b.begin() + long(at + n));
        at += n;
        return out;
    }
};

void P8(Bytes& b, uint32_t v) { b.push_back(uint8_t(v)); }
void P16(Bytes& b, uint32_t v) {
    b.push_back(uint8_t(v));
    b.push_back(uint8_t(v >> 8));
}
void P32(Bytes& b, uint32_t v) {
    for (int i = 0; i < 4; ++i) b.push_back(uint8_t(v >> (8 * i)));
}
void Append(Bytes& b, const Bytes& more) { b.insert(b.end(), more.begin(), more.end()); }
Bytes Desc(const std::string& text) {
    Bytes b;
    PutCardinality(b, uint32_t(text.size() * 2 + 1));
    b.insert(b.end(), text.begin(), text.end());
    return b;
}

// Agenda dates are days from 1980-01-01; Frond's are YYYY-MM-DD.
int64_t DaysFromCivil(int y, unsigned m, unsigned d) {
    y -= m <= 2;
    const int era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = unsigned(y - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return int64_t(era) * 146097 + doe - 719468;
}
constexpr int64_t epoch1980 = 3652;  // days from 1970-01-01
void CivilFromDay(uint16_t day, int& y, unsigned& m, unsigned& d) {
    int64_t z = int64_t(day) + epoch1980 + 719468;
    const int64_t era = z / 146097;
    const unsigned doe = unsigned(z - era * 146097);
    const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const unsigned mp = (5 * doy + 2) / 153;
    d = doy - (153 * mp + 2) / 5 + 1;
    m = mp < 10 ? mp + 3 : mp - 9;
    y = int(yoe) + int(era) * 400 + (m <= 2);
}
std::string DateText(uint16_t day) {
    int y;
    unsigned m, d;
    CivilFromDay(day, y, m, d);
    char text[16];
    std::snprintf(text, sizeof(text), "%04d-%02u-%02u", y, m, d);
    return text;
}
// False for anything that isn't a date Agenda takes.
bool ParseDate(const std::string& s, uint16_t& day) {
    int y;
    unsigned m, d;
    if (s.size() != 10 || std::sscanf(s.c_str(), "%4d-%2u-%2u", &y, &m, &d) != 3 || m < 1 || m > 12 || d < 1 || d > 31)
        return false;
    const int64_t days = DaysFromCivil(y, m, d) - epoch1980;
    if (days < 0 || days > forever) return false;
    day = uint16_t(days);
    return DateText(day) == s;
}
// Minutes from midnight.
std::string TimeText(uint16_t minutes) {
    char text[8];
    std::snprintf(text, sizeof(text), "%02u:%02u", minutes / 60u, minutes % 60u);
    return text;
}
bool ParseTime(const std::string& s, uint16_t& minutes) {
    unsigned h, m;
    if (s.size() != 5 || std::sscanf(s.c_str(), "%2u:%2u", &h, &m) != 2 || h > 23 || m > 59) return false;
    minutes = uint16_t(h * 60 + m);
    return true;
}
// Day of week, Monday 0, as EPOC counts.
unsigned Weekday(uint16_t day) { return unsigned((int64_t(day) + 1) % 7); }  // 1980-01-01 was a Tuesday

void Now(uint16_t& day, uint16_t& minutes) {
    const std::time_t t = std::time(nullptr);
    std::tm local{};
#if defined(_WIN32)
    localtime_s(&local, &t);
#else
    localtime_r(&t, &local);
#endif
    const int64_t days = DaysFromCivil(local.tm_year + 1900, unsigned(local.tm_mon + 1), unsigned(local.tm_mday)) - epoch1980;
    day = uint16_t(std::clamp<int64_t>(days, 0, forever));
    minutes = uint16_t(local.tm_hour * 60 + local.tm_min);
}

// EPOC text is code page 1252, as a Palm's is; paragraph ends are 6 and line breaks 7.
std::string TextFromEpoc(const Bytes& raw) {
    Bytes plain(raw);
    for (auto& c : plain)
        if (c == 6 || c == 7) c = '\n';
    while (!plain.empty() && plain.back() == '\n') plain.pop_back();
    return PalmPimText(plain);
}
Bytes TextToEpoc(const std::string& utf8, bool paragraphs) {
    Bytes out;
    for (size_t i = 0; i < utf8.size();) {
        size_t n = 1;
        const auto lead = uint8_t(utf8[i]);
        if (lead >= 0xf0) n = 4;
        else if (lead >= 0xe0) n = 3;
        else if (lead >= 0xc0) n = 2;
        n = std::min(n, utf8.size() - i);
        Bytes one;
        if (!EncodePalmPimText(utf8.substr(i, n), one) || one.size() != 1) one = {'?'};
        if (one[0] == '\r') one.clear();
        else if (one[0] == '\n') one[0] = paragraphs ? paragraphEnd : ' ';
        else if (one[0] < 0x20 && one[0] != '\t') one[0] = ' ';
        out.insert(out.end(), one.begin(), one.end());
        i += n;
    }
    while (!out.empty() && out.back() == paragraphEnd) out.pop_back();
    return out;
}
std::string Field(const PimRecord& r, const char* key) {
    auto it = r.fields.find(key);
    return it == r.fields.end() ? std::string() : it->second;
}
int Number(const PimRecord& r, const char* key, int fallback) {
    auto it = r.fields.find(key);
    if (it == r.fields.end() || it->second.empty()) return fallback;
    try {
        return std::stoi(it->second);
    } catch (...) {
        return fallback;
    }
}

// The Text Layout Section (psiconv's name) that follows formatted text: no styles, paragraph types, one entry
// per paragraph and the character runs. Objects are runs of type 1. Returns the characters it covers.
struct Run {
    uint32_t chars{0}, offset{0}, width{0}, height{0};
    bool object{false};
};
size_t ReadLayout(In& in, std::vector<Run>& runs) {
    if (in.U16() != 0) throw std::runtime_error("styled text");
    const uint32_t types = in.U8();
    for (uint32_t i = 0; i < types; ++i) {
        in.U32();
        in.Take(in.U32());
        in.Take(in.U32());
    }
    const uint32_t paragraphs = in.U32();
    if (paragraphs > 4096) throw std::runtime_error("layout");
    size_t paragraphChars = 0;
    for (uint32_t i = 0; i < paragraphs; ++i) {
        paragraphChars += in.U32();
        if (in.U8() == 0) {
            in.Take(in.U32());
            in.U32();
        }
    }
    const uint32_t count = in.U32();
    if (count > 65536) throw std::runtime_error("layout");
    size_t runChars = 0;
    for (uint32_t i = 0; i < count; ++i) {
        Run run;
        const uint32_t type = in.U8();
        run.chars = in.U32();
        in.Take(in.U32());
        if (type == 1) {
            if (in.U32() != inlineObject) throw std::runtime_error("layout object");
            run.object = true;
            run.offset = in.U32();
            run.width = in.U32();
            run.height = in.U32();
        } else if (type != 0) {
            throw std::runtime_error("layout run");
        }
        runChars += run.chars;
        runs.push_back(run);
    }
    if (count && runChars != paragraphChars) throw std::runtime_error("layout length");
    return paragraphChars;
}

// The plain layout Agenda writes for a title followed by a note: the title and a space, the note's object, the
// paragraph end.
Bytes TitleLayout(size_t titleSize, uint32_t object, uint32_t width, uint32_t height) {
    Bytes b;
    P16(b, 0);
    P8(b, 0);
    P32(b, 1);
    P32(b, uint32_t(titleSize + 3));
    P8(b, 0);
    P32(b, 0);
    P32(b, 3);
    P32(b, 3);
    P8(b, 0), P32(b, uint32_t(titleSize + 1)), P32(b, 0);
    P8(b, 1), P32(b, 1), P32(b, 0), P32(b, inlineObject), P32(b, object), P32(b, width), P32(b, height);
    P8(b, 0), P32(b, 1), P32(b, 0);
    return b;
}
Bytes TitleRoot(const Bytes& title, uint32_t layout) {
    Bytes b;
    P32(b, textEd);
    P32(b, textReplacement), P32(b, 0);
    P32(b, textUnknown), P32(b, 0);
    P32(b, textLayout), P32(b, layout);
    P32(b, textSection);
    PutCardinality(b, uint32_t(title.size() + 3));
    Append(b, title);
    b.push_back(' ');
    b.push_back(objectChar);
    b.push_back(paragraphEnd);
    return b;
}

// An entry's text stream holding a title and a plain note: the note is an embedded Word document laid out as
// Agenda's note editor writes one, shown as an icon after the title.
Bytes NoteStream(const Bytes& title, const Bytes& note) {
    Bytes s(4, 0);
    // Object display (as an icon) and icon sections.
    P8(s, 0), P32(s, iconWidth), P32(s, iconHeight), P32(s, 0);
    Append(s, Desc("Word"));
    P32(s, iconWidth), P32(s, iconHeight);
    const size_t doc = s.size();
    // The Word document: section table offset, status, styles, page layout, text, application id, table.
    Bytes w(4, 0);
    const size_t status = w.size();
    P8(w, 2), P8(w, 0), P8(w, 3), P8(w, 1), P8(w, 1), P8(w, 0);
    P32(w, uint32_t(note.size()));  // the cursor, at the end of the text
    P32(w, 1000);                   // zoom
    const size_t styles = w.size();
    w.insert(w.end(), wordDefaults, wordDefaults + sizeof(wordDefaults));
    const size_t layout = styles + wordStylesSize;
    const size_t text = w.size();
    PutCardinality(w, uint32_t(note.size() + 1));
    Append(w, note);
    w.push_back(paragraphEnd);
    const size_t app = w.size();
    P32(w, wordApp);
    Append(w, Desc("Word.app"));
    const size_t table = w.size();
    PutCardinality(w, 5);
    for (const auto& [id, at] : {std::pair<uint32_t, size_t>{wordStatus, status}, {wordStyles, styles},
                                 {pageLayout, layout}, {wordText, text}, {applicationId, app}})
        P32(w, id), P32(w, uint32_t(at));
    for (int i = 0; i < 4; ++i) w[size_t(i)] = uint8_t(table >> (8 * i));
    Append(s, w);
    const size_t objects = s.size();
    PutCardinality(s, 3);
    P32(s, objectDisplay), P32(s, 4);
    P32(s, objectIcon), P32(s, 0x11);
    P32(s, objectStart), P32(s, uint32_t(doc));
    const size_t layoutAt = s.size();
    Append(s, TitleLayout(title.size(), uint32_t(objects), iconWidth, iconHeight));
    const size_t root = s.size();
    Append(s, TitleRoot(title, uint32_t(layoutAt)));
    for (int i = 0; i < 4; ++i) s[size_t(i)] = uint8_t(root >> (8 * i));
    return s;
}

// A text stream's parts, as far as Frond reads them.
struct StreamText {
    Bytes text;
    uint32_t layout{0}, root{0};
    size_t layoutEnd{0}, rootEnd{0};
    std::vector<Run> runs;
};
StreamText ReadStreamText(const Bytes& b) {
    StreamText t;
    In in{b};
    t.root = in.U32();
    in.at = t.root;
    if (in.U32() != textEd) throw std::runtime_error("text stream");
    for (;;) {
        const uint32_t id = in.U32();
        if (id == textSection) break;
        const uint32_t at = in.U32();
        if (id == textLayout) t.layout = at;
        else if ((id != textReplacement && id != textUnknown) || at) throw std::runtime_error("text stream section");
    }
    t.text = in.Take(in.Card());
    t.rootEnd = in.at;
    if (t.layout) {
        In layout{b, t.layout};
        if (ReadLayout(layout, t.runs) != t.text.size()) throw std::runtime_error("layout length");
        t.layoutEnd = layout.at;
    }
    return t;
}

// The text of the Word document an object section points to.
Bytes ReadNote(const Bytes& b, uint32_t objects) {
    In in{b, objects};
    const uint32_t pairs = in.Card();
    uint32_t start = 0;
    for (uint32_t i = 0; i < pairs; ++i) {
        const uint32_t id = in.U32(), at = in.U32();
        if (id == objectStart) start = at;
    }
    if (!start) throw std::runtime_error("object");
    In doc{b, start};
    In table{b, start + doc.U32()};
    const uint32_t sections = table.Card();
    uint32_t text = 0, app = 0;
    for (uint32_t i = 0; i < sections; ++i) {
        const uint32_t id = table.U32(), at = table.U32();
        if (id == password) throw std::runtime_error("encrypted note");
        if (id == wordText) text = at;
        if (id == applicationId) app = at;
    }
    if (!text || !app) throw std::runtime_error("object");
    In appIn{b, start + app};
    if (appIn.U32() != wordApp) throw std::runtime_error("not a Word note");
    In textIn{b, start + text};
    Bytes note = textIn.Take(textIn.Card());
    while (!note.empty() && note.back() == paragraphEnd) note.pop_back();
    return note;
}

Bytes Title(Bytes text) {
    text.erase(std::remove(text.begin(), text.end(), objectChar), text.end());
    while (!text.empty() && (text.back() == paragraphEnd || text.back() == ' ')) text.pop_back();
    return text;
}

void ReadRepeat(In& in, EpocAgenda::Repeat& r) {
    r.type = uint8_t(in.U8());
    r.start = uint16_t(in.U16());
    r.until = uint16_t(in.U16());
    r.interval = uint16_t(in.U16());
    r.ended = uint8_t(in.U8());
    r.forever = uint8_t(in.U8());
    switch (r.type) {
        case 1: case 5: break;
        case 2: r.weekDays = uint8_t(in.U8()), r.weekStart = uint8_t(in.U8()); break;
        case 3: r.monthDates = in.U32(); break;
        case 4: for (auto& m : r.monthDays) m = uint8_t(in.U8()); break;
        case 6: r.yearWeek = uint8_t(in.U8()), r.yearDay = uint8_t(in.U8()); break;
        default: throw std::runtime_error("repeat type");
    }
    const uint32_t has = in.U8();
    if (has > 1) throw std::runtime_error("repeat exceptions");
    if (has) {
        const uint32_t n = in.Card();
        if (n > 4096) throw std::runtime_error("repeat exceptions");
        for (uint32_t i = 0; i < n; ++i) r.exceptions.push_back(uint16_t(in.U16()));
    }
}
void WriteRepeat(Bytes& b, const EpocAgenda::Repeat& r) {
    P8(b, r.type), P16(b, r.start), P16(b, r.until), P16(b, r.interval), P8(b, r.ended), P8(b, r.forever);
    switch (r.type) {
        case 2: P8(b, r.weekDays), P8(b, r.weekStart); break;
        case 3: P32(b, r.monthDates); break;
        case 4: for (auto m : r.monthDays) P8(b, m); break;
        case 6: P8(b, r.yearWeek), P8(b, r.yearDay); break;
        default: break;
    }
    P8(b, r.exceptions.empty() ? 0 : 1);
    if (!r.exceptions.empty()) {
        PutCardinality(b, uint32_t(r.exceptions.size()));
        for (auto d : r.exceptions) P16(b, d);
    }
}

bool AlarmStored(const EpocAgenda::Entry& e) { return (e.flags & alarmed) && !(e.flags & crossedOut); }

EpocAgenda::Entry ReadEntry(In& in, uint8_t type) {
    EpocAgenda::Entry e;
    e.type = type;
    e.id = in.U32();
    e.flags = uint16_t(in.U16());
    e.uid = in.U32();
    e.replicationA = uint8_t(in.U8());
    e.replicationB = uint8_t(in.U8());
    e.status = uint8_t(in.U8());
    e.changedDate = uint16_t(in.U16());
    e.changedTime = uint16_t(in.U16());
    if (e.flags & repeats) ReadRepeat(in, e.repeat);
    if (e.flags & hasSymbol) e.symbol = uint16_t(in.U16());
    if (AlarmStored(e)) {
        const size_t start = in.at;
        const uint32_t card = in.Card();
        if (!(card & 1)) throw std::runtime_error("alarm sound");
        in.Take(card >> 1);
        e.sound.assign(in.b.begin() + long(start), in.b.begin() + long(in.at));
        e.alarm = in.U32();
    }
    const uint32_t lead = in.U8();
    if (lead != (e.flags & textInEntry)) throw std::runtime_error("entry text");
    if (lead) {
        const size_t start = in.at;
        if (in.U8() != 0) throw std::runtime_error("styled entry text");
        const uint32_t markup = in.U8();
        if (markup > 1) throw std::runtime_error("entry text markup");
        std::vector<Run> runs;
        size_t covered = 0;
        if (markup) covered = ReadLayout(in, runs);
        const uint32_t n = in.Card();
        if (markup && covered != n) throw std::runtime_error("entry text markup");
        in.Take(n);
        e.text.embedded.assign(in.b.begin() + long(start), in.b.begin() + long(in.at));
    } else {
        e.text.inStream = true;
        e.text.stream = in.U32();
    }
    switch (type) {
        case appointment:
            e.startDate = uint16_t(in.U16()), e.startTime = uint16_t(in.U16());
            e.endDate = uint16_t(in.U16()), e.endTime = uint16_t(in.U16());
            break;
        case todo:
            e.list = in.U32();
            e.due = uint16_t(in.U16());
            if (e.flags & crossedOut) e.crossedDate = uint16_t(in.U16());
            if (e.due != noDate) e.warning = uint16_t(in.U16());
            e.dated = uint8_t(in.U8());
            e.todoTime = uint16_t(in.U16());
            e.priority = uint8_t(in.U8());
            e.todoTail = uint8_t(in.U8());
            break;
        case event:
        case anniversary:
            e.startDate = uint16_t(in.U16()), e.endDate = uint16_t(in.U16()), e.displayTime = uint16_t(in.U16());
            if (type == anniversary) {
                e.baseYear = uint16_t(in.U16());
                e.anniversaryA = uint8_t(in.U8());
                e.anniversaryB = uint8_t(in.U8());
            }
            break;
        default:
            throw std::runtime_error("entry type");
    }
    return e;
}

void WriteEntry(Bytes& b, const EpocAgenda::Entry& e) {
    P8(b, e.type);
    P32(b, e.id), P16(b, e.flags), P32(b, e.uid);
    P8(b, e.replicationA), P8(b, e.replicationB), P8(b, e.status), P16(b, e.changedDate), P16(b, e.changedTime);
    if (e.flags & repeats) WriteRepeat(b, e.repeat);
    if (e.flags & hasSymbol) P16(b, e.symbol);
    if (AlarmStored(e)) Append(b, e.sound), P32(b, e.alarm);
    if (e.text.inStream) {
        P8(b, 0), P32(b, e.text.stream);
    } else {
        P8(b, textInEntry), Append(b, e.text.embedded);
    }
    switch (e.type) {
        case appointment:
            P16(b, e.startDate), P16(b, e.startTime), P16(b, e.endDate), P16(b, e.endTime);
            break;
        case todo:
            P32(b, e.list), P16(b, e.due);
            if (e.flags & crossedOut) P16(b, e.crossedDate);
            if (e.due != noDate) P16(b, e.warning);
            P8(b, e.dated), P16(b, e.todoTime), P8(b, e.priority), P8(b, e.todoTail);
            break;
        default:
            P16(b, e.startDate), P16(b, e.endDate), P16(b, e.displayTime);
            if (e.type == anniversary) P16(b, e.baseYear), P8(b, e.anniversaryA), P8(b, e.anniversaryB);
            break;
    }
}

// The extension block every entry Agenda writes has: an id, two empty strings, no records, a date and a zero.
Bytes ReadExtension(In& in) {
    const size_t start = in.at;
    if (in.U32() != 0x110000f1 || in.U32() || in.U32() || in.U32()) throw std::runtime_error("entry extension");
    in.U16();
    if (in.U8()) throw std::runtime_error("entry extension");
    return Bytes(in.b.begin() + long(start), in.b.begin() + long(in.at));
}
Bytes NewExtension(uint16_t today) {
    Bytes b;
    P32(b, 0x110000f1), P32(b, 0), P32(b, 0), P32(b, 0), P16(b, today), P8(b, 0);
    return b;
}

uint8_t KindOf(const EpocAgenda::Entry& e) {
    if (e.type == todo) return todoSet;
    return (e.flags & repeats) ? repeatSet : otherSet;
}

// An emptied set is a single zero.
Bytes WriteSet(uint8_t kind, const std::vector<EpocAgenda::Entry>& entries) {
    Bytes b;
    if (entries.empty()) return Bytes{0};
    P8(b, kind);
    P8(b, uint32_t(entries.size()));
    for (const auto& e : entries) WriteEntry(b, e);
    for (const auto& e : entries)
        if (e.flags & hasExtension) Append(b, e.extension);
    return b;
}

Bytes FromHex(const char* hex) {
    Bytes b;
    for (; hex[0] && hex[1]; hex += 2) b.push_back(uint8_t(std::stoi(std::string(hex, 2), nullptr, 16)));
    return b;
}

// Palm alarm advance and unit (0 minutes, 1 hours, 2 days) for an alarm this many minutes ahead.
bool PalmAlarm(uint32_t minutes, int& advance, int& unit) {
    if (minutes % 1440 == 0 && minutes / 1440 <= 99) return advance = int(minutes / 1440), unit = 2, true;
    if (minutes % 60 == 0 && minutes / 60 <= 99) return advance = int(minutes / 60), unit = 1, true;
    if (minutes <= 99) return advance = int(minutes), unit = 0, true;
    return false;
}

// Psion weekday mask (Monday bit 0) to Palm's (Sunday bit 0) and back.
uint8_t PalmWeekMask(uint8_t m) { return uint8_t(((m << 1) & 0x7e) | ((m >> 6) & 1)); }
uint8_t EpocWeekMask(uint8_t m) { return uint8_t(((m >> 1) & 0x3f) | ((m & 1) << 6)); }

}  // namespace

bool EpocAgenda::Load(const Bytes& file, std::string& error) {
    *this = EpocAgenda();
    if (!store.Load(file, error)) return false;
    if (store.Uid(1) != fileUid2 || store.Uid(2) != agendaUid3) return error = "This isn't an Agenda file.", false;
    try {
        In root{store.Stream(store.Root())};
        uint32_t idStream = 0;
        for (uint32_t n = root.Card(), i = 0; i < n; ++i) {
            const uint32_t uid = root.U32(), id = root.U32();
            if (uid == modelIds) idStream = id;
        }
        In ids{store.Stream(idStream)};
        if (ids.U32() != 0x00900101) throw std::runtime_error("model");
        for (auto& m : model) m = ids.U32();
        In listIn{store.Stream(model[0])};
        for (uint32_t n = listIn.Card(), i = 0; i < n; ++i) lists.push_back(listIn.U32());
        for (const auto list : lists) {
            In in{store.Stream(list)};
            auto& entries = listEntries[list];
            for (uint32_t n = in.Card(), i = 0; i < n; ++i) entries.push_back(in.U32());
            listRest[list].assign(in.b.begin() + long(in.at), in.b.end());
            if (in.U32() != list) throw std::runtime_error("to-do list");
            in.U32();
            const uint32_t card = in.Card();
            listNames[list] = PalmPimText(in.Take(card >> 1));
        }
        In setIn{store.Stream(model[2])};
        for (uint32_t n = setIn.Card(), i = 0; i < n; ++i) setList.push_back(setIn.U32());
        lastUid = In{store.Stream(model[4])}.U32();
        In currentIn{store.Stream(model[7])};
        uint32_t slots[3];
        for (auto& s : slots) s = currentIn.U32();
        for (int kind = 0; kind < 3; ++kind) current[kind] = slots[slotOf[kind]];
        std::set<uint32_t> uids;
        for (const auto id : setList) {
            const Bytes& data = store.Stream(id);
            In in{data};
            Set set;
            set.stream = id;
            set.kind = uint8_t(in.U8());
            if (set.kind > otherSet) throw std::runtime_error("entry set");
            const uint32_t count = in.U8();
            if (!count || count > 16) throw std::runtime_error("entry set size");
            uint32_t slotsUsed = 0;
            for (uint32_t i = 0; i < count; ++i) {
                Entry e = ReadEntry(in, uint8_t(in.U8()));
                const uint32_t slot = e.id >> 28;
                if ((e.id & 0x0fffffff) != id || (slotsUsed & (1u << slot)) || KindOf(e) != set.kind || !uids.insert(e.uid).second)
                    throw std::runtime_error("entry ids");
                slotsUsed |= 1u << slot;
                set.entries.push_back(std::move(e));
            }
            for (auto& e : set.entries)
                if (e.flags & hasExtension) e.extension = ReadExtension(in);
            if (in.at != data.size() || WriteSet(set.kind, set.entries) != data) throw std::runtime_error("entry set layout");
            for (auto& e : set.entries) ReadText(e, error);
            sets.push_back(std::move(set));
        }
        // A text stream is the entry's own: one that's also a model, list or set stream, or another entry's,
        // would be overwritten by a text change.
        std::set<uint32_t> taken{store.Root(), idStream};
        taken.insert(std::begin(model), std::end(model));
        taken.insert(lists.begin(), lists.end());
        taken.insert(setList.begin(), setList.end());
        for (const auto& set : sets)
            for (const auto& e : set.entries)
                if (e.text.inStream && !taken.insert(e.text.stream).second) throw std::runtime_error("text streams");
    } catch (const std::exception& e) {
        error = std::string("The Agenda file has something Frond doesn't read (") + e.what() + "), so it's left as it is.";
        return false;
    }
    error.clear();
    return true;
}

bool EpocAgenda::ReadText(Entry& e, std::string&) const {
    auto& t = e.text;
    t.readable = false;
    try {
        if (!t.inStream) {
            In in{t.embedded};
            in.U8();
            t.formatted = in.U8() != 0;
            if (t.formatted) {
                std::vector<Run> runs;
                ReadLayout(in, runs);
                for (const auto& r : runs)
                    if (r.object) return false;
            }
            Bytes text = in.Take(in.Card());
            if (std::count(text.begin(), text.end(), objectChar)) return false;
            t.title = Title(std::move(text));
            t.hasNote = false;
            return t.readable = true;
        }
        const Bytes& b = store.Stream(t.stream);
        const StreamText st = ReadStreamText(b);
        int objects = 0;
        uint32_t at = 0;
        for (const auto& r : st.runs)
            if (r.object) ++objects, at = r.offset;
        if (objects > 1 || std::count(st.text.begin(), st.text.end(), objectChar) != objects) return false;
        t.title = Title(st.text);
        t.hasNote = objects == 1;
        if (t.hasNote) t.note = ReadNote(b, at);
        return t.readable = true;
    } catch (const std::exception&) {
        return false;
    }
}

std::string EpocAgenda::ListName(uint32_t list) const {
    auto it = listNames.find(list);
    return it == listNames.end() ? std::string() : it->second;
}

// What doesn't change while an entry lives: to-do or not, and the creation date in its extension block.
std::string EpocAgenda::Birth(const Entry& e) {
    std::string birth = e.type == todo ? "t" : "c";
    if (e.extension.size() >= 18) birth += std::to_string(e.extension[16] | e.extension[17] << 8);
    return birth;
}

std::string EpocAgenda::BirthOf(uint32_t uid) const {
    for (const auto& set : sets)
        for (const auto& e : set.entries)
            if (e.uid == uid) return Birth(e);
    return {};
}

std::string EpocAgenda::Hash(const Entry& e) const {
    Bytes b;
    WriteEntry(b, e);
    Append(b, e.extension);
    if (e.text.inStream) Append(b, store.Stream(e.text.stream));
    return Birth(e) + ":" + Sha256Hex(b.data(), b.size());
}

unsigned EpocAgenda::Unmapped() const {
    unsigned n = 0;
    PimRecord r;
    for (const auto& set : sets)
        for (const auto& e : set.entries) n += !Map(e, r);
    return n;
}

std::set<std::string> EpocAgenda::ListNames() const {
    std::set<std::string> names;
    for (const auto& [list, name] : listNames) names.insert(name);
    return names;
}

namespace {
// The Palm alarm an entry maps to, if it has one Palm can show.
bool MappedAlarm(const EpocAgenda::Entry& e, int& advance, int& unit) {
    const bool timed = e.type == appointment && !(e.flags & dayNote);
    return timed && AlarmStored(e) && e.alarm >= 1440 && PalmAlarm(e.alarm - 1440, advance, unit);
}

// A profile alarm the Psion holds as it is: 0-99 minutes, hours or days.
bool StoredAlarm(const PimRecord& r) {
    const int advance = Number(r, "alarmAdvance", -1), unit = Number(r, "alarmUnit", -1);
    return advance >= 0 && advance <= 99 && unit >= 0 && unit <= 2;
}

bool MapRepeat(const EpocAgenda::Entry& e, PimRecord& r) {
    const auto& p = e.repeat;
    if (p.start != e.startDate || p.interval < 1 || p.interval > 99) return false;
    std::string until;
    if (p.ended == 0 && p.forever == 1 && p.until == forever) until.clear();
    else if (p.ended == 1 && p.forever == 0 && p.until >= p.start && p.until <= lastPalmDay) until = DateText(p.until);
    else return false;
    int type = 0, on = 0, weekStart = 0;
    int y;
    unsigned m, d;
    CivilFromDay(e.startDate, y, m, d);
    switch (p.type) {
        case 1: type = 1; break;
        case 2:
            if (!p.weekDays || (p.weekDays & 0x80)) return false;
            type = 2, on = PalmWeekMask(p.weekDays), weekStart = 1;
            break;
        case 3:
            if (p.monthDates != 1u << (d - 1)) return false;
            type = 4;
            break;
        case 4: {
            int found = 0;
            for (int w = 0; w < 5; ++w)
                for (int bit = 0; bit < 7; ++bit)
                    if (p.monthDays[w] & (1 << bit)) ++found, on = w * 7 + (bit + 1) % 7;
            for (int w = 0; w < 5; ++w)
                if (p.monthDays[w] & 0x80) return false;
            if (found != 1) return false;
            type = 3;
            break;
        }
        case 5: type = 5; break;
        default: return false;
    }
    std::string dates;
    for (const auto x : p.exceptions) {
        if (x > lastPalmDay) return false;
        if (!dates.empty()) dates.push_back(',');
        dates += DateText(x);
    }
    r.fields["repeatType"] = std::to_string(type);
    r.fields["repeatUntil"] = until;
    r.fields["repeatInterval"] = std::to_string(p.interval);
    r.fields["repeatOn"] = std::to_string(on);
    r.fields["repeatWeekStart"] = std::to_string(weekStart);
    if (!dates.empty()) r.fields["exceptions"] = dates;
    return true;
}

// A repeat rule from a profile record, starting on date; old is the entry's rule, kept where it agrees.
bool BuildRepeat(const PimRecord& r, uint16_t date, const EpocAgenda::Repeat* old, EpocAgenda::Repeat& out) {
    out = EpocAgenda::Repeat{};
    const int type = Number(r, "repeatType", 0);
    out.start = date;
    const int interval = Number(r, "repeatInterval", 1);
    if (interval > 99) return false;
    out.interval = uint16_t(std::max(interval, 1));
    const std::string until = Field(r, "repeatUntil");
    if (until.empty()) {
        out.until = forever, out.ended = 0, out.forever = 1;
    } else {
        if (!ParseDate(until, out.until) || out.until < date) return false;
        out.ended = 1, out.forever = 0;
    }
    const int on = Number(r, "repeatOn", 0);
    int y;
    unsigned m, d;
    CivilFromDay(date, y, m, d);
    switch (type) {
        case 1: out.type = 1; break;
        case 2:
            out.type = 2;
            out.weekDays = EpocWeekMask(uint8_t(on & 0x7f));
            if (!out.weekDays) out.weekDays = uint8_t(1u << Weekday(date));
            out.weekStart = old && old->type == 2 ? old->weekStart : 1;
            break;
        case 3:
            if (on < 0 || on > 34) return false;
            out.type = 4;
            out.monthDays[on / 7] = uint8_t(1u << ((on % 7 + 6) % 7));
            break;
        case 4: out.type = 3, out.monthDates = 1u << (d - 1); break;
        case 5: out.type = 5; break;
        default: return false;
    }
    const std::string dates = Field(r, "exceptions");
    for (size_t at = 0; at < dates.size();) {
        size_t comma = dates.find(',', at);
        if (comma == std::string::npos) comma = dates.size();
        uint16_t x;
        if (!ParseDate(dates.substr(at, comma - at), x)) return false;
        out.exceptions.push_back(x);
        at = comma + 1;
    }
    return true;
}
}  // namespace

bool EpocAgenda::Map(const Entry& e, PimRecord& r) const {
    if (e.status == 2 || !e.text.readable) return false;
    r = PimRecord{};
    r.secret = e.status == 1;
    r.fields["summary"] = TextFromEpoc(e.text.title);
    if (e.text.hasNote) r.fields["note"] = TextFromEpoc(e.text.note);
    if (e.type == todo) {
        if ((e.flags & repeats) || (e.due != noDate && e.due > lastPalmDay)) return false;
        r.kind = PimKind::tasks;
        r.fields["dueDate"] = e.due == noDate ? std::string() : DateText(e.due);
        r.fields["priority"] = std::to_string(std::clamp<int>(e.priority, 1, 5));
        r.fields["complete"] = (e.flags & crossedOut) ? "1" : "0";
        r.category = ListName(e.list);
        return true;
    }
    r.kind = PimKind::calendar;
    if (e.startDate != e.endDate || e.startDate > lastPalmDay) return false;
    r.fields["date"] = DateText(e.startDate);
    const bool timed = e.type == appointment && !(e.flags & dayNote);
    if (timed) {
        if (e.startTime >= 1440 || e.endTime >= 1440 || e.endTime < e.startTime) return false;
        r.fields["startTime"] = TimeText(e.startTime);
        r.fields["endTime"] = TimeText(e.endTime);
    } else {
        r.fields["startTime"] = "";
        r.fields["endTime"] = "";
    }
    if (e.type == anniversary && !(e.flags & repeats)) return false;
    if ((e.flags & repeats) && !MapRepeat(e, r)) return false;
    int advance, unit;
    if (MappedAlarm(e, advance, unit)) {
        r.fields["alarmAdvance"] = std::to_string(advance);
        r.fields["alarmUnit"] = std::to_string(unit);
    }
    return true;
}

std::vector<EpocAgenda::Item> EpocAgenda::Items() const {
    std::vector<Item> items;
    for (const auto& set : sets)
        for (const auto& e : set.entries) {
            Item item;
            if (!Map(e, item.record)) continue;
            item.uid = e.uid;
            item.hash = Hash(e);
            items.push_back(std::move(item));
        }
    return items;
}

bool EpocAgenda::Has(uint32_t uid) const {
    for (const auto& set : sets)
        for (const auto& e : set.entries)
            if (e.uid == uid) return true;
    return false;
}

EpocAgenda::Entry* EpocAgenda::Find(uint32_t uid, size_t* setIndex) {
    for (size_t s = 0; s < sets.size(); ++s)
        for (auto& e : sets[s].entries)
            if (e.uid == uid) {
                if (setIndex) *setIndex = s;
                return &e;
            }
    return nullptr;
}

// Into the current set of its kind, in the lowest free slot as Agenda does, or a new set when that one is full.
uint32_t EpocAgenda::Place(Entry e) {
    const uint8_t kind = KindOf(e);
    Set* set = nullptr;
    for (auto& s : sets)
        if (s.stream == current[kind] && s.entries.size() < 16) set = &s;
    if (!set) {
        Set made;
        made.kind = kind;
        made.stream = store.Add(Bytes{0});
        setList.push_back(made.stream);
        current[kind] = made.stream;
        sets.push_back(std::move(made));
        set = &sets.back();
    }
    uint32_t used = 0;
    for (const auto& x : set->entries) used |= 1u << (x.id >> 28);
    uint32_t slot = 0;
    while (used & (1u << slot)) ++slot;
    e.id = set->stream | slot << 28;
    set->entries.push_back(std::move(e));
    return set->entries.back().id;
}

// An emptied set leaves the set list and the current slots; its stream stays, as Agenda leaves it.
void EpocAgenda::Unlist(size_t setIndex, size_t index) {
    auto& set = sets[setIndex];
    set.entries.erase(set.entries.begin() + long(index));
    if (!set.entries.empty()) return;
    store.Set(set.stream, Bytes{0});
    setList.erase(std::remove(setList.begin(), setList.end(), set.stream), setList.end());
    for (auto& c : current)
        if (c == set.stream) c = 0;
    sets.erase(sets.begin() + long(setIndex));
}

// Writes the title and note when their text changed: a plain title in the entry, or a text stream with the
// note. A note whose text didn't change keeps its bytes. True when anything changed.
bool EpocAgenda::SetText(Entry& e, const std::string& title, const std::string* note) {
    auto& t = e.text;
    const bool titleSame = t.readable && TextFromEpoc(t.title) == title;
    const bool noteSame = t.readable && (note ? t.hasNote && TextFromEpoc(t.note) == *note : !t.hasNote);
    if (titleSame && noteSame) return false;
    const Bytes newTitle = titleSame ? t.title : TextToEpoc(title, false);
    t.readable = true;
    t.title = newTitle;
    if (!note) {
        // A stream left behind is unreferenced, as Agenda leaves emptied sets.
        t.inStream = false;
        t.stream = 0;
        t.embedded = {0, 0};
        PutCardinality(t.embedded, uint32_t(newTitle.size() + 1));
        Append(t.embedded, newTitle);
        t.embedded.push_back(paragraphEnd);
        t.hasNote = false;
        t.note.clear();
        e.flags |= textInEntry;
        return true;
    }
    const Bytes newNote = noteSame ? t.note : TextToEpoc(*note, true);
    Bytes stream;
    if (noteSame && t.inStream) {
        // Only the title changed: the layout and text at the stream's end are replaced, the note stays.
        try {
            const Bytes& old = store.Stream(t.stream);
            const StreamText st = ReadStreamText(old);
            const Run* object = nullptr;
            for (const auto& r : st.runs)
                if (r.object) object = &r;
            if (object && st.layout && st.layout < st.root && st.layoutEnd == st.root && st.rootEnd == old.size()) {
                stream.assign(old.begin(), old.begin() + long(st.layout));
                Append(stream, TitleLayout(newTitle.size(), object->offset, object->width, object->height));
                const size_t root = stream.size();
                Append(stream, TitleRoot(newTitle, st.layout));
                for (int i = 0; i < 4; ++i) stream[size_t(i)] = uint8_t(root >> (8 * i));
            }
        } catch (const std::exception&) {
            stream.clear();
        }
    }
    if (stream.empty()) stream = NoteStream(newTitle, newNote);
    if (t.inStream) store.Set(t.stream, stream);
    else t.stream = store.Add(stream);
    t.inStream = true;
    t.embedded.clear();
    t.note = newNote;
    t.hasNote = true;
    e.flags &= uint16_t(~textInEntry);
    return true;
}

bool EpocAgenda::ApplyCalendar(const PimRecord& r, const Entry& before, Entry& e, PutNote& note) const {
    uint16_t date;
    if (!ParseDate(Field(r, "date"), date)) return false;
    const std::string start = Field(r, "startTime"), end = Field(r, "endTime");
    const bool timed = !start.empty();
    uint16_t from = 0, to = 0;
    if (timed) {
        if (!ParseTime(start, from)) return false;
        if (!ParseTime(end, to) || to < from) to = from;
    }
    const bool repeat = r.fields.count("repeatType") && Number(r, "repeatType", 0) != 0;
    Repeat rule;
    if (repeat && !BuildRepeat(r, date, (e.flags & repeats) ? &e.repeat : nullptr, rule)) {
        if (Number(r, "repeatInterval", 1) > 99) note = PutNote::longRepeat;
        return false;
    }
    // Events and anniversaries that no longer fit become appointments, keeping their text.
    const bool fits = e.type == appointment || (e.type == event && !timed) ||
                      (e.type == anniversary && !timed && repeat && rule.type == 5 && rule.interval == 1);
    if (!fits) {
        Entry made;
        made.type = appointment;
        made.id = e.id, made.uid = e.uid;
        made.flags = uint16_t(e.flags & (textInEntry | hasExtension));
        made.replicationA = e.replicationA, made.replicationB = e.replicationB, made.status = e.status;
        made.text = e.text;
        made.extension = e.extension;
        e = std::move(made);
    }
    e.startDate = e.endDate = date;
    if (e.type == appointment) {
        if (timed) {
            e.flags &= uint16_t(~(dayNote | dateOnly));
            e.startTime = from, e.endTime = to;
        } else {
            e.flags |= dayNote | dateOnly;
            e.startTime = e.endTime = 0;
        }
    }
    const auto& oldExceptions = (e.flags & repeats) ? e.repeat.exceptions : std::vector<uint16_t>();
    if (oldExceptions != rule.exceptions) {
        if (rule.exceptions.empty()) e.flags &= uint16_t(~hasExceptions);
        else e.flags |= hasExceptions;
    }
    if (repeat) {
        e.flags |= repeats;
        e.repeat = rule;
    } else {
        e.flags &= uint16_t(~(repeats | hasExceptions));
        e.repeat = Repeat{};
    }
    int advance, unit;
    const bool hadAlarm = MappedAlarm(before, advance, unit);
    // Only an alarm that reads back the same is written; another stays in the profile (see ApplyMapped).
    const bool wantsAlarm = r.fields.count("alarmAdvance") != 0;
    const bool holdsAlarm = wantsAlarm && timed && e.type == appointment && StoredAlarm(r);
    if (wantsAlarm && !holdsAlarm) note = PutNote::alarmKept;
    if (holdsAlarm) {
        static const uint32_t scale[] = {1, 60, 1440};
        const uint32_t minutes = uint32_t(Number(r, "alarmAdvance", 0)) * scale[Number(r, "alarmUnit", 0)];
        if (!(e.flags & alarmed) || e.sound.empty()) e.sound = Desc("Chimes");
        e.flags |= alarmed;
        e.alarm = 1440 + minutes;
    } else if (hadAlarm) {
        e.flags &= uint16_t(~alarmed);
        e.sound.clear();
        e.alarm = 0;
    }
    if (r.secret) e.status = 1;
    else if (e.status == 1) e.status = 0;
    return true;
}

bool EpocAgenda::ApplyTask(const PimRecord& r, Entry& e, uint16_t today) const {
    uint16_t due = noDate;
    const std::string dueText = Field(r, "dueDate");
    if (!dueText.empty() && !ParseDate(dueText, due)) return false;
    if (due != e.due) {
        if (due == noDate) e.dated = 0, e.warning = 0;
        else if (e.due == noDate) e.dated = 1, e.warning = 0;
        e.due = due;
    }
    const int priority = std::clamp(Number(r, "priority", 1), 1, 5);
    if (std::clamp<int>(e.priority, 1, 5) != priority) e.priority = uint8_t(priority);
    const bool complete = Number(r, "complete", 0) != 0;
    if (complete && !(e.flags & crossedOut)) {
        e.flags |= crossedOut;
        e.crossedDate = today;
    } else if (!complete && (e.flags & crossedOut)) {
        e.flags &= uint16_t(~crossedOut);
        e.crossedDate = 0;
    }
    if (r.secret) e.status = 1;
    else if (e.status == 1) e.status = 0;
    return true;
}

bool EpocAgenda::Put(uint32_t uid, const PimRecord& record, uint32_t& newUid, std::string& hash, std::string&) {
    newUid = 0;
    if (record.kind != PimKind::calendar && record.kind != PimKind::tasks) return true;
    uint16_t today, minutes;
    Now(today, minutes);
    size_t setIndex = 0;
    Entry* found = uid ? Find(uid, &setIndex) : nullptr;
    PimRecord mapped;
    if (uid && (!found || !Map(*found, mapped) || mapped.kind != record.kind)) return true;
    Entry e;
    if (found) {
        e = *found;
    } else if (record.kind == PimKind::tasks) {
        if (lists.empty()) return true;
        e.type = todo;
        e.flags = hasExtension | dateOnly | textInEntry;
        e.list = lists.front();
        for (const auto list : lists)
            if (ListName(list) == record.category) e.list = list;
    } else {
        e.type = appointment;
        e.flags = hasExtension | textInEntry;
    }
    const Entry before = e;
    PutNote left = PutNote::none;
    const bool ok = record.kind == PimKind::tasks ? ApplyTask(record, e, today) : ApplyCalendar(record, before, e, left);
    if (!ok) {
        ++(left == PutNote::longRepeat ? notes.longRepeats : notes.notStored);
        return true;
    }
    if (left == PutNote::alarmKept) ++notes.alarmsKept;
    auto note = record.fields.find("note");
    const std::string* noteText = note != record.fields.end() && !note->second.empty() ? &note->second : nullptr;
    Bytes was, now;
    WriteEntry(was, before);
    WriteEntry(now, e);
    // A new entry's text goes in after it has its set, so a note's stream comes after the set's as in Agenda.
    const bool textChanged = found && SetText(e, Field(record, "summary"), noteText);
    if (found && was == now && !textChanged) {
        newUid = uid;
        hash = Hash(*found);
        return true;
    }
    e.changedDate = today;
    e.changedTime = minutes;
    if (!found) {
        e.uid = ++lastUid;
        e.extension = NewExtension(today);
    }
    if (found && KindOf(e) == sets[setIndex].kind) {
        *found = e;
    } else {
        if (found) {
            auto& entries = sets[setIndex].entries;
            Unlist(setIndex, size_t(found - entries.data()));
        }
        e.id = Place(e);
        if (!found && e.type == todo) listEntries[e.list].push_back(e.id);
        if (!found) SetText(*Find(e.uid), Field(record, "summary"), noteText);
    }
    changed = true;
    newUid = e.uid;
    hash = Hash(*Find(e.uid));
    return true;
}

bool EpocAgenda::Remove(uint32_t uid) {
    size_t setIndex;
    Entry* e = Find(uid, &setIndex);
    if (!e) return false;
    if (e->type == todo)
        for (auto& [list, ids] : listEntries) ids.erase(std::remove(ids.begin(), ids.end(), e->id), ids.end());
    Unlist(setIndex, size_t(e - sets[setIndex].entries.data()));
    changed = true;
    return true;
}

void EpocAgenda::WriteModel() {
    for (const auto& set : sets) store.Set(set.stream, WriteSet(set.kind, set.entries));
    Bytes list;
    PutCardinality(list, uint32_t(setList.size()));
    for (const auto id : setList) P32(list, id);
    store.Set(model[2], list);
    Bytes last;
    P32(last, lastUid);
    store.Set(model[4], last);
    Bytes slots(12, 0);
    for (int kind = 0; kind < 3; ++kind)
        for (int i = 0; i < 4; ++i) slots[size_t(slotOf[kind] * 4 + i)] = uint8_t(current[kind] >> (8 * i));
    store.Set(model[7], slots);
    for (const auto& [id, entries] : listEntries) {
        Bytes b;
        PutCardinality(b, uint32_t(entries.size()));
        for (const auto x : entries) P32(b, x);
        Append(b, listRest[id]);
        store.Set(id, b);
    }
}

bool EpocAgenda::Save(Bytes& out, std::string&) {
    WriteModel();
    out = store.Save();
    return true;
}

Bytes EpocAgenda::MakeEmpty() {
    static const char* const streams[] = {
        "040a0000000b000000", "00", "00",
        "0900000001ffffff075000000011000000190000001cb40000002206417269616c00", "03000000", "00",
        "0000000000000080", "000000000000000000000000",
        "010190000100000002000000030000000400000005000000060000000700000008000000",
        "000a000000020000002a546f2d646f206c6973740201680100010000000020000000000d021a4368696d65730000000000a2410000",
        "000b00000003000000164e6f7465730001680100000000000054000000000d021a4368696d65730000000000a2410000",
        "0120030000bf01000000000000010101680148033c000101480364053c000101", "0120030000bf01000000000000",
        "a5a5a5a5a1010000001c02fc03a401ec040201", "0120030000a8010000000101a8010000", "0120030000b0010000",
        "014500000000000000000d021a4368696d65736801000000000000114100000000000000000d021a4368696d65736801000000104400"
        "000000000000000f001a4368696d65730000000d021a4368696d65731c0200003c000000680100000002000000a5c3acfcdd0000c06f"
        "5a748deb00e8030000ff010000004500010132000500c020a316eedf0000005e2272f0df00ff0100000041",
        "140000000100000000000000010000000000000001000000d0020000d0020000a0050000a0050000a0050000a0050000010000000000"
        "000000000000005c000010630000100400000065000010000000006600001000000000640000100206010000000000000000000000005c"
        "000010630000100c00000065000010000000006600001000000000640000100206fd000010822e0000c641000000",
        "840000102a4167656e64612e617070",
        "12f100001009000000300200100c000000310200100d0000005f0c00100e000000340200100f00000033020010100000003502001011"
        "0000000d010010120000008900001013000000",
    };
    std::vector<Bytes> list;
    for (const auto* s : streams) list.push_back(FromHex(s));
    return EpocStore::Create(fileUid2, agendaUid3, 20, list);
}

void EpocAgenda::ApplyMapped(const PimRecord& from, PimRecord& to, const std::set<std::string>* lists) {
    static const char* const calendarKeys[] = {"date", "startTime", "endTime", "alarmAdvance", "alarmUnit",
                                               "repeatType", "repeatUntil", "repeatInterval", "repeatOn",
                                               "repeatWeekStart", "exceptions", "summary", "note"};
    static const char* const taskKeys[] = {"dueDate", "priority", "complete", "summary", "note"};
    std::map<std::string, std::string> alarm;
    if (from.kind == PimKind::tasks) {
        for (const auto* k : taskKeys) to.fields.erase(k);
        // A task filed under a category with no to-do list of its name keeps it.
        if (!lists || !to.id || lists->count(to.category)) to.category = from.category;
    } else {
        // The Psion has no alarm here because it can't hold this one: untimed, or past 99 units.
        if (to.fields.count("alarmAdvance") && !from.fields.count("alarmAdvance") &&
            (Field(from, "startTime").empty() || !StoredAlarm(to)))
            for (const auto* k : {"alarmAdvance", "alarmUnit"})
                if (to.fields.count(k)) alarm[k] = to.fields[k];
        for (const auto* k : calendarKeys) to.fields.erase(k);
    }
    for (const auto& [k, v] : from.fields) to.fields[k] = v;
    for (const auto& [k, v] : alarm) to.fields[k] = v;
    to.kind = from.kind;
    to.secret = from.secret;
}

bool EpocAgendaSync::Finish(std::string& error) {
    if (!ran) return true;
    ran = false;
    const PimKind kinds[2] = {PimKind::calendar, PimKind::tasks};
    for (int k = 0; k < 2; ++k)
        if (actions[k] != PimAction::skip && !profile.FinishPimAction(deviceKey, kinds[k], actions[k], error)) return false;
    return true;
}

bool EpocAgendaSync::Run(const Bytes& in, Bytes& out, PimSyncCounts& counts, std::string& error) {
    out.clear();
    skipped.clear();
    note.clear();
    const PimKind kinds[2] = {PimKind::calendar, PimKind::tasks};
    for (int k = 0; k < 2; ++k) actions[k] = profile.GetPimAction(deviceKey, kinds[k]);
    if (actions[0] == PimAction::skip && actions[1] == PimAction::skip) return true;
    EpocAgenda book;
    std::string why;
    if (!book.Load(in, why)) {
        skipped = why;
        return true;
    }
    try {
        auto check = [&](bool ok) {
            if (!ok) throw std::runtime_error(error.empty() ? "Could not update the sync profile." : error);
        };
        // The file has no identity of its own. Unique ids only grow, so a file whose last one is below what this
        // device's file reached is a new one; so is a linked entry with another birth (creation date or to-do)
        // than the entry the link was made for. A new file's old links go and nothing is deleted.
        const std::string highKey = "agenda-last-uid:" + scope;
        const std::string high = profile.DeviceValue(deviceKey, highKey);
        bool replaced = !high.empty() && book.LastUid() < std::strtoul(high.c_str(), nullptr, 10);
        std::map<uint32_t, PimLink> links[2];
        for (int k = 0; k < 2; ++k) {
            const std::string linkScope = scope + "/agenda/" + PimKindName(kinds[k]);
            for (auto& link : profile.PimLinks(linkScope, error)) {
                const auto mark = link.guestHash.find(':');
                if (link.guestId > book.LastUid()) replaced = true;
                else if (mark != std::string::npos && book.Has(link.guestId) &&
                         book.BirthOf(link.guestId) != link.guestHash.substr(0, mark))
                    replaced = true;
                links[k].emplace(link.guestId, std::move(link));
            }
            check(error.empty());
        }
        if (replaced)
            for (int k = 0; k < 2; ++k) {
                for (const auto& [id, link] : links[k])
                    check(profile.RemovePimLink(scope + "/agenda/" + PimKindName(kinds[k]), id, error));
                links[k].clear();
            }
        const auto items = book.Items();
        const auto listNames = book.ListNames();
        for (int k = 0; k < 2; ++k) {
            const PimAction action = actions[k];
            if (action == PimAction::skip) continue;
            const PimKind kind = kinds[k];
            const std::string linkScope = scope + "/agenda/" + PimKindName(kind);
            std::map<uint32_t, EpocAgenda::Item> guests;
            for (const auto& item : items)
                if (item.record.kind == kind) guests.emplace(item.uid, item);
            std::set<int64_t> matched;

            auto saveIncoming = [&](const EpocAgenda::Item& guest, PimRecord local) {
                EpocAgenda::ApplyMapped(guest.record, local, &listNames);
                local.deleted = false;
                check(profile.SavePimRecord(local, error));
                check(profile.SavePimLink(linkScope, {guest.uid, local.id, local.revision, guest.hash}, error));
                matched.insert(local.id);
                ++counts.downloaded;
            };
            auto removeGuest = [&](uint32_t id) {
                book.Remove(id);
                check(profile.RemovePimLink(linkScope, id, error));
                ++counts.deleted;
            };
            auto push = [&](const PimRecord& local, uint32_t id, const std::string* current) {
                uint32_t newUid = 0;
                std::string hash;
                check(book.Put(id, local, newUid, hash, error));
                if (!newUid) return;
                check(profile.SavePimLink(linkScope, {newUid, local.id, local.revision, hash}, error));
                if (!current || *current != hash) ++counts.uploaded;
            };

            for (const auto& [id, guest] : guests) {
                auto link = links[k].find(id);
                if (link == links[k].end()) {
                    if (action == PimAction::desktopOverwrites) {
                        book.Remove(id);
                        ++counts.deleted;
                    } else {
                        saveIncoming(guest, PimRecord{});
                    }
                    continue;
                }
                const auto record = profile.FindPimRecord(link->second.recordId);
                if (!record) throw std::runtime_error("Missing mapped profile record");
                const auto& local = *record;
                const bool guestChanged = guest.hash != link->second.guestHash;
                const bool localChanged = local.revision != link->second.revision;
                const bool gone = local.deleted || local.archived;
                matched.insert(local.id);
                if (action == PimAction::desktopOverwrites) {
                    if (gone) removeGuest(id);
                    else push(local, id, &guest.hash);
                } else if (action == PimAction::handheldOverwrites) {
                    if (guestChanged || localChanged || gone) saveIncoming(guest, local);
                } else if (!guestChanged) {
                    if (gone) removeGuest(id);
                    else if (localChanged) push(local, id, &guest.hash);
                } else if (!localChanged || gone) {
                    saveIncoming(guest, local);
                } else {
                    PimRecord projected = local;
                    EpocAgenda::ApplyMapped(guest.record, projected, &listNames);
                    if (projected.fields == local.fields && projected.secret == local.secret) {
                        check(profile.SavePimLink(linkScope, {id, local.id, local.revision, guest.hash}, error));
                        continue;
                    }
                    // Both changed: the Psion's version becomes a new profile record, the profile's goes over as
                    // a new entry.
                    PimRecord copy = local;
                    copy.id = 0;
                    copy.revision = 0;
                    saveIncoming(guest, copy);
                    matched.erase(local.id);
                    ++counts.conflicts;
                }
            }
            for (const auto& [id, link] : links[k]) {
                if (guests.count(id)) continue;
                if (book.Has(id)) {
                    // Still on the Psion but no longer mapped: both sides stay as they are.
                    matched.insert(link.recordId);
                    continue;
                }
                const auto record = profile.FindPimRecord(link.recordId);
                if (!record) throw std::runtime_error("Missing mapped profile record");
                const bool gone = record->deleted || record->archived;
                if (!gone && (action == PimAction::desktopOverwrites ||
                              (action == PimAction::synchronize && record->revision != link.revision))) {
                    check(profile.RemovePimLink(linkScope, id, error));
                    continue;
                }
                if (!gone) {
                    check(profile.DeletePimRecord(record->id, record->revision, error));
                    ++counts.deleted;
                }
                check(profile.RemovePimLink(linkScope, id, error));
                matched.insert(record->id);
            }
            std::vector<PimRecord> records;
            check(profile.ReadPimRecords(kind, false, records, error));
            for (const auto& record : records) {
                if (record.archived || matched.count(record.id)) continue;
                if (action == PimAction::handheldOverwrites) {
                    check(profile.DeletePimRecord(record.id, record.revision, error));
                    ++counts.deleted;
                } else {
                    push(record, 0, nullptr);
                }
            }
        }
        ran = true;
        if (book.Changed() && !book.Save(out, error)) throw std::runtime_error(error);
        check(profile.SetDeviceValue(deviceKey, highKey, std::to_string(book.LastUid()), &error));
        const auto plural = [](unsigned n, const char* one, const char* many) {
            return std::to_string(n) + " " + (n == 1 ? one : many);
        };
        std::vector<std::string> parts;
        const auto& put = book.Notes();
        if (const unsigned n = book.Unmapped())
            parts.push_back(plural(n, "entry Frond can't map stays", "entries Frond can't map stay") +
                            std::string(" on the Psion only"));
        if (put.longRepeats)
            parts.push_back(plural(put.longRepeats, "entry repeating at an interval over 99 isn't",
                                   "entries repeating at an interval over 99 aren't") + std::string(" on the Psion"));
        if (put.notStored)
            parts.push_back(plural(put.notStored, "entry the Psion can't hold isn't", "entries the Psion can't hold aren't") +
                            std::string(" on it"));
        if (put.alarmsKept)
            parts.push_back(plural(put.alarmsKept, "alarm the Psion can't hold stays", "alarms the Psion can't hold stay") +
                            std::string(" in the profile only"));
        for (size_t i = 0; i < parts.size(); ++i) note += (i ? "; " : "Agenda: ") + parts[i];
        if (!note.empty()) note += ".";
    } catch (const std::runtime_error& e) {
        error = std::string("Agenda: ") + e.what();
        return false;
    }
    return true;
}

}  // namespace frondSync
