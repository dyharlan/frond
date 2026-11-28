// EPOC Contacts.cdb on the host: synthetic databases written, read back and merged with a profile.
// With EPOC_CONTACTS set to a Contacts.cdb, it is also read and written back unchanged in content.

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>

#include "EpocPim.h"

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
    Merge(work);
    if (const char* sample = std::getenv("EPOC_CONTACTS")) Sample(sample);
    std::filesystem::remove_all(work);
    std::printf("epoc-pim: all passed\n");
    return 0;
}
