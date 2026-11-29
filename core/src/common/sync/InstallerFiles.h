#ifndef FROND_SYNC_INSTALLER_FILES_H
#define FROND_SYNC_INSTALLER_FILES_H

#include <functional>

#include "PalmDb.h"

namespace frondSync {

struct InstallerFile {
    std::string name;
    Bytes bytes;
};

bool IsInstallPayload(const InstallerFile& file);
bool IsInstallFileName(const std::string& name);
bool IsInstallerFileName(const std::string& name);
// UnpackInstaller's error when a setup program or archive holds nothing to install.
inline constexpr const char* kNoInstallFiles = "No Palm or Windows Mobile install files were found.";
bool UnpackInstaller(const std::string& name, const Bytes& bytes, std::vector<InstallerFile>& files, std::string& error,
                     bool openNested = true, const std::function<bool()>& stopped = {});

}  // namespace frondSync
#endif
