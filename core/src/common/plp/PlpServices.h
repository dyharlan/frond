#ifndef FROND_PLP_SERVICES_H
#define FROND_PLP_SERVICES_H

// Clients for the Psion's link servers over NCP: RFSV32 (SYS$RFSV, the file server) and RPCS (SYS$RPCS,
// machine information and the clock). EPOC Release 5's side, facts from plptools (GPL-2.0, read for the
// protocol only). One request waits on each server at a time, so replies come back in order.
//
// RFSV32: a request is [command word][operation id word][arguments], the reply [0x11 word][id word][status
// int32][data]. Names are EPOC paths ("C:\Documents\x"), lengths little-endian words. Statuses are EPOC
// errors: 0 fine, -25 end of file.
// RPCS: a request is [command byte][arguments], the reply [status byte][data].

#include <cstdint>
#include <deque>
#include <functional>
#include <string>
#include <vector>

#include "PlpNcp.h"

namespace frondPlp {

constexpr int32_t errNone = 0, errNotFound = -1, errAlreadyExists = -11, errPathNotFound = -12, errInUse = -14,
                  errEof = -25, errDisconnected = -36;

struct DirEntry {
    std::string name;
    uint32_t attributes{0};
    uint32_t size{0};
    uint64_t modified{0};  // EPOC time: microseconds since 0 AD
    uint32_t uid[3]{};
};

class Server {
   public:
    using Reply = std::function<void(int32_t status, const Bytes& data)>;
    Server(Ncp& ncp, std::string name) : ncp(ncp), name(std::move(name)) {}
    virtual ~Server() = default;
    // Connects; done runs with the outcome.
    void Open(std::function<void(bool)> done);
    bool IsOpen() const { return channel && ncp.Open(channel); }
    // Open was called and the Psion hasn't answered yet.
    bool Connecting() const { return channel && !ncp.Open(channel); }
    void Close();

   protected:
    void Queue(Bytes request, Reply reply);
    virtual void Answer(const Bytes& message) = 0;
    void Next();
    void Fail();

    Ncp& ncp;
    std::string name;
    int channel{0};
    struct Pending {
        Bytes request;
        Reply reply;
    };
    std::deque<Pending> pending;
    bool busy{false};
};

class Rfsv32 final : public Server {
   public:
    enum Command : uint16_t {
        closeHandle = 0x01, openDir = 0x10, readDir = 0x12, getDriveList = 0x13, driveInfo = 0x14,
        openFile = 0x16, readFile = 0x18, writeFile = 0x19, seekFile = 0x1a, deleteFile = 0x1b, setSize = 0x1e,
        renameFile = 0x1f, mkDirAll = 0x20, rmDir = 0x21, setAtt = 0x22, att = 0x23, setModified = 0x24,
        modified = 0x25, createFile = 0x29, replaceFile = 0x2a, pathTest = 0x2b
    };
    enum Attribute : uint32_t { readOnly = 0x01, hidden = 0x02, system = 0x04, directory = 0x10, archive = 0x20 };
    enum OpenMode : uint32_t { shareReaders = 0x0001, shareAny = 0x0002, readWrite = 0x0200 };
    static constexpr uint32_t readChunk = 2000;

    explicit Rfsv32(Ncp& ncp) : Server(ncp, "SYS$RFSV") {}
    void Request(uint16_t command, const Bytes& arguments, Reply reply);

    // Drive letters present, bit 0 for A.
    void DriveList(std::function<void(int32_t, uint32_t)> done);
    // Every entry of a folder ("C:\" or "C:\Documents\"), hidden and system ones too.
    void Dir(const std::string& path, std::function<void(int32_t, std::vector<DirEntry>)> done);
    void ReadFile(const std::string& path, std::function<void(int32_t, Bytes)> done);
    // Makes or replaces the file with data.
    void WriteFile(const std::string& path, const Bytes& data, std::function<void(int32_t)> done);
    void Delete(const std::string& path, std::function<void(int32_t)> done);
    // Makes the folder and any missing above it.
    void MakeDir(const std::string& path, std::function<void(int32_t)> done);
    // An empty folder.
    void RemoveDir(const std::string& path, std::function<void(int32_t)> done);
    void Rename(const std::string& from, const std::string& to, std::function<void(int32_t)> done);
    // Sets then clears Attribute bits.
    void SetAttributes(const std::string& path, uint32_t set, uint32_t clear, std::function<void(int32_t)> done);
    // EPOC time, microseconds since 0 AD.
    void SetModified(const std::string& path, uint64_t modified, std::function<void(int32_t)> done);
    struct DriveInfo {
        uint32_t mediaType{0};
        uint64_t size{0}, free{0};
        std::string name;
    };
    // drive is a letter.
    void GetDriveInfo(char drive, std::function<void(int32_t, DriveInfo)> done);

    static std::vector<DirEntry> ParseDir(const Bytes& data);

   private:
    void Answer(const Bytes& message) override;
    uint16_t operation{0};
};

class Rpcs final : public Server {
   public:
    enum Command : uint8_t {
        queryNcp = 0x00, execProgram = 0x01, queryDrive = 0x02, stopProgram = 0x03, queryProgram = 0x04,
        getUniqueId = 0x07, getOwnerInfo = 0x08, getMachineType = 0x09, getCommandLine = 0x0a, getMachineInfo = 0x64,
        setTime = 0x6b
    };
    struct MachineInfo {
        uint32_t type{0};
        uint8_t romMajor{0}, romMinor{0};
        uint16_t romBuild{0};
        std::string name;
        uint64_t uid{0};
        uint32_t country{0}, ramSize{0}, romSize{0}, ramFree{0};
    };
    explicit Rpcs(Ncp& ncp) : Server(ncp, "SYS$RPCS") {}
    void Request(uint8_t command, const Bytes& arguments, Reply reply);
    void GetMachineInfo(std::function<void(int32_t, MachineInfo)> done);
    // Starts a program ("C:\System\Apps\X\X.app") or opens a document through EPOC's recognisers, with a
    // command line tail.
    void Exec(const std::string& program, const std::string& arguments, std::function<void(int32_t)> done);
    struct Process {
        std::string id;         // "Agenda.$11": the name and EPOC's process number
        std::string arguments;  // its document, usually
    };
    // The programs with files open on drive.
    void QueryDrive(char drive, std::function<void(int32_t, std::vector<Process>)> done);
    // The program file a process runs ("Z:\System\Apps\Agenda\Agenda.app").
    void CommandLine(const std::string& id, std::function<void(int32_t, std::string)> done);
    // Asks the process to close, as the Psion's own close does.
    void Stop(const std::string& id, std::function<void(int32_t)> done);
    // The owner's lines.
    void GetOwnerInfo(std::function<void(int32_t, std::vector<std::string>)> done);

   private:
    void Answer(const Bytes& message) override;
};

// The Psion's remote clipboard server, CLIPSVR.RSY. The clipboard itself is the file
// C:\System\Data\Clpboard.cbd, read and written through RFSV; this channel only says when it changes.
// Messages are [command][data]: init [0x00][word 0x100], answered with the same three bytes; listen [0x04],
// answered with [0x00] once the Psion's clipboard changes; notify [0x08][0x00] after the PC wrote the file,
// answered with [0x08]. A listen stays waiting while a notify goes, so the answers are told apart by their
// first byte and length.
class Rclip {
   public:
    static constexpr const char* clipboardFile = "C:\\System\\Data\\Clpboard.cbd";
    explicit Rclip(Ncp& ncp) : ncp(ncp) {}
    // Connects and sends init; done runs with the outcome, then it listens.
    void Open(std::function<void(bool)> done);
    bool IsOpen() const { return ready; }
    void Close();
    // The Psion's clipboard changed (after the PC's own notify too, if the Psion says so).
    std::function<void()> changed;
    // The PC wrote the clipboard file: the Psion reads it. done runs with the answer.
    bool Notify(std::function<void(bool)> done);

   private:
    void Answer(const Bytes& m);
    void Lost();
    Ncp& ncp;
    int channel{0};
    bool ready{false};
    std::function<void(bool)> opening, notifying;
};

// The Psion's print server, SYS$WPRT, behind EPOC's "Printer via PC". The PC sends init (version 2.0) and then
// asks for data with get, which EPOC answers once it prints: a packet starting [0x2a] for more of the job or
// [0xff] for its last, the rest being EPOC's page format: a type byte, the length as a dword, the page size in
// twips and the drawing commands (fonts, lines, text). A job EPOC cancels comes as plptools' 15-byte cancelled
// packet. Replies carry no status byte.
class Wprt final : public Server {
   public:
    enum Command : uint8_t { init = 0x00, get = 0xf0, cancel = 0xf1, stop = 0xff };
    static constexpr uint8_t morePacket = 0x2a, lastPacket = 0xff;
    explicit Wprt(Ncp& ncp) : Server(ncp, "SYS$WPRT") {}
    void Init(std::function<void(bool)> done);
    // The next packet, whole; it waits until EPOC prints.
    void Get(Reply done);
    void Cancel(Reply done);
    static bool Cancelled(const Bytes& packet);

   private:
    void Answer(const Bytes& message) override;
};

// The plain text in a Clpboard.cbd (its text sections, EPOC's paragraph, line and page breaks as \n and \f,
// its tab as \t), as UTF-8 from EPOC's Latin-1. Empty for a file that isn't a clipboard store.
std::string ClipboardText(const Bytes& file);
// A Clpboard.cbd holding text (UTF-8; what Latin-1 can't hold becomes ?), as EPOC's Word reads it.
Bytes ClipboardFile(const std::string& text);

// The PC's end of the link on a serial line: link, NCP and the clients, on the guest's clock.
class Host {
   public:
    explicit Host(std::function<uint64_t()> clock, const Link::Options& options = {});
    Link link;
    Ncp ncp;
    Rfsv32 rfsv;
    Rpcs rpcs;
    Rclip rclip;
    Wprt wprt;

    void Start() { link.Start(clock()); }
    void Service() { link.Service(clock()); }

    // HostUartPort's read, write and active callbacks with this as the context.
    static uint_fast16_t ReadByte(void* host);
    static void WriteByte(uint_fast16_t byte, void* host);
    static bool HasBytes(void* host);

   private:
    std::function<uint64_t()> clock;
};

// Little-endian helpers for building requests.
void PutU16(Bytes& b, uint16_t v);
void PutU32(Bytes& b, uint32_t v);
uint32_t GetU32(const Bytes& b, size_t at);
uint16_t GetU16(const Bytes& b, size_t at);

}  // namespace frondPlp

#endif
