#ifndef FROND_SYNC_EPOC_AGENDA_H
#define FROND_SYNC_EPOC_AGENDA_H

// The Psion Revo's (EPOC ER5) Agenda file, C:\Documents\Agenda, read and written on the host, and merged with
// a sync profile's Date Book and To Do records by the same rules as the Contacts.
//
// The file is a permanent store. Entries sit in entry-set streams of up to 16, listed in model stream 3; an
// entry's id is its set's stream id plus its slot in the top four bits, and its unique id (from stream 5) is
// what the profile links to. Each entry is parsed into known fields and written back from them, and a file
// whose sets don't come back byte for byte isn't touched. Mapped: timed appointments within a day, day notes
// and one-day events as untimed entries, anniversaries as yearly ones, repeats Palm can express with their
// exceptions, alarms on timed appointments, the text and the note, and to-dos as tasks with the to-do list's
// name as category. Entries that don't map (several days long, repeats Palm can't express, dates past 2031,
// not synchronised, unreadable text) stay on the Psion as they are. Symbols, tentative and crossed-out
// appointments, anniversary years and the text's formatting are kept on the Psion but not mapped.
//
// Text with formatting is kept byte for byte until the text itself changes, then written plain. A note is an
// embedded Word document in the entry's own text stream; a changed note is written as a plain one.

#include <map>
#include <set>
#include <string>
#include <vector>

#include "EpocStore.h"
#include "PimSync.h"
#include "SyncStore.h"

namespace frondSync {

class EpocAgenda {
   public:
    struct Item {
        uint32_t uid{0};
        PimRecord record;  // kind calendar or tasks, mapped fields only
        std::string hash;  // of the entry as stored, to see an edit on the Psion
    };

    bool Load(const Bytes& file, std::string& error);
    std::vector<Item> Items() const;
    // Every entry on the Psion, mapped or not.
    bool Has(uint32_t uid) const;
    // What stays the same while an entry lives (to-do or not, creation date); empty if there's no such entry.
    // Each Item's hash starts with it, so a link can tell a new file's entry from the one it was made for.
    std::string BirthOf(uint32_t uid) const;
    // Entries that stay on the Psion only.
    unsigned Unmapped() const;
    std::set<std::string> ListNames() const;
    uint32_t LastUid() const { return lastUid; }
    // Adds (uid 0) or changes an entry from a profile record, keeping what doesn't map. The new uid and the
    // hash the Psion's copy will have; newUid 0 when the record can't be stored on the Psion.
    bool Put(uint32_t uid, const PimRecord& record, uint32_t& newUid, std::string& hash, std::string& error);
    bool Remove(uint32_t uid);
    bool Changed() const { return changed; }
    // Profile records Put couldn't store, in full or in part, since Load.
    struct PutNotes {
        unsigned longRepeats{0};  // repeat interval over 99: not on the Psion
        unsigned notStored{0};    // anything else the Psion can't hold: not on the Psion
        unsigned alarmsKept{0};   // an alarm the Psion can't hold: the rest is on the Psion
    };
    const PutNotes& Notes() const { return notes; }
    bool Save(Bytes& out, std::string& error);

    // An empty Agenda as the Revo makes one, with the two to-do lists "To-do list" and "Notes", for tests.
    static Bytes MakeEmpty();
    // A record as the profile would keep it after a round trip (only mapped fields). An alarm the Psion can't
    // hold stays, and so does an existing task's category when it isn't one of lists (the to-do list names).
    static void ApplyMapped(const PimRecord& from, PimRecord& to, const std::set<std::string>* lists = nullptr);

    struct Repeat {
        uint8_t type{0};
        uint16_t start{0}, until{0}, interval{1};
        uint8_t ended{0}, forever{1};
        uint8_t weekDays{0}, weekStart{1};
        uint32_t monthDates{0};
        uint8_t monthDays[5]{};
        uint8_t yearWeek{0}, yearDay{0};
        std::vector<uint16_t> exceptions;
    };
    struct Text {
        bool inStream{false};
        uint32_t stream{0};
        Bytes embedded;     // as stored after the leading byte: style flag, markup flag, markup, text
        bool readable{false};
        bool formatted{false};
        Bytes title, note;  // EPOC text, no final paragraph end
        bool hasNote{false};
    };
    struct Entry {
        uint8_t type{0};  // 0 appointment, 1 to-do, 2 event, 3 anniversary
        uint32_t id{0}, uid{0};
        uint16_t flags{0};
        uint8_t replicationA{0}, replicationB{0}, status{0};
        uint16_t changedDate{0}, changedTime{0};
        Repeat repeat;
        uint16_t symbol{0};
        Bytes sound;  // as stored, a descriptor
        uint32_t alarm{0};
        Text text;
        uint16_t startDate{0}, startTime{0}, endDate{0}, endTime{0}, displayTime{0}, baseYear{0};
        uint8_t anniversaryA{0}, anniversaryB{0};
        uint32_t list{0};
        uint16_t due{0xffff}, crossedDate{0}, warning{0}, todoTime{0};
        uint8_t dated{0}, priority{1}, todoTail{0};
        Bytes extension;
    };

   private:
    struct Set {
        uint32_t stream{0};
        uint8_t kind{0};
        std::vector<Entry> entries;
    };
    enum class PutNote { none, longRepeat, alarmKept };
    bool Map(const Entry& e, PimRecord& out) const;
    static std::string Birth(const Entry& e);
    std::string Hash(const Entry& e) const;
    bool ReadText(Entry& e, std::string& error) const;
    bool ApplyCalendar(const PimRecord& r, const Entry& before, Entry& e, PutNote& note) const;
    bool ApplyTask(const PimRecord& r, Entry& e, uint16_t today) const;
    bool SetText(Entry& e, const std::string& title, const std::string* note);
    Entry* Find(uint32_t uid, size_t* set = nullptr);
    uint32_t Place(Entry e);
    void Unlist(size_t set, size_t index);
    std::string ListName(uint32_t list) const;
    void WriteModel();

    EpocStore store;
    std::vector<Set> sets;
    std::vector<uint32_t> setList;  // stream 3
    uint32_t current[3]{};          // stream 8, by set kind
    uint32_t model[8]{};            // the model's streams, from the root's id set
    std::vector<uint32_t> lists;    // stream 1
    std::map<uint32_t, std::vector<uint32_t>> listEntries;
    std::map<uint32_t, Bytes> listRest;  // each list's stream after its entry ids
    std::map<uint32_t, std::string> listNames;
    uint32_t lastUid{0};
    bool changed{false};
    PutNotes notes;
};

// Merges the Agenda with the profile's calendar and tasks inside the caller's profile transaction (see
// EpocContactSync). out is empty when the Psion's file needs no change.
class EpocAgendaSync {
   public:
    EpocAgendaSync(SyncProfile& profile, std::string deviceKey, std::string scope)
        : profile(profile), deviceKey(std::move(deviceKey)), scope(std::move(scope)) {}
    // False only when the profile couldn't be updated. A file Frond can't read is left alone: Skipped says why.
    bool Run(const Bytes& in, Bytes& out, PimSyncCounts& counts, std::string& error);
    const std::string& Skipped() const { return skipped; }
    // What stayed on one side only, for the result line; empty when everything synced.
    const std::string& Note() const { return note; }
    // Marks the actions done, after the caller's commit.
    bool Finish(std::string& error);

   private:
    SyncProfile& profile;
    std::string deviceKey, scope;
    bool ran{false};
    std::string skipped, note;
    PimAction actions[2]{PimAction::synchronize, PimAction::synchronize};
};

}  // namespace frondSync

#endif
