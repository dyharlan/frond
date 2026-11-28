// The Psion jobs (core/src/common/sync/PsionBackup) against a Psion kept in memory: a .sis read and installed
// with its embedded .sis, its text and its residual, an app started by name, and a drive backed up to a host
// folder and put back. With --write-sis OUT it writes the test .sis instead, for a probe run on the real ROM.

#include <cassert>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "sync/PsionBackup.h"

using namespace frondPlp;
namespace fs = std::filesystem;

namespace {

// A .sis as makesis lays one out: header, languages, file records, the component name, the names, then the
// files' data. One language (UK English).
struct SisBuilder {
    struct File {
        uint32_t type, details;
        std::string source, destination;
        Bytes data;
    };
    uint32_t uid = 0x0badf00d;
    std::string name;
    std::vector<File> files;

    static void Put32(Bytes& b, size_t at, uint32_t v) {
        for (int i = 0; i < 4; i++) b[at + i] = uint8_t(v >> 8 * i);
    }
    static void Put16(Bytes& b, size_t at, uint16_t v) {
        b[at] = uint8_t(v);
        b[at + 1] = uint8_t(v >> 8);
    }
    Bytes Build() const {
        const size_t languagesAt = 0x44, filesAt = languagesAt + 2, nameAt = filesAt + 36 * files.size();
        size_t textAt = nameAt + 8;
        Bytes b(textAt, 0);
        Put32(b, 0, uid);
        Put32(b, 4, 0x1000006d);
        Put32(b, 8, 0x10000419);
        Put16(b, 18, 1);
        Put16(b, 20, uint16_t(files.size()));
        Put32(b, 32, 100);
        Put16(b, 40, 1);
        Put32(b, 48, uint32_t(languagesAt));
        Put32(b, 52, uint32_t(filesAt));
        Put32(b, 56, uint32_t(nameAt));
        Put32(b, 64, uint32_t(nameAt));
        Put16(b, languagesAt, 1);
        auto text = [&](const std::string& s) {
            const size_t at = b.size();
            b.insert(b.end(), s.begin(), s.end());
            return uint32_t(at);
        };
        Put32(b, nameAt, uint32_t(name.size()));
        Put32(b, nameAt + 4, text(name));
        for (size_t i = 0; i < files.size(); i++) {
            const size_t r = filesAt + 36 * i;
            Put32(b, r + 4, files[i].type);
            Put32(b, r + 8, files[i].details);
            Put32(b, r + 12, uint32_t(files[i].source.size()));
            Put32(b, r + 16, text(files[i].source));
            Put32(b, r + 20, uint32_t(files[i].destination.size()));
            Put32(b, r + 24, text(files[i].destination));
        }
        for (size_t i = 0; i < files.size(); i++) {
            const size_t r = filesAt + 36 * i;
            Put32(b, r + 28, uint32_t(files[i].data.size()));
            Put32(b, r + 32, uint32_t(b.size()));
            b.insert(b.end(), files[i].data.begin(), files[i].data.end());
        }
        (void)textAt;
        return b;
    }
};

Bytes Of(const std::string& s) { return Bytes(s.begin(), s.end()); }

Bytes TestSis() {
    SisBuilder inner;
    inner.uid = 0x0badf00e;
    inner.name = "Frond inner";
    inner.files.push_back({SisFile::standard, 0, "inner.txt", "!:\\Documents\\Frond inner.txt", Of("Inner file\r\n")});
    SisBuilder outer;
    outer.name = "Frond test";
    outer.files.push_back({SisFile::text, 0, "readme.txt", "", Of("Thanks for trying Frond's installer.")});
    outer.files.push_back({SisFile::standard, 0, "test.txt", "!:\\Documents\\Frond test.txt",
                           Of("Installed by Frond over the link.\r\n")});
    outer.files.push_back({SisFile::standard, 0, "notes.txt", "!:\\System\\Apps\\FrondTest\\Notes.txt", Of("caf\xe9")});
    outer.files.push_back({SisFile::component, 0, "inner.sis", "", inner.Build()});
    return outer.Build();
}

// A Psion's drives in memory, answering at once.
struct FakePsion final : Remote {
    struct Node {
        bool folder{false};
        Bytes data;
        uint32_t attributes{0};
        uint64_t modified{0};
    };
    std::map<std::string, Node> nodes;  // upper-cased full paths, folders ending in a backslash
    std::map<std::string, std::string> names;  // the same keys, the names as made
    std::vector<std::string> execs;
    std::set<std::string> inUse;
    struct Program {
        std::string id, file, arguments;
        std::vector<std::string> files;  // keys held in use
        bool stubborn{false};
    };
    std::vector<Program> running;
    std::vector<std::string> stops;
    uint64_t clock = 63000000000000000ull;
    int32_t readError{0};   // answered for every read when set
    bool dropReads{false};  // reads never answered, as when the link goes

    static std::string Key(std::string p) {
        for (auto& c : p) c = char(std::toupper(uint8_t(c)));
        return p;
    }
    static std::string Parent(const std::string& p) {
        const std::string t = p.back() == '\\' ? p.substr(0, p.size() - 1) : p;
        return t.substr(0, t.rfind('\\') + 1);
    }
    bool HasFolder(const std::string& folder) const {
        return folder.size() == 3 || (nodes.count(Key(folder)) && nodes.at(Key(folder)).folder);
    }
    FakePsion() {}

    void Dir(const std::string& path, std::function<void(int32_t, std::vector<DirEntry>)> done) override {
        if (!HasFolder(path)) return done(errPathNotFound, {});
        std::vector<DirEntry> out;
        for (const auto& [key, node] : nodes) {
            if (key.size() <= path.size() || key.compare(0, path.size(), Key(path)) != 0) continue;
            std::string rest = names.at(key).substr(path.size());
            if (node.folder) rest.pop_back();
            if (rest.find('\\') != std::string::npos) continue;
            DirEntry e;
            e.name = rest;
            e.attributes = node.attributes | (node.folder ? uint32_t(Rfsv32::directory) : 0u);
            e.size = uint32_t(node.data.size());
            e.modified = node.modified;
            out.push_back(e);
        }
        done(errNone, out);
    }
    void Read(const std::string& path, std::function<void(int32_t, Bytes)> done) override {
        if (dropReads) return;
        if (readError) return done(readError, {});
        auto it = nodes.find(Key(path));
        if (it == nodes.end() || it->second.folder) return done(errNotFound, {});
        if (inUse.count(Key(path))) return done(errInUse, {});
        done(errNone, it->second.data);
    }
    void Write(const std::string& path, const Bytes& data, Done done) override {
        if (!HasFolder(Parent(path))) return done(errPathNotFound);
        if (inUse.count(Key(path))) return done(errInUse);
        auto& n = nodes[Key(path)];
        if (n.attributes & Rfsv32::readOnly) return done(-21);
        n.data = data;
        n.modified = ++clock;
        n.attributes |= Rfsv32::archive;
        names[Key(path)] = path;
        done(errNone);
    }
    void MakeDir(const std::string& path, Done done) override {
        std::string p = path.back() == '\\' ? path : path + "\\";
        for (size_t at = 3; at < p.size(); at++) {
            if (p[at] != '\\') continue;
            const std::string part = p.substr(0, at + 1);
            if (!nodes.count(Key(part))) {
                nodes[Key(part)] = {true, {}, 0, ++clock};
                names[Key(part)] = part;
            }
        }
        done(errNone);
    }
    void Delete(const std::string& path, Done done) override { done(nodes.erase(Key(path)) ? errNone : errNotFound); }
    void RemoveDir(const std::string& path, Done done) override { done(nodes.erase(Key(path + "\\")) ? errNone : errNotFound); }
    void Rename(const std::string&, const std::string&, Done done) override { done(-5); }
    void SetAttributes(const std::string& path, uint32_t set, uint32_t clear, Done done) override {
        auto it = nodes.find(Key(path));
        if (it == nodes.end()) it = nodes.find(Key(path + "\\"));
        if (it == nodes.end()) return done(errNotFound);
        it->second.attributes = (it->second.attributes | set) & ~clear;
        done(errNone);
    }
    void SetModified(const std::string& path, uint64_t modified, Done done) override {
        auto it = nodes.find(Key(path));
        if (it == nodes.end()) it = nodes.find(Key(path + "\\"));
        if (it == nodes.end()) return done(errNotFound);
        it->second.modified = modified;
        done(errNone);
    }
    void DriveInfo(char, std::function<void(int32_t, Rfsv32::DriveInfo)> done) override { done(errNone, {}); }
    void Programs(char, std::function<void(int32_t, std::vector<Rpcs::Process>)> done) override {
        std::vector<Rpcs::Process> list;
        for (const auto& p : running) list.push_back({p.id, p.arguments});
        done(errNone, list);
    }
    void CommandLine(const std::string& id, std::function<void(int32_t, std::string)> done) override {
        for (const auto& p : running)
            if (p.id == id) return done(errNone, p.file);
        done(errNotFound, {});
    }
    void Stop(const std::string& id, Done done) override {
        stops.push_back(id);
        for (auto it = running.begin(); it != running.end(); ++it)
            if (it->id == id && !it->stubborn) {
                for (const auto& f : it->files) inUse.erase(f);
                running.erase(it);
                break;
            }
        done(errNone);
    }
    void Exec(const std::string& program, const std::string& arguments, Done done) override {
        execs.push_back(arguments.empty() ? program : program + " " + arguments);
        // Only ROM apps here.
        done(program.rfind("Z:", 0) == 0 ? errNone : errNotFound);
    }
    const Bytes* File(const std::string& path) const {
        auto it = nodes.find(Key(path));
        return it == nodes.end() ? nullptr : &it->second.data;
    }
};

void TestSisRead() {
    const Bytes sis = TestSis();
    Sis s;
    std::string error;
    assert(s.Parse(sis, error));
    assert(s.name == "Frond test" && s.files.size() == 4 && s.LanguageCode() == 1 && s.installer == 100);
    assert(Sis::Destination(s.files[1], 'C') == "C:\\Documents\\Frond test.txt");
    // The residual stops where the data starts, every file pointing at its end; it reads back.
    Bytes r = s.Residual(sis, 'C', 4);
    assert(!r.empty() && r.size() < sis.size() && r[26] == 4 && r[28] == 'C' && r[24] == 1);
    for (size_t i = 0; i < 4; i++) {
        const size_t at = 0x46 + 36 * i + 32;
        assert(uint32_t(r[at] | r[at + 1] << 8 | r[at + 2] << 16 | r[at + 3] << 24) == r.size());
    }
    // Cut short, wrong UIDs, Release 6.
    Bytes cut(sis.begin(), sis.end() - 10);
    assert(!s.Parse(cut, error) && error.find("cut short") != std::string::npos);
    Bytes other = sis;
    other[8] = 0;
    assert(!s.Parse(other, error));
    Bytes er6 = sis;
    er6[32] = 200;
    assert(!s.Parse(er6, error) && error.find("Release 6") != std::string::npos);
}

void TestInstall() {
    FakePsion psion;
    JobResult result{-99, ""};
    InstallSis(psion, TestSis(), "FrondTest.sis", 'C', [&](JobResult r) { result = r; });
    assert(result.ok());
    assert(result.message.find("Frond test installed, 3 files.") == 0);
    assert(result.message.find("Thanks for trying") != std::string::npos);
    assert(psion.File("C:\\Documents\\Frond test.txt") && *psion.File("C:\\Documents\\Frond test.txt") ==
                                                              Of("Installed by Frond over the link.\r\n"));
    assert(psion.File("C:\\System\\Apps\\FrondTest\\Notes.txt"));
    assert(psion.File("C:\\Documents\\Frond inner.txt"));
    // Both .sis files leave a residual.
    assert(psion.File("C:\\System\\Install\\FrondTest.sis") && psion.File("C:\\System\\Install\\inner.sis"));
    // A file that won't go in stops the job with its name.
    FakePsion busy;
    busy.MakeDir("C:\\Documents\\", [](int32_t) {});
    busy.inUse.insert(FakePsion::Key("C:\\Documents\\Frond test.txt"));
    InstallSis(busy, TestSis(), "FrondTest.sis", 'C', [&](JobResult r) { result = r; });
    assert(result.status == errInUse && result.message.find("Frond test.txt") != std::string::npos);
    // Not a .sis.
    InstallSis(psion, Of("hello"), "x.sis", 'C', [&](JobResult r) { result = r; });
    assert(!result.ok() && result.message.find("isn't an EPOC install file") != std::string::npos);
}

void TestLaunch() {
    FakePsion psion;
    JobResult result{-99, ""};
    LaunchApp(psion, "Calc", [&](JobResult r) { result = r; });
    assert(result.ok() && result.message == "Calc started.");
    assert(psion.execs == std::vector<std::string>({"C:\\System\\Apps\\Calc\\Calc.app", "D:\\System\\Apps\\Calc\\Calc.app",
                                                    "Z:\\System\\Apps\\Calc\\Calc.app"}));
    psion.execs.clear();
    LaunchApp(psion, "C:\\System\\Apps\\Missing\\Missing.app", [&](JobResult r) { result = r; });
    assert(result.status == errNotFound && psion.execs.size() == 1);
}

void TestBackupRestore(const fs::path& work) {
    FakePsion psion;
    psion.MakeDir("C:\\Documents\\Caf\xe9\\", [](int32_t) {});
    psion.Write("C:\\Documents\\Caf\xe9\\menu", Of("soup"), [](int32_t) {});
    psion.Write("C:\\Documents\\empty", {}, [](int32_t) {});
    psion.MakeDir("C:\\System\\Data\\", [](int32_t) {});
    psion.Write("C:\\System\\Data\\open.db", Of("busy"), [](int32_t) {});
    psion.inUse.insert(FakePsion::Key("C:\\System\\Data\\open.db"));
    // Agenda holds its file until it's closed; Stubborn won't close and holds open.db.
    psion.Write("C:\\Documents\\Agenda", Of("diary"), [](int32_t) {});
    psion.inUse.insert(FakePsion::Key("C:\\Documents\\Agenda"));
    psion.running.push_back({"Agenda.$12", "Z:\\System\\Apps\\Agenda\\Agenda.app", "C:\\Documents\\Agenda",
                             {FakePsion::Key("C:\\Documents\\Agenda")}, false});
    psion.running.push_back({"Stubborn.$13", "Z:\\System\\Apps\\Stubborn\\Stubborn.app", "",
                             {FakePsion::Key("C:\\System\\Data\\open.db")}, true});
    psion.SetAttributes("C:\\Documents\\empty", Rfsv32::readOnly | Rfsv32::hidden, Rfsv32::archive, [](int32_t) {});
    psion.SetModified("C:\\Documents\\empty", 63123456789000000ull, [](int32_t) {});
    const fs::path folder = work / "backup";
    fs::remove_all(folder);
    JobResult result{-99, ""};
    BackupDrive(psion, 'C', folder.string(), [&](JobResult r) { result = r; });
    assert(result.ok() && result.message.find("Backed up 3 files, 9 bytes.") == 0 &&
           result.message.find("System\\Data\\open.db") != std::string::npos);
    // Agenda was closed for it and started again with its file; Stubborn wasn't started twice.
    assert(psion.stops.size() == 2 && psion.execs.size() == 1 &&
           psion.execs[0] == "Z:\\System\\Apps\\Agenda\\Agenda.app C:\\Documents\\Agenda");
    assert(fs::exists(folder / "C" / "Documents" / "Agenda"));
    assert(fs::exists(folder / "C" / "Documents" / fs::u8path("Caf\xc3\xa9") / "menu"));
    // Not into a folder with something in it.
    BackupDrive(psion, 'C', folder.string(), [&](JobResult r) { result = r; });
    assert(!result.ok() && result.message.find("empty folder") != std::string::npos);
    // Put back onto a Psion that lost them, with the attributes and times.
    FakePsion fresh;
    RestoreDrive(fresh, folder.string(), [&](JobResult r) { result = r; });
    assert(result.ok() && result.message == "Restored 3 files.");
    assert(fresh.File("C:\\Documents\\Caf\xe9\\menu") && *fresh.File("C:\\Documents\\Caf\xe9\\menu") == Of("soup"));
    const auto& e = fresh.nodes.at(FakePsion::Key("C:\\Documents\\empty"));
    assert(e.attributes == (Rfsv32::readOnly | Rfsv32::hidden) && e.modified == 63123456789000000ull);
    // Restoring again goes over the read-only file.
    RestoreDrive(fresh, folder.string(), [&](JobResult r) { result = r; });
    assert(result.ok());
    // A folder that isn't a backup.
    RestoreDrive(fresh, work.string(), [&](JobResult r) { result = r; });
    assert(!result.ok() && result.message.find("isn't a Frond backup") != std::string::npos);
}

uint32_t Get32(const Bytes& b, size_t at) {
    return uint32_t(b[at] | b[at + 1] << 8 | b[at + 2] << 16 | uint32_t(b[at + 3]) << 24);
}

// Residuals for .sis files whose data offsets point into the header or the records: nothing is written past
// the cut, the result is empty and the install still goes.
void TestSisBadOffsets() {
    const Bytes sis = TestSis();
    Sis s;
    std::string error;
    for (uint32_t offset : {0u, 20u, 0x44u, 0x46u + 10u}) {
        Bytes bad = sis;
        SisBuilder::Put32(bad, 0x46 + 36 * 1 + 32, offset);
        assert(s.Parse(bad, error));
        assert(s.Residual(bad, 'C', 4).empty());
    }
    // A record past the end of the file list (more files than records) is refused, not read.
    Bytes many = sis;
    SisBuilder::Put16(many, 20, 0xffff);
    assert(!s.Parse(many, error));
    // A null record pointing past the end: Parse keeps it without data, Residual and the install skip it.
    SisBuilder b;
    b.name = "Null";
    b.files.push_back({SisFile::standard, 0, "a.txt", "!:\\Documents\\a.txt", Of("a")});
    b.files.push_back({SisFile::null, 0, "", "!:\\Documents\\later.dat", Of("xyz")});
    Bytes withNull = b.Build();
    SisBuilder::Put32(withNull, 0x46 + 36 + 28, 0x7fffffff);
    SisBuilder::Put32(withNull, 0x46 + 36 + 32, 0xfffffff0);
    assert(s.Parse(withNull, error) && s.files[1].length == 0 && s.files[1].offset == 0);
    const Bytes r = s.Residual(withNull, 'C', 2);
    assert(!r.empty() && Get32(r, 0x46 + 32) == r.size());
    FakePsion psion;
    JobResult result{-99, ""};
    InstallSis(psion, withNull, "Null.sis", 'C', [&](JobResult rr) { result = rr; });
    assert(result.ok() && result.message.find("Null installed, 1 file.") == 0);
    assert(!psion.File("C:\\Documents\\later.dat"));
}

// Names from the Psion or backup.txt that would leave the backup folder are skipped and reported.
void TestUnsafeNames(const fs::path& work) {
    FakePsion psion;
    psion.MakeDir("C:\\Documents\\", [](int32_t) {});
    psion.Write("C:\\Documents\\ok", Of("ok"), [](int32_t) {});
    psion.nodes[FakePsion::Key("C:\\..\\")] = {true, {}, 0, 1};
    psion.names[FakePsion::Key("C:\\..\\")] = "C:\\..\\";
    psion.nodes[FakePsion::Key("C:\\Documents\\a/b")] = {false, Of("slash"), 0, 1};
    psion.names[FakePsion::Key("C:\\Documents\\a/b")] = "C:\\Documents\\a/b";
    psion.nodes[FakePsion::Key("C:\\Documents\\.")] = {false, Of("dot"), 0, 1};
    psion.names[FakePsion::Key("C:\\Documents\\.")] = "C:\\Documents\\.";
    const fs::path folder = work / "unsafe";
    fs::remove_all(folder);
    fs::remove_all(work / "a");
    JobResult result{-99, ""};
    BackupDrive(psion, 'C', folder.string(), [&](JobResult r) { result = r; });
    assert(result.ok() && result.message.find("Backed up 1 file, 2 bytes.") == 0);
    assert(result.message.find("names the host can't use safely") != std::string::npos &&
           result.message.find("Documents\\a/b") != std::string::npos && result.message.find("\n..") != std::string::npos);
    assert(fs::exists(folder / "C" / "Documents" / "ok") && !fs::exists(folder / "C" / "Documents" / "a"));
    // A backup.txt naming paths outside the folder: those are skipped, the rest goes back.
    {
        std::ofstream m(folder / "backup.txt", std::ios::app | std::ios::binary);
        auto hex = [](const std::string& t) {
            std::string out;
            char d[3];
            for (unsigned char c : t) std::snprintf(d, sizeof d, "%02x", c), out += d;
            return out;
        };
        for (const char* bad : {"..\\..\\evil", "Documents\\..\\x", "/etc/passwd", "Documents\\\\y", "\\root"})
            m << "f\t0\t0\t1\t" << hex(bad) << "\n";
        m << "d\t10\t0\t" << hex("..") << "\n";
    }
    FakePsion fresh;
    RestoreDrive(fresh, folder.string(), [&](JobResult r) { result = r; });
    assert(result.ok() && result.message.find("Restored 1 file.") == 0 &&
           result.message.find("names that aren't safe") != std::string::npos &&
           result.message.find("/etc/passwd") != std::string::npos);
    assert(fresh.File("C:\\Documents\\ok"));
    for (const auto& [key, node] : fresh.nodes) assert(key.find("..") == std::string::npos && key.find('/') == std::string::npos);
    fs::remove_all(folder);
}

// A backup that fails or is dropped part way leaves its folder empty, so the next one can use it.
void TestBackupFailure(const fs::path& work) {
    FakePsion psion;
    psion.MakeDir("C:\\Documents\\", [](int32_t) {});
    psion.Write("C:\\Documents\\a", Of("a"), [](int32_t) {});
    const fs::path folder = work / "failing";
    fs::remove_all(folder);
    JobResult result{-99, ""};
    psion.readError = -2;
    BackupDrive(psion, 'C', folder.string(), [&](JobResult r) { result = r; });
    assert(!result.ok() && fs::is_directory(folder) && fs::is_empty(folder));
    // Dropped: the job's state goes with the link's callbacks, and the partial folder with it.
    psion.readError = 0;
    psion.dropReads = true;
    result = {-99, ""};
    BackupDriveOpen(psion, 'C', folder.string(), [&](JobResult r) { result = r; });
    assert(result.status == -99 && fs::is_empty(folder));
    psion.dropReads = false;
    BackupDrive(psion, 'C', folder.string(), [&](JobResult r) { result = r; });
    assert(result.ok() && fs::exists(folder / "backup.txt") && fs::exists(folder / "C" / "Documents" / "a") &&
           !fs::exists(folder / ".frond-partial"));
    fs::remove_all(folder);
}

// A read-only file that's in use keeps its read-only bit when the restore skips it; a bad drive letter
// closes nothing.
void TestRestoreReadOnlyAndDrive(const fs::path& work) {
    FakePsion psion;
    psion.MakeDir("C:\\Documents\\", [](int32_t) {});
    psion.Write("C:\\Documents\\locked", Of("v1"), [](int32_t) {});
    const fs::path folder = work / "readonly";
    fs::remove_all(folder);
    JobResult result{-99, ""};
    BackupDrive(psion, 'C', folder.string(), [&](JobResult r) { result = r; });
    assert(result.ok());
    psion.SetAttributes("C:\\Documents\\locked", Rfsv32::readOnly, 0, [](int32_t) {});
    psion.inUse.insert(FakePsion::Key("C:\\Documents\\locked"));
    RestoreDrive(psion, folder.string(), [&](JobResult r) { result = r; });
    assert(result.ok() && result.message.find("Documents\\locked") != std::string::npos);
    assert(psion.nodes.at(FakePsion::Key("C:\\Documents\\locked")).attributes & Rfsv32::readOnly);
    // Read-only and free: cleared, written, and set as the backup had it.
    psion.inUse.clear();
    RestoreDrive(psion, folder.string(), [&](JobResult r) { result = r; });
    assert(result.ok() && result.message == "Restored 1 file.");
    assert(*psion.File("C:\\Documents\\locked") == Of("v1") &&
           !(psion.nodes.at(FakePsion::Key("C:\\Documents\\locked")).attributes & Rfsv32::readOnly));
    // Bad drive letters: nothing closed.
    psion.running.push_back({"Agenda.$12", "Z:\\System\\Apps\\Agenda\\Agenda.app", "", {}, false});
    {
        std::ofstream m(folder / "backup.txt", std::ios::binary | std::ios::trunc);
        m << "frond-psion-backup 1 ?\n";
    }
    RestoreDrive(psion, folder.string(), [&](JobResult r) { result = r; });
    assert(!result.ok() && psion.stops.empty());
    BackupDrive(psion, '?', (work / "baddrive").string(), [&](JobResult r) { result = r; });
    assert(!result.ok() && psion.stops.empty() && !fs::exists(work / "baddrive"));
    fs::remove_all(folder);
}

// The job's time limit grows with the bytes moved, well past the link's own rate.
void TestJobLimit() {
    assert(JobLimitNs(0) == 600000000000ull);
    // 1 MB at 115200 baud is about 91 s on the wire; the limit gives four times that on top of the base.
    const uint64_t mb = 1u << 20;
    assert(JobLimitNs(mb) - JobLimitNs(0) >= 4 * mb * 1000000000ull / 11520 - mb);
    assert(JobLimitNs(16 * mb) > JobLimitNs(mb) && JobLimitNs(1ull << 40) == JobLimitNs(32 * mb));
}

void TestText() {
    assert(Latin1ToUtf8("caf\xe9") == "caf\xc3\xa9");
    assert(Utf8ToLatin1("caf\xc3\xa9 \xe2\x82\xac") == "caf\xe9 ?");
}

}  // namespace

int main(int argc, char** argv) {
    if (argc == 3 && std::strcmp(argv[1], "--write-sis") == 0) {
        const Bytes sis = TestSis();
        std::ofstream(argv[2], std::ios::binary).write(reinterpret_cast<const char*>(sis.data()), std::streamsize(sis.size()));
        return 0;
    }
    const fs::path work = argc == 2 ? fs::path(argv[1]) : fs::temp_directory_path() / "frond-plp-jobs";
    fs::create_directories(work);
    TestText();
    TestSisRead();
    TestInstall();
    TestLaunch();
    TestBackupRestore(work);
    TestSisBadOffsets();
    TestUnsafeNames(work);
    TestBackupFailure(work);
    TestRestoreReadOnlyAndDrive(work);
    TestJobLimit();
    fs::remove_all(work / "backup");
    std::printf("plp-jobs: ok\n");
    return 0;
}
