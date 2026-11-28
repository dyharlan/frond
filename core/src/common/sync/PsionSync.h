#ifndef FROND_SYNC_PSION_SYNC_H
#define FROND_SYNC_PSION_SYNC_H

// The Psion's Contacts and Agenda synced with the sync manager's profile over its link, as a HotSync does for
// a Palm: with the programs that have C: files open closed, C:\System\Data\Contacts.cdb and
// C:\Documents\Agenda are read, merged with the profile in one transaction (EpocContactSync, EpocAgendaSync)
// and, when they changed, written back under another name and swapped in. An Agenda file Frond can't read is
// left as it is and the Contacts still sync. The sync manager's status shows it like any other sync.
//
// The profile's changes wait for Settle, which the caller runs once the whole job, programs started again
// included, has ended: Settle(true) keeps them, Settle(false) drops them. A job that fails or is cancelled
// loads the checkpoint, so the Psion and the profile go back together. Start runs on the link's callbacks,
// Settle after the link is gone. The status ends in Settle, or in the destructor when Settle never ran.

#include <functional>
#include <memory>
#include <string>

#include "PsionBackup.h"

namespace frondPlp {

class PsionPimSync {
   public:
    PsionPimSync();
    ~PsionPimSync();
    void Start(Remote& remote, std::function<void(JobResult)> done);
    // False when the changes couldn't be kept (message says why): the caller then loads the checkpoint and
    // calls Settle(false).
    bool Settle(bool ok, std::string& message);

    struct Session;

   private:
    std::shared_ptr<Session> session;
    bool owns{false}, settled{false};
};

}  // namespace frondPlp

#endif
