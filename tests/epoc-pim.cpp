// EPOC Contacts.cdb and Agenda on the host: synthetic files written, read back and merged with a profile, and
// the psion-sync session against a Psion kept in memory. With EPOC_CONTACTS set to a Contacts.cdb, it is also
// read and written back unchanged in content. With EPOC_AGENDA set to a folder of Agenda files saved by the Revo
// (*.agn), each is read and written back unchanged, and note1.agn and f1.agn are checked against Frond's notes
// and formatted text.

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>

#include "EpocAgenda.h"
#include "EpocPim.h"
#include "PsionSync.h"
#include "SyncManager.h"

using namespace frondSync;

namespace {

void Check(bool ok, const char* expression, int line) {
    if (ok) return;
    std::fprintf(stderr, "epoc-pim.cpp:%d: %s\n", line, expression);
    std::exit(1);
}

#define CHECK(...) Check(bool((__VA_ARGS__)), #__VA_ARGS__, __LINE__)

PimRecord Person(const std::string& first, const std::string& last) {
    PimRecord r;
    r.kind = PimKind::contacts;
    r.fields["firstName"] = first;
    r.fields["lastName"] = last;
    return r;
}

uint32_t Le32(const Bytes& b, size_t at) {
    return uint32_t(b[at]) | uint32_t(b[at + 1]) << 8 | uint32_t(b[at + 2]) << 16 | uint32_t(b[at + 3]) << 24;
}
void Add32(Bytes& b, uint32_t v) {
    for (int i = 0; i < 4; ++i) b.push_back(uint8_t(v >> (8 * i)));
}

// A contact blob's fields by template index: attributes and the value as stored.
using Blob = std::map<uint32_t, std::pair<uint32_t, Bytes>>;
Blob ParseBlob(const Bytes& blob) {
    Blob out;
    const uint32_t header = Le32(blob, 0), count = Le32(blob, header);
    std::set<uint32_t> starts{header};
    for (uint32_t i = 0; i < count; ++i) starts.insert(Le32(blob, header + 8 + 8 * i));
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t attributes = Le32(blob, header + 4 + 8 * i), offset = Le32(blob, header + 8 + 8 * i);
        out[attributes >> 22] = {attributes, Bytes(blob.begin() + offset, blob.begin() + *starts.upper_bound(offset))};
    }
    return out;
}
Bytes BuildBlob(const Blob& fields) {
    Bytes blob(4, 0), header;
    Add32(header, uint32_t(fields.size()));
    for (const auto& [index, f] : fields) {
        Add32(header, f.first);
        Add32(header, uint32_t(blob.size()));
        blob.insert(blob.end(), f.second.begin(), f.second.end());
    }
    const uint32_t at = uint32_t(blob.size());
    for (int i = 0; i < 4; ++i) blob[size_t(i)] = uint8_t(at >> (8 * i));
    blob.insert(blob.end(), header.begin(), header.end());
    return blob;
}
Bytes Text(const std::string& text) {
    Bytes b;
    Add32(b, uint32_t(text.size()));
    b.push_back(uint8_t(text.size() * 2 + 1));
    b.insert(b.end(), text.begin(), text.end());
    return b;
}

// Changes a saved file's tables in place.
Bytes EditTables(const Bytes& file, const std::function<void(EpocStore&, EpocDatabase&)>& edit) {
    EpocStore store;
    EpocDatabase db;
    std::string error;
    CHECK(store.Load(file, error) && db.Load(store, error));
    edit(store, db);
    return store.Save();
}

std::map<std::string, std::string> Fields(const EpocContacts& book, int32_t id) {
    for (const auto& c : book.Contacts())
        if (c.id == id) return c.record.fields;
    return {};
}

void StoreRoundTrip() {
    // Streams across anchors, a stream of exactly 0x3fff and 0x4000 bytes and small ones after them.
    std::vector<Bytes> streams;
    for (size_t size : {9u, 300u, 0x3fffu, 0x4000u, 1u, 2u, 3u, 40000u, 5u})
        streams.emplace_back(size, uint8_t(size));
    const Bytes file = EpocStore::Create(0x10000ebe, 0, 2, streams);
    EpocStore store;
    std::string error;
    CHECK(store.Load(file, error));
    for (size_t i = 0; i < streams.size(); ++i) CHECK(store.Stream(uint32_t(i + 1)) == streams[i]);
    // Changed and new streams, saved twice over.
    for (int round = 0; round < 40; ++round) {
        store.Set(2, Bytes(size_t(100 + round * 977), uint8_t(round)));
        store.Add(Bytes(size_t(1 + round), uint8_t(0x80 + round)));
        const Bytes saved = store.Save();
        EpocStore again;
        CHECK(again.Load(saved, error));
        CHECK(again.Stream(2) == Bytes(size_t(100 + round * 977), uint8_t(round)));
        CHECK(again.Stream(4) == streams[3] && again.Stream(8) == streams[7]);
        CHECK(again.Stream(uint32_t(streams.size() + 1 + round)) == Bytes(size_t(1 + round), uint8_t(0x80 + round)));
        store = again;
    }
    Bytes damaged = file;
    damaged[28] ^= 1;
    CHECK(!store.Load(damaged, error));
}

void ContactsRoundTrip() {
    EpocContacts book;
    std::string error;
    CHECK(book.Load(EpocContacts::MakeEmpty(0xe324fb56242e53), error));
    CHECK(book.Contacts().empty());
    CHECK(book.Identity() == "e324fb56242e53");

    PimRecord ada = Person("Ada", "Lovelace");
    ada.fields["company"] = "Analytical Engines";
    ada.fields["title"] = "Countess";
    ada.fields["street"] = "1 Work St\nFloor 2";
    ada.fields["city2"] = "London";
    ada.fields["note"] = "Met at the RS.\nTwice. Caf\xc3\xa9 \xe2\x82\xac 5 " + std::string(200, 'x');
    ada.fields["phone1"] = "020 7946 0000";
    ada.fields["phoneLabel1"] = "0";
    ada.fields["phone2"] = "07700 900123";
    ada.fields["phoneLabel2"] = "7";
    ada.fields["phone3"] = "ada@example.org";
    ada.fields["phoneLabel3"] = "4";
    ada.fields["phone4"] = "020 7946 0001";
    ada.fields["phoneLabel4"] = "2";
    int32_t adaId = 0;
    std::string hash;
    CHECK(book.Put(0, ada, adaId, hash, error) && adaId == 1);
    std::vector<int32_t> ids{adaId};
    for (int i = 0; i < 130; ++i) {
        int32_t id = 0;
        CHECK(book.Put(0, Person("N" + std::to_string(i), "Person"), id, hash, error));
        ids.push_back(id);
    }
    Bytes file;
    CHECK(book.Save(file, error));
    CHECK(file.size() > 0x4002);

    EpocContacts again;
    CHECK(again.Load(file, error));
    CHECK(again.Contacts().size() == 131);
    auto got = Fields(again, adaId);
    CHECK(got["company"] == "Analytical Engines" && got["title"] == "Countess" && got["city2"] == "London");
    CHECK(got["street"] == "1 Work St\nFloor 2");
    CHECK(got["note"] == ada.fields["note"]);
    CHECK(got["phone1"] == "020 7946 0000" && got["phoneLabel1"] == "0" && got["epocPhoneField1"] == "workTel");
    CHECK(got["phone2"] == "07700 900123" && got["phoneLabel2"] == "7" && got["epocPhoneField2"] == "mobile");
    CHECK(got["phone3"] == "ada@example.org" && got["phoneLabel3"] == "4" && got["epocPhoneField3"] == "homeEmail");
    CHECK(got["phone4"] == "020 7946 0001" && got["phoneLabel4"] == "2" && got["epocPhoneField4"] == "workFax");
    CHECK(Fields(again, ids[100])["firstName"] == "N99");

    // Edit, remove and add, then the same again from the saved file.
    PimRecord changed = ada;
    changed.fields = got;
    changed.fields["lastName"] = "King";
    changed.fields.erase("company");
    int32_t sameId = 0;
    CHECK(again.Put(adaId, changed, sameId, hash, error) && sameId == adaId);
    for (int i = 10; i < 60; ++i) CHECK(again.Remove(ids[size_t(i)]));
    int32_t newId = 0;
    CHECK(again.Put(0, Person("Grace", "Hopper"), newId, hash, error) && newId == 132);
    CHECK(again.Save(file, error));
    EpocContacts third;
    CHECK(third.Load(file, error));
    CHECK(third.Contacts().size() == 82);
    got = Fields(third, adaId);
    CHECK(got["lastName"] == "King" && !got.count("company") && got["title"] == "Countess");
    CHECK(Fields(third, newId)["lastName"] == "Hopper");
    CHECK(Fields(third, ids[20]).empty() && Fields(third, ids[70])["firstName"] == "N69");
    std::string sameHash;
    for (const auto& c : third.Contacts())
        if (c.id == newId) sameHash = c.hash;
    CHECK(sameHash == hash);

    // A phone a field can't take any more goes to the next free one.
    PimRecord phones = Person("Many", "Phones");
    for (unsigned slot = 1; slot <= 3; ++slot) {
        phones.fields["phone" + std::to_string(slot)] = "555 000" + std::to_string(slot);
        phones.fields["phoneLabel" + std::to_string(slot)] = "6";
    }
    CHECK(third.Put(0, phones, newId, hash, error));
    got = Fields(third, newId);
    CHECK(got["phone1"] == "5550001" || got["phone1"] == "555 0001");
    CHECK(got.count("phone2") && !got.count("phone3"));
}

// Birthday, the display name and a field Frond doesn't know stay as they were through an edit.
void UnmappedFieldsKept() {
    EpocContacts book;
    std::string error;
    CHECK(book.Load(EpocContacts::MakeEmpty(0xe324fb56242e53), error));
    int32_t id = 0;
    std::string hash;
    CHECK(book.Put(0, Person("Ada", "Lovelace"), id, hash, error));
    Bytes file;
    CHECK(book.Save(file, error));
    // Template places in MakeEmpty: birthday 32, displayName 34; 40 isn't in the template.
    const Bytes birthday{8, 0, 0, 0, 0x00, 0x40, 0x1d, 0x5a, 0x8e, 0xbb, 0xd1, 0x00};
    const Bytes display = Text("Ada L."), unknown = Text("kept as it is");
    Blob extra;
    file = EditTables(file, [&](EpocStore&, EpocDatabase& db) {
        const auto* t = db.Table("CONTACTS");
        std::vector<EpocRow> rows;
        CHECK(db.Read(*t, rows, error));
        const int blobColumn = t->Column("CM_TextBlob"), idColumn = t->Column("CM_Identifier");
        for (auto& r : rows) {
            if (r.values[size_t(idColumn)].number != id) continue;
            auto fields = ParseBlob(r.values[size_t(blobColumn)].bytes);
            fields[32] = {32u << 22 | 0x200 | 0x3c, birthday};
            fields[34] = {34u << 22 | 0x200 | 0x05, display};
            fields[40] = {40u << 22 | 0x200, unknown};
            extra = fields;
            r.values[size_t(blobColumn)].bytes = BuildBlob(fields);
        }
        CHECK(db.Write(*t, rows, error));
    });
    CHECK(book.Load(file, error));
    PimRecord edit = book.Contacts().at(0).record;
    CHECK(!edit.fields.count("birthday") && !edit.fields.count("displayName"));
    edit.fields["title"] = "Countess";
    int32_t same = 0;
    CHECK(book.Put(id, edit, same, hash, error) && same == id);
    CHECK(book.Save(file, error));
    EditTables(file, [&](EpocStore&, EpocDatabase& db) {
        const auto* t = db.Table("CONTACTS");
        std::vector<EpocRow> rows;
        CHECK(db.Read(*t, rows, error));
        for (auto& r : rows) {
            if (r.values[size_t(t->Column("CM_Identifier"))].number != id) continue;
            const auto fields = ParseBlob(r.values[size_t(t->Column("CM_TextBlob"))].bytes);
            for (const uint32_t index : {32u, 34u, 40u}) CHECK(fields.count(index) && fields.at(index) == extra.at(index));
        }
    });
    CHECK(Fields(book, id)["title"] == "Countess");
}

// A row EPOC marked deleted isn't a contact; a removed contact leaves its groups; new ids carry on from the
// auto-increment count, not from the highest id left.
void DeletedRowsAndGroups() {
    EpocContacts book;
    std::string error;
    CHECK(book.Load(EpocContacts::MakeEmpty(0xe324fb56242e53), error));
    std::vector<int32_t> ids;
    std::string hash;
    for (const char* last : {"Babbage", "Lovelace", "Hopper"}) {
        int32_t id = 0;
        CHECK(book.Put(0, Person("X", last), id, hash, error));
        ids.push_back(id);
    }
    Bytes file;
    CHECK(book.Save(file, error));
    file = EditTables(file, [&](EpocStore&, EpocDatabase& db) {
        const auto* t = db.Table("CONTACTS");
        std::vector<EpocRow> rows;
        CHECK(db.Read(*t, rows, error));
        for (auto& r : rows)
            if (r.values[size_t(t->Column("CM_Identifier"))].number == ids[0]) r.values[size_t(t->Column("CM_DeleteFlag"))].number = 1;
        CHECK(db.Write(*t, rows, error));
        const auto* g = db.Table("GROUPS");
        EpocRow group;
        group.values.resize(2);
        group.values[0].null = false;
        group.values[0].number = 50;
        group.values[1].null = false;
        Add32(group.values[1].bytes, 3);
        for (auto id : ids) Add32(group.values[1].bytes, uint32_t(id));
        CHECK(db.Write(*g, {group}, error));
    });
    CHECK(book.Load(file, error));
    CHECK(book.Contacts().size() == 2 && Fields(book, ids[0]).empty());
    CHECK(!book.Remove(ids[0]));
    CHECK(book.Remove(ids[2]));
    CHECK(book.Save(file, error));
    CHECK(book.Load(file, error));
    int32_t added = 0;
    CHECK(book.Put(0, Person("Y", "Turing"), added, hash, error) && added == ids[2] + 1);
    EditTables(file, [&](EpocStore&, EpocDatabase& db) {
        std::vector<EpocRow> rows;
        CHECK(db.Read(*db.Table("GROUPS"), rows, error) && rows.size() == 1);
        Bytes members;
        Add32(members, 2);
        Add32(members, uint32_t(ids[0]));
        Add32(members, uint32_t(ids[1]));
        CHECK(rows[0].values[1].bytes == members);
        // The row marked deleted is still there for EPOC.
        CHECK(db.Read(*db.Table("CONTACTS"), rows, error) && rows.size() == 3);
    });
}

// An index page cut short is read only as far as it goes.
void DamagedIndexPage() {
    EpocContacts book;
    std::string error;
    CHECK(book.Load(EpocContacts::MakeEmpty(0xe324fb56242e53), error));
    std::string hash;
    for (int i = 0; i < 130; ++i) {
        int32_t id = 0;
        CHECK(book.Put(0, Person("N" + std::to_string(i), "Person"), id, hash, error));
    }
    Bytes file;
    CHECK(book.Save(file, error));
    file = EditTables(file, [&](EpocStore& store, EpocDatabase& db) {
        const auto* t = db.Table("CONTACTS");
        CHECK(!t->indexes.empty());
        const Bytes& token = store.Stream(t->indexes[0].token);
        CHECK(token.size() > 8 && token[8] >= 2);
        const uint32_t root = Le32(token, 4) >> 4;
        Bytes cut(store.Stream(root).begin(), store.Stream(root).begin() + 12);
        store.Set(root, cut);
        std::vector<EpocRow> rows;
        CHECK(db.Read(*t, rows, error));
        CHECK(db.Write(*t, rows, error));
    });
    CHECK(book.Load(file, error) && book.Contacts().size() == 130);
}

struct Scratch {
    std::filesystem::path folder;
    SyncProfile profile;
    explicit Scratch(const std::filesystem::path& path) : folder(path) {
        std::filesystem::remove_all(folder);
        std::filesystem::create_directories(folder);
        std::string error;
        CHECK(profile.Open(folder.u8string(), error));
    }
};

Bytes Sync(SyncProfile& profile, const Bytes& file, PimSyncCounts& counts) {
    EpocContactSync sync(profile, "machine:revo", "machine:revo/test");
    Bytes out;
    std::string error;
    CHECK(sync.Run(file, out, counts, error));
    CHECK(sync.Commit(error));
    return out.empty() ? file : out;
}

std::optional<PimRecord> Named(SyncProfile& profile, const std::string& last) {
    for (auto& r : profile.PimRecords(PimKind::contacts))
        if (r.fields["lastName"] == last) return r;
    return std::nullopt;
}

void Merge(const std::filesystem::path& work) {
    Scratch s(work / "merge");
    std::string error;
    EpocContacts book;
    CHECK(book.Load(EpocContacts::MakeEmpty(0xe324fb56242e53), error));
    int32_t id = 0, babbageId = 0;
    std::string hash;
    CHECK(book.Put(0, Person("Charles", "Babbage"), babbageId, hash, error));
    CHECK(book.Put(0, Person("Ada", "Lovelace"), id, hash, error));
    Bytes psion;
    CHECK(book.Save(psion, error));

    // First sync: both into the profile, nothing written back.
    PimSyncCounts counts;
    Bytes after = Sync(s.profile, psion, counts);
    CHECK(counts.downloaded == 2 && counts.uploaded == 0 && after == psion);
    CHECK(s.profile.PimRecords(PimKind::contacts).size() == 2);

    // A profile edit and a new profile contact go to the Psion.
    auto ada = *Named(s.profile, "Lovelace");
    ada.fields["company"] = "Analytical Engines";
    ada.category = "Friends";
    CHECK(s.profile.SavePimRecord(ada, error));
    PimRecord grace = Person("Grace", "Hopper");
    CHECK(s.profile.SavePimRecord(grace, error));
    counts = {};
    psion = Sync(s.profile, psion, counts);
    CHECK(counts.uploaded == 2 && counts.downloaded == 0);
    CHECK(book.Load(psion, error) && book.Contacts().size() == 3);
    bool sawCompany = false;
    for (const auto& c : book.Contacts()) sawCompany |= c.record.fields.count("company") > 0;
    CHECK(sawCompany);

    // Nothing changed: no new file.
    counts = {};
    CHECK(Sync(s.profile, psion, counts) == psion && counts.uploaded == 0 && counts.downloaded == 0);

    // A Psion edit comes back and keeps the profile's category; a Psion deletion deletes.
    for (const auto& c : book.Contacts()) {
        if (c.record.fields.at("lastName") == "Lovelace") {
            PimRecord edit = c.record;
            edit.fields["title"] = "Countess";
            CHECK(book.Put(c.id, edit, id, hash, error));
        }
    }
    CHECK(book.Remove(babbageId));
    CHECK(book.Save(psion, error));
    counts = {};
    psion = Sync(s.profile, psion, counts);
    CHECK(counts.downloaded == 1 && counts.deleted == 1);
    ada = *Named(s.profile, "Lovelace");
    CHECK(ada.fields["title"] == "Countess" && ada.category == "Friends" && ada.fields["company"] == "Analytical Engines");
    CHECK(!Named(s.profile, "Babbage"));

    // Both sides change Ada: the Psion's version is kept in the profile and the profile's goes over as a copy.
    ada.fields["title"] = "Lady";
    CHECK(s.profile.SavePimRecord(ada, error));
    CHECK(book.Load(psion, error));
    for (const auto& c : book.Contacts()) {
        if (c.record.fields.at("lastName") == "Lovelace") {
            PimRecord edit = c.record;
            edit.fields["title"] = "Mathematician";
            CHECK(book.Put(c.id, edit, id, hash, error));
        }
    }
    CHECK(book.Save(psion, error));
    counts = {};
    psion = Sync(s.profile, psion, counts);
    CHECK(counts.conflicts == 1);
    CHECK(book.Load(psion, error));
    std::set<std::string> titles;
    for (const auto& c : book.Contacts())
        if (c.record.fields.at("lastName") == "Lovelace") titles.insert(c.record.fields.at("title"));
    CHECK(titles == std::set<std::string>({"Lady", "Mathematician"}));
    int adas = 0;
    for (auto& r : s.profile.PimRecords(PimKind::contacts)) adas += r.fields["lastName"] == "Lovelace";
    CHECK(adas == 2);

    // A profile deletion removes it from the Psion.
    auto hopper = *Named(s.profile, "Hopper");
    CHECK(s.profile.DeletePimRecord(hopper.id, hopper.revision, error));
    counts = {};
    psion = Sync(s.profile, psion, counts);
    CHECK(counts.deleted == 1);
    CHECK(book.Load(psion, error) && book.Contacts().size() == 2);

    // A failed write leaves the profile as it was: no Commit.
    auto lady = *Named(s.profile, "Lovelace");
    lady.fields["suffix"] = "PhD";
    CHECK(s.profile.SavePimRecord(lady, error));
    {
        EpocContactSync sync(s.profile, "machine:revo", "machine:revo/test");
        Bytes out;
        CHECK(sync.Run(psion, out, counts, error) && !out.empty());
    }
    counts = {};
    CHECK(!Sync(s.profile, psion, counts).empty() && counts.uploaded == 1);
}

// An older copy of Contacts.cdb (a restored backup, or the Revo losing what a sync wrote) deletes nothing.
void ContactsRestoredOlder(const std::filesystem::path& work) {
    Scratch s(work / "contacts-restored");
    std::string error, hash;
    EpocContacts book;
    CHECK(book.Load(EpocContacts::MakeEmpty(0xe324fb56242e53), error));
    int32_t id = 0;
    CHECK(book.Put(0, Person("Charles", "Babbage"), id, hash, error));
    CHECK(book.Put(0, Person("Ada", "Lovelace"), id, hash, error));
    Bytes backup;
    CHECK(book.Save(backup, error));
    PimSyncCounts counts;
    CHECK(Sync(s.profile, backup, counts) == backup && counts.downloaded == 2);

    // A contact made on the Psion and one made in the profile meet in a sync, then the backup comes back.
    CHECK(book.Load(backup, error));
    CHECK(book.Put(0, Person("Alan", "Turing"), id, hash, error));
    Bytes psion;
    CHECK(book.Save(psion, error));
    PimRecord grace = Person("Grace", "Hopper");
    CHECK(s.profile.SavePimRecord(grace, error));
    counts = {};
    psion = Sync(s.profile, psion, counts);
    CHECK(counts.downloaded == 1 && counts.uploaded == 1);
    counts = {};
    psion = Sync(s.profile, backup, counts);
    CHECK(counts.deleted == 0 && counts.conflicts == 0 && counts.downloaded == 0 && counts.uploaded == 2);
    CHECK(s.profile.PimRecords(PimKind::contacts).size() == 4);
    CHECK(Named(s.profile, "Turing") && Named(s.profile, "Hopper"));
    CHECK(book.Load(psion, error) && book.Contacts().size() == 4);

    // The same file again is in step, and a real deletion of its newest contact still deletes.
    counts = {};
    CHECK(Sync(s.profile, psion, counts) == psion && counts.uploaded == 0 && counts.downloaded == 0 && counts.deleted == 0);
    int32_t newest = 0;
    for (const auto& c : book.Contacts()) newest = std::max(newest, c.id);
    CHECK(book.Remove(newest));
    CHECK(book.Save(psion, error));
    counts = {};
    psion = Sync(s.profile, psion, counts);
    CHECK(counts.deleted == 1 && counts.uploaded == 0 && s.profile.PimRecords(PimKind::contacts).size() == 3);

    // The Revo loses a sync's write: the contact the profile sent isn't deleted.
    PimRecord edsger = Person("Edsger", "Dijkstra");
    CHECK(s.profile.SavePimRecord(edsger, error));
    const Bytes before = psion;
    counts = {};
    psion = Sync(s.profile, psion, counts);
    CHECK(counts.uploaded == 1);
    counts = {};
    psion = Sync(s.profile, before, counts);
    CHECK(counts.deleted == 0 && counts.uploaded == 1 && Named(s.profile, "Dijkstra"));
    CHECK(book.Load(psion, error) && book.Contacts().size() == 4);
}

// A Psion's C: in memory for the psion-sync session, answering at once. With hangExec, starting a program
// again never answers, as when the job is cancelled there.
struct MemoryPsion final : frondPlp::Remote {
    std::map<std::string, Bytes> files;
    bool hangExec{false}, contactsOpen{true};
    std::vector<std::function<void()>> held;
    void Dir(const std::string&, std::function<void(int32_t, std::vector<frondPlp::DirEntry>)> done) override { done(0, {}); }
    void Read(const std::string& path, std::function<void(int32_t, Bytes)> done) override {
        auto it = files.find(path);
        if (it == files.end()) return done(frondPlp::errNotFound, {});
        done(0, it->second);
    }
    void Write(const std::string& path, const Bytes& data, Done done) override {
        files[path] = data;
        done(0);
    }
    void MakeDir(const std::string&, Done done) override { done(0); }
    void Delete(const std::string& path, Done done) override { done(files.erase(path) ? 0 : frondPlp::errNotFound); }
    void RemoveDir(const std::string&, Done done) override { done(0); }
    void Rename(const std::string& from, const std::string& to, Done done) override {
        auto it = files.find(from);
        if (it == files.end()) return done(frondPlp::errNotFound);
        files[to] = it->second;
        files.erase(from);
        done(0);
    }
    void SetAttributes(const std::string&, uint32_t, uint32_t, Done done) override { done(0); }
    void SetModified(const std::string&, uint64_t, Done done) override { done(0); }
    void DriveInfo(char, std::function<void(int32_t, frondPlp::Rfsv32::DriveInfo)> done) override { done(0, {}); }
    void Exec(const std::string&, const std::string&, Done done) override {
        contactsOpen = true;
        if (hangExec) held.push_back([done] { done(0); });
        else done(0);
    }
    void Programs(char, std::function<void(int32_t, std::vector<frondPlp::Rpcs::Process>)> done) override {
        std::vector<frondPlp::Rpcs::Process> list;
        if (contactsOpen) list.push_back({"Contacts.$1", ""});
        done(0, list);
    }
    void CommandLine(const std::string&, std::function<void(int32_t, std::string)> done) override {
        done(0, "Z:\\System\\Apps\\Contacts\\Contacts.app");
    }
    void Stop(const std::string&, Done done) override {
        contactsOpen = false;
        done(0);
    }
};

const std::string psionContacts = "C:\\System\\Data\\Contacts.cdb";

std::set<std::string> PsionNames(const MemoryPsion& psion) {
    EpocContacts book;
    std::string error;
    CHECK(book.Load(psion.files.at(psionContacts), error));
    std::set<std::string> names;
    for (const auto& c : book.Contacts()) names.insert(c.record.fields.at("lastName"));
    return names;
}

// One whole psion-sync as runPsionJob runs it: the job, then Settle.
frondPlp::JobResult PsionSync(MemoryPsion& psion) {
    frondPlp::PsionPimSync sync;
    frondPlp::JobResult result{-1, "not finished"};
    bool finished = false;
    sync.Start(psion, [&](frondPlp::JobResult r) { result = std::move(r); finished = true; });
    CHECK(finished);
    std::string message = result.message;
    CHECK(sync.Settle(result.ok(), message));
    return result;
}

std::set<std::string> ProfileNames(const std::filesystem::path& root) {
    SyncLibrary library;
    std::string error;
    CHECK(library.Open(root.u8string(), error));
    const auto info = library.FindProfile("Default");
    CHECK(bool(info));
    SyncProfile profile;
    CHECK(profile.Open(library.ProfilePath(*info), error));
    std::set<std::string> names;
    for (auto& r : profile.PimRecords(PimKind::contacts)) names.insert(r.fields["lastName"]);
    return names;
}

void Session(const std::filesystem::path& work) {
    const auto root = work / "session";
    std::filesystem::remove_all(root);
    SyncOptions options;
    options.root = root.u8string();
    options.machineKey = "revo-test";
    SyncManager::Get().Configure(options);
    auto syncing = [] { return SyncManager::Get().Status().state == SyncStatus::State::syncing; };

    MemoryPsion psion;
    EpocContacts book;
    std::string error, hash;
    CHECK(book.Load(EpocContacts::MakeEmpty(0xe324fb56242e53), error));
    int32_t id = 0;
    for (const char* last : {"Babbage", "Lovelace"}) CHECK(book.Put(0, Person("X", last), id, hash, error));
    CHECK(book.Save(psion.files[psionContacts], error));
    auto r = PsionSync(psion);
    CHECK(r.ok() && !syncing());
    CHECK(ProfileNames(root) == std::set<std::string>({"Babbage", "Lovelace"}));

    // The profile drops Babbage and adds Hopper; the job is cancelled after the swap, while Contacts starts
    // again, and the checkpoint puts the old file back.
    {
        SyncLibrary library;
        CHECK(library.Open(root.u8string(), error));
        SyncProfile profile;
        CHECK(profile.Open(library.ProfilePath(*library.FindProfile("Default")), error));
        for (auto& rec : profile.PimRecords(PimKind::contacts))
            if (rec.fields["lastName"] == "Babbage") CHECK(profile.DeletePimRecord(rec.id, rec.revision, error));
        PimRecord hopper = Person("Grace", "Hopper");
        CHECK(profile.SavePimRecord(hopper, error));
    }
    const auto checkpoint = psion.files;
    {
        frondPlp::PsionPimSync sync;
        bool finished = false;
        psion.hangExec = true;
        sync.Start(psion, [&](frondPlp::JobResult) { finished = true; });
        CHECK(!finished && syncing());
        CHECK(PsionNames(psion) == std::set<std::string>({"Lovelace", "Hopper"}));
        // A second sync while this one runs is refused.
        frondPlp::PsionPimSync other;
        frondPlp::JobResult refused;
        other.Start(psion, [&](frondPlp::JobResult got) { refused = got; });
        CHECK(!refused.ok());
        psion.held.clear();
        psion.hangExec = false;
        psion.files = checkpoint;
        std::string message = "Cancelled.";
        CHECK(sync.Settle(false, message));
        CHECK(!syncing() && SyncManager::Get().Status().state == SyncStatus::State::failed);
    }
    CHECK(ProfileNames(root) == std::set<std::string>({"Lovelace", "Hopper"}));
    CHECK(PsionNames(psion) == std::set<std::string>({"Babbage", "Lovelace"}));
    {
        // The failure is in the profile's log, after the rollback.
        SyncLibrary library;
        CHECK(library.Open(root.u8string(), error));
        SyncProfile profile;
        CHECK(profile.Open(library.ProfilePath(*library.FindProfile("Default")), error));
        const auto log = profile.LogEntries(MachineDeviceKey("revo-test"), 5);
        CHECK(!log.empty() && log.back().text == "Psion sync: Cancelled.");
    }
    // The next sync does it again: Babbage goes, Hopper comes, nothing is brought back.
    r = PsionSync(psion);
    CHECK(r.ok() && r.message.find("1 to the Psion, 0 from it, 1 deleted") != std::string::npos);
    CHECK(PsionNames(psion) == std::set<std::string>({"Lovelace", "Hopper"}));
    CHECK(ProfileNames(root) == std::set<std::string>({"Lovelace", "Hopper"}));

    // A job dropped without Settle (the runner gone) still ends the status, and the next sync runs.
    {
        frondPlp::PsionPimSync sync;
        psion.hangExec = true;
        sync.Start(psion, [](frondPlp::JobResult) {});
        CHECK(syncing());
        psion.held.clear();
        psion.hangExec = false;
    }
    CHECK(!syncing());
    r = PsionSync(psion);
    CHECK(r.ok() && r.message.find("0 to the Psion, 0 from it, 0 deleted") != std::string::npos);
    SyncManager::Get().Configure({});
}

// ---- Agenda

const std::string psionAgenda = "C:\\Documents\\Agenda";

PimRecord Appointment(const std::string& summary, const std::string& date, const std::string& start,
                      const std::string& end) {
    PimRecord r;
    r.kind = PimKind::calendar;
    r.fields["summary"] = summary;
    r.fields["date"] = date;
    r.fields["startTime"] = start;
    r.fields["endTime"] = end;
    return r;
}
PimRecord Task(const std::string& summary, const std::string& due, int priority) {
    PimRecord r;
    r.kind = PimKind::tasks;
    r.fields["summary"] = summary;
    r.fields["dueDate"] = due;
    r.fields["priority"] = std::to_string(priority);
    r.fields["complete"] = "0";
    return r;
}

// The first entry set's stream, or the stream with this id.
Bytes AgendaStream(const Bytes& file, uint32_t id = 0) {
    EpocStore store;
    std::string error;
    CHECK(store.Load(file, error));
    if (!id) id = Le32(store.Stream(3), 1);
    return store.Stream(id);
}
bool Contains(const Bytes& b, const Bytes& part) {
    return std::search(b.begin(), b.end(), part.begin(), part.end()) != b.end();
}
std::map<uint32_t, EpocAgenda::Item> AgendaItems(const Bytes& file) {
    EpocAgenda book;
    std::string error;
    CHECK(book.Load(file, error));
    std::map<uint32_t, EpocAgenda::Item> items;
    for (auto& i : book.Items()) items.emplace(i.uid, std::move(i));
    return items;
}
PimRecord Mapped(const PimRecord& from) {
    PimRecord to;
    EpocAgenda::ApplyMapped(from, to);
    return to;
}

void AgendaRoundTrip() {
    EpocAgenda book;
    std::string error, hash;
    CHECK(book.Load(EpocAgenda::MakeEmpty(), error));
    CHECK(book.Items().empty());
    std::vector<PimRecord> records;
    records.push_back(Appointment("Lunch", "2026-01-01", "09:00", "10:00"));
    auto alarm = Appointment("Dentist", "2026-03-04", "14:30", "15:00");
    alarm.fields["alarmAdvance"] = "15";
    alarm.fields["alarmUnit"] = "0";
    records.push_back(alarm);
    records.push_back(Appointment("Holiday", "2026-07-01", "", ""));
    auto weekly = Appointment("Gym", "2026-01-01", "18:00", "19:00");
    weekly.fields["repeatType"] = "2";
    weekly.fields["repeatOn"] = "20";  // Tuesday and Thursday
    weekly.fields["repeatInterval"] = "1";
    weekly.fields["repeatUntil"] = "2026-06-30";
    weekly.fields["repeatWeekStart"] = "1";
    weekly.fields["exceptions"] = "2026-01-08,2026-01-13";
    records.push_back(weekly);
    auto monthly = Appointment("Rent", "2026-01-31", "", "");
    monthly.fields["repeatType"] = "4";
    monthly.fields["repeatOn"] = "0";
    monthly.fields["repeatInterval"] = "1";
    monthly.fields["repeatUntil"] = "";
    monthly.fields["repeatWeekStart"] = "0";
    records.push_back(monthly);
    auto lastFriday = Appointment("Review", "2026-01-30", "16:00", "17:00");
    lastFriday.fields["repeatType"] = "3";
    lastFriday.fields["repeatOn"] = "33";
    lastFriday.fields["repeatInterval"] = "1";
    lastFriday.fields["repeatUntil"] = "";
    lastFriday.fields["repeatWeekStart"] = "0";
    records.push_back(lastFriday);
    auto noted = Appointment("Meeting", "2026-02-02", "11:00", "12:00");
    noted.fields["note"] = "Bring the papers\nand the minutes";
    noted.secret = true;
    records.push_back(noted);
    records.push_back(Task("Buy milk", "", 1));
    auto rent = Task("Pay rent", "2026-02-01", 3);
    rent.category = "Notes";
    rent.fields["note"] = "By cheque";
    records.push_back(rent);
    std::vector<uint32_t> uids;
    for (const auto& r : records) {
        uint32_t uid = 0;
        CHECK(book.Put(0, r, uid, hash, error) && uid);
        uids.push_back(uid);
    }
    CHECK(uids.front() == 4 && book.LastUid() == 3 + records.size());
    Bytes file;
    CHECK(book.Save(file, error));
    auto items = AgendaItems(file);
    CHECK(items.size() == records.size());
    for (size_t i = 0; i < records.size(); ++i) {
        auto want = Mapped(records[i]);
        if (records[i].kind == PimKind::tasks && want.category.empty()) want.category = "To-do list";
        const auto& got = items.at(uids[i]).record;
        if (got.fields != want.fields || got.category != want.category || got.secret != want.secret) {
            for (const auto& [k, v] : got.fields) std::fprintf(stderr, "got %s=%s\n", k.c_str(), v.c_str());
            for (const auto& [k, v] : want.fields) std::fprintf(stderr, "want %s=%s\n", k.c_str(), v.c_str());
            CHECK(false);
        }
    }
    // Putting the same records back changes nothing.
    EpocAgenda again;
    CHECK(again.Load(file, error));
    for (size_t i = 0; i < records.size(); ++i) {
        uint32_t uid;
        CHECK(again.Put(uids[i], items.at(uids[i]).record, uid, hash, error) && uid == uids[i]);
        CHECK(hash == items.at(uids[i]).hash);
    }
    CHECK(!again.Changed());

    // A time change keeps the uid and the note's stream as it was.
    auto moved = items.at(uids[6]).record;
    moved.fields["startTime"] = "13:00";
    moved.fields["endTime"] = "14:00";
    uint32_t uid;
    CHECK(again.Put(uids[6], moved, uid, hash, error) && uid == uids[6]);
    // Adding a repeat moves the entry to a repeating set with the same uid.
    auto lunch = items.at(uids[0]).record;
    lunch.fields["repeatType"] = "1";
    lunch.fields["repeatInterval"] = "2";
    lunch.fields["repeatUntil"] = "2026-01-09";
    CHECK(again.Put(uids[0], lunch, uid, hash, error) && uid == uids[0]);
    // Completing a to-do crosses it out.
    auto milk = items.at(uids[7]).record;
    milk.fields["complete"] = "1";
    CHECK(again.Put(uids[7], milk, uid, hash, error));
    CHECK(again.Remove(uids[2]));
    Bytes second;
    CHECK(again.Save(second, error));
    auto after = AgendaItems(second);
    CHECK(after.size() == records.size() - 1 && !after.count(uids[2]));
    CHECK(after.at(uids[6]).record.fields.at("startTime") == "13:00");
    CHECK(after.at(uids[6]).record.fields.at("note") == "Bring the papers\nand the minutes");
    CHECK(after.at(uids[0]).record.fields.at("repeatInterval") == "2");
    CHECK(after.at(uids[7]).record.fields.at("complete") == "1");
    // The note stream is the one written first, untouched.
    EpocAgenda third;
    CHECK(third.Load(second, error));
    CHECK(third.Items().size() == after.size());
}

void AgendaSets() {
    EpocAgenda book;
    std::string error, hash;
    CHECK(book.Load(EpocAgenda::MakeEmpty(), error));
    std::vector<uint32_t> uids;
    for (int i = 0; i < 18; ++i) {
        uint32_t uid;
        CHECK(book.Put(0, Appointment("E" + std::to_string(i), "2026-01-01", "09:00", "10:00"), uid, hash, error));
        uids.push_back(uid);
    }
    Bytes file;
    CHECK(book.Save(file, error));
    EpocStore store;
    CHECK(store.Load(file, error));
    CHECK(store.Stream(3) == Bytes({4, 21, 0, 0, 0, 22, 0, 0, 0}));
    CHECK(store.Stream(21)[0] == 2 && store.Stream(21)[1] == 16 && store.Stream(22)[1] == 2);
    CHECK(Le32(store.Stream(8), 0) == 22);
    // A deleted entry's slot is taken by the next new entry in the current set; an emptied set leaves the list.
    CHECK(book.Load(file, error));
    CHECK(book.Remove(uids[16]) && book.Remove(uids[17]));
    uint32_t uid;
    CHECK(book.Put(0, Appointment("New", "2026-01-02", "09:00", "10:00"), uid, hash, error));
    CHECK(book.Save(file, error));
    CHECK(store.Load(file, error));
    CHECK(store.Stream(3) == Bytes({4, 21, 0, 0, 0, 23, 0, 0, 0}) && store.Stream(22) == Bytes({0}));
    CHECK(Le32(store.Stream(8), 0) == 23);
    CHECK(Le32(store.Stream(23), 3) == 23);
    CHECK(AgendaItems(file).size() == 17);
}

// Formatted text as Agenda stores it: "Lun" plain, "ch" bold.
const Bytes boldMarkup = {0, 0, 0, 1, 0, 0, 0, 6, 0, 0, 0, 0, 0, 0, 0, 0, 3, 0, 0, 0, 3, 0, 0, 0, 0, 3, 0, 0, 0, 0,
                          0, 0, 0, 0, 2, 0, 0, 0, 2, 0, 0, 0, 0x1e, 1, 0, 1, 0, 0, 0, 0, 0, 0, 0};

void AgendaFormattedText() {
    EpocAgenda book;
    std::string error, hash;
    CHECK(book.Load(EpocAgenda::MakeEmpty(), error));
    uint32_t uid;
    CHECK(book.Put(0, Appointment("Lunch", "2026-01-01", "09:00", "10:00"), uid, hash, error));
    Bytes file;
    CHECK(book.Save(file, error));
    // Make the title bold as Agenda would.
    const Bytes plain = {8, 0, 0, 0x0c, 'L', 'u', 'n', 'c', 'h', 6};
    Bytes bold = {8, 0, 1};
    bold.insert(bold.end(), boldMarkup.begin(), boldMarkup.end());
    for (uint8_t c : Bytes{0x0c, 'L', 'u', 'n', 'c', 'h', 6}) bold.push_back(c);
    EpocStore store;
    CHECK(store.Load(file, error));
    Bytes set = store.Stream(21);
    auto at = std::search(set.begin(), set.end(), plain.begin(), plain.end());
    CHECK(at != set.end());
    set.erase(at, at + long(plain.size()));
    set.insert(set.begin() + (at - set.begin()), bold.begin(), bold.end());
    store.Set(21, set);
    file = store.Save();
    auto items = AgendaItems(file);
    CHECK(items.at(uid).record.fields.at("summary") == "Lunch");
    // Unchanged, and a time change, keep the formatting.
    CHECK(book.Load(file, error));
    CHECK(book.Put(uid, items.at(uid).record, uid, hash, error) && !book.Changed() && hash == items.at(uid).hash);
    auto later = items.at(uid).record;
    later.fields["startTime"] = "11:00";
    later.fields["endTime"] = "12:00";
    CHECK(book.Put(uid, later, uid, hash, error));
    Bytes out;
    CHECK(book.Save(out, error));
    CHECK(Contains(AgendaStream(out), bold));
    // A title change writes it plain.
    CHECK(book.Load(out, error));
    later.fields["summary"] = "Brunch";
    CHECK(book.Put(uid, later, uid, hash, error));
    CHECK(book.Save(out, error));
    CHECK(Contains(AgendaStream(out), Bytes({8, 0, 0, 0x0e, 'B', 'r', 'u', 'n', 'c', 'h', 6})));
    CHECK(AgendaItems(out).at(uid).record.fields.at("summary") == "Brunch");
}

void AgendaNotes() {
    EpocAgenda book;
    std::string error, hash;
    CHECK(book.Load(EpocAgenda::MakeEmpty(), error));
    auto lunch = Appointment("Lunch", "2026-01-01", "09:00", "10:00");
    lunch.fields["note"] = "Bring the papers";
    uint32_t uid;
    CHECK(book.Put(0, lunch, uid, hash, error));
    Bytes file;
    CHECK(book.Save(file, error));
    const Bytes note = AgendaStream(file, 22);
    CHECK(!note.empty() && Contains(note, Bytes({'W', 'o', 'r', 'd', '.', 'a', 'p', 'p'})));
    // A title change keeps the note document's bytes; the title and layout at the end are rewritten.
    auto record = AgendaItems(file).at(uid).record;
    record.fields["summary"] = "Late lunch";
    CHECK(book.Load(file, error));
    CHECK(book.Put(uid, record, uid, hash, error));
    Bytes out;
    CHECK(book.Save(out, error));
    const Bytes renamed = AgendaStream(out, 22);
    const size_t layout = Le32(note, Le32(note, 0) + 24);
    CHECK(std::equal(note.begin() + 4, note.begin() + long(layout), renamed.begin() + 4));
    auto items = AgendaItems(out);
    CHECK(items.at(uid).record.fields.at("summary") == "Late lunch");
    CHECK(items.at(uid).record.fields.at("note") == "Bring the papers");
    // A note change writes a new plain note; removing it puts the title back in the entry.
    record = items.at(uid).record;
    record.fields["note"] = "Bring the papers\nand a pen";
    CHECK(book.Load(out, error) && book.Put(uid, record, uid, hash, error) && book.Save(out, error));
    CHECK(AgendaItems(out).at(uid).record.fields.at("note") == "Bring the papers\nand a pen");
    record.fields.erase("note");
    CHECK(book.Load(out, error) && book.Put(uid, record, uid, hash, error) && book.Save(out, error));
    CHECK(!AgendaItems(out).at(uid).record.fields.count("note"));
    CHECK(Contains(AgendaStream(out), Bytes({8, 0, 0, 0x16, 'L', 'a', 't', 'e'})));
}

// Merges inside one transaction, as the session does.
Bytes AgendaSync(SyncProfile& profile, const Bytes& file, PimSyncCounts& counts, std::string* note = nullptr) {
    std::string error;
    CHECK(profile.BeginPimChange(error));
    EpocAgendaSync sync(profile, "machine:revo", "machine:revo/test");
    Bytes out;
    CHECK(sync.Run(file, out, counts, error));
    CHECK(sync.Skipped().empty());
    if (note) *note = sync.Note();
    CHECK(profile.CommitPimChange(error) && sync.Finish(error));
    return out.empty() ? file : out;
}

std::optional<PimRecord> Summary(SyncProfile& profile, PimKind kind, const std::string& summary) {
    for (auto& r : profile.PimRecords(kind))
        if (r.fields["summary"] == summary) return r;
    return std::nullopt;
}

void AgendaMerge(const std::filesystem::path& work) {
    Scratch s(work / "agenda-merge");
    std::string error, hash;
    EpocAgenda book;
    CHECK(book.Load(EpocAgenda::MakeEmpty(), error));
    uint32_t uid;
    CHECK(book.Put(0, Appointment("Lunch", "2026-01-01", "12:00", "13:00"), uid, hash, error));
    CHECK(book.Put(0, Task("Buy milk", "", 2), uid, hash, error));
    CHECK(book.Put(0, Appointment("Not synced", "2026-01-02", "09:00", "10:00"), uid, hash, error));
    Bytes psion;
    CHECK(book.Save(psion, error));
    // Mark the last entry not synchronised: its replication status byte.
    {
        EpocStore store;
        CHECK(store.Load(psion, error));
        Bytes set = store.Stream(21);
        const Bytes text = {0x16, 'N', 'o', 't', ' ', 's', 'y', 'n', 'c', 'e', 'd'};
        auto at = std::search(set.begin(), set.end(), text.begin(), text.end());
        CHECK(at != set.end());
        // The entry id, flags, unique id, two bytes, the status and the change date and time come before the
        // text's three leading bytes.
        const size_t entry = size_t(at - set.begin()) - 3 - 17;
        CHECK(Le32(set, entry) == (21u | 1u << 28));
        set[entry + 12] = 2;
        store.Set(21, set);
        psion = store.Save();
    }
    PimRecord dinner = Appointment("Dinner", "2026-01-03", "19:00", "21:00");
    CHECK(s.profile.SavePimRecord(dinner, error));
    PimRecord call = Task("Call Ada", "2026-01-05", 1);
    CHECK(s.profile.SavePimRecord(call, error));
    PimSyncCounts counts;
    psion = AgendaSync(s.profile, psion, counts);
    CHECK(counts.downloaded == 2 && counts.uploaded == 2 && counts.deleted == 0);
    CHECK(s.profile.PimRecords(PimKind::calendar).size() == 2 && s.profile.PimRecords(PimKind::tasks).size() == 2);
    CHECK(AgendaItems(psion).size() == 4);
    CHECK(book.Load(psion, error) && book.Has(6));

    // Nothing changed: nothing written.
    counts = {};
    {
        CHECK(s.profile.BeginPimChange(error));
        EpocAgendaSync sync(s.profile, "machine:revo", "machine:revo/test");
        Bytes out;
        CHECK(sync.Run(psion, out, counts, error) && out.empty());
        CHECK(s.profile.CommitPimChange(error) && sync.Finish(error));
    }
    CHECK(counts.uploaded == 0 && counts.downloaded == 0);

    // A profile edit goes over, a Psion deletion comes back, the unsynchronised entry stays.
    auto lunch = *Summary(s.profile, PimKind::calendar, "Lunch");
    lunch.fields["note"] = "At the cafe";
    CHECK(s.profile.SavePimRecord(lunch, error));
    CHECK(book.Load(psion, error));
    for (const auto& item : book.Items())
        if (item.record.fields.at("summary") == "Buy milk") CHECK(book.Remove(item.uid));
    CHECK(book.Save(psion, error));
    counts = {};
    psion = AgendaSync(s.profile, psion, counts);
    CHECK(counts.uploaded == 1 && counts.deleted == 1);
    CHECK(!Summary(s.profile, PimKind::tasks, "Buy milk"));
    CHECK(book.Load(psion, error) && book.Has(6));
    bool noted = false;
    for (const auto& item : book.Items()) noted |= item.record.fields.count("note") && item.record.fields.at("note") == "At the cafe";
    CHECK(noted);

    // Both sides change: the Psion's becomes a new profile record and the profile's a new entry.
    lunch = *Summary(s.profile, PimKind::calendar, "Lunch");
    lunch.fields["startTime"] = "12:30";
    CHECK(s.profile.SavePimRecord(lunch, error));
    for (auto item : book.Items())
        if (item.record.fields.at("summary") == "Lunch") {
            item.record.fields["endTime"] = "14:00";
            uint32_t u;
            CHECK(book.Put(item.uid, item.record, u, hash, error));
        }
    CHECK(book.Save(psion, error));
    counts = {};
    psion = AgendaSync(s.profile, psion, counts);
    CHECK(counts.conflicts == 1);
    CHECK(AgendaItems(psion).size() == 4);

    // A new Agenda file (unique ids start again) drops the old links instead of deleting profile records.
    CHECK(book.Load(EpocAgenda::MakeEmpty(), error));
    Bytes fresh;
    CHECK(book.Save(fresh, error));
    const size_t before = s.profile.PimRecords(PimKind::calendar).size();
    counts = {};
    fresh = AgendaSync(s.profile, fresh, counts);
    CHECK(counts.deleted == 0 && s.profile.PimRecords(PimKind::calendar).size() == before);
    CHECK(AgendaItems(fresh).size() == before + 1);
}

// Sets every entry's creation date in the file, as if it had been made on another day.
Bytes AgendaBornOn(const Bytes& file, uint16_t day) {
    EpocStore store;
    std::string error;
    CHECK(store.Load(file, error));
    const Bytes mark = {0xf1, 0, 0, 0x11, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    const Bytes& list = store.Stream(3);
    for (uint32_t n = list[0] >> 1, i = 0; i < n; ++i) {
        const uint32_t id = Le32(list, 1 + 4 * i);
        Bytes set = store.Stream(id);
        for (auto at = std::search(set.begin(), set.end(), mark.begin(), mark.end()); at != set.end();
             at = std::search(at + 1, set.end(), mark.begin(), mark.end())) {
            at[16] = uint8_t(day), at[17] = uint8_t(day >> 8);
        }
        store.Set(id, set);
    }
    return store.Save();
}

// A repeating event edited on the Palm side stays an event, with its flags and alarm.
void AgendaRepeatingEvent() {
    EpocAgenda book;
    std::string error, hash;
    CHECK(book.Load(EpocAgenda::MakeEmpty(), error));
    auto birthday = Appointment("Birthday", "2026-05-05", "09:00", "09:00");
    birthday.fields["repeatType"] = "5";
    birthday.fields["repeatInterval"] = "1";
    birthday.fields["repeatUntil"] = "";
    birthday.fields["alarmAdvance"] = "15";
    birthday.fields["alarmUnit"] = "0";
    uint32_t uid;
    CHECK(book.Put(0, birthday, uid, hash, error) && uid);
    Bytes file;
    CHECK(book.Save(file, error));
    // Make it a tentative event as Agenda would: type 2, flag 0x400, and start, end and display time for the
    // appointment's start, start time, end and end time.
    EpocStore store;
    CHECK(store.Load(file, error));
    const uint32_t setId = Le32(store.Stream(3), 1);
    Bytes set = store.Stream(setId);
    CHECK(set[0] == 1 && set[1] == 1 && set[2] == 0);
    set[2] = 2;
    set[8] |= 0x04;
    const size_t part = set.size() - 19 - 8;
    const Bytes times(set.begin() + long(part), set.begin() + long(part) + 8);
    const Bytes event = {times[0], times[1], times[4], times[5], times[2], times[3]};
    set.erase(set.begin() + long(part), set.begin() + long(part) + 8);
    set.insert(set.begin() + long(part), event.begin(), event.end());
    store.Set(setId, set);
    file = store.Save();
    const Bytes alarm = {0xaf, 0x05, 0, 0};  // 1440 + 15 minutes
    CHECK(Contains(store.Stream(setId), alarm));
    auto record = AgendaItems(file).at(uid).record;
    CHECK(record.fields.at("startTime").empty() && record.fields.at("repeatType") == "5");
    CHECK(!record.fields.count("alarmAdvance"));
    record.fields["summary"] = "Ada's birthday";
    CHECK(book.Load(file, error) && book.Put(uid, record, uid, hash, error) && book.Save(file, error));
    const Bytes after = AgendaStream(file, setId);
    CHECK(after[2] == 2 && (after[7] | after[8] << 8) == ((set[7] | set[8] << 8)));
    CHECK(Contains(after, alarm));
    CHECK(AgendaItems(file).at(uid).record.fields.at("summary") == "Ada's birthday");
}

// Alarms the Psion can't hold, repeats past 99, task categories and replaced files, through the merge.
void AgendaMergeLimits(const std::filesystem::path& work) {
    Scratch s(work / "agenda-limits");
    std::string error, hash, note;
    EpocAgenda book;
    auto untimed = Appointment("Holiday", "2026-07-01", "", "");
    untimed.fields["alarmAdvance"] = "1";
    untimed.fields["alarmUnit"] = "2";
    CHECK(s.profile.SavePimRecord(untimed, error));
    auto longAlarm = Appointment("Exam", "2026-07-02", "09:00", "11:00");
    longAlarm.fields["alarmAdvance"] = "150";
    longAlarm.fields["alarmUnit"] = "0";
    CHECK(s.profile.SavePimRecord(longAlarm, error));
    auto rare = Appointment("Census", "2026-07-03", "10:00", "11:00");
    rare.fields["repeatType"] = "1";
    rare.fields["repeatInterval"] = "120";
    rare.fields["repeatUntil"] = "";
    CHECK(s.profile.SavePimRecord(rare, error));
    auto business = Task("File taxes", "", 2);
    business.category = "Business";
    CHECK(s.profile.SavePimRecord(business, error));
    auto notes = Task("Read", "", 3);
    notes.category = "Notes";
    CHECK(s.profile.SavePimRecord(notes, error));
    PimSyncCounts counts;
    Bytes psion = AgendaSync(s.profile, EpocAgenda::MakeEmpty(), counts, &note);
    CHECK(counts.uploaded == 4);
    CHECK(note.find("1 entry repeating at an interval over 99 isn't on the Psion") != std::string::npos);
    CHECK(note.find("2 alarms the Psion can't hold stay in the profile only") != std::string::npos);
    auto items = AgendaItems(psion);
    CHECK(items.size() == 4);
    // Edit everything on the Psion: the profile keeps its alarms and the category with no to-do list.
    CHECK(book.Load(psion, error));
    for (auto& [uid, item] : items) {
        CHECK(!item.record.fields.count("alarmAdvance"));
        if (item.record.kind == PimKind::tasks)
            CHECK(item.record.category == (item.record.fields.at("summary") == "Read" ? "Notes" : "To-do list"));
        item.record.fields["summary"] += " (edited)";
        uint32_t u;
        CHECK(book.Put(uid, item.record, u, hash, error) && u == uid);
    }
    CHECK(book.Save(psion, error));
    counts = {};
    psion = AgendaSync(s.profile, psion, counts);
    CHECK(counts.downloaded == 4 && counts.conflicts == 0);
    const auto holiday = *Summary(s.profile, PimKind::calendar, "Holiday (edited)");
    CHECK(holiday.fields.at("alarmAdvance") == "1" && holiday.fields.at("alarmUnit") == "2");
    CHECK(Summary(s.profile, PimKind::calendar, "Exam (edited)")->fields.at("alarmAdvance") == "150");
    CHECK(Summary(s.profile, PimKind::calendar, "Census")->fields.at("repeatInterval") == "120");
    CHECK(Summary(s.profile, PimKind::tasks, "File taxes (edited)")->category == "Business");
    CHECK(Summary(s.profile, PimKind::tasks, "Read (edited)")->category == "Notes");
}

// A remade Agenda whose unique ids reach the old links' drops them and deletes nothing.
void AgendaReplaced(const std::filesystem::path& work) {
    Scratch s(work / "agenda-replaced");
    std::string error, hash;
    EpocAgenda book;
    CHECK(book.Load(EpocAgenda::MakeEmpty(), error));
    uint32_t uid;
    for (int i = 0; i < 3; ++i)
        CHECK(book.Put(0, Appointment("Old " + std::to_string(i), "2026-01-0" + std::to_string(i + 1), "09:00", "10:00"),
                       uid, hash, error));
    Bytes old;
    CHECK(book.Save(old, error));
    old = AgendaBornOn(old, 16000);
    PimSyncCounts counts;
    old = AgendaSync(s.profile, old, counts);
    CHECK(counts.downloaded == 3);
    // Another day's file with more entries: same unique ids, other creation dates.
    CHECK(book.Load(EpocAgenda::MakeEmpty(), error));
    for (int i = 0; i < 5; ++i)
        CHECK(book.Put(0, Appointment("New " + std::to_string(i), "2026-02-0" + std::to_string(i + 1), "09:00", "10:00"),
                       uid, hash, error));
    Bytes fresh;
    CHECK(book.Save(fresh, error));
    counts = {};
    fresh = AgendaSync(s.profile, fresh, counts);
    CHECK(counts.deleted == 0 && counts.conflicts == 0 && counts.downloaded == 5 && counts.uploaded == 3);
    CHECK(Summary(s.profile, PimKind::calendar, "Old 0") && Summary(s.profile, PimKind::calendar, "Old 2"));
    CHECK(AgendaItems(fresh).size() == 8);

    // Same day, but the old file had reached a higher unique id than the new one has.
    Scratch t(work / "agenda-replaced-2");
    CHECK(book.Load(EpocAgenda::MakeEmpty(), error));
    std::vector<uint32_t> uids;
    for (int i = 0; i < 6; ++i) {
        CHECK(book.Put(0, Appointment("Old " + std::to_string(i), "2026-01-0" + std::to_string(i + 1), "09:00", "10:00"),
                       uid, hash, error));
        uids.push_back(uid);
    }
    CHECK(book.Save(old, error));
    counts = {};
    old = AgendaSync(t.profile, old, counts);
    CHECK(book.Load(old, error));
    for (size_t i = 3; i < uids.size(); ++i) CHECK(book.Remove(uids[i]));
    CHECK(book.Save(old, error));
    counts = {};
    old = AgendaSync(t.profile, old, counts);
    CHECK(counts.deleted == 3 && t.profile.PimRecords(PimKind::calendar).size() == 3);
    CHECK(book.Load(EpocAgenda::MakeEmpty(), error));
    for (int i = 0; i < 4; ++i)
        CHECK(book.Put(0, Appointment("New " + std::to_string(i), "2026-02-0" + std::to_string(i + 1), "09:00", "10:00"),
                       uid, hash, error));
    CHECK(book.Save(fresh, error));
    counts = {};
    fresh = AgendaSync(t.profile, fresh, counts);
    CHECK(counts.deleted == 0 && counts.conflicts == 0 && counts.downloaded == 4);
    CHECK(t.profile.PimRecords(PimKind::calendar).size() == 7 && Summary(t.profile, PimKind::calendar, "Old 0"));
}

// A text stream that's a model stream, or another entry's, leaves the file alone.
void AgendaSharedText() {
    EpocAgenda book;
    std::string error, hash;
    CHECK(book.Load(EpocAgenda::MakeEmpty(), error));
    uint32_t uid;
    for (const char* title : {"One", "Two"}) {
        auto r = Appointment(title, "2026-01-01", "09:00", "10:00");
        r.fields["note"] = std::string("Note for ") + title;
        CHECK(book.Put(0, r, uid, hash, error));
    }
    Bytes file;
    CHECK(book.Save(file, error));
    CHECK(book.Load(file, error));
    EpocStore store;
    CHECK(store.Load(file, error));
    const uint32_t setId = Le32(store.Stream(3), 1);
    const Bytes set = store.Stream(setId);
    // The second entry's text stream id, after a zero leading byte.
    auto patched = [&](uint32_t from, uint32_t to) {
        Bytes b = set;
        const Bytes ref = {0, uint8_t(from), 0, 0, 0};
        auto at = std::search(b.begin(), b.end(), ref.begin(), ref.end());
        CHECK(at != b.end() && std::search(at + 1, b.end(), ref.begin(), ref.end()) == b.end());
        at[1] = uint8_t(to);
        EpocStore copy;
        CHECK(copy.Load(file, error));
        copy.Set(setId, b);
        return copy.Save();
    };
    const uint32_t first = setId + 1, second = setId + 2;
    CHECK(store.Has(first) && store.Has(second));
    EpocAgenda bad;
    CHECK(!bad.Load(patched(second, first), error) && error.find("text streams") != std::string::npos);
    CHECK(!bad.Load(patched(second, 3), error) && error.find("text streams") != std::string::npos);
    CHECK(!bad.Load(patched(second, setId), error));
}

std::set<std::string> PsionAgenda(const MemoryPsion& psion) {
    std::set<std::string> names;
    for (const auto& [uid, item] : AgendaItems(psion.files.at(psionAgenda))) names.insert(item.record.fields.at("summary"));
    return names;
}
std::set<std::string> ProfileAgenda(const std::filesystem::path& root) {
    SyncLibrary library;
    std::string error;
    CHECK(library.Open(root.u8string(), error));
    SyncProfile profile;
    CHECK(profile.Open(library.ProfilePath(*library.FindProfile("Default")), error));
    std::set<std::string> names;
    for (auto kind : {PimKind::calendar, PimKind::tasks})
        for (auto& r : profile.PimRecords(kind)) names.insert(r.fields["summary"]);
    return names;
}

void AgendaSession(const std::filesystem::path& work) {
    const auto root = work / "agenda-session";
    std::filesystem::remove_all(root);
    SyncOptions options;
    options.root = root.u8string();
    options.machineKey = "revo-agenda";
    SyncManager::Get().Configure(options);
    MemoryPsion psion;
    EpocContacts contacts;
    EpocAgenda book;
    std::string error, hash;
    CHECK(contacts.Load(EpocContacts::MakeEmpty(0xe324fb56242e53), error));
    int32_t id;
    CHECK(contacts.Put(0, Person("Ada", "Lovelace"), id, hash, error));
    CHECK(contacts.Save(psion.files[psionContacts], error));
    CHECK(book.Load(EpocAgenda::MakeEmpty(), error));
    uint32_t uid;
    CHECK(book.Put(0, Appointment("Lunch", "2026-01-01", "12:00", "13:00"), uid, hash, error));
    CHECK(book.Put(0, Task("Buy milk", "", 1), uid, hash, error));
    CHECK(book.Save(psion.files[psionAgenda], error));
    auto r = PsionSync(psion);
    CHECK(r.ok() && r.message.find("Agenda synced: 0 to the Psion, 2 from it, 0 deleted") != std::string::npos);
    CHECK(ProfileAgenda(root) == std::set<std::string>({"Lunch", "Buy milk"}));

    // The profile drops Lunch and adds Dinner; the job is cancelled after both swaps and the checkpoint puts the
    // old files back. Contacts and Agenda changes go back together.
    {
        SyncLibrary library;
        CHECK(library.Open(root.u8string(), error));
        SyncProfile profile;
        CHECK(profile.Open(library.ProfilePath(*library.FindProfile("Default")), error));
        auto lunch = *Summary(profile, PimKind::calendar, "Lunch");
        CHECK(profile.DeletePimRecord(lunch.id, lunch.revision, error));
        PimRecord dinner = Appointment("Dinner", "2026-01-03", "19:00", "21:00");
        CHECK(profile.SavePimRecord(dinner, error));
        PimRecord hopper = Person("Grace", "Hopper");
        CHECK(profile.SavePimRecord(hopper, error));
    }
    const auto checkpoint = psion.files;
    {
        frondPlp::PsionPimSync sync;
        psion.hangExec = true;
        sync.Start(psion, [](frondPlp::JobResult) {});
        CHECK(PsionAgenda(psion) == std::set<std::string>({"Dinner", "Buy milk"}));
        CHECK(PsionNames(psion) == std::set<std::string>({"Lovelace", "Hopper"}));
        CHECK(!psion.files.count("C:\\Documents\\Agenda.frond"));
        psion.held.clear();
        psion.hangExec = false;
        psion.files = checkpoint;
        std::string message = "Cancelled.";
        CHECK(sync.Settle(false, message));
    }
    CHECK(ProfileAgenda(root) == std::set<std::string>({"Dinner", "Buy milk"}));
    CHECK(PsionAgenda(psion) == std::set<std::string>({"Lunch", "Buy milk"}));
    r = PsionSync(psion);
    CHECK(r.ok() && r.message.find("Agenda synced: 1 to the Psion, 0 from it, 1 deleted") != std::string::npos);
    CHECK(PsionAgenda(psion) == std::set<std::string>({"Dinner", "Buy milk"}));
    CHECK(ProfileAgenda(root) == std::set<std::string>({"Dinner", "Buy milk"}));
    CHECK(PsionNames(psion) == std::set<std::string>({"Lovelace", "Hopper"}));

    // An Agenda Frond can't read is left alone, and the Contacts still sync.
    Bytes broken = psion.files.at(psionAgenda);
    {
        EpocStore store;
        CHECK(store.Load(broken, error));
        Bytes set = AgendaStream(broken);
        set.push_back(0);
        store.Set(Le32(store.Stream(3), 1), set);
        broken = store.Save();
    }
    psion.files[psionAgenda] = broken;
    r = PsionSync(psion);
    CHECK(r.ok() && r.message.find("Agenda left as it is") != std::string::npos);
    CHECK(psion.files.at(psionAgenda) == broken);
    SyncManager::Get().Configure({});
}

Bytes ReadFile(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    return Bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

// Agenda files the Revo saved: each read and written back unchanged; Frond's note and plain text compared with
// Agenda's own.
void AgendaSamples(const std::filesystem::path& folder) {
    size_t files = 0, entries = 0;
    std::string error, hash;
    for (const auto& f : std::filesystem::directory_iterator(folder)) {
        if (f.path().extension() != ".agn") continue;
        const Bytes file = ReadFile(f.path());
        EpocAgenda book;
        if (!book.Load(file, error)) {
            std::fprintf(stderr, "%s: %s\n", f.path().u8string().c_str(), error.c_str());
            std::exit(1);
        }
        for (const auto& item : book.Items()) {
            uint32_t uid;
            CHECK(book.Put(item.uid, item.record, uid, hash, error) && uid == item.uid && hash == item.hash);
            ++entries;
        }
        CHECK(!book.Changed());
        ++files;
    }
    std::printf("samples: %zu Agenda files, %zu entries read and put back unchanged\n", files, entries);
    // note1: Lunch 09:00-10:00 on 2026-01-01 with the note "Bring the papers", typed on the Revo.
    const Bytes note1 = ReadFile(folder / "note1.agn");
    if (!note1.empty()) {
        EpocAgenda book;
        CHECK(book.Load(EpocAgenda::MakeEmpty(), error));
        auto lunch = Appointment("Lunch", "2026-01-01", "09:00", "10:00");
        lunch.fields["note"] = "Bring the papers";
        uint32_t uid;
        CHECK(book.Put(0, lunch, uid, hash, error));
        Bytes mine;
        CHECK(book.Save(mine, error));
        CHECK(AgendaStream(mine, 22) == AgendaStream(note1, 22));
        // Only a time change keeps the note's stream byte for byte.
        auto items = AgendaItems(note1);
        CHECK(items.size() == 1);
        auto record = items.begin()->second.record;
        CHECK(record.fields.at("note") == "Bring the papers" && record.fields.at("summary") == "Lunch");
        record.fields["startTime"] = "08:00";
        CHECK(book.Load(note1, error) && book.Put(items.begin()->first, record, uid, hash, error) && book.Save(mine, error));
        CHECK(AgendaStream(mine, 22) == AgendaStream(note1, 22));
        CHECK(AgendaItems(mine).begin()->second.record.fields.at("startTime") == "08:00");
    }
    // f1: "Lunch" with "ch" bold.
    const Bytes f1 = ReadFile(folder / "f1.agn");
    if (!f1.empty()) {
        Bytes bold = {8, 0, 1};
        bold.insert(bold.end(), boldMarkup.begin(), boldMarkup.end());
        CHECK(Contains(AgendaStream(f1), bold));
        auto items = AgendaItems(f1);
        CHECK(items.begin()->second.record.fields.at("summary") == "Lunch");
    }
    // t1: a plain "Lunch" 09:00-10:00 made by Frond matches Agenda's but for the change time.
    const Bytes t1 = ReadFile(folder / "t1.agn");
    if (!t1.empty()) {
        EpocAgenda book;
        CHECK(book.Load(EpocAgenda::MakeEmpty(), error));
        uint32_t uid;
        CHECK(book.Put(0, Appointment("Lunch", "2026-01-01", "09:00", "10:00"), uid, hash, error));
        Bytes mine;
        CHECK(book.Save(mine, error));
        Bytes a = AgendaStream(mine), b = AgendaStream(t1);
        CHECK(a.size() == b.size());
        for (size_t i : {16, 17, 18, 19, 54, 55}) a[i] = b[i] = 0;  // change date and time, extension date
        CHECK(a == b);
    }
}

void Sample(const char* path) {
    std::ifstream in(path, std::ios::binary);
    const Bytes file((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    EpocContacts book;
    std::string error;
    if (!book.Load(file, error)) {
        std::fprintf(stderr, "%s: %s\n", path, error.c_str());
        std::exit(1);
    }
    const auto before = book.Contacts();
    for (const auto& c : before) {
        int32_t id;
        std::string hash;
        CHECK(book.Put(c.id, c.record, id, hash, error) && hash == c.hash);
    }
    Bytes out;
    CHECK(book.Save(out, error));
    EpocContacts again;
    CHECK(again.Load(out, error));
    const auto after = again.Contacts();
    CHECK(after.size() == before.size());
    for (size_t i = 0; i < after.size(); ++i) CHECK(after[i].hash == before[i].hash && after[i].record.fields == before[i].record.fields);
    std::printf("sample: %zu contacts read and written back\n", before.size());
}

}  // namespace

int main(int argc, char** argv) {
    const std::filesystem::path work = argc > 1 ? argv[1] : "epoc-pim-work";
    StoreRoundTrip();
    ContactsRoundTrip();
    UnmappedFieldsKept();
    DeletedRowsAndGroups();
    DamagedIndexPage();
    Merge(work);
    ContactsRestoredOlder(work);
    Session(work);
    AgendaRoundTrip();
    AgendaSets();
    AgendaFormattedText();
    AgendaNotes();
    AgendaMerge(work);
    AgendaSession(work);
    AgendaRepeatingEvent();
    AgendaMergeLimits(work);
    AgendaReplaced(work);
    AgendaSharedText();
    if (const char* sample = std::getenv("EPOC_CONTACTS")) Sample(sample);
    if (const char* folder = std::getenv("EPOC_AGENDA")) AgendaSamples(folder);
    std::filesystem::remove_all(work);
    std::printf("epoc-pim: all passed\n");
    return 0;
}
