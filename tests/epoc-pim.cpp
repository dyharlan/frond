// EPOC Contacts.cdb on the host: synthetic databases written, read back and merged with a profile, and the
// psion-sync session against a Psion kept in memory. With EPOC_CONTACTS set to a Contacts.cdb, it is also read
// and written back unchanged in content.

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>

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
    Session(work);
    if (const char* sample = std::getenv("EPOC_CONTACTS")) Sample(sample);
    std::filesystem::remove_all(work);
    std::printf("epoc-pim: all passed\n");
    return 0;
}
