#ifndef FROND_SYNC_EPOC_STORE_H
#define FROND_SYNC_EPOC_STORE_H

// EPOC (ER5) permanent file stores and the DBMS tables kept in them, as the Psion's Contacts.cdb uses.
//
// A store file starts with three UIDs and their checksum, then a header (the TOC's reference and a CRC),
// then frames: a 16-bit descriptor (type in the top two bits, length below, 0 meaning "to the next anchor")
// and its bytes. An anchor descriptor sits every 0x4002 bytes from 0x1e, so a logical position p is at file
// offset 0x20 + p + 2 * (p / 0x4000). A stream is a data frame and the continuation frames after it. The TOC
// lists each stream's position; stream IDs are TOC index + 1. A commit appends the changed streams and a new
// TOC and points the header at it, as EPOC does, leaving the old frames in place.
//
// A DBMS database is a schema stream (the store's root) naming tables, columns and indexes. A table's rows
// sit in clusters of up to 16, chained from the table's token stream; a record ID is the cluster's stream ID
// times 16 plus its slot. Indexes are B-trees of 512-byte pages.

#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "PalmDb.h"

namespace frondSync {

class EpocStore {
   public:
    bool Load(const Bytes& file, std::string& error);
    uint32_t Uid(int index) const { return uids[index]; }
    uint32_t Root() const { return root; }
    bool Has(uint32_t id) const { return streams.count(id); }
    // Empty for a stream that isn't there.
    const Bytes& Stream(uint32_t id) const;
    // Replaces a stream; the same bytes change nothing.
    void Set(uint32_t id, Bytes data);
    uint32_t Add(Bytes data);
    bool Changed() const { return !changed.empty(); }
    // The loaded file with the changed streams and a new TOC appended.
    Bytes Save() const;
    // A new store with streams 1..n and root as its root stream.
    static Bytes Create(uint32_t uid2, uint32_t uid3, uint32_t root, const std::vector<Bytes>& streams);

   private:
    struct Entry {
        uint8_t handle{0};
        int32_t position{-1};
    };
    Bytes file;
    uint32_t uids[3]{};
    uint32_t root{0};
    int32_t avail{0};
    int32_t reference{0};
    std::vector<Entry> toc;
    std::map<uint32_t, Bytes> streams;
    std::set<uint32_t> changed;
};

// EPOC's TCardinality: 1, 2 or 4 bytes.
void PutCardinality(Bytes& out, uint32_t value);
bool GetCardinality(const Bytes& in, size_t& at, uint32_t& value);

enum class EpocColumnType : uint8_t {
    bit = 0, int32 = 5, uint32 = 6, dateTime = 10, text8 = 11, longBinary = 16
};

struct EpocColumn {
    std::string name;
    uint8_t type{0}, attributes{0};
    bool NotNull() const { return attributes & 1; }
};

struct EpocIndex {
    std::string name;
    std::vector<std::string> keys;
    uint32_t token{0};
};

struct EpocTable {
    std::string name;
    std::vector<EpocColumn> columns;
    uint32_t token{0};
    std::vector<EpocIndex> indexes;
    int Column(const std::string& name) const;
};

struct EpocValue {
    bool null{true};
    int64_t number{0};  // bit, integers and times
    Bytes bytes;        // text and long binary, read in full
    uint32_t blobStream{0};  // where a long value was out of line, 0 inline
};

struct EpocRow {
    uint32_t recordId{0};
    std::vector<EpocValue> values;
};

class EpocDatabase {
   public:
    bool Load(EpocStore& store, std::string& error);
    const EpocTable* Table(const std::string& name) const;
    bool Read(const EpocTable& table, std::vector<EpocRow>& rows, std::string& error) const;
    // Writes rows as the table's whole contents in this order: clusters, token and every index (each a
    // single Int32 key) rebuilt. An auto-increment column's next value stays above every row's.
    bool Write(const EpocTable& table, const std::vector<EpocRow>& rows, std::string& error);
    // The auto-increment column's next value as the table keeps it (it doesn't go down when rows go), 0 if
    // the token can't be read.
    uint32_t NextAutoIncrement(const EpocTable& table) const;

   private:
    struct Token {
        uint32_t firstCluster{0}, nextRecord{0}, count{0}, autoIncrement{0};
    };
    bool ReadToken(const EpocTable& table, Token& token, std::string& error) const;
    bool WriteIndex(const EpocIndex& index, int column, const std::vector<std::pair<int32_t, uint32_t>>& keys,
                    std::string& error);
    EpocStore* store{nullptr};
    std::vector<EpocTable> tables;
};

}  // namespace frondSync

#endif
