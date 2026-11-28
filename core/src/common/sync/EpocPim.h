#ifndef FROND_SYNC_EPOC_PIM_H
#define FROND_SYNC_EPOC_PIM_H

// The Psion Revo's (EPOC ER5) Contacts database, C:\System\Data\Contacts.cdb, read and written on the host, and
// merged with a sync profile by the same rules as a Palm's conduit.
//
// A contact is a CONTACTS row whose CM_TextBlob holds its fields, each tagged with its field's place in the
// template row (CM_Type 0x1000130b). Template fields are known by their content UIDs, so a template in another
// language maps the same. Mapped to the profile's keys: names, company, job title, web page, notes, home and
// work addresses, and the phone, fax, pager and e-mail fields as phone1-7 with Palm labels. Phone-type
// fields past the seventh, the PO box and extended address lines keep their own epoc... keys. Birthday,
// the display name and fields Frond doesn't know stay on the Psion as they are. EPOC has no categories,
// so a contact's category and private flag stay in the profile.

#include <map>
#include <memory>
#include <set>
#include <string>

#include "EpocStore.h"
#include "PimSync.h"
#include "SyncStore.h"

namespace frondSync {

class EpocContacts {
   public:
    struct Contact {
        int32_t id{0};
        PimRecord record;  // mapped fields only, kind contacts
        std::string hash;  // of the stored fields, to see an edit on the Psion
    };

    bool Load(const Bytes& file, std::string& error);
    // The database's creation time, so a new Contacts.cdb isn't taken for the old one.
    const std::string& Identity() const { return identity; }
    // The id the next new contact takes. It only grows, so an older copy of the file has a lower one.
    int64_t NextId() const { return nextId; }
    std::vector<Contact> Contacts() const;
    // Adds (id 0) or changes a contact from a profile record, keeping fields that don't map. The new id and
    // the hash the Psion's copy will have. False when the text can't be stored.
    bool Put(int32_t id, const PimRecord& record, int32_t& newId, std::string& hash, std::string& error);
    bool Remove(int32_t id);
    bool Changed() const { return changed; }
    bool Save(Bytes& out, std::string& error);

    // An empty Contacts.cdb with a template, as EPOC lays one out, for tests. Labels are the field ids.
    static Bytes MakeEmpty(int64_t created);
    // A contact's record as the profile would keep it after a round trip (only mapped fields).
    static void ApplyMapped(const PimRecord& from, PimRecord& to);

   private:
    struct Field {
        uint32_t attributes{0};
        Bytes value;  // as stored: length, then the text
    };
    struct Row {
        EpocRow row;
        bool contact{false};
        std::map<uint32_t, Field> fields;  // by template index
    };
    struct TemplateField {
        uint32_t index{0}, attributes{0};
        std::string id;  // Frond's name for it, empty if unknown
    };
    bool Decode(const Row& row, Contact& out) const;
    Bytes Encode(const std::map<uint32_t, Field>& fields) const;
    bool ReadBlob(const Bytes& blob, std::map<uint32_t, Field>& fields) const;

    EpocStore store;
    EpocDatabase db;
    const EpocTable* table{nullptr};
    int colId{-1}, colType{-1}, colUid{-1}, colModified{-1}, colAttributes{-1}, colReplication{-1}, colDelete{-1},
        colBlob{-1};
    std::vector<Row> rows;
    const EpocTable* groupTable{nullptr};
    std::vector<EpocRow> groups;
    std::set<int32_t> removed;  // since the last Save, to leave their groups
    std::vector<TemplateField> templ;
    std::string identity;
    int64_t nextId{0};
    int64_t clock{0};
    bool changed{false};
};

// Merges contacts with the profile inside one profile transaction that stays open until Commit, so the
// profile only changes once the new file is on the Psion. out is empty when the Psion's file needs no change.
// With shared set the caller begins, commits and rolls back the transaction, so Agenda can share it; Commit then
// only marks the action done.
class EpocContactSync {
   public:
    EpocContactSync(SyncProfile& profile, std::string deviceKey, std::string scope, bool shared = false)
        : profile(profile), deviceKey(std::move(deviceKey)), scope(std::move(scope)), shared(shared) {}
    ~EpocContactSync();
    bool Run(const Bytes& in, Bytes& out, PimSyncCounts& counts, std::string& error);
    bool Commit(std::string& error);

   private:
    SyncProfile& profile;
    std::string deviceKey, scope;
    bool shared{false};
    bool open{false};
    PimAction action{PimAction::synchronize};
};

}  // namespace frondSync

#endif
