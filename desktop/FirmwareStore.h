#ifndef FROND_FIRMWARE_STORE_H
#define FROND_FIRMWARE_STORE_H

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QString>
#include <QTemporaryDir>
#include "FirmwareInput.h"
#include "../zodiac-rom/ZodiacRom.h"

// Firmware copies the desktop keeps under <root>/<device name>/.
namespace frondFirmware {
inline QString folder(const QString& root, Device device) { return root + '/' + deviceId(device); }
inline QString storedPrimaryFirmware(const QString& root, Device device) {
    return folder(root, device) + (nandBootDevice(device) ? "/boot-nand.bin" : "/nor.bin");
}
// Present when the firmware was imported with "Allow other firmware" on; launches then pass --any-firmware.
inline QString anyFirmwareMarker(const QString& root, Device device) { return folder(root, device) + "/any-firmware"; }
inline bool storedAnyFirmware(const QString& root, Device device) { return QFileInfo(anyFirmwareMarker(root, device)).isFile(); }
inline QString storedNand(const QString& root, Device device) {
    if (nandBootDevice(device)) return {};
    const auto path = folder(root, device) + "/nand.bin";
    return QFileInfo(path).isFile() ? path : QString();
}

// The Zodiac's NOR can also be picked as Tapwave's Zodiac 1.1 update (the zip or the PRC), which holds the ROM.
inline bool takesZodiacUpdate(Device device) {
    return device == Device::automatic || isZodiac(device);
}

// The file to use as the NOR: the ROM made from a Zodiac update into 'scratch', or 'path' itself for anything
// else, so the usual checks still apply. Empty with 'error' set for an update that isn't the right one.
inline QString norFile(const QString& path, Device device, QTemporaryDir& scratch, QString* error = nullptr) {
    if (!takesZodiacUpdate(device) || !QFileInfo(path).isFile()) return path;
    const auto result = frondZodiacRom::extractFile(path.toStdString());
    if (result.status == frondZodiacRom::Result::Status::notUpdate) return path;
    if (result.status == frondZodiacRom::Result::Status::error) {
        if (error) *error = QString::fromStdString(result.error);
        return {};
    }
    const auto rom = scratch.filePath("zodiac.rom");
    QFile out(rom);
    if (!scratch.isValid() || !out.open(QIODevice::WriteOnly) ||
        out.write(reinterpret_cast<const char*>(result.rom.data()), qint64(result.rom.size())) != qint64(result.rom.size())) {
        if (error) *error = QStringLiteral("Couldn't save the firmware.");
        return {};
    }
    return rom;
}

// The device a picked NOR is for, also from a Zodiac update.
inline Device detectPicked(const QString& path) {
    if (QFileInfo(path).isFile() && frondZodiacRom::looksLikeUpdateFile(path.toStdString()))
        for (auto device : devices)
            if (takesZodiacUpdate(device)) return device;
    return detectDevice(path);
}

// The stored images pass the same checks as an import.
inline bool ready(const QString& root, Device device) {
    if (device == Device::automatic) return false;
    return validateFiles(device, storedPrimaryFirmware(root, device), storedNand(root, device), nullptr, storedAnyFirmware(root, device)).isEmpty();
}

// Validates, then copies the images in (to .part files first, so a failure leaves the old ones).
// A device whose NAND is optional loses its old NAND when the new import has none.
// 'resolved' gets the device the images were stored for. Returns an error message or empty.
inline QString importImages(const QString& root, Device chosen, const QString& norPicked, const QString& nandPath,
                            Device* resolved = nullptr, bool anyFirmware = false) {
    Device device = chosen;
    QTemporaryDir scratch;
    QString updateError;
    const auto norPath = norPicked.isEmpty() ? norPicked : norFile(norPicked, chosen, scratch, &updateError);
    if (!updateError.isEmpty()) return updateError;
    if (const auto error = validateFiles(chosen, norPath, nandPath, &device, anyFirmware, storedPrimaryFirmware(root, chosen));
        !error.isEmpty())
        return error;
    const auto directory = folder(root, device);
    const bool keepNor = norPath.isEmpty();
    if (!QDir().mkpath(directory)) return QStringLiteral("Couldn't save the firmware.");
    const auto nor = storedPrimaryFirmware(root, device), nand = directory + "/nand.bin";
    if (nandBootDevice(device)) {
        QFile input(norPath);
        QSaveFile output(nor);
        if (!input.open(QIODevice::ReadOnly) || !output.open(QIODevice::WriteOnly))
            return QStringLiteral("Couldn't save the firmware.");
        char buffer[64 * 1024];
        qint64 count;
        while ((count = input.read(buffer, sizeof(buffer))) > 0)
            if (output.write(buffer, count) != count) return QStringLiteral("Couldn't save the firmware.");
        if (count < 0 || output.size() != qint64(profile(device).nandSize) || !output.commit())
            return QStringLiteral("Couldn't save the firmware.");
        if (resolved) *resolved = device;
        return {};
    }
    auto cleanup = [&] { QFile::remove(nor + ".part"); QFile::remove(nand + ".part"); };
    cleanup();
    // The marker is set first, so a failed write stops the import before any file changes.
    const auto marker = anyFirmwareMarker(root, device);
    const bool hadMarker = QFile::exists(marker);
    auto setMarker = [&](bool on) {
        if (!on) return !QFile::exists(marker) || QFile::remove(marker);
        if (QFile::exists(marker)) return true;
        QFile file(marker);
        return file.open(QIODevice::WriteOnly);
    };
    if (!setMarker(anyFirmware)) { setMarker(hadMarker); return QStringLiteral("Couldn't save the firmware."); }
    if ((!keepNor && !QFile::copy(norPath, nor + ".part")) || (!nandPath.isEmpty() && !QFile::copy(nandPath, nand + ".part"))) {
        cleanup();
        setMarker(hadMarker);
        return QStringLiteral("Couldn't save the firmware.");
    }
    if (!keepNor) QFile::remove(nor);
    if (!keepNor && !QFile::rename(nor + ".part", nor)) { cleanup(); setMarker(hadMarker); return QStringLiteral("Couldn't save the firmware."); }
    QFile::remove(nand);
    if (!nandPath.isEmpty() && !QFile::rename(nand + ".part", nand)) { cleanup(); setMarker(hadMarker); return QStringLiteral("Couldn't save the firmware."); }
    if (resolved) *resolved = device;
    return {};
}
}
#endif
