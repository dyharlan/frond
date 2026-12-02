#include "EpocPim.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <set>
#include <stdexcept>

#include "Sha256.h"

namespace frondSync {
namespace {

constexpr uint32_t contactCard = 0x10001309, contactTemplate = 0x1000130b;
constexpr uint32_t contactsUid2 = 0x10000ebe;

// The Revo's template fields: Frond's id, the template's field attributes, the low bits of its vCard
// mapping word and its content UIDs. Fields are matched on the last two.
struct KnownField {
    const char* id;
    uint32_t attributes, mapping;
    std::vector<uint32_t> uids;
};

const std::vector<KnownField>& KnownFields() {
    static const std::vector<KnownField> fields{
        {"nameTitle", 0x11c, 0x200, {0x1000402e}},
        {"firstName", 0x114, 0x20, {0x1000402e}},
        {"middleName", 0x11c, 0x80, {0x1000402e}},
        {"lastName", 0x114, 0x10, {0x1000402e}},
        {"suffix", 0x11c, 0x100, {0x1000402e}},
        {"mobile", 0x80114, 0x2, {0x100039db, 0x10003e71, 0x1000402a}},
        {"homeTel", 0x40114, 0x2, {0x100039db, 0x1000402a}},
        {"homeFax", 0xc011c, 0x0, {0x10001791, 0x100039db, 0x100039de, 0x1000402a}},
        {"pager", 0x8011c, 0x2, {0x10003e72, 0x100039db, 0x1000402a}},
        {"homeEmail", 0x40114, 0x4000, {0x100039db, 0x10004020}},
        {"homePoBox", 0x8011c, 0x0, {0x10004df4, 0x100039db, 0x10004dea}},
        {"homeExtAddress", 0x8011c, 0x0, {0x10004df5, 0x100039db, 0x10004deb}},
        {"homeStreet", 0x40114, 0x40, {0x100039db, 0x1000401d}},
        {"homeCity", 0x80114, 0x0, {0x10004df6, 0x100039db, 0x10004dec}},
        {"homeState", 0x80114, 0x0, {0x10004df7, 0x100039db, 0x10004ded}},
        {"homePostalCode", 0x80114, 0x0, {0x10004df8, 0x100039db, 0x10004dee}},
        {"homeCountry", 0x80114, 0x0, {0x10004df9, 0x100039db, 0x10004def}},
        {"company", 0x124, 0x8, {0x10004026}},
        {"jobTitle", 0x124, 0x0, {0x1000402c}},
        {"workMobile", 0x8012c, 0x2, {0x10003e71, 0x100039da, 0x1000402a}},
        {"workTel", 0x40124, 0x2, {0x100039da, 0x1000402a}},
        {"workFax", 0xc0124, 0x0, {0x10001791, 0x100039da, 0x100039de, 0x1000402a}},
        {"workPager", 0x8012c, 0x2, {0x10003e72, 0x100039da, 0x1000402a}},
        {"workEmail", 0x40124, 0x4000, {0x100039da, 0x10004020}},
        {"webpage", 0x40124, 0x0, {0x10004035, 0x1000402d}},
        {"workPoBox", 0x8012c, 0x0, {0x10004df4, 0x100039da, 0x10004dea}},
        {"workExtAddress", 0x8012c, 0x0, {0x10004df5, 0x100039da, 0x10004deb}},
        {"workStreet", 0x40124, 0x40, {0x100039da, 0x1000401d}},
        {"workCity", 0x80124, 0x0, {0x10004df6, 0x100039da, 0x10004dec}},
        {"workState", 0x80124, 0x0, {0x10004df7, 0x100039da, 0x10004ded}},
        {"workPostalCode", 0x80124, 0x0, {0x10004df8, 0x100039da, 0x10004dee}},
        {"workCountry", 0x80124, 0x0, {0x10004df9, 0x100039da, 0x10004def}},
        {"birthday", 0x4313c, 0x0, {0x10004034, 0x1000401f}},
        {"note", 0x40134, 0x0, {0x1000401c, 0x10004025}},
        {"displayName", 0x105, 0x0, {0x1000402f}},
    };
    return fields;
}

// Text fields with a profile key of their own.
const std::map<std::string, std::string>& TextKeys() {
    static const std::map<std::string, std::string> keys{
        {"nameTitle", "nameTitle"}, {"firstName", "firstName"}, {"middleName", "middleName"},
        {"lastName", "lastName"}, {"suffix", "suffix"}, {"company", "company"}, {"jobTitle", "title"},
        {"webpage", "webpage"}, {"note", "note"},
        {"workStreet", "street"}, {"workCity", "city"}, {"workState", "state"}, {"workPostalCode", "postalCode"},
        {"workCountry", "country"}, {"homeStreet", "street2"}, {"homeCity", "city2"}, {"homeState", "state2"},
        {"homePostalCode", "postalCode2"}, {"homeCountry", "country2"},
        {"homePoBox", "epocHomePoBox"}, {"homeExtAddress", "epocHomeExtAddress"},
        {"workPoBox", "epocWorkPoBox"}, {"workExtAddress", "epocWorkExtAddress"},
    };
    return keys;
}

// Phone-type fields in the order they take phone slots, with their Palm label (0 work, 1 home, 2 fax,
// 3 other, 4 e-mail, 5 main, 6 pager, 7 mobile).
const std::vector<std::pair<std::string, int>>& PhoneFields() {
    static const std::vector<std::pair<std::string, int>> phones{
        {"workTel", 0}, {"homeTel", 1}, {"mobile", 7}, {"homeEmail", 4}, {"workEmail", 4},
        {"workFax", 2}, {"homeFax", 2}, {"pager", 6}, {"workMobile", 7}, {"workPager", 6},
    };
    return phones;
}

// Where a Palm label goes first when the slot has no field of its own yet.
std::vector<std::string> PhoneTargets(int label) {
    switch (label) {
        case 0: return {"workTel", "homeTel", "mobile", "workMobile"};
        case 1: return {"homeTel", "workTel", "mobile", "workMobile"};
        case 2: return {"workFax", "homeFax"};
        case 4: return {"homeEmail", "workEmail"};
        case 5: return {"workTel", "homeTel", "mobile", "workMobile"};
        case 6: return {"pager", "workPager"};
        case 7: return {"mobile", "workMobile", "homeTel", "workTel"};
        default: return {"homeTel", "workTel", "mobile", "workMobile"};
    }
}

constexpr unsigned phoneSlots = 7;
std::string SlotKey(unsigned slot) { return "phone" + std::to_string(slot); }
std::string LabelKey(unsigned slot) { return "phoneLabel" + std::to_string(slot); }
std::string HintKey(unsigned slot) { return "epocPhoneField" + std::to_string(slot); }
std::string OverflowKey(const std::string& id) {
    return "epoc" + std::string(1, char(std::toupper(static_cast<unsigned char>(id[0])))) + id.substr(1);
}

bool IsPhone(const std::string& id) {
    for (const auto& [name, label] : PhoneFields())
        if (name == id) return true;
    return false;
}

// Every profile key the contacts mapping writes, so an edit on the Psion replaces only those.
bool MappedKey(const std::string& key) {
    for (const auto& [id, name] : TextKeys())
        if (name == key) return true;
    for (unsigned slot = 1; slot <= phoneSlots; ++slot)
        if (key == SlotKey(slot) || key == LabelKey(slot) || key == HintKey(slot)) return true;
    for (const auto& [id, label] : PhoneFields())
        if (key == OverflowKey(id)) return true;
    return false;
}

uint32_t Get32(const Bytes& b, size_t at) {
    return uint32_t(b[at]) | uint32_t(b[at + 1]) << 8 | uint32_t(b[at + 2]) << 16 | uint32_t(b[at + 3]) << 24;
}
void Put32(Bytes& b, uint32_t v) {
    for (int i = 0; i < 4; ++i) b.push_back(uint8_t(v >> (8 * i)));
}
void Put64(Bytes& b, uint64_t v) {
    for (int i = 0; i < 8; ++i) b.push_back(uint8_t(v >> (8 * i)));
}
void PutDesc(Bytes& b, const std::string& text) {
    PutCardinality(b, uint32_t(text.size() * 2 + 1));
    b.insert(b.end(), text.begin(), text.end());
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
        else if (one[0] == '\n') one[0] = paragraphs ? 6 : ' ';
        else if (one[0] < 0x20 && one[0] != '\t') one[0] = ' ';
        out.insert(out.end(), one.begin(), one.end());
        i += n;
    }
    return out;
}

Bytes TextValue(const Bytes& text) {
    Bytes v;
    Put32(v, uint32_t(text.size()));
    PutCardinality(v, uint32_t(text.size() * 2 + 1));
    v.insert(v.end(), text.begin(), text.end());
    return v;
}

bool ValueText(const Bytes& value, Bytes& text) {
    if (value.size() < 4) return false;
    const uint32_t length = Get32(value, 0);
    size_t at = 4;
    uint32_t card;
    if (!length) return text.clear(), true;
    if (!GetCardinality(value, at, card) || (card >> 1) != length || length > value.size() - at) return false;
    text.assign(value.begin() + long(at), value.begin() + long(at + length));
    return true;
}

// EPOC's clock: microseconds since 0 AD, local time.
int64_t EpocNow() {
    const auto now = std::chrono::system_clock::now();
    const int64_t micros = std::chrono::duration_cast<std::chrono::microseconds>(now.time_since_epoch()).count();
    const std::time_t seconds = std::time_t(micros / 1000000);
    std::tm local{}, utc{};
#if defined(_WIN32)
    localtime_s(&local, &seconds);
    gmtime_s(&utc, &seconds);
#else
    localtime_r(&seconds, &local);
    gmtime_r(&seconds, &utc);
#endif
    local.tm_isdst = utc.tm_isdst = 0;
    const int64_t offset = int64_t(std::difftime(std::mktime(&local), std::mktime(&utc)));
    return micros + (62168256000LL + offset) * 1000000LL;
}

std::string Hex(uint64_t v) {
    static const char digits[] = "0123456789abcdef";
    std::string s;
    do s.insert(s.begin(), digits[v & 15]); while (v >>= 4);
    return s;
}

std::string Signature(uint32_t mapping, std::vector<uint32_t> uids) {
    std::sort(uids.begin(), uids.end());
    std::string s = Hex(mapping);
    for (const auto u : uids) s += ":" + Hex(u);
    return s;
}

}  // namespace

bool EpocContacts::ReadBlob(const Bytes& blob, std::map<uint32_t, Field>& fields) const {
    fields.clear();
    if (blob.empty()) return true;
    if (blob.size() < 8) return false;
    const uint32_t header = Get32(blob, 0);
    if (header > blob.size() - 4) return false;
    const uint32_t count = Get32(blob, header);
    if (count > (blob.size() - header - 4) / 8) return false;
    std::vector<std::pair<uint32_t, uint32_t>> entries;
    for (uint32_t i = 0; i < count; ++i)
        entries.push_back({Get32(blob, header + 4 + 8 * i), Get32(blob, header + 8 + 8 * i)});
    std::set<uint32_t> starts{header};
    for (const auto& e : entries) {
        if (e.second < 4 || e.second >= header) return false;
        starts.insert(e.second);
    }
    for (const auto& [attributes, offset] : entries) {
        // A value runs to the next one, or to the header.
        const uint32_t end = *starts.upper_bound(offset);
        Field f;
        f.attributes = attributes;
        f.value.assign(blob.begin() + offset, blob.begin() + end);
        if (!fields.emplace(attributes >> 22, std::move(f)).second) return false;
    }
    return true;
}

Bytes EpocContacts::Encode(const std::map<uint32_t, Field>& fields) const {
    Bytes blob(4, 0), header;
    Put32(header, uint32_t(fields.size()));
    for (const auto& [index, f] : fields) {
        Put32(header, f.attributes);
        Put32(header, uint32_t(blob.size()));
        blob.insert(blob.end(), f.value.begin(), f.value.end());
    }
    const uint32_t at = uint32_t(blob.size());
    for (int i = 0; i < 4; ++i) blob[size_t(i)] = uint8_t(at >> (8 * i));
    blob.insert(blob.end(), header.begin(), header.end());
    return blob;
}

bool EpocContacts::Load(const Bytes& file, std::string& error) {
    rows.clear();
    templ.clear();
    groups.clear();
    removed.clear();
    groupTable = nullptr;
    changed = false;
    if (!store.Load(file, error)) return false;
    if (store.Uid(1) != contactsUid2) return error = "This isn't a Contacts file.", false;
    if (!db.Load(store, error)) return false;
    table = db.Table("CONTACTS");
    if (!table) return error = "This Contacts file has no contacts table.", false;
    colId = table->Column("CM_Identifier");
    colType = table->Column("CM_Type");
    colUid = table->Column("CM_UIDString");
    colModified = table->Column("CM_Last_modified");
    colAttributes = table->Column("CM_Attributes");
    colReplication = table->Column("CM_ReplicationCount");
    colDelete = table->Column("CM_DeleteFlag");
    colBlob = table->Column("CM_TextBlob");
    if (colId < 0 || colType < 0 || colUid < 0 || colModified < 0 || colAttributes < 0 || colReplication < 0 ||
        colDelete < 0 || colBlob < 0)
        return error = "This Contacts file's table isn't one Frond reads.", false;

    identity.clear();
    if (const auto* prefs = db.Table("PREFERENCES")) {
        std::vector<EpocRow> list;
        const int created = prefs->Column("CM_creationdate");
        if (created >= 0 && db.Read(*prefs, list, error) && !list.empty() && !list[0].values[size_t(created)].null)
            identity = Hex(uint64_t(list[0].values[size_t(created)].number));
    }
    if (identity.empty()) return error = "This Contacts file has no creation date.", false;

    std::vector<EpocRow> list;
    if (!db.Read(*table, list, error)) return false;
    nextId = 1;
    bool haveTemplate = false;
    for (auto& r : list) {
        Row row;
        row.row = std::move(r);
        const auto& v = row.row.values;
        nextId = std::max(nextId, v[size_t(colId)].number + 1);
        const auto type = uint32_t(v[size_t(colType)].number);
        // A row EPOC has marked deleted is kept as it is and counts as gone.
        row.contact = type == contactCard && !v[size_t(colType)].null &&
                      (v[size_t(colDelete)].null || v[size_t(colDelete)].number == 0);
        if (type == contactTemplate && !haveTemplate) {
            haveTemplate = true;
            const Bytes& blob = v[size_t(colBlob)].bytes;
            if (blob.size() < 8) return error = "The contact template is damaged.", false;
            const uint32_t header = Get32(blob, 0);
            if (header > blob.size() - 4) return error = "The contact template is damaged.", false;
            const uint32_t count = Get32(blob, header);
            if (count > (blob.size() - header - 4) / 8) return error = "The contact template is damaged.", false;
            for (uint32_t i = 0; i < count; ++i) {
                TemplateField f;
                f.attributes = Get32(blob, header + 4 + 8 * i);
                const uint32_t info = Get32(blob, header + 8 + 8 * i);
                const uint32_t uidCount = 1 + ((f.attributes >> 18) & 15);
                if (info > blob.size() || 8 + 4 * size_t(uidCount) > blob.size() - info)
                    return error = "The contact template is damaged.", false;
                const uint32_t mapping = Get32(blob, info + 4);
                f.index = mapping >> 22;
                std::vector<uint32_t> uids;
                for (uint32_t u = 0; u < uidCount; ++u) uids.push_back(Get32(blob, info + 8 + 4 * u));
                const auto signature = Signature(mapping & 0x3fffff, uids);
                for (const auto& known : KnownFields())
                    if (Signature(known.mapping, known.uids) == signature) f.id = known.id;
                templ.push_back(std::move(f));
            }
        }
        if (row.contact && !ReadBlob(v[size_t(colBlob)].bytes, row.fields))
            return error = "A contact's fields are damaged.", false;
        rows.push_back(std::move(row));
    }
    if (!haveTemplate) return error = "This Contacts file has no template.", false;
    groupTable = db.Table("GROUPS");
    if (groupTable && (groupTable->Column("CM_Members") < 0 || !db.Read(*groupTable, groups, error)))
        return error = "This Contacts file's groups are damaged.", false;
    // New contacts take ids from the auto-increment count, so a deleted contact's id isn't used again.
    nextId = std::max<int64_t>({nextId, int64_t(db.NextAutoIncrement(*table)), 1});
    clock = EpocNow();
    return true;
}

bool EpocContacts::Decode(const Row& row, Contact& out) const {
    out.id = int32_t(row.row.values[size_t(colId)].number);
    out.record = PimRecord{};
    out.record.kind = PimKind::contacts;
    auto& fields = out.record.fields;
    std::map<std::string, std::string> values;
    Bytes hashed;
    for (const auto& [index, f] : row.fields) {
        const TemplateField* t = nullptr;
        for (const auto& candidate : templ)
            if (candidate.index == index) t = &candidate;
        if (!t || t->id.empty()) continue;
        if (!TextKeys().count(t->id) && !IsPhone(t->id)) continue;
        Bytes text;
        if (!ValueText(f.value, text)) continue;
        const auto value = TextFromEpoc(text);
        if (!value.empty()) values[t->id] = value;
        Put32(hashed, index);
        Put32(hashed, uint32_t(f.value.size()));
        hashed.insert(hashed.end(), f.value.begin(), f.value.end());
    }
    out.hash = Sha256Hex(hashed.data(), hashed.size());
    for (const auto& [id, key] : TextKeys()) {
        auto it = values.find(id);
        if (it != values.end()) fields[key] = it->second;
    }
    unsigned slot = 1;
    for (const auto& [id, label] : PhoneFields()) {
        auto it = values.find(id);
        if (it == values.end()) continue;
        if (slot > phoneSlots) {
            fields[OverflowKey(id)] = it->second;
            continue;
        }
        fields[SlotKey(slot)] = it->second;
        fields[LabelKey(slot)] = std::to_string(label);
        fields[HintKey(slot)] = id;
        ++slot;
    }
    return true;
}

std::vector<EpocContacts::Contact> EpocContacts::Contacts() const {
    std::vector<Contact> list;
    for (const auto& row : rows) {
        if (!row.contact) continue;
        Contact c;
        Decode(row, c);
        list.push_back(std::move(c));
    }
    return list;
}

void EpocContacts::ApplyMapped(const PimRecord& from, PimRecord& to) {
    for (auto it = to.fields.begin(); it != to.fields.end();) {
        if (MappedKey(it->first)) it = to.fields.erase(it);
        else ++it;
    }
    for (const auto& [key, value] : from.fields)
        if (MappedKey(key)) to.fields[key] = value;
}

bool EpocContacts::Put(int32_t id, const PimRecord& record, int32_t& newId, std::string& hash, std::string& error) {
    Row* target = nullptr;
    if (id) {
        for (auto& row : rows)
            if (row.contact && row.row.values[size_t(colId)].number == id) target = &row;
        if (!target) return error = "That contact isn't on the Psion.", false;
    }
    std::map<std::string, const TemplateField*> byId;
    for (const auto& t : templ)
        if (!t.id.empty()) byId[t.id] = &t;

    // What the record says each mapped field holds.
    std::map<std::string, std::string> wanted;
    for (const auto& [fieldId, key] : TextKeys()) {
        auto it = record.fields.find(key);
        if (it != record.fields.end() && !it->second.empty()) wanted[fieldId] = it->second;
    }
    std::set<std::string> taken;
    std::vector<std::pair<int, std::string>> unplaced;
    for (unsigned slot = 1; slot <= phoneSlots; ++slot) {
        auto value = record.fields.find(SlotKey(slot));
        if (value == record.fields.end() || value->second.empty()) continue;
        int label = slot <= 5 ? int(slot - 1) : 3;
        if (auto l = record.fields.find(LabelKey(slot)); l != record.fields.end()) {
            try {
                label = std::stoi(l->second);
            } catch (const std::exception&) {
            }
        }
        auto hint = record.fields.find(HintKey(slot));
        const auto targets = PhoneTargets(label);
        if (hint != record.fields.end() && byId.count(hint->second) && !taken.count(hint->second) &&
            std::find(targets.begin(), targets.end(), hint->second) != targets.end()) {
            taken.insert(hint->second);
            wanted[hint->second] = value->second;
        } else {
            unplaced.push_back({label, value->second});
        }
    }
    for (const auto& [label, value] : unplaced) {
        for (const auto& candidate : PhoneTargets(label)) {
            if (!byId.count(candidate) || taken.count(candidate)) continue;
            taken.insert(candidate);
            wanted[candidate] = value;
            break;
        }
    }
    for (const auto& [fieldId, label] : PhoneFields()) {
        auto it = record.fields.find(OverflowKey(fieldId));
        if (it == record.fields.end() || it->second.empty() || taken.count(fieldId)) continue;
        taken.insert(fieldId);
        wanted[fieldId] = it->second;
    }

    std::map<uint32_t, Field> fields;
    if (target) fields = target->fields;
    for (const auto& t : templ) {
        if (t.id.empty() || (!TextKeys().count(t.id) && !IsPhone(t.id))) continue;
        fields.erase(t.index);
        auto it = wanted.find(t.id);
        if (it == wanted.end()) continue;
        Field f;
        f.attributes = t.index << 22 | 0x200 | (t.attributes & 0xff);
        const bool paragraphs = t.id == "note" || t.id == "homeStreet" || t.id == "workStreet";
        const Bytes text = TextToEpoc(it->second, paragraphs);
        if (text.empty()) continue;
        f.value = TextValue(text);
        fields[t.index] = std::move(f);
    }
    newId = 0;
    // A new contact with nothing EPOC can hold stays in the profile only.
    if (fields.empty() && !target) return true;
    const Bytes blob = Encode(fields);
    if (target && target->row.values[size_t(colBlob)].bytes == blob) {
        Contact same;
        Decode(*target, same);
        newId = same.id;
        hash = same.hash;
        return true;
    }

    if (!target) {
        rows.push_back({});
        target = &rows.back();
        target->contact = true;
        auto& v = target->row.values;
        v.resize(table->columns.size());
        for (auto& value : v) value.null = false;
        const int64_t created = ++clock;
        v[size_t(colId)].number = nextId++;
        v[size_t(colType)].number = contactCard;
        const auto uid = Hex(uint64_t(created));
        v[size_t(colUid)].bytes.assign(uid.begin(), uid.end());
        v[size_t(colAttributes)].number = 4;
        v[size_t(colReplication)].number = 0;
        v[size_t(colDelete)].number = 0;
    }
    auto& v = target->row.values;
    target->fields = std::move(fields);
    v[size_t(colModified)].number = ++clock;
    v[size_t(colBlob)].bytes = blob;
    v[size_t(colBlob)].null = false;
    Contact decoded;
    Decode(*target, decoded);
    newId = decoded.id;
    hash = decoded.hash;
    changed = true;
    return true;
}

bool EpocContacts::Remove(int32_t id) {
    for (auto it = rows.begin(); it != rows.end(); ++it) {
        if (it->contact && it->row.values[size_t(colId)].number == id) {
            rows.erase(it);
            removed.insert(id);
            changed = true;
            return true;
        }
    }
    return false;
}

bool EpocContacts::Save(Bytes& out, std::string& error) {
    std::vector<EpocRow> list;
    for (const auto& row : rows) list.push_back(row.row);
    if (!db.Write(*table, list, error)) return false;
    // Removed contacts leave their groups. Members are a contact id array: an Int32 count, then the ids; a
    // value in any other shape is left alone.
    bool groupsChanged = false;
    if (groupTable && !removed.empty()) {
        const int col = groupTable->Column("CM_Members");
        for (auto& g : groups) {
            auto& v = g.values[size_t(col)];
            if (v.null || v.bytes.size() < 4) continue;
            const uint32_t count = Get32(v.bytes, 0);
            if (size_t(count) * 4 + 4 != v.bytes.size()) continue;
            Bytes kept;
            uint32_t left = 0;
            for (uint32_t i = 0; i < count; ++i) {
                const uint32_t member = Get32(v.bytes, 4 + 4 * i);
                if (removed.count(int32_t(member))) continue;
                Put32(kept, member);
                ++left;
            }
            if (left == count) continue;
            Bytes value;
            Put32(value, left);
            value.insert(value.end(), kept.begin(), kept.end());
            v.bytes = std::move(value);
            groupsChanged = true;
        }
    }
    if (groupsChanged && !db.Write(*groupTable, groups, error)) return false;
    removed.clear();
    out = store.Save();
    return true;
}

Bytes EpocContacts::MakeEmpty(int64_t created) {
    // Template blob: per field an empty value, then its own value offset, mapping word, UIDs and label.
    Bytes blob(4, 0), header;
    const auto& known = KnownFields();
    Put32(header, uint32_t(known.size()));
    for (size_t i = 0; i < known.size(); ++i) {
        const auto& k = known[i];
        const uint32_t value = uint32_t(blob.size());
        Put32(blob, 0);
        Put32(header, k.attributes);
        Put32(header, uint32_t(blob.size()));
        Put32(blob, value);
        Put32(blob, uint32_t(i) << 22 | k.mapping);
        for (const auto u : k.uids) Put32(blob, u);
        Put32(blob, uint32_t(std::strlen(k.id)));
        PutDesc(blob, k.id);
    }
    const uint32_t at = uint32_t(blob.size());
    for (int i = 0; i < 4; ++i) blob[size_t(i)] = uint8_t(at >> (8 * i));
    blob.insert(blob.end(), header.begin(), header.end());

    Bytes schema;
    Put32(schema, 0x10000069);
    schema.insert(schema.end(), {0, 1, 0, 0, 0});
    PutCardinality(schema, 3);
    auto column = [&](const char* name, uint8_t type, uint8_t attributes) {
        PutDesc(schema, name);
        schema.push_back(type);
        schema.push_back(attributes);
        if (type == 11) schema.push_back(0xf4);
    };
    PutDesc(schema, "CONTACTS");
    PutCardinality(schema, 8);
    column("CM_Identifier", 5, 3);
    column("CM_Type", 5, 0);
    column("CM_UIDString", 11, 0);
    column("CM_Last_modified", 10, 0);
    column("CM_Attributes", 6, 0);
    column("CM_ReplicationCount", 6, 0);
    column("CM_DeleteFlag", 0, 0);
    column("CM_TextBlob", 16, 0);
    schema.push_back(0x20);
    Put32(schema, 4);
    PutCardinality(schema, 1);
    PutDesc(schema, "cnt_id_index");
    schema.insert(schema.end(), {0, 1});
    PutCardinality(schema, 1);
    PutDesc(schema, "CM_Identifier");
    schema.insert(schema.end(), {0, 0});
    Put32(schema, 5);
    PutDesc(schema, "GROUPS");
    PutCardinality(schema, 2);
    column("CM_Identifier", 5, 0);
    column("CM_Members", 16, 0);
    schema.push_back(0x20);
    Put32(schema, 7);
    PutCardinality(schema, 0);
    PutDesc(schema, "PREFERENCES");
    PutCardinality(schema, 3);
    column("CM_PrefTemplateId", 5, 0);
    column("CM_PrefFileVer", 5, 0);
    column("CM_creationdate", 10, 0);
    schema.push_back(0x20);
    Put32(schema, 9);
    PutCardinality(schema, 0);

    // The template row: id 0, out-of-line blob in stream 10.
    Bytes row;
    Put32(row, 0);
    row.push_back(0xbf);
    Put32(row, contactTemplate);
    const auto uid = Hex(uint64_t(created));
    row.push_back(uint8_t(uid.size()));
    row.insert(row.end(), uid.begin(), uid.end());
    Put64(row, uint64_t(created));
    Put32(row, 4);
    Put32(row, 0);
    row.push_back(0);
    Put32(row, 10);
    Put32(row, uint32_t(blob.size()));
    Bytes cluster;
    Put32(cluster, 0);
    cluster.insert(cluster.end(), {1, 0});
    PutCardinality(cluster, uint32_t(row.size()));
    cluster.insert(cluster.end(), row.begin(), row.end());

    Bytes token;
    Put32(token, 3);
    Put32(token, 3 << 4 | 1);
    PutCardinality(token, 1);
    Put32(token, 1);

    Bytes leaf;
    Put32(leaf, 1);
    Put32(leaf, 0);
    Put32(leaf, 3 << 4);
    Put32(leaf, 0);
    leaf.resize(512, 0);
    Bytes indexToken;
    Put32(indexToken, 11 << 4);
    Put32(indexToken, 11 << 4);
    indexToken.push_back(1);
    PutCardinality(indexToken, 1);
    indexToken.insert(indexToken.end(), {0x41, 0, 0, 0});
    Put64(indexToken, 0);
    Put64(indexToken, 0);

    Bytes groupsCluster(6, 0);
    Bytes groupsToken;
    Put32(groupsToken, 6);
    Put32(groupsToken, 6 << 4);
    PutCardinality(groupsToken, 0);
    Put32(groupsToken, 0);

    Bytes prefRow{7};
    Put32(prefRow, 0);
    Put32(prefRow, 3);
    Put64(prefRow, uint64_t(created));
    Bytes prefCluster;
    Put32(prefCluster, 0);
    prefCluster.insert(prefCluster.end(), {1, 0});
    PutCardinality(prefCluster, uint32_t(prefRow.size()));
    prefCluster.insert(prefCluster.end(), prefRow.begin(), prefRow.end());
    Bytes prefToken;
    Put32(prefToken, 8);
    Put32(prefToken, 8 << 4 | 1);
    PutCardinality(prefToken, 1);
    Put32(prefToken, 0);

    return EpocStore::Create(contactsUid2, 0, 2,
                             {Bytes(9, 0), schema, cluster, token, indexToken, groupsCluster, groupsToken, prefCluster,
                              prefToken, blob, leaf});
}

// The merge, by PimSync's conduit rules: a record changed on both sides keeps the Psion's version in the
// profile record and the profile's as a new copy that goes to the Psion; a deletion on one side deletes on
// the other unless the other side changed it.
EpocContactSync::~EpocContactSync() {
    if (open && !shared) profile.RollBackPimChange();
}

bool EpocContactSync::Commit(std::string& error) {
    if (!open) return true;
    // The action is marked done inside the transaction, so a failure rolls both back.
    if (!profile.FinishPimAction(deviceKey, PimKind::contacts, action, error)) return false;
    if (!shared && !profile.CommitPimChange(error)) return false;
    open = false;
    return true;
}

bool EpocContactSync::Run(const Bytes& in, Bytes& out, PimSyncCounts& counts, std::string& error) {
    out.clear();
    action = profile.GetPimAction(deviceKey, PimKind::contacts);
    if (action == PimAction::skip) return true;
    EpocContacts book;
    if (!book.Load(in, error)) return false;
    const std::string linkScope = scope + "/contacts/" + book.Identity();
    if (!shared && !profile.BeginPimChange(error)) return false;
    open = true;
    try {
        auto check = [&](bool ok) {
            if (!ok) throw std::runtime_error(error.empty() ? "Could not update the sync profile." : error);
        };
        std::map<uint32_t, PimLink> links;
        for (auto& link : profile.PimLinks(linkScope, error)) links.emplace(link.guestId, std::move(link));
        check(error.empty());
        std::map<uint32_t, EpocContacts::Contact> guests;
        for (auto& c : book.Contacts()) guests.emplace(uint32_t(c.id), std::move(c));
        // Ids only grow, so a file whose next id is below what this file reached, or that lacks a linked id at or
        // past its next id, is an older copy (a restored backup). Only links to unchanged contacts stay; nothing is
        // deleted and the profile's other contacts go back as new ones.
        const std::string highKey = "contacts-next-id:" + linkScope;
        const std::string high = profile.DeviceValue(deviceKey, highKey);
        bool replaced = !high.empty() && book.NextId() < std::strtoll(high.c_str(), nullptr, 10);
        for (const auto& [id, link] : links)
            if (int64_t(id) >= book.NextId()) replaced = true;
        if (replaced)
            for (auto it = links.begin(); it != links.end();) {
                const auto guest = guests.find(it->first);
                if (guest != guests.end() && guest->second.hash == it->second.guestHash) {
                    ++it;
                    continue;
                }
                check(profile.RemovePimLink(linkScope, it->first, error));
                it = links.erase(it);
            }
        std::set<int64_t> matched;

        auto saveIncoming = [&](const EpocContacts::Contact& guest, PimRecord local) {
            EpocContacts::ApplyMapped(guest.record, local);
            local.kind = PimKind::contacts;
            local.deleted = false;
            check(profile.SavePimRecord(local, error));
            check(profile.SavePimLink(linkScope, {uint32_t(guest.id), local.id, local.revision, guest.hash}, error));
            matched.insert(local.id);
            ++counts.downloaded;
        };
        auto removeGuest = [&](uint32_t id) {
            book.Remove(int32_t(id));
            check(profile.RemovePimLink(linkScope, id, error));
            ++counts.deleted;
        };
        auto push = [&](const PimRecord& local, uint32_t id, const std::string* current) {
            int32_t newId = 0;
            std::string hash;
            check(book.Put(int32_t(id), local, newId, hash, error));
            if (!newId) return;
            check(profile.SavePimLink(linkScope, {uint32_t(newId), local.id, local.revision, hash}, error));
            if (!current || *current != hash) ++counts.uploaded;
        };

        for (const auto& [id, guest] : guests) {
            auto link = links.find(id);
            if (link == links.end()) {
                if (action == PimAction::desktopOverwrites) {
                    book.Remove(int32_t(id));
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
                EpocContacts::ApplyMapped(guest.record, projected);
                PimRecord mine = local;
                if (projected.fields == mine.fields) {
                    check(profile.SavePimLink(linkScope, {id, local.id, local.revision, guest.hash}, error));
                    continue;
                }
                // Both changed: the Psion's version becomes a new profile record, the profile's goes over as a
                // new contact.
                PimRecord copy = local;
                copy.id = 0;
                copy.revision = 0;
                saveIncoming(guest, copy);
                matched.erase(local.id);
                ++counts.conflicts;
            }
        }
        for (const auto& [id, link] : links) {
            if (guests.count(id)) continue;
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
        check(profile.ReadPimRecords(PimKind::contacts, false, records, error));
        for (const auto& record : records) {
            if (record.archived || matched.count(record.id)) continue;
            if (action == PimAction::handheldOverwrites) {
                check(profile.DeletePimRecord(record.id, record.revision, error));
                ++counts.deleted;
            } else {
                push(record, 0, nullptr);
            }
        }
        if (book.Changed() && !book.Save(out, error)) throw std::runtime_error(error);
        check(profile.SetDeviceValue(deviceKey, highKey, std::to_string(book.NextId()), &error));
    } catch (const std::runtime_error& e) {
        error = std::string("Contacts: ") + e.what();
        if (!shared) profile.RollBackPimChange();
        open = false;
        return false;
    }
    return true;
}

}  // namespace frondSync
