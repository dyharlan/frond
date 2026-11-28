#include "EpocStore.h"

#include <algorithm>
#include <cstring>

namespace frondSync {
namespace {

constexpr size_t headerEnd = 0x1e;     // UIDs, checksum and header
constexpr size_t anchorSpan = 0x4002;  // an anchor descriptor every 0x4000 bytes of frames
constexpr int frameFree = 0, frameData = 1, frameToc = 2, frameMore = 3;

uint16_t Crc(const uint8_t* data, size_t size, uint16_t crc = 0) {
    for (size_t i = 0; i < size; ++i) {
        crc ^= uint16_t(data[i] << 8);
        for (int bit = 0; bit < 8; ++bit) crc = uint16_t(crc & 0x8000 ? (crc << 1) ^ 0x1021 : crc << 1);
    }
    return crc;
}

uint32_t Get32(const Bytes& b, size_t at) {
    return uint32_t(b[at]) | uint32_t(b[at + 1]) << 8 | uint32_t(b[at + 2]) << 16 | uint32_t(b[at + 3]) << 24;
}
uint16_t Get16(const Bytes& b, size_t at) { return uint16_t(b[at] | b[at + 1] << 8); }
void Put32(Bytes& b, uint32_t v) {
    for (int i = 0; i < 4; ++i) b.push_back(uint8_t(v >> (8 * i)));
}
void Set32(Bytes& b, size_t at, uint32_t v) {
    for (int i = 0; i < 4; ++i) b[at + size_t(i)] = uint8_t(v >> (8 * i));
}
void Set16(Bytes& b, size_t at, uint16_t v) {
    b[at] = uint8_t(v);
    b[at + 1] = uint8_t(v >> 8);
}

size_t Physical(uint32_t logical) { return 0x20 + size_t(logical) + 2 * (logical / 0x4000); }
uint32_t Logical(size_t physical) { return uint32_t(physical - 0x20 - 2 * ((physical - 0x20) / anchorSpan)); }
bool AtAnchor(size_t physical) { return physical >= headerEnd && (physical - headerEnd) % anchorSpan == 0; }
size_t NextAnchor(size_t physical) { return headerEnd + ((physical - headerEnd) / anchorSpan + 1) * anchorSpan; }

// The UIDs' checksum: CRCs of the odd and the even bytes.
uint32_t UidChecksum(const uint8_t* uids) {
    uint8_t even[6], odd[6];
    for (int i = 0; i < 6; ++i) even[i] = uids[2 * i], odd[i] = uids[2 * i + 1];
    return uint32_t(Crc(odd, 6)) << 16 | Crc(even, 6);
}

// EPOC computes the header's CRC as if the backup reference were the TOC's own.
uint16_t HeaderCrc(int32_t reference) {
    Bytes h;
    Put32(h, uint32_t(reference) << 1);
    Put32(h, 0);
    Put32(h, uint32_t(reference));
    return Crc(h.data(), h.size());
}

// A stream's bytes from the frame whose data starts at logical position. False if the frames run off the
// file or the first one isn't of type.
bool ReadFrames(const Bytes& file, uint32_t logical, int type, Bytes& out) {
    out.clear();
    size_t desc = Physical(logical) - 2;
    bool first = true;
    while (desc + 2 <= file.size()) {
        const uint16_t d = Get16(file, desc);
        if ((d >> 14) != (first ? type : frameMore)) break;
        const size_t data = desc + 2;
        size_t length = d & 0x3fff;
        if (!length) length = std::min(NextAnchor(desc) - data, file.size() - data);
        if (data + length > file.size() || out.size() + length > (64u << 20)) return false;
        out.insert(out.end(), file.begin() + long(data), file.begin() + long(data + length));
        desc = data + length;
        first = false;
    }
    return !first;
}

// Appends a stream's frames; returns where its data starts. The file must not end one or two bytes before an
// anchor. A frame never leaves such a gap either: a stream's last frame is cut short and continued instead,
// and a stream too small for that starts after a free frame that runs to the anchor.
size_t AppendFrames(Bytes& file, int type, const Bytes& data) {
    size_t start = 0, at = 0;
    bool first = true;
    do {
        const size_t here = file.size();
        const size_t room = AtAnchor(here) ? 0x4000 : NextAnchor(here) - here - 2;
        size_t length = std::min({data.size() - at, room, size_t(0x3fff)});
        const size_t left = room - length;
        if (left == 1 || left == 2) {
            if (length > 3 - left) {
                length -= 3 - left;
            } else {
                file.push_back(0);
                file.push_back(0);
                file.resize(file.size() + room, 0);
                continue;
            }
        }
        const uint16_t desc = uint16_t((first ? type : frameMore) << 14 | length);
        file.push_back(uint8_t(desc));
        file.push_back(uint8_t(desc >> 8));
        if (first) start = file.size();
        file.insert(file.end(), data.begin() + long(at), data.begin() + long(at + length));
        at += length;
        first = false;
    } while (at < data.size() || first);
    return start;
}

bool GetDesc(const Bytes& in, size_t& at, std::string& text) {
    uint32_t card;
    if (!GetCardinality(in, at, card) || !(card & 1)) return false;
    const size_t length = card >> 1;
    if (length > in.size() - at) return false;
    text.assign(in.begin() + long(at), in.begin() + long(at + length));
    at += length;
    return true;
}

}  // namespace

void PutCardinality(Bytes& out, uint32_t v) {
    if (v < 128) out.push_back(uint8_t(v << 1));
    else if (v < 16384) {
        const uint16_t w = uint16_t(v << 2 | 1);
        out.push_back(uint8_t(w));
        out.push_back(uint8_t(w >> 8));
    } else Put32(out, v << 3 | 3);
}

bool GetCardinality(const Bytes& in, size_t& at, uint32_t& value) {
    if (at >= in.size()) return false;
    const uint8_t b = in[at];
    if (!(b & 1)) {
        value = b >> 1;
        at += 1;
    } else if (!(b & 2)) {
        if (at + 2 > in.size()) return false;
        value = Get16(in, at) >> 2;
        at += 2;
    } else {
        if (at + 4 > in.size()) return false;
        value = Get32(in, at) >> 3;
        at += 4;
    }
    return true;
}

bool EpocStore::Load(const Bytes& data, std::string& error) {
    *this = EpocStore();
    error = "This isn't an EPOC store file.";
    if (data.size() < headerEnd + 2) return false;
    for (int i = 0; i < 3; ++i) uids[i] = Get32(data, size_t(4 * i));
    if (uids[0] != 0x10000050 || Get32(data, 12) != UidChecksum(data.data())) return false;
    const uint32_t backup = Get32(data, 16);
    const int32_t handle = int32_t(Get32(data, 20));
    reference = int32_t(Get32(data, 24));
    error = "The file is part way through a change on the Psion. Open and close it there first.";
    if ((backup & 1) || handle != 0 || reference < 12 || Get16(data, 28) != HeaderCrc(reference)) return false;
    Bytes table;
    error = "The file's table of contents is damaged.";
    if (!ReadFrames(data, uint32_t(reference - 12), frameToc, table) || table.size() < 12) return false;
    root = Get32(table, 0);
    avail = int32_t(Get32(table, 4));
    const uint32_t count = Get32(table, 8);
    if (count > (table.size() - 12) / 5) return false;
    for (uint32_t i = 0; i < count; ++i) {
        Entry e;
        e.handle = table[12 + 5 * i];
        e.position = int32_t(Get32(table, 12 + 5 * i + 1));
        toc.push_back(e);
        Bytes stream;
        // Free entries hold a link rather than a position; they don't read as a data frame.
        if (e.position >= 0 && ReadFrames(data, uint32_t(e.position), frameData, stream))
            streams[i + 1] = std::move(stream);
    }
    file = data;
    // The last frame must end where it says, or appending would extend it, and leave room for a frame.
    size_t at = headerEnd;
    while (at + 2 <= file.size()) {
        const uint16_t desc = Get16(file, at);
        size_t length = desc & 0x3fff;
        if (!length) {
            length = NextAnchor(at) - at - 2;
            if (at + 2 + length > file.size()) return error = "The file ends part way through a frame.", false;
        }
        at += 2 + length;
    }
    if (at != file.size() || (!AtAnchor(at) && NextAnchor(at) - at < 3))
        return error = "The file ends part way through a frame.", false;
    error.clear();
    return true;
}

const Bytes& EpocStore::Stream(uint32_t id) const {
    static const Bytes none;
    auto it = streams.find(id);
    return it == streams.end() ? none : it->second;
}

void EpocStore::Set(uint32_t id, Bytes data) {
    auto it = streams.find(id);
    if (it != streams.end() && it->second == data) return;
    if (id == 0 || id > toc.size()) return;
    streams[id] = std::move(data);
    changed.insert(id);
}

uint32_t EpocStore::Add(Bytes data) {
    toc.push_back({});
    const auto id = uint32_t(toc.size());
    streams[id] = std::move(data);
    changed.insert(id);
    return id;
}

Bytes EpocStore::Save() const {
    Bytes out = file;
    std::vector<Entry> entries = toc;
    for (const auto id : changed) {
        const size_t start = AppendFrames(out, frameData, streams.at(id));
        entries[id - 1].position = int32_t(Logical(start));
    }
    Bytes table;
    Put32(table, root);
    Put32(table, uint32_t(avail));
    Put32(table, uint32_t(entries.size()));
    for (const auto& e : entries) {
        table.push_back(e.handle);
        Put32(table, uint32_t(e.position));
    }
    const int32_t newReference = int32_t(Logical(AppendFrames(out, frameToc, table))) + 12;
    Set32(out, 16, uint32_t(reference ? reference : newReference) << 1);
    Set32(out, 20, 0);
    Set32(out, 24, uint32_t(newReference));
    Set16(out, 28, HeaderCrc(newReference));
    return out;
}

Bytes EpocStore::Create(uint32_t uid2, uint32_t uid3, uint32_t rootId, const std::vector<Bytes>& list) {
    EpocStore s;
    s.file.clear();
    for (const uint32_t uid : {0x10000050u, uid2, uid3}) Put32(s.file, uid);
    Put32(s.file, UidChecksum(s.file.data()));
    s.file.resize(headerEnd, 0);
    s.uids[0] = 0x10000050;
    s.uids[1] = uid2;
    s.uids[2] = uid3;
    s.root = rootId;
    for (const auto& stream : list) s.Add(stream);
    return s.Save();
}

int EpocTable::Column(const std::string& wanted) const {
    for (size_t i = 0; i < columns.size(); ++i)
        if (columns[i].name == wanted) return int(i);
    return -1;
}

bool EpocDatabase::Load(EpocStore& s, std::string& error) {
    store = &s;
    tables.clear();
    const Bytes& schema = s.Stream(s.Root());
    error = "The database's schema isn't one Frond reads.";
    if (schema.size() < 10 || Get32(schema, 0) != 0x10000069) return false;
    size_t at = 9;
    uint32_t tableCount;
    if (!GetCardinality(schema, at, tableCount) || tableCount > 64) return false;
    for (uint32_t t = 0; t < tableCount; ++t) {
        EpocTable table;
        uint32_t columnCount;
        if (!GetDesc(schema, at, table.name) || !GetCardinality(schema, at, columnCount) || columnCount > 256)
            return false;
        for (uint32_t c = 0; c < columnCount; ++c) {
            EpocColumn column;
            if (!GetDesc(schema, at, column.name) || at + 2 > schema.size()) return false;
            column.type = schema[at++];
            column.attributes = schema[at++];
            uint32_t maxLength;
            if (column.type >= 11 && column.type <= 13 && !GetCardinality(schema, at, maxLength)) return false;
            table.columns.push_back(std::move(column));
        }
        if (at + 5 > schema.size()) return false;
        at += 1;  // 0x20 in every table seen
        table.token = Get32(schema, at);
        at += 4;
        uint32_t indexCount;
        if (!GetCardinality(schema, at, indexCount) || indexCount > 64) return false;
        for (uint32_t i = 0; i < indexCount; ++i) {
            EpocIndex index;
            uint32_t keyCount;
            if (!GetDesc(schema, at, index.name) || at + 2 > schema.size()) return false;
            at += 2;
            if (!GetCardinality(schema, at, keyCount) || keyCount > 16) return false;
            for (uint32_t k = 0; k < keyCount; ++k) {
                std::string key;
                if (!GetDesc(schema, at, key) || at + 2 > schema.size()) return false;
                at += 2;
                index.keys.push_back(std::move(key));
            }
            if (at + 4 > schema.size()) return false;
            index.token = Get32(schema, at);
            at += 4;
            table.indexes.push_back(std::move(index));
        }
        tables.push_back(std::move(table));
    }
    error.clear();
    return true;
}

const EpocTable* EpocDatabase::Table(const std::string& name) const {
    for (const auto& t : tables)
        if (t.name == name) return &t;
    return nullptr;
}

bool EpocDatabase::ReadToken(const EpocTable& table, Token& token, std::string& error) const {
    const Bytes& b = store->Stream(table.token);
    size_t at = 8;
    if (b.size() < 13 || !GetCardinality(b, at, token.count) || at + 4 > b.size())
        return error = table.name + ": the table's token is damaged.", false;
    token.firstCluster = Get32(b, 0);
    token.nextRecord = Get32(b, 4);
    token.autoIncrement = Get32(b, at);
    return true;
}

uint32_t EpocDatabase::NextAutoIncrement(const EpocTable& table) const {
    Token token;
    std::string error;
    return ReadToken(table, token, error) ? token.autoIncrement : 0;
}

namespace {

// DBMS packs null flags and bit columns into bytes taken from the row as they're first needed.
struct BitReader {
    const Bytes& row;
    size_t at{0}, bits{0};
    int left{0};
    bool Bit(bool& value) {
        if (!left) {
            if (at >= row.size()) return false;
            bits = at++;
            left = 8;
        }
        value = (row[bits] >> (8 - left)) & 1;
        --left;
        return true;
    }
    bool Take(size_t n, size_t& from) {
        if (n > row.size() - at) return false;
        from = at;
        at += n;
        return true;
    }
};

struct BitWriter {
    Bytes& row;
    size_t bits{0};
    int used{8};
    void Bit(bool value) {
        if (used == 8) {
            bits = row.size();
            row.push_back(0);
            used = 0;
        }
        if (value) row[bits] |= uint8_t(1 << used);
        ++used;
    }
};

bool FixedSize(uint8_t type, size_t& size) {
    switch (EpocColumnType(type)) {
        case EpocColumnType::int32:
        case EpocColumnType::uint32: size = 4; return true;
        case EpocColumnType::dateTime: size = 8; return true;
        default: return false;
    }
}

constexpr size_t inlineLimit = 64;  // longer long values go in their own stream
constexpr size_t clusterRows = 15;  // EPOC's limit is 16; one slot left so the next insert stays in the cluster
constexpr size_t clusterBytes = 1100;
constexpr size_t pageSize = 512, leafEntries = 56, nodeKeys = 56;

}  // namespace

bool EpocDatabase::Read(const EpocTable& table, std::vector<EpocRow>& rows, std::string& error) const {
    rows.clear();
    Token token;
    if (!ReadToken(table, token, error)) return false;
    std::set<uint32_t> seen;
    const auto damaged = [&](const std::string& what) { return error = table.name + ": " + what, false; };
    for (uint32_t cluster = token.firstCluster; cluster; ) {
        if (!seen.insert(cluster).second || seen.size() > 65536) return damaged("the cluster chain loops.");
        const Bytes& c = store->Stream(cluster);
        if (c.size() < 6) return damaged("a cluster is missing.");
        const uint32_t next = Get32(c, 0);
        const uint16_t members = Get16(c, 4);
        size_t at = 6;
        std::vector<std::pair<int, uint32_t>> sizes;
        for (int slot = 0; slot < 16; ++slot) {
            if (!(members >> slot & 1)) continue;
            uint32_t size;
            if (!GetCardinality(c, at, size)) return damaged("a cluster is cut short.");
            sizes.push_back({slot, size});
        }
        for (const auto& [slot, size] : sizes) {
            if (size > c.size() - at) return damaged("a cluster is cut short.");
            const Bytes raw(c.begin() + long(at), c.begin() + long(at + size));
            at += size;
            EpocRow row;
            row.recordId = cluster << 4 | uint32_t(slot);
            BitReader in{raw};
            for (const auto& column : table.columns) {
                EpocValue v;
                bool present = true;
                if (!column.NotNull() && !in.Bit(present)) return damaged("a row is cut short.");
                if (present) {
                    v.null = false;
                    size_t from, fixed;
                    const auto type = EpocColumnType(column.type);
                    if (type == EpocColumnType::bit) {
                        bool b;
                        if (!in.Bit(b)) return damaged("a row is cut short.");
                        v.number = b;
                    } else if (FixedSize(column.type, fixed)) {
                        if (!in.Take(fixed, from)) return damaged("a row is cut short.");
                        uint64_t n = 0;
                        for (size_t i = 0; i < fixed; ++i) n |= uint64_t(raw[from + i]) << (8 * i);
                        v.number = type == EpocColumnType::int32 ? int64_t(int32_t(n)) : int64_t(n);
                    } else if (type == EpocColumnType::text8) {
                        if (!in.Take(1, from) || !in.Take(raw[from], from)) return damaged("a row is cut short.");
                        v.bytes.assign(raw.begin() + long(from), raw.begin() + long(in.at));
                    } else if (type == EpocColumnType::longBinary) {
                        bool inlined;
                        if (!in.Bit(inlined)) return damaged("a row is cut short.");
                        if (inlined) {
                            if (!in.Take(1, from) || !in.Take(raw[from], from)) return damaged("a row is cut short.");
                            v.bytes.assign(raw.begin() + long(from), raw.begin() + long(in.at));
                        } else {
                            if (!in.Take(8, from)) return damaged("a row is cut short.");
                            v.blobStream = Get32(raw, from);
                            const uint32_t size = Get32(raw, from + 4);
                            const Bytes& blob = store->Stream(v.blobStream);
                            if (blob.size() < size) return damaged("a long value is missing.");
                            v.bytes.assign(blob.begin(), blob.begin() + long(size));
                        }
                    } else {
                        return damaged("column " + column.name + " has a type Frond doesn't read.");
                    }
                }
                row.values.push_back(std::move(v));
            }
            rows.push_back(std::move(row));
        }
        cluster = next;
    }
    if (rows.size() != token.count) return damaged("the row count doesn't match.");
    return true;
}

bool EpocDatabase::Write(const EpocTable& table, const std::vector<EpocRow>& rows, std::string& error) {
    Token old;
    if (!ReadToken(table, old, error)) return false;
    std::vector<uint32_t> clusters;
    std::set<uint32_t> seen;
    for (uint32_t c = old.firstCluster; c && seen.insert(c).second; c = store->Stream(c).size() >= 4 ? Get32(store->Stream(c), 0) : 0)
        clusters.push_back(c);
    // Long values keep their streams where they can.
    std::set<uint32_t> blobStreams;
    int autoColumn = -1;
    for (size_t i = 0; i < table.columns.size(); ++i)
        if (table.columns[i].attributes & 2) autoColumn = int(i);
    uint32_t nextAuto = old.autoIncrement;

    std::vector<Bytes> encoded;
    for (const auto& row : rows) {
        if (row.values.size() != table.columns.size()) return error = table.name + ": a row has the wrong columns.", false;
        Bytes raw;
        BitWriter bits{raw};
        for (size_t i = 0; i < table.columns.size(); ++i) {
            const auto& column = table.columns[i];
            const auto& v = row.values[i];
            if (column.NotNull() && v.null) return error = table.name + ": " + column.name + " can't be empty.", false;
            if (!column.NotNull()) bits.Bit(!v.null);
            if (v.null) continue;
            size_t fixed;
            const auto type = EpocColumnType(column.type);
            if (type == EpocColumnType::bit) bits.Bit(v.number != 0);
            else if (FixedSize(column.type, fixed)) {
                for (size_t b = 0; b < fixed; ++b) raw.push_back(uint8_t(uint64_t(v.number) >> (8 * b)));
            } else if (type == EpocColumnType::text8) {
                if (v.bytes.size() > 255) return error = table.name + ": " + column.name + " is too long.", false;
                raw.push_back(uint8_t(v.bytes.size()));
                raw.insert(raw.end(), v.bytes.begin(), v.bytes.end());
            } else if (type == EpocColumnType::longBinary) {
                const bool inlined = v.bytes.size() <= inlineLimit;
                bits.Bit(inlined);
                if (inlined) {
                    raw.push_back(uint8_t(v.bytes.size()));
                    raw.insert(raw.end(), v.bytes.begin(), v.bytes.end());
                } else {
                    uint32_t id = v.blobStream;
                    if (id && store->Has(id) && blobStreams.insert(id).second) store->Set(id, v.bytes);
                    else blobStreams.insert(id = store->Add(v.bytes));
                    Put32(raw, id);
                    Put32(raw, uint32_t(v.bytes.size()));
                }
            } else {
                return error = table.name + ": column " + column.name + " has a type Frond doesn't write.", false;
            }
        }
        if (autoColumn >= 0) nextAuto = std::max(nextAuto, uint32_t(row.values[size_t(autoColumn)].number) + 1);
        encoded.push_back(std::move(raw));
    }

    // Rows into clusters, in order.
    std::vector<std::vector<size_t>> groups(1);
    size_t bytes = 6;
    for (size_t i = 0; i < encoded.size(); ++i) {
        const size_t size = encoded[i].size() + 2;
        if (groups.back().size() >= clusterRows || (!groups.back().empty() && bytes + size > clusterBytes)) {
            groups.emplace_back();
            bytes = 6;
        }
        groups.back().push_back(i);
        bytes += size;
    }
    while (clusters.size() < groups.size()) clusters.push_back(store->Add({}));
    std::vector<std::pair<int32_t, uint32_t>> recordIds;  // per row
    for (size_t g = 0; g < groups.size(); ++g) {
        Bytes c;
        Put32(c, g + 1 < groups.size() ? clusters[g + 1] : 0);
        const uint16_t members = uint16_t((1u << groups[g].size()) - 1);
        c.push_back(uint8_t(members));
        c.push_back(uint8_t(members >> 8));
        for (const auto i : groups[g]) PutCardinality(c, uint32_t(encoded[i].size()));
        for (const auto i : groups[g]) c.insert(c.end(), encoded[i].begin(), encoded[i].end());
        store->Set(clusters[g], std::move(c));
        for (size_t slot = 0; slot < groups[g].size(); ++slot) recordIds.push_back({0, clusters[g] << 4 | uint32_t(slot)});
    }

    Bytes t;
    Put32(t, clusters[0]);
    Put32(t, clusters[groups.size() - 1] << 4 | uint32_t(groups.back().size()));
    PutCardinality(t, uint32_t(rows.size()));
    Put32(t, nextAuto);
    store->Set(table.token, std::move(t));

    for (const auto& index : table.indexes) {
        const int column = index.keys.size() == 1 ? table.Column(index.keys[0]) : -1;
        if (column < 0 || EpocColumnType(table.columns[size_t(column)].type) != EpocColumnType::int32)
            return error = table.name + ": index " + index.name + " isn't one Frond writes.", false;
        std::vector<std::pair<int32_t, uint32_t>> keys;
        for (size_t i = 0; i < rows.size(); ++i)
            keys.push_back({int32_t(rows[i].values[size_t(column)].number), recordIds[i].second});
        std::sort(keys.begin(), keys.end());
        if (!WriteIndex(index, column, keys, error)) return false;
    }
    return true;
}

bool EpocDatabase::WriteIndex(const EpocIndex& index, int, const std::vector<std::pair<int32_t, uint32_t>>& keys,
                              std::string& error) {
    const Bytes& oldToken = store->Stream(index.token);
    if (oldToken.size() < 10) return error = "Index " + index.name + " is damaged.", false;
    size_t at = 9;
    uint32_t oldCount;
    if (!GetCardinality(oldToken, at, oldCount) || at + 4 + 16 > oldToken.size())
        return error = "Index " + index.name + " is damaged.", false;
    Bytes flags(oldToken.begin() + long(at), oldToken.begin() + long(at + 4));
    // The old pages are used again first.
    std::vector<uint32_t> pages;
    {
        std::vector<uint32_t> level{Get32(oldToken, 4) >> 4};
        std::set<uint32_t> seen;
        for (int depth = oldToken[8]; depth > 0 && !level.empty() && depth < 16; --depth) {
            std::vector<uint32_t> next;
            for (const auto id : level) {
                if (!seen.insert(id).second) continue;
                pages.push_back(id);
                const Bytes& p = store->Stream(id);
                if (depth == 1 || p.size() < 8) continue;
                const uint32_t count = std::min<uint32_t>(Get32(p, 0), (pageSize - 8) / 8);
                next.push_back(Get32(p, 4) >> 4);
                for (uint32_t k = 0; k < count && 16 + 8 * k <= p.size(); ++k) next.push_back(Get32(p, 8 + 8 * k + 4) >> 4);
            }
            level = std::move(next);
        }
    }
    size_t used = 0;
    auto page = [&]() { return used < pages.size() ? pages[used++] : store->Add({}); };

    struct Node {
        uint32_t id;
        int32_t maxKey;
    };
    std::vector<Node> level;
    // Leaves, linked left to right.
    const size_t leafCount = std::max<size_t>(1, (keys.size() + leafEntries - 1) / leafEntries);
    std::vector<uint32_t> leafIds;
    for (size_t i = 0; i < leafCount; ++i) leafIds.push_back(page());
    for (size_t i = 0; i < leafCount; ++i) {
        const size_t from = i * keys.size() / leafCount, to = (i + 1) * keys.size() / leafCount;
        Bytes p;
        Put32(p, uint32_t(to - from));
        Put32(p, i + 1 < leafCount ? leafIds[i + 1] << 4 : 0);
        for (size_t k = from; k < to; ++k) {
            Put32(p, keys[k].second);
            Put32(p, uint32_t(keys[k].first));
        }
        p.resize(pageSize, 0);
        store->Set(leafIds[i], std::move(p));
        level.push_back({leafIds[i], to > from ? keys[to - 1].first : 0});
    }
    int height = 1;
    while (level.size() > 1) {
        std::vector<Node> up;
        const size_t nodes = (level.size() + nodeKeys) / (nodeKeys + 1);
        for (size_t n = 0; n < nodes; ++n) {
            const size_t from = n * level.size() / nodes, to = (n + 1) * level.size() / nodes;
            Bytes p;
            Put32(p, uint32_t(to - from - 1));
            Put32(p, level[from].id << 4);
            for (size_t k = from + 1; k < to; ++k) {
                Put32(p, uint32_t(level[k - 1].maxKey));
                Put32(p, level[k].id << 4);
            }
            p.resize(pageSize, 0);
            const uint32_t id = page();
            store->Set(id, std::move(p));
            up.push_back({id, level[to - 1].maxKey});
        }
        level = std::move(up);
        ++height;
    }

    Bytes t;
    Put32(t, leafIds[0] << 4);
    Put32(t, level[0].id << 4);
    t.push_back(uint8_t(height));
    PutCardinality(t, uint32_t(keys.size()));
    flags[1] = uint8_t(height - 1);  // 0x41 0x00 with one level, 0x41 0x01 with two
    t.insert(t.end(), flags.begin(), flags.end());
    for (const double bound : {keys.empty() ? 0.0 : double(keys.front().first), keys.empty() ? 0.0 : double(keys.back().first)}) {
        uint64_t bitsOf;
        std::memcpy(&bitsOf, &bound, 8);
        for (int i = 0; i < 8; ++i) t.push_back(uint8_t(bitsOf >> (8 * i)));
    }
    store->Set(index.token, std::move(t));
    return true;
}

}  // namespace frondSync
