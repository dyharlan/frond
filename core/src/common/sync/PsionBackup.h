#ifndef FROND_SYNC_PSION_BACKUP_H
#define FROND_SYNC_PSION_BACKUP_H

// What Frond does with a Psion over its link: install a .sis, start a program, files in and out, and a whole
// drive backed up to a host folder and put back. Each job runs on the link's callbacks, so on the emulation
// thread, and ends by calling its done once. The machine side (taking the dock port, a checkpoint and putting
// it back on a failure) belongs to the caller.
//
// A backup folder holds backup.txt and the drive's files under a folder named after its letter (C/). backup.txt
// starts "frond-psion-backup 1 C" and has a line per folder ("d") and file ("f"): the type, attributes in hex,
// the modified time (EPOC microseconds since 0 AD), the size for a file, and the EPOC path below the drive's
// root in hex, as EPOC's names are Latin-1. Host names are the same names in UTF-8.

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "plp/PlpServices.h"
#include "plp/PlpSis.h"

namespace frondPlp {

// The Psion's servers as the jobs use them. HostRemote is the link's; tests answer from memory.
class Remote {
   public:
    using Done = std::function<void(int32_t)>;
    virtual ~Remote() = default;
    virtual void Dir(const std::string& path, std::function<void(int32_t, std::vector<DirEntry>)> done) = 0;
    virtual void Read(const std::string& path, std::function<void(int32_t, Bytes)> done) = 0;
    virtual void Write(const std::string& path, const Bytes& data, Done done) = 0;
    virtual void MakeDir(const std::string& path, Done done) = 0;
    virtual void Delete(const std::string& path, Done done) = 0;
    virtual void RemoveDir(const std::string& path, Done done) = 0;
    virtual void Rename(const std::string& from, const std::string& to, Done done) = 0;
    virtual void SetAttributes(const std::string& path, uint32_t set, uint32_t clear, Done done) = 0;
    virtual void SetModified(const std::string& path, uint64_t modified, Done done) = 0;
    virtual void DriveInfo(char drive, std::function<void(int32_t, Rfsv32::DriveInfo)> done) = 0;
    virtual void Exec(const std::string& program, const std::string& arguments, Done done) = 0;
    virtual void Programs(char drive, std::function<void(int32_t, std::vector<Rpcs::Process>)> done) = 0;
    virtual void CommandLine(const std::string& id, std::function<void(int32_t, std::string)> done) = 0;
    virtual void Stop(const std::string& id, Done done) = 0;
};

// Remote over a Host: RFSV and RPCS open on first use.
class HostRemote final : public Remote {
   public:
    explicit HostRemote(Host& host) : host(host) {}
    void Dir(const std::string& path, std::function<void(int32_t, std::vector<DirEntry>)> done) override;
    void Read(const std::string& path, std::function<void(int32_t, Bytes)> done) override;
    void Write(const std::string& path, const Bytes& data, Done done) override;
    void MakeDir(const std::string& path, Done done) override;
    void Delete(const std::string& path, Done done) override;
    void RemoveDir(const std::string& path, Done done) override;
    void Rename(const std::string& from, const std::string& to, Done done) override;
    void SetAttributes(const std::string& path, uint32_t set, uint32_t clear, Done done) override;
    void SetModified(const std::string& path, uint64_t modified, Done done) override;
    void DriveInfo(char drive, std::function<void(int32_t, Rfsv32::DriveInfo)> done) override;
    void Exec(const std::string& program, const std::string& arguments, Done done) override;
    void Programs(char drive, std::function<void(int32_t, std::vector<Rpcs::Process>)> done) override;
    void CommandLine(const std::string& id, std::function<void(int32_t, std::string)> done) override;
    void Stop(const std::string& id, Done done) override;

   private:
    void OpenFiles();
    void OpenPrograms();
    Host& host;
};

// EPOC's error as a sentence for the host.
std::string ErrorText(int32_t status);
// EPOC's Latin-1 names to UTF-8 and back (what Latin-1 can't hold becomes ?).
std::string Latin1ToUtf8(const std::string& text);
std::string Utf8ToLatin1(const std::string& text);

struct JobResult {
    int32_t status{errNone};
    std::string message;
    bool ok() const { return status == errNone; }
};

// Guest time a link job may take once bytes have moved over the link (both ways counted): 600 s for answers
// and closing programs, then 115200 baud (11520 bytes/s) at a quarter of its speed for PLP's framing, acks and
// EPOC's own pace. Counts at most 32 MB, more than a Psion's drive.
uint64_t JobLimitNs(uint64_t bytes);

// Copies the .sis's files to drive (the language picked as Sis::Parse does), its embedded .sis files too, writes
// its residual to C:\System\Install\<sisName> for Add/remove and starts the programs it runs at install.
// Requisites aren't checked. message says what went in, with any text the .sis shows at install.
void InstallSis(Remote& remote, const Bytes& sis, const std::string& sisName, char drive,
                std::function<void(JobResult)> done);

// Starts an app by name ("Calc": \System\Apps\Calc\Calc.app on C:, then Z:) or a path.
void LaunchApp(Remote& remote, const std::string& app, std::function<void(JobResult)> done);

// Runs job with the programs that have files open on drive closed, as PsiWin and plptools do for a backup, and
// starts them again after with their documents. Programs that won't close in time are left; their files then
// come back in use.
void WithProgramsClosed(Remote& remote, char drive, std::function<void(std::function<void(JobResult)>)> job,
                        std::function<void(JobResult)> done);

// The whole drive into folder (made if missing; it must be empty), inside WithProgramsClosed. Files still in use
// and names that aren't safe on the host are skipped and named in message. It's written into a partial folder
// first, so a failed or dropped backup leaves folder empty.
void BackupDrive(Remote& remote, char drive, const std::string& folder, std::function<void(JobResult)> done);

// A backup folder's files and folders written back onto its drive, with their attributes and times, inside
// WithProgramsClosed. Files already there are replaced; others are left. Files still in use and names that
// could reach outside the folder are skipped and named in message.
void RestoreDrive(Remote& remote, const std::string& folder, std::function<void(JobResult)> done);
// The same without closing programs first.
void BackupDriveOpen(Remote& remote, char drive, const std::string& folder, std::function<void(JobResult)> done);
void RestoreDriveOpen(Remote& remote, const std::string& folder, std::function<void(JobResult)> done);

}  // namespace frondPlp

#endif
