#ifndef FROND_SYNC_PSION_SYNC_H
#define FROND_SYNC_PSION_SYNC_H

// The Psion's Contacts synced with the sync manager's profile over its link, as a HotSync does for a Palm:
// with the programs that have C: files open closed, C:\System\Data\Contacts.cdb is read, merged with the
// profile (EpocContactSync) and, when it changed, written back under another name and swapped in. The
// profile's changes are kept only once the file is in place. The sync manager's status shows it like any
// other sync. Runs on the link's callbacks; the caller takes the dock port and a checkpoint.

#include <functional>

#include "PsionBackup.h"

namespace frondPlp {

void SyncPsionPim(Remote& remote, std::function<void(JobResult)> done);

}  // namespace frondPlp

#endif
