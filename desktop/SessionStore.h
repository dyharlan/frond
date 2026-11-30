#ifndef FROND_SESSION_STORE_H
#define FROND_SESSION_STORE_H

#include "spitz_nand.h"

#include <QDateTime>
#include <QDir>
#include <QCoreApplication>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QList>
#include <QRandomGenerator>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QStorageInfo>
#include <QLockFile>
#include <QString>
#include <QStringList>
#include <QTemporaryDir>
#include <algorithm>
#include <filesystem>
#include <functional>
#include <zlib.h>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#ifdef _WIN32
#include "winshim/sys/file.h"
#else
#include <sys/file.h>
#include <sys/stat.h>
#endif
#include <optional>
#ifdef __linux__
#include <linux/fs.h>
#include <sys/ioctl.h>
#endif
#include <unistd.h>
#include "FirmwareInput.h"
#include "storage/Packed.h"
#include "zip/miniz.h"
#include "DanaView.h"
#include "DanaSession.h"

// Each machine is a folder: sessions/<name>/ holds <name>.frond, <name>.frond.settings.json,
// the lock, sd.frondsd / ms.frondms / ms.frondmsp, nand.frondnand, and <name>.frond.new until the first save.
namespace frondSessions {
constexpr quint32 magic = 0x19800819, newestVersion = 9, firstNamedVersion = 6;

// CLIE jog controls: hidden, left of the LCD or left of the keyboard. The names are saved and
// passed to the core's --jog-controls. On a CLIE without a keyboard, keyboard puts them beside
// the silkscreen and buttons.
enum class JogControls { hidden, screen, keyboard };
// Devices whose art has the jog side tab get the choice.
inline bool jogControlsShown(const DeviceFrontend5& frontend) { return frontend.sideTabWidth > 0; }
// A side tab and a silkscreen: no keyboard, so keyboard reads as beside the buttons.
inline bool jogBesideButtons(const DeviceFrontend5& frontend) {
    return frontend.sideTabWidth > 0 && frontend.silkscreenHeight > 0;
}
// The choice's label as the menus show it.
inline QString jogControlsLabel(JogControls jog, bool besideButtons) {
    return jog == JogControls::hidden ? QCoreApplication::translate("JogControls", "Hidden")
         : jog == JogControls::screen ? QCoreApplication::translate("JogControls", "Left of screen")
         : besideButtons ? QCoreApplication::translate("JogControls", "Beside the buttons")
                         : QCoreApplication::translate("JogControls", "Left of keyboard");
}
inline QString jogControlsName(JogControls jog) {
    return jog == JogControls::hidden ? QStringLiteral("hidden") : jog == JogControls::screen ? QStringLiteral("screen")
                                                                                               : QStringLiteral("keyboard");
}
// Settings saved before the choice only had showJogControls: shown was left of the LCD.
inline JogControls readJogControls(const QJsonObject& object) {
    const auto name = object.value("jogControls").toString();
    for (auto jog : {JogControls::hidden, JogControls::screen, JogControls::keyboard})
        if (name == jogControlsName(jog)) return jog;
    return object.value("showJogControls").toBool(true) ? JogControls::screen : JogControls::hidden;
}
// CLIE jog controls in landscape with the game controller: hidden, left of the left grip, or
// turned on their side under or over the screen. Saved as jogControlsLandscape and passed to the
// core's --jog-controls-landscape and display jog-landscape=.
enum class JogLandscape { hidden, beside, under, over };
// Devices that take the game controller get the choice.
inline bool jogLandscapeShown(const DeviceFrontend5& frontend) { return frontend.sideTabWidth > 0 && frontend.clieGamepad; }
inline QString jogLandscapeLabel(JogLandscape jog) {
    return jog == JogLandscape::hidden ? QCoreApplication::translate("JogControls", "Hidden")
         : jog == JogLandscape::beside ? QCoreApplication::translate("JogControls", "Left of controller")
         : jog == JogLandscape::under ? QCoreApplication::translate("JogControls", "Under screen")
                                      : QCoreApplication::translate("JogControls", "Over screen");
}
inline QString jogLandscapeName(JogLandscape jog) {
    return jog == JogLandscape::hidden ? QStringLiteral("hidden") : jog == JogLandscape::beside ? QStringLiteral("beside")
         : jog == JogLandscape::under ? QStringLiteral("under") : QStringLiteral("over");
}
inline JogLandscape readJogLandscape(const QJsonObject& object) {
    const auto name = object.value("jogControlsLandscape").toString();
    for (auto jog : {JogLandscape::hidden, JogLandscape::beside, JogLandscape::under, JogLandscape::over})
        if (name == jogLandscapeName(jog)) return jog;
    return JogLandscape::beside;
}

// Host preferences stay beside the guest file, including before its first save.
struct Preferences {
    int scale{4};  // quarter steps
    bool smooth{false}, audio{true}, fastAudio{false}, microphone{false};
    bool showKeyboard{true};
    // New machines put the jog controls left of the keyboard.
    JogControls jogControls{JogControls::keyboard};
    // Engine: Fast is the JIT (on the Zodiac its lean path), Exact the interpreter. Applies at next launch.
    bool fastEngine{false};
    // Uncapped speed instead of the device's Original speed; 68k devices also have an LCD contrast 0-100.
    int contrast{50};
    bool uncapped{false};
    // False until a contrast is chosen, so a session's own saved contrast stays.
    bool contrastSet{false};
    // Peripherals: off, pty, tcp:PORT, link:local or link:<connection id>; Bluetooth off or
    // socket:/abs. Not stored in the .frond.
    QString infrared{"off"}, serial{"off"}, usb{"off"}, bluetooth{"off"};
    // False for settings from before these were kept per machine: they take the old global
    // choices once, on the machine's next start.
    bool peripheralsSet{false};
    // The running bar is shown over the Palm; Hide bar turns it off for this machine.
    bool barShown{true};
    // Dana: what is on the USB host port, off, printer or wifi.
    QString usbPort{"off"};
    // Dana Wireless: the built-in Wi-Fi module's radio.
    bool wifiModule{true};
    // Psion Revo Plus: the Diamond Mako model (US locale) instead of the Revo Plus (UK).
    bool mako{false};
    frondDana::Preferences danaView;
    // ARM devices: a MIPS readout in the corner of the Palm.
    bool showMips{false};
    // Zodiac: rumble on game controllers, or a tag in the window without one.
    bool rumble{true};
    // Zodiac in Fast: the ROM takes each stick sample as it is (the core's --direct-stick).
    bool directStick{true};
    // CLIÉ: the game controller attached. Unset (gamepadSet false) leaves the session's state at start.
    bool gamepad{false}, gamepadSet{false};
    // CLIÉ with the game controller: the jog controls in landscape.
    JogLandscape jogLandscape{JogLandscape::beside};
    // Battery: max, level (batteryLevel) or host (the host's own); charging for max and level, on by default.
    QString batteryMode{"max"};
    int batteryLevel{100};
    bool batteryCharging{true};
    bool headphonesIn{false};
    // Speed multiplier of Original (1.5x, 2x, 3x, 4x, 8x) when uncapped is false; empty is Original.
    QString multiplier;
    // Zodiac: the games' music as the guest's own FM ("fm"), through the SoundFont file soundFont ("soundfont"), or
    // to the MIDI output port midiOutPort ("midi", a port name or "virtual"). Applied at start.
    QString musicOutput{"fm"};
    QString soundFont, midiOutPort;
    // Game controller buttons for the device's buttons (ControllerMap.h text); unset follows the device's defaults.
    bool controllerMapSet{false};
    QString controllerMap;
};
// The core's arguments for the Music output setting: none for FM, or for a choice with nothing picked.
inline QStringList musicArguments(const Preferences& prefs) {
    if (prefs.musicOutput == QLatin1String("soundfont") && !prefs.soundFont.isEmpty()) return {"--music-soundfont", prefs.soundFont};
    if (prefs.musicOutput == QLatin1String("midi") && !prefs.midiOutPort.isEmpty()) return {"--music-midi-out", prefs.midiOutPort};
    return {};
}
// Direct stick for the core: only with the Fast engine, where the core uses it. The caller checks for a Zodiac.
inline QStringList directStickArguments(const Preferences& prefs) {
    return prefs.fastEngine && prefs.directStick ? QStringList{QStringLiteral("--direct-stick")} : QStringList{};
}
// The speed setting as the core names it: original, 1.5x..8x or uncapped.
inline QString speedName(const Preferences& prefs) {
    return prefs.uncapped ? QStringLiteral("uncapped") : prefs.multiplier.isEmpty() ? QStringLiteral("original") : prefs.multiplier;
}
inline bool validMultiplier(const QString& name) {
    for (const char* known : {"1.5x", "2x", "3x", "4x", "8x"}) if (name == QLatin1String(known)) return true;
    return false;
}
// Takes a name from speedName; anything unknown is Original.
inline void setSpeed(Preferences* prefs, const QString& name) {
    prefs->uncapped = name == QLatin1String("uncapped");
    prefs->multiplier = validMultiplier(name) ? name : QString();
}
// The choices in order; the 68k Palms have no 8x (their Uncapped is the same speed).
inline QStringList speedChoices(bool m68k) {
    QStringList names{"original", "1.5x", "2x", "3x", "4x"};
    if (!m68k) names << "8x";
    return names << "uncapped";
}
inline QString speedLabel(const QString& name) {
    if (name == QLatin1String("original")) return QObject::tr("Original");
    if (name == QLatin1String("uncapped")) return QObject::tr("Uncapped");
    return name;
}
// What the core is given: the 68k runner refuses 8x, so there it is Uncapped.
inline QString speedForCore(const Preferences& prefs, bool m68k) {
    const auto name = speedName(prefs);
    return m68k && name == QLatin1String("8x") ? QStringLiteral("uncapped") : name;
}
inline QString preferencesPath(const QString& path) { return path + ".settings.json"; }
inline QString syncIdPath(const QString& path) { return path + ".sync-id"; }
inline bool readPreferences(const QString& path, Preferences* result) {
    QFile file(preferencesPath(path));
    if (!file.open(QIODevice::ReadOnly)) return false;
    const auto object = QJsonDocument::fromJson(file.readAll()).object();
    if (object.value("version").toInt() != 1 || !object.value("scale").isDouble() ||
        !object.value("smooth").isBool() || !object.value("audio").isBool() || !object.value("fastAudio").isBool()) return false;
    const auto scale = object.value("scale").toInt();
    if (scale < 4 || scale > 8) return false;
    *result = {scale, object.value("smooth").toBool(), object.value("audio").toBool(), object.value("fastAudio").toBool(), object.value("microphone").toBool(false),
               object.value("showKeyboard").toBool(true), readJogControls(object),
               object.value("engine").toString() == QLatin1String("fast"),
               std::clamp(object.value("contrast").toInt(50), 0, 100),
               object.value("speed").toString() == QLatin1String("uncapped"), object.contains("contrast")};
    // "speed" stays original or uncapped so earlier versions read a multiplier as Original.
    if (const auto name = object.value("speedMultiplier").toString(); validMultiplier(name) && !result->uncapped) result->multiplier = name;
    result->barShown = object.value("barShown").toBool(true);
    result->showMips = object.value("showMips").toBool(false);
    if (const auto mode = object.value("batteryMode").toString(); mode == "level" || mode == "host") result->batteryMode = mode;
    result->batteryLevel = std::clamp(object.value("batteryLevel").toInt(100), 0, 100);
    result->batteryCharging = object.value("batteryCharging").toBool(true);
    result->headphonesIn = object.value("headphonesIn").toBool(false);
    result->rumble = object.value("rumble").toBool(true);
    result->directStick = object.value("directStick").toBool(true);
    if (const auto music = object.value("musicOutput").toString(); music == "soundfont" || music == "midi") result->musicOutput = music;
    result->soundFont = object.value("soundFont").toString();
    result->midiOutPort = object.value("midiOutPort").toString();
    result->controllerMapSet = !object.value("controllerMap").toString().isEmpty();
    result->controllerMap = object.value("controllerMap").toString();
    result->gamepadSet = object.value("gamepad").isBool();
    result->gamepad = object.value("gamepad").toBool(false);
    result->jogLandscape = readJogLandscape(object);
    // Earlier machine settings only have the printer switch.
    const auto port = object.value("usbPort").toString();
    result->usbPort = port == "printer" || port == "wifi" ? port : object.value("usbPrinter").toBool(false) ? "printer" : "off";
    result->wifiModule = object.value("wifiModule").toBool(true);
    result->mako = object.value("psionModel").toString() == QLatin1String("mako");
    if (object.value("infrared").isString()) {
        result->infrared = object.value("infrared").toString();
        result->serial = object.value("serial").toString("off");
        result->usb = object.value("usb").toString("off");
        result->bluetooth = object.value("bluetooth").toString("off");
        result->peripheralsSet = true;
    }
    if (object.value("danaView").isObject()) frondDana::fromJson(object.value("danaView").toObject(), &result->danaView);
    return true;
}
// The caller holds the session lock, or has just reserved a new machine.
inline QString writePreferences(const QString& path, const Preferences& prefs) {
    QSaveFile file(preferencesPath(path));
    QJsonObject object{{"version", 1}, {"scale", std::clamp(prefs.scale, 4, 8)},
                             {"smooth", prefs.smooth}, {"audio", prefs.audio}, {"fastAudio", prefs.fastAudio}, {"microphone", prefs.microphone},
                             {"showKeyboard", prefs.showKeyboard}, {"jogControls", jogControlsName(prefs.jogControls)},
                             {"showJogControls", prefs.jogControls != JogControls::hidden},
                             {"jogControlsLandscape", jogLandscapeName(prefs.jogLandscape)},
                             {"engine", prefs.fastEngine ? "fast" : "exact"}, {"speed", prefs.uncapped ? "uncapped" : "original"}};
    if (!prefs.uncapped && validMultiplier(prefs.multiplier)) object.insert("speedMultiplier", prefs.multiplier);
    if (!prefs.barShown) object.insert("barShown", false);
    if (prefs.showMips) object.insert("showMips", true);
    if (prefs.batteryMode != "max") object.insert("batteryMode", prefs.batteryMode);
    if (prefs.batteryLevel != 100) object.insert("batteryLevel", std::clamp(prefs.batteryLevel, 0, 100));
    if (!prefs.batteryCharging) object.insert("batteryCharging", false);
    if (prefs.headphonesIn) object.insert("headphonesIn", true);
    if (!prefs.rumble) object.insert("rumble", false);
    if (!prefs.directStick) object.insert("directStick", false);
    if (prefs.musicOutput != "fm") object.insert("musicOutput", prefs.musicOutput);
    if (!prefs.soundFont.isEmpty()) object.insert("soundFont", prefs.soundFont);
    if (!prefs.midiOutPort.isEmpty()) object.insert("midiOutPort", prefs.midiOutPort);
    if (prefs.controllerMapSet) object.insert("controllerMap", prefs.controllerMap);
    if (prefs.gamepadSet) object.insert("gamepad", prefs.gamepad);
    if (prefs.usbPort != "off") object.insert("usbPort", prefs.usbPort);
    if (prefs.usbPort == "printer") object.insert("usbPrinter", true);
    if (!prefs.wifiModule) object.insert("wifiModule", false);
    if (prefs.mako) object.insert("psionModel", "mako");
    if (prefs.contrastSet) object.insert("contrast", std::clamp(prefs.contrast, 0, 100));
    if (prefs.peripheralsSet) {
        object.insert("infrared", prefs.infrared);
        object.insert("serial", prefs.serial);
        object.insert("usb", prefs.usb);
        object.insert("bluetooth", prefs.bluetooth);
    }
    object.insert("danaView", frondDana::json(prefs.danaView));
    const auto bytes = QJsonDocument(object).toJson(QJsonDocument::Compact);
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit())
        return QStringLiteral("Couldn't save the machine settings.");
    return {};
}

struct Header {
    bool readable{false};
    quint32 magic{0}, version{0};
    QString device;  // the fixed name; empty before version 6
};

inline Header readHeader(const QString& path) {
    Header header;
    const auto dana=frondDanaSession::inspect(path);
    if (dana.wrapped) {
        header.readable=true;
        if (dana.valid) { header.magic=magic; header.version=dana.version; header.device=dana.device; }
        return header;
    }
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return header;
    const auto bytes = file.read(8 + 32);
    header.readable = true;
    if (bytes.size() < 8) return header;
    auto at = [&](int i) {
        return quint32(uchar(bytes[i])) | (quint32(uchar(bytes[i + 1])) << 8) | (quint32(uchar(bytes[i + 2])) << 16) |
               (quint32(uchar(bytes[i + 3])) << 24);
    };
    header.magic = at(0); header.version = at(4);
    if (header.version >= firstNamedVersion && bytes.size() == 8 + 32)
        header.device = QString::fromLatin1(bytes.mid(8, 32).constData());  // stops at the first NUL
    return header;
}

// A session a version of Frond can open: right magic, a version with a device name, a device we run.
inline bool openable(const Header& header) {
    return header.readable && header.magic == magic && header.version >= firstNamedVersion &&
           header.version <= newestVersion &&
           frondFirmware::deviceFromId(header.device) != frondFirmware::Device::automatic;
}

// Why a picked file can't be imported; empty when it can.
inline QString importError(const Header& header) {
    if (!header.readable) return QStringLiteral("Couldn't read that file.");
    if (header.magic != magic) return QStringLiteral("That isn't a Frond session.");
    if (header.version > newestVersion) return QStringLiteral("That session is from a newer Frond.");
    if (header.version < firstNamedVersion) return QStringLiteral("That session is from an older Frond and can't be opened.");
    const auto device = frondFirmware::deviceFromId(header.device);
    if (device == frondFirmware::Device::automatic)
        return QStringLiteral("That session is for a device Frond can't run here yet.");
    return {};
}

inline quint32 le32(const QByteArray& bytes, int i) {
    return quint32(uchar(bytes[i])) | (quint32(uchar(bytes[i + 1])) << 8) |
           (quint32(uchar(bytes[i + 2])) << 16) | (quint32(uchar(bytes[i + 3])) << 24);
}
inline quint64 le64(const QByteArray& bytes, int i) {
    return quint64(le32(bytes, i)) | (quint64(le32(bytes, i + 4)) << 32);
}

// A classic stick's v2 .frondms header (FRONDMS version 2): its physical size (pages x 521) from
// the payload and side region sizes, or 0 when they aren't one of the 4 to 128 MB layouts. The
// payload is the user blocks (496 a segment of 512, 2 fewer in segment 0); the side region holds
// the 2 boot blocks, 9 extra bytes a page, a u32 a block and the spare blocks.
inline quint64 classicV2Physical(const QByteArray& hdr) {
    const quint64 payload = le64(hdr, 16), side = le64(hdr, 48);
    for (const auto& [b, p] : {std::pair<quint64, quint64>{512, 16}, {1024, 16}, {1024, 32}, {2048, 32}, {4096, 32}, {8192, 32}}) {
        const quint64 user = b / 512 * 496 - 2, block = p * 512;
        if (payload == user * block && side == 2 * block + 9 * b * p + 4 * b + (b - 2 - user) * block) return b * p * 521;
    }
    return 0;
}
// The stored bytes of a v2 card file: the payload, then the side region from the next MiB.
inline quint64 storedBytesV2(const QByteArray& hdr) {
    const quint64 payload = le64(hdr, 16), side = le64(hdr, 48);
    return side ? ((payload + (1u << 20) - 1) >> 20 << 20) + side : payload;
}

inline constexpr auto zaurusCf = "microdrive.img";
inline constexpr auto zaurusCfId = "microdrive.id";
inline constexpr auto zaurusCfCommit = "microdrive.commit";
inline constexpr auto zaurusCfPendingId = ".microdrive.id.pending";
inline constexpr auto zaurusNand = "zaurus-nand.bin";
inline constexpr auto zaurusProm = "zaurus-prom.bin";
inline constexpr auto zaurusExternalCf = "cf.frondcf";
inline constexpr auto zaurusExternalCfSlot = "cf-slot.json";

inline bool zaurusFileName(const QString& name) {
    return name == zaurusCf || name == zaurusCfId || name == zaurusCfCommit || name == zaurusNand || name == zaurusProm ||
           name == zaurusExternalCf || name == zaurusExternalCfSlot;
}

inline bool validZaurusNand(QFile& nand, frondFirmware::Device device) {
    constexpr int blocks = 1024, headerBytes = 16;
    const bool small = device == frondFirmware::Device::zaurus;
    const qint64 rawBytes = small ? spitzNandRawSize : spitzLargeNandRawSize;
    const qint64 backupBytes = small ? spitzNandDbkSize : spitzLargeNandDbkSize;
    if (!nand.open(QIODevice::ReadOnly) || (nand.size() != rawBytes && nand.size() != backupBytes)) return false;
    if (!small) {
        const size_t prefixSize = spitzNandBootPrefixSize(nand.size());
        const auto prefix = nand.read(prefixSize);
        SpitzNandInfo info;
        if (!spitzReadNandInfoFromPrefix(reinterpret_cast<const uint8_t*>(prefix.constData()), prefix.size(),
                                        nand.size(), info) || int(spitzNandDevice(info.model)) != int(device)) return false;
    }
    if (nand.size() == rawBytes) return true;
    const int blockBytes = rawBytes / blocks;
    const int mainBytes = blockBytes / 33 * 32;
    if (!nand.seek(0)) return false;
    const auto header = nand.read(headerBytes);
    if (header.size() != headerBytes || !header.startsWith("[I]JFFS2TOP:") ||
        le32(header, 12) != (small ? 0x6a0000u : 0x680000u)) return false;
    for (int block = 0; block < blocks; ++block) {
        if (!nand.seek(headerBytes + qint64(block) * (headerBytes + blockBytes))) return false;
        const auto record = nand.read(8);
        if (record.size() != 8 || le32(record, 0) != quint32(block * mainBytes)) return false;
        const auto tag = QByteArrayView(record).sliced(4);
        if (tag != "[GL]" && tag != "[GP]" && tag != "[E] ") return false;
    }
    return true;
}

inline QString checkZaurusCompanions(const QString& dir, bool saved,
                                     frondFirmware::Device device = frondFirmware::Device::zaurus) {
    const auto plainFile = [](const QFileInfo& file) { return file.isFile() && !file.isSymLink(); };
    for (const auto* name : {zaurusCf, zaurusCfId, zaurusCfCommit, zaurusNand, zaurusProm, zaurusExternalCf, zaurusExternalCfSlot}) {
        const QFileInfo file(dir + '/' + name);
        if ((file.exists() || file.isSymLink()) && !plainFile(file))
            return QStringLiteral("That Zaurus machine has an invalid storage file.");
    }
    const QFileInfo cf(dir + '/' + zaurusCf);
    const bool hasMicrodrive = frondFirmware::hasZaurusMicrodrive(device);
    if (hasMicrodrive && (!plainFile(cf) || cf.size() < 512 || cf.size() % 512 || cf.size() > (1ll << 37)))
        return QStringLiteral("The Zaurus machine's internal CF image is missing or invalid.");
    QFile nand(dir + '/' + zaurusNand);
    if (nand.exists() ? !validZaurusNand(nand, device) : !saved)
        return QStringLiteral("The Zaurus machine's NAND backup is missing or invalid.");
    const QFileInfo prom(dir + '/' + zaurusProm);
    if (prom.exists() && prom.size() != 8ll * 1024 * 1024)
        return QStringLiteral("The Zaurus machine's boot PROM is invalid.");
    const auto validId = [](const QString& name) {
        QFile file(name);
        if (!file.open(QIODevice::ReadOnly) || file.size() != 32) return false;
        const auto bytes = file.readAll();
        return bytes.size() == 32 && QByteArray::fromHex(bytes).toHex() == bytes;
    };
    const auto id = dir + '/' + zaurusCfId, commit = dir + '/' + zaurusCfCommit;
    if (!hasMicrodrive && (cf.exists() || QFileInfo::exists(id) || QFileInfo::exists(commit)))
        return QStringLiteral("The SL-C1000 has no internal CF.");
    if (hasMicrodrive && saved && !QFileInfo::exists(id))
        return QStringLiteral("Open this Zaurus machine and save it once before copying it.");
    if ((QFileInfo::exists(id) && !validId(id)) || (QFileInfo::exists(commit) && !validId(commit)))
        return QStringLiteral("The Zaurus machine's internal CF identity is invalid.");
    const auto journals = QDir(dir).entryList({"microdrive.journal-*"}, QDir::Files | QDir::System | QDir::Hidden);
    for (const auto& name : journals) {
        const auto id = name.mid(int(sizeof("microdrive.journal-") - 1)).toLatin1();
        if (id.size() == 32 && QByteArray::fromHex(id).toHex() == id)
            return QStringLiteral("Open this Zaurus machine once to finish its internal CF save.");
    }
    return {};
}

inline bool classicV2(const QByteArray& hdr) { return hdr.left(8) == QByteArray("FRONDMS\0", 8) && le32(hdr, 8) == 2; }

// Header, size and magic of each v7, v8 or v9 sibling. A stub shorter than the TOC is no media.
// v8 and v9 descriptors are 100 bytes and end with the content generation, which a v2 card or
// NAND file header must match; v7 descriptors are 92 bytes and go with a v1 .frondsd. With `swap` (slot.json
// says the slot changed since the save) each card file only has to be a good card on its own;
// nand.frondnand (v9, kind 4) is checked against its descriptor either way.
inline QString checkImportedSiblings(const QString& dir, const QString& frond, bool swap = false, bool cfSwap = false, bool packedNand = false) {
    const auto mismatch = QStringLiteral("That session's card files don't match.");
    QFile file(frond);
    if (!file.open(QIODevice::ReadOnly)) return QStringLiteral("Couldn't read that file.");
    const auto head = file.read(8 + 32);
    if (head.size() < 8) return QStringLiteral("Couldn't read that file.");
    const bool zaurus = head.size() == 40 && frondFirmware::isZaurus(
        frondFirmware::deviceFromId(QString::fromLatin1(head.mid(8).constData())));
    if (QFileInfo::exists(dir + '/' + zaurusExternalCf) && !zaurus) return mismatch;
    const auto version = le32(head, 4);
    if (version != 7 && version != 8 && version != 9) return {};
    const int descSize = version == 7 ? 92 : 100;
    struct Card {
        quint32 kind;
        quint64 physical;
        quint64 generation;
    };
    QList<Card> cards;
    std::optional<Card> nand;
    const auto toc = file.read(52);
    if (toc.size() == 52) {
        const auto mediaCount = le32(toc, 48);
        const qint64 descBytes = qint64(mediaCount) * descSize;
        if (mediaCount && (descBytes / descSize != qint64(mediaCount) || file.size() < qint64(8 + 32 + 52) + descBytes))
            return mismatch;
        for (quint32 i = 0; i < mediaCount; ++i) {
            const auto desc = file.read(descSize);
            if (desc.size() != descSize) return mismatch;
            const auto kind = le32(desc, 0);
            const auto name = QString::fromLatin1(desc.mid(4, 32).constData());
            const auto logical = le64(desc, 76);
            const auto physical = le64(desc, 84);
            const quint64 generation = descSize == 100 ? le64(desc, 92) : 0;
            if (kind == 1 || kind == 5 || kind == 6) {
                if ((kind == 6 && (!zaurus || version != 9)) ||
                    name != QLatin1String(kind == 1 ? "sd.frondsd" : kind == 5 ? "sd2.frondsd" : zaurusExternalCf) ||
                    logical != physical || physical < 512 || physical % 512 || (kind == 6 && physical > (2ull << 30)))
                    return mismatch;
            } else if (kind == 3) {
                // Memory Stick Pro: flat sectors in an SD-style file, 256 MB to 2 GB (1886 MiB).
                bool known = false;
                for (quint64 mib : {256, 512, 1024, 1886}) known |= logical == mib << 20;
                if (name != QLatin1String("ms.frondmsp") || logical != physical || !known) return mismatch;
            } else if (kind == 2) {
                // Classic sticks of 4 to 128 MB; each MB is 2048 pages of 512 + 9 bytes.
                bool known = false;
                for (quint64 mb : {4, 8, 16, 32, 64, 128}) known |= logical == mb << 20 && physical == mb * 2048 * 521;
                if (name != QLatin1String("ms.frondms") || !known) return mismatch;
            } else if (kind == 4 && version == 9) {
                // Internal NAND: 528-byte units of 512 main and 16 spare bytes, up to 256 MiB.
                if (nand || name != QLatin1String("nand.frondnand") || !physical || physical % 528 ||
                    physical > (quint64(256) << 20) || logical != physical / 33 * 32)
                    return mismatch;
                nand = Card{kind, physical, generation};
                continue;
            } else {
                return mismatch;
            }
            cards.append({kind, physical, generation});
        }
    }
    if (swap) {
        // The cards are whatever files are there, described by their own headers.
        cards.removeIf([](const Card& card) { return card.kind != 6; });
        for (quint32 kind : {1u, 2u, 3u, 5u}) {
            QFile card(dir + (kind == 1 ? "/sd.frondsd" : kind == 2 ? "/ms.frondms" : kind == 5 ? "/sd2.frondsd" : "/ms.frondmsp"));
            if (!card.exists()) continue;
            if (!card.open(QIODevice::ReadOnly)) return mismatch;
            const auto hdr = card.read(64);
            if (hdr.size() != 64) return mismatch;
            if (kind == 2 && classicV2(hdr)) cards.append({kind, classicV2Physical(hdr), le64(hdr, 28)});
            else if (kind == 2) cards.append({kind, quint64(card.size() - 64), le64(hdr, 32)});
            else cards.append({kind, le64(hdr, 16), le32(hdr, 8) == 2 ? le64(hdr, 28) : 0});
        }
    }
    if (zaurus && cfSwap) {
        cards.removeIf([](const Card& card) { return card.kind == 6; });
        QFile cf(dir + '/' + zaurusExternalCf);
        if (cf.exists()) {
            if (!cf.open(QIODevice::ReadOnly)) return mismatch;
            const auto hdr = cf.read(64);
            if (hdr.size() != 64 || le32(hdr, 8) != 2) return mismatch;
            cards.append({6, le64(hdr, 16), le64(hdr, 28)});
        }
    }
    bool expectSd = false, expectSd2 = false, expectMs = false, expectPro = false, expectCf = false;
    for (const auto& card : cards) {
        if (card.kind == 1 || card.kind == 3 || card.kind == 5 || card.kind == 6) {
            auto& expect = card.kind == 1 ? expectSd : card.kind == 5 ? expectSd2 : card.kind == 6 ? expectCf : expectPro;
            if (expect) return mismatch;
            expect = true;
            const auto path = dir + '/' + (card.kind == 1 ? "sd.frondsd" : card.kind == 5 ? "sd2.frondsd"
                                          : card.kind == 6 ? zaurusExternalCf : "ms.frondmsp");
            QFile sd(path);
            if (!sd.open(QIODevice::ReadOnly)) return mismatch;
            const auto hdr = sd.read(64);
            if (hdr.size() != 64 || hdr.left(8) != QByteArray("FRONDSD\0", 8)) return mismatch;
            const auto sdVersion = le32(hdr, 8);
            if ((sdVersion != 1 && sdVersion != 2) || (card.kind == 6 && sdVersion != 2) || le32(hdr, 12) != 512)
                return mismatch;
            const auto payload = le64(hdr, 16);
            if (payload < 512 || payload % 512 || payload != card.physical ||
                (card.kind == 6 && payload > (2ull << 30))) return mismatch;
            if (sdVersion == 1) {
                if (card.generation || quint64(sd.size()) != 64 + payload) return mismatch;
                for (int i = 28; i < 64; ++i)
                    if (hdr[i]) return mismatch;
            } else {
                // v2: generation, table offset and 1 MiB chunks, one CRC each after the payload.
                const quint64 chunks = (payload + (1u << 20) - 1) >> 20;
                if (le64(hdr, 28) != card.generation || le64(hdr, 36) != 64 + payload ||
                    le32(hdr, 44) != (1u << 20) || quint64(sd.size()) != 64 + payload + 4 * chunks)
                    return mismatch;
                for (int i = 48; i < 64; ++i)
                    if (hdr[i]) return mismatch;
                if (card.kind == 6) {
                    sd.close();
                    frondSdFile::Info info;
                    if (!frondStorage::verify(std::filesystem::u8path(path.toUtf8().constData()), info).ok) return mismatch;
                }
            }
        } else {
            if (expectMs) return mismatch;
            expectMs = true;
            QFile ms(dir + "/ms.frondms");
            if (!ms.open(QIODevice::ReadOnly)) return mismatch;
            const auto hdr = ms.read(64);
            if (hdr.size() != 64 || hdr.left(8) != QByteArray("FRONDMS\0", 8)) return mismatch;
            if (classicV2(hdr)) {
                // v2: logical blocks, then the side region; generation, table and 1 MiB chunks as SD.
                const quint64 stored = storedBytesV2(hdr), chunks = (stored + (1u << 20) - 1) >> 20;
                if (le32(hdr, 12) != 512 || !classicV2Physical(hdr) || classicV2Physical(hdr) != card.physical ||
                    le64(hdr, 28) != card.generation || le64(hdr, 36) != 64 + stored || le32(hdr, 44) != (1u << 20) ||
                    quint64(ms.size()) != 64 + stored + 4 * chunks)
                    return mismatch;
                for (int i = 56; i < 64; ++i)
                    if (hdr[i]) return mismatch;
                continue;
            }
            // Blocks and pages per block of the 4 to 128 MB sticks, then the change counter (0249).
            const quint64 blocks = le32(hdr, 12), pages = le32(hdr, 16);
            bool shape = false;
            for (const auto& [b, p] : {std::pair<quint64, quint64>{512, 16}, {1024, 16}, {1024, 32}, {2048, 32}, {4096, 32}, {8192, 32}})
                shape |= blocks == b && pages == p;
            if (le32(hdr, 8) != 1 || !shape || blocks * pages * 521 != card.physical || le32(hdr, 20) != 512 ||
                le32(hdr, 24) != 9 || le64(hdr, 32) != card.generation)
                return mismatch;
            for (int i = 40; i < 64; ++i)
                if (hdr[i]) return mismatch;
            if (quint64(ms.size()) != 64 + card.physical) return mismatch;
        }
    }
    if (!expectCf && QFileInfo::exists(dir + '/' + zaurusExternalCf)) return mismatch;
    if (!expectSd && QFileInfo::exists(dir + "/sd.frondsd")) return mismatch;
    if (!expectSd2 && QFileInfo::exists(dir + "/sd2.frondsd")) return mismatch;
    if (!expectMs && QFileInfo::exists(dir + "/ms.frondms")) return mismatch;
    if (!expectPro && QFileInfo::exists(dir + "/ms.frondmsp")) return mismatch;
    if (expectMs && expectPro) return mismatch;
    if (nand && packedNand && QFileInfo(dir + "/nand.frondnand.gz").isFile()) return {};
    if (nand) {
        // v2 only: main bytes, then the spare bytes from the next MiB, one CRC a MiB of both.
        QFile file(dir + "/nand.frondnand");
        if (!file.open(QIODevice::ReadOnly)) return mismatch;
        const auto hdr = file.read(64);
        if (hdr.size() != 64 || hdr.left(8) != QByteArray("FRONDNA\0", 8)) return mismatch;
        const quint64 payload = le64(hdr, 16), side = le64(hdr, 48);
        const quint64 stored = storedBytesV2(hdr), chunks = (stored + (1u << 20) - 1) >> 20;
        if (le32(hdr, 8) != 2 || le32(hdr, 12) != 512 || payload != nand->physical / 33 * 32 || side * 32 != payload ||
            le64(hdr, 28) != nand->generation || le64(hdr, 36) != 64 + stored || le32(hdr, 44) != (1u << 20) ||
            quint64(file.size()) != 64 + stored + 4 * chunks)
            return mismatch;
        for (int i = 56; i < 64; ++i)
            if (hdr[i]) return mismatch;
        file.close();
        // Every CRC, as the core's load checks them.
        frondSdFile::Info info;
        if (!frondStorage::verify(std::filesystem::path((dir + "/nand.frondnand").toStdString()), info).ok) return mismatch;
    } else if (QFileInfo::exists(dir + "/nand.frondnand")) {
        return mismatch;
    }
    return {};
}

struct Info {
    QString name, path;    // path is the .frond file, saved or not
    QString device;        // the fixed name; empty for one that can't be opened
    bool saved{false}, old{false};
    QDateTime when;        // the save time, or when it was created
    qint64 size{0};
};

inline QString cleanName(QString name) {
    name = name.trimmed();
    name.replace('/', '-').replace(QChar(0), '-');
    while (name.startsWith('.')) name.remove(0, 1);
    return name.trimmed();
}
inline bool ignoredName(const QString& name) {
    return name.contains(".frond.tmp-") || name.contains(".frondsd.tmp-") ||
           name.contains(".frondms.tmp-") || name.contains(".frondsd.journal-") ||
           name.contains(".frondmsp.journal-") || name.contains(".frondms.journal-") || name.contains(".frondnand.tmp-") ||
           name.contains(".frondnand.journal-") || name.contains(".frondcf.journal-") || name.contains(".frondcf.tmp-") ||
           name.contains(".gen-") || name == zaurusCfPendingId ||
           name.startsWith("microdrive.journal-") || name.startsWith(".microdrive.journal-") ||
           name.startsWith(".dup-");
}
inline bool packableName(const QString& name) {
    if (ignoredName(name) || name.contains('/')) return false;
    return name == "sd.frondsd" || name == "sd2.frondsd" || name == "ms.frondms" || name == "ms.frondmsp" || name == "nand.frondnand" ||
           name == "nand.frondnand.gz" || name == "slot.json" || name == "slot2.json" ||
           name.endsWith(".frond.settings.json") ||
           (name.endsWith(".frond") && !name.endsWith(".frond.new"));
}
inline bool tempName(const QString& name) {
    return name.contains(".frond.tmp-") || name.contains(".frondsd.tmp-") || name.contains(".frondms.tmp-") ||
           name.contains(".frondnand.tmp-") || name.contains(".frondcf.tmp-") ||
           (name.startsWith(".gen-") && name.contains("-tmp-"));
}
// Files Frond keeps in a machine folder, saved or working.
inline bool machineFileName(const QString& name) {
    return zaurusFileName(name) || packableName(name) || ignoredName(name) || name.endsWith(".frond.lock") || name.endsWith(".frond.new") ||
           name.endsWith(".frond.work") || name.endsWith(".frond.core");
}
inline QString packableDestName(const QString& name, const QString& sessionName) {
    if (name.endsWith(".frond.settings.json")) return sessionName + ".frond.settings.json";
    if (name.endsWith(".frond")) return sessionName + ".frond";
    return name;
}
inline QString machineDir(const QString& folder, const QString& name) { return folder + '/' + name; }
inline QString filePath(const QString& folder, const QString& name) { return machineDir(folder, name) + '/' + name + ".frond"; }
inline QString markerPath(const QString& path) { return path + ".new"; }
inline QString machineDirOf(const QString& path) { return QFileInfo(path).absolutePath(); }
inline QString machineNameOf(const QString& path) { return QFileInfo(machineDirOf(path)).fileName(); }

inline QString sessionFrondIn(const QString& dir) {
    const auto named = dir + '/' + QFileInfo(dir).fileName() + ".frond";
    if (QFileInfo::exists(named) || QFileInfo::exists(markerPath(named))) return named;
    const auto android = dir + "/session.frond";
    if (QFileInfo::exists(android)) return android;
    QString found;
    int count = 0;
    for (const auto& entry : QDir(dir).entryInfoList(QDir::Files)) {
        if (!packableName(entry.fileName()) || !entry.fileName().endsWith(".frond")) continue;
        found = entry.absoluteFilePath();
        ++count;
    }
    return count == 1 ? found : named;
}

inline bool taken(const QString& folder, const QString& name) {
    if (QFileInfo(machineDir(folder, name)).isDir()) return true;
    const auto loose = folder + '/' + name + ".frond";
    return QFileInfo::exists(loose) || QFileInfo::exists(markerPath(loose)) || QFileInfo::exists(preferencesPath(loose));
}

// "Palm TX", then "Palm TX 2" and so on.
inline QString freeName(const QString& folder, const QString& base) {
    if (!taken(folder, base)) return base;
    int n = 2;
    while (taken(folder, base + ' ' + QString::number(n))) n++;
    return base + ' ' + QString::number(n);
}

inline qint64 packableSize(const QString& dir) {
    qint64 n = 0;
    for (const auto& entry : QDir(dir).entryInfoList(QDir::Files))
        if (packableName(entry.fileName()) || zaurusFileName(entry.fileName())) n += entry.size();
    return n;
}

inline QString resolveFrond(const QString& path) {
    if (QFileInfo(path).isDir()) return sessionFrondIn(path);
    return path;
}

inline Info describe(const QString& path) {
    Info info;
    const auto frond = resolveFrond(path);
    info.path = frond;
    info.name = QFileInfo(frond).completeBaseName();
    const auto parent = machineDirOf(frond);
    const auto parentName = QFileInfo(parent).fileName();
    if (QFileInfo(frond).fileName() == parentName + ".frond" || QFileInfo(frond).fileName() == "session.frond")
        info.name = parentName;
    QFileInfo file(frond);
    if (file.isFile()) {
        const auto header = readHeader(frond);
        info.saved = true; info.when = file.lastModified(); info.size = packableSize(machineDirOf(frond));
        info.old = !openable(header);
        if (!info.old) info.device = header.device;
        return info;
    }
    QFile marker(markerPath(frond));
    if (marker.open(QIODevice::ReadOnly)) {
        info.device = QString::fromUtf8(marker.readAll()).trimmed();
        info.when = QFileInfo(marker).lastModified();
    }
    info.old = frondFirmware::deviceFromId(info.device) == frondFirmware::Device::automatic;
    if (info.old) info.device.clear();
    return info;
}

// A core run with --save-on-disconnect holds <session>.core locked with flock for its whole run.
// It outlives a Frond that died while it saves, so the session's QLockFile alone isn't enough.
inline QString corePath(const QString& frond) { return frond + ".core"; }
inline bool coreRunning(const QString& frond) {
    const int fd = ::open(QFile::encodeName(corePath(frond)).constData(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    const bool held = ::flock(fd, LOCK_EX | LOCK_NB) != 0 && errno == EWOULDBLOCK;
    ::close(fd);
    return held;
}
// Takes a session's lock only when no core still runs it.
inline bool tryLockSession(QLockFile& lock, const QString& frond) {
    if (!lock.tryLock()) return false;
    if (!coreRunning(frond)) return true;
    lock.unlock();
    return false;
}

inline bool inUse(const QString& path) {
    const auto frond = resolveFrond(path);
    QLockFile lock(frond + ".lock");
    lock.setStaleLockTime(0);
    if (!tryLockSession(lock, frond)) return true;
    lock.unlock();
    return false;
}

// Deletes save temps that no running save owns: only in folders nobody has open, and only old ones.
inline void removeStaleTemps(const QString& dir) {
    if (inUse(sessionFrondIn(dir))) return;
    const auto cutoff = QDateTime::currentDateTime().addSecs(-10 * 60);
    for (const auto& entry : QDir(dir).entryInfoList(QDir::Files | QDir::Hidden | QDir::System))
        if (tempName(entry.fileName()) && entry.lastModified() < cutoff) QFile::remove(entry.absoluteFilePath());
}

inline QString workPath(const QString& path) { return path + ".work"; }

// A folder an outside session runs from is marked with <name>.frond.work until its first save.
// The marker is touched once the core has copied the cards in, so a card file newer than the
// marker holds the guest's writes.
inline void touchWork(const QString& frond) {
    QFile work(workPath(frond));
    if (work.open(QIODevice::ReadWrite)) work.setFileTime(QDateTime::currentDateTime(), QFileDevice::FileModificationTime);
}

// If Frond stopped before the first save, the folder goes once it is 10 minutes old, nobody
// has it open and its cards are still the copies. One whose cards changed stays and is listed,
// so it can be opened or deleted. True when it was removed.
inline bool removeStaleWork(const QString& frond) {
    const QFileInfo work(workPath(frond));
    if (!work.isFile()) return false;
    if (inUse(frond)) return false;
    if (QFileInfo(frond).isFile()) {
        QFile::remove(work.absoluteFilePath());
        return false;
    }
    if (work.lastModified() >= QDateTime::currentDateTime().addSecs(-10 * 60)) return false;
    const auto dir = machineDirOf(frond);
    QDir folder(dir);
    const QStringList markers{work.fileName(), QFileInfo(markerPath(frond)).fileName(),
                              QFileInfo(preferencesPath(frond)).fileName(), QFileInfo(frond).fileName() + ".lock",
                              QFileInfo(corePath(frond)).fileName(), QFileInfo(syncIdPath(frond)).fileName()};
    for (const auto& entry : folder.entryInfoList(QDir::Files | QDir::Hidden | QDir::System))
        if (!markers.contains(entry.fileName()) && entry.lastModified() > work.lastModified()) return false;
    QFile::remove(markerPath(frond));
    QFile::remove(preferencesPath(frond));
    QFile::remove(syncIdPath(frond));
    QFile::remove(work.absoluteFilePath());
    for (const auto& entry : folder.entryInfoList(QDir::Files | QDir::Hidden | QDir::System))
        if (machineFileName(entry.fileName())) QFile::remove(entry.absoluteFilePath());
    QDir().rmdir(dir);
    return true;
}

inline bool moveInto(const QString& from, const QString& to) {
    if (!QFileInfo::exists(from)) return true;
    if (QFileInfo::exists(to)) return true;
    return QFile::rename(from, to);
}

// Loose sessions/<name>.frond (and .new / .settings.json / .lock) become sessions/<name>/.
inline void migrateLoose(const QString& folder) {
    QDir dir(folder);
    QStringList stems;
    for (const auto& entry : dir.entryInfoList(QDir::Files)) {
        const auto name = entry.fileName();
        if (ignoredName(name)) continue;
        QString stem;
        if (name.endsWith(".frond.new")) stem = name.chopped(int(sizeof(".frond.new") - 1));
        else if (name.endsWith(".frond.settings.json")) stem = name.chopped(int(sizeof(".frond.settings.json") - 1));
        else if (name.endsWith(".frond.lock")) stem = name.chopped(int(sizeof(".frond.lock") - 1));
        else if (name.endsWith(".frond")) stem = name.chopped(int(sizeof(".frond") - 1));
        else continue;
        if (stem.isEmpty() || stems.contains(stem)) continue;
        stems << stem;
    }
    for (const auto& stem : stems) {
        const auto loose = folder + '/' + stem + ".frond";
        if (inUse(loose)) continue;
        const auto dest = machineDir(folder, stem);
        if (QFileInfo(dest).isFile()) continue;
        if (!QDir().mkpath(dest)) continue;
        moveInto(loose, dest + '/' + stem + ".frond");
        moveInto(markerPath(loose), dest + '/' + stem + ".frond.new");
        moveInto(preferencesPath(loose), dest + '/' + stem + ".frond.settings.json");
        moveInto(syncIdPath(loose), dest + '/' + stem + ".frond.sync-id");
        moveInto(loose + ".lock", dest + '/' + stem + ".frond.lock");
    }
}

// Removes hidden copy folders left by a crashed duplicate: not locked, and untouched for ten minutes.
inline void removeStaleCopies(const QString& folder) {
    for (const auto& entry : QDir(folder).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden)) {
        if (!entry.fileName().startsWith(".dup-")) continue;
        QLockFile lock(entry.absoluteFilePath() + ".lock");
        lock.setStaleLockTime(0);
        if (!lock.tryLock()) continue;
        QDateTime newest = entry.lastModified();
        for (const auto& child : QDir(entry.absoluteFilePath()).entryInfoList(QDir::Files | QDir::Hidden))
            newest = std::max(newest, child.lastModified());
        if (newest.secsTo(QDateTime::currentDateTime()) > 600) QDir(entry.absoluteFilePath()).removeRecursively();
        lock.unlock();
        if (!QFileInfo::exists(entry.absoluteFilePath())) QFile::remove(entry.absoluteFilePath() + ".lock");
    }
}

// Newest first.
inline QList<Info> list(const QString& folder) {
    migrateLoose(folder);
    removeStaleCopies(folder);
    QList<Info> sessions;
    for (const auto& entry : QDir(folder).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        if (ignoredName(entry.fileName())) continue;
        const auto frond = sessionFrondIn(entry.absoluteFilePath());
        if (!QFileInfo::exists(frond) && !QFileInfo::exists(markerPath(frond))) continue;
        removeStaleTemps(entry.absoluteFilePath());
        if (removeStaleWork(frond)) continue;
        sessions << describe(frond);
    }
    std::stable_sort(sessions.begin(), sessions.end(), [](const Info& a, const Info& b) { return a.when > b.when; });
    return sessions;
}

// A session that has not been saved yet. Returns false if the marker couldn't be written or already exists.
inline bool create(const QString& folder, const QString& name, const QString& deviceId) {
    const auto dir = machineDir(folder, name);
    if (!QDir().mkpath(dir)) return false;
    QFile marker(markerPath(filePath(folder, name)));
    if (!marker.open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
        QDir().rmdir(dir);
        return false;
    }
    return marker.write(deviceId.toUtf8()) >= 0;
}

// Takes the first free name starting at 'base' by writing its marker. Returns the name, or empty on failure.
inline QString reserve(const QString& folder, const QString& base, const QString& deviceId) {
    for (int tries = 0; tries < 100; tries++) {
        const auto name = freeName(folder, base);
        if (create(folder, name, deviceId)) return name;
        if (!QDir().mkpath(folder)) return {};
    }
    return {};
}

// The content generation of the file-backed card a v8 or v9 .frond describes, or 0 for none.
// `kind` gets the descriptor's kind, 1 for SD, 2 for a classic stick or 3 for Pro. With `nand`
// it's the v9 internal NAND's (kind 4) instead, and with `second` the Zodiac's second SD (kind 5).
inline quint64 sdGenerationOf(const QString& frond, quint32* kind = nullptr, bool nand = false, bool second = false, bool cf = false) {
    QFile file(frond);
    if (!file.open(QIODevice::ReadOnly)) return 0;
    const auto head = file.read(8 + 32 + 52);
    if (head.size() != 8 + 32 + 52 || (le32(head, 4) != 8 && le32(head, 4) != 9)) return 0;
    const auto count = le32(head, 88);
    for (quint32 i = 0; i < count && i < 6; ++i) {
        const auto desc = file.read(100);
        if (desc.size() != 100) return 0;
        const auto found = le32(desc, 0);
        if (cf ? found == 6 : second ? found == 5 : nand ? found == 4 : found == 1 || found == 2 || found == 3) {
            if (kind) *kind = found;
            return le64(desc, 92);
        }
    }
    return 0;
}

// A save the core didn't finish leaves sd.frondsd behind the .frond: the card it describes is
// sd.frondsd.journal-<G>.full, or sd.frondsd one generation behind plus sd.frondsd.journal-<G>.
// Copies settle it as a load would, so they hold a plain sd.frondsd at G. Both empty when
// sd.frondsd is right as it is, or nothing can settle it. `frond` is the session file in `dir`.
// A Memory Stick Pro or a v2 classic stick works the same way with ms.frondmsp or ms.frondms;
// `sibling` names the card file. With `nand` it's the same for a v9 nand.frondnand.
struct SdSettle {
    QString full, journal, sibling{QStringLiteral("sd.frondsd")};
};
inline SdSettle sdSettleOf(const QString& dir, const QString& frond, bool nand = false, bool second = false, bool cf = false) {
    quint32 kind = 1;
    const auto want = sdGenerationOf(frond, &kind, nand, second, cf);
    const QString sibling = cf ? QLatin1String(zaurusExternalCf) : nand ? QStringLiteral("nand.frondnand")
                          : second ? QStringLiteral("sd2.frondsd") : kind == 3 ? QStringLiteral("ms.frondmsp")
                                  : kind == 2 ? QStringLiteral("ms.frondms") : QStringLiteral("sd.frondsd");
    if (!want) return {{}, {}, sibling};
    QFile sd(dir + '/' + sibling);
    QByteArray hdr;
    if (sd.open(QIODevice::ReadOnly)) hdr = sd.read(64);
    const bool v2 = hdr.size() == 64 &&
                    (hdr.left(8) == QByteArray("FRONDSD\0", 8) || hdr.left(8) == QByteArray("FRONDMS\0", 8) ||
                     hdr.left(8) == QByteArray("FRONDNA\0", 8)) &&
                    le32(hdr, 8) == 2;
    const quint64 have = v2 ? le64(hdr, 28) : 0;
    if (v2 && have == want) return {{}, {}, sibling};
    const auto prefix = dir + '/' + sibling + ".journal-" + QString::number(want);
    if (QFileInfo(prefix + ".full").isFile()) return {prefix + ".full", {}, sibling};
    if (v2 && have + 1 == want && QFileInfo(prefix).isFile()) return {{}, prefix, sibling};
    return {{}, {}, sibling};
}

// Applies a complete journal to a copied v2 card file: pages, the new chunk table, then the header
// at the journal's generation with its CRC. Checks the trailer CRC and every bound first. The
// journal's offsets are in the stored bytes, which for a classic stick go on past the payload.
inline bool applySdJournalCopy(const QString& journalPath, const QString& sdPath) {
    QFile journal(journalPath), sd(sdPath);
    if (!journal.open(QIODevice::ReadOnly) || !sd.open(QIODevice::ReadWrite)) return false;
    const qint64 size = journal.size();
    if (size < 64 + 16) return false;
    const auto head = journal.read(64);
    journal.seek(size - 16);
    const auto trailer = journal.read(16);
    // Version 1 (flags 0) or 2 (flags 0 for a session save, 1 for a standalone change).
    const quint32 version = head.size() == 64 ? le32(head, 8) : 0, flags = head.size() == 64 ? le32(head, 12) : 1;
    if (head.size() != 64 || trailer.size() != 16 || head.left(8) != "FRONDJNL" ||
        (version == 1 ? flags != 0 : version != 2 || flags > 1) || trailer.left(8) != "FRONDEND" || le32(trailer, 12))
        return false;
    const quint64 payload = le64(head, 16), from = le64(head, 24), to = le64(head, 32);
    const quint64 records = le64(head, 40), chunks = le64(head, 48);
    const auto hdr = sd.read(64);
    if (hdr.size() != 64 || le32(hdr, 8) != 2 || storedBytesV2(hdr) != payload || le64(hdr, 28) != from ||
        to != from + 1 || chunks != (payload + (1u << 20) - 1) >> 20 ||
        quint64(sd.size()) != 64 + payload + 4 * chunks)
        return false;
    const qint64 body = size - 16;
    uLong crc = crc32(0, nullptr, 0);
    journal.seek(0);
    for (qint64 off = 0; off < body;) {
        const auto block = journal.read(std::min<qint64>(1 << 20, body - off));
        if (block.isEmpty()) return false;
        crc = crc32(crc, reinterpret_cast<const Bytef*>(block.constData()), uInt(block.size()));
        off += block.size();
    }
    if (quint32(crc) != le32(trailer, 8)) return false;
    qint64 at = 64;
    for (quint64 i = 0; i < records; ++i) {
        if (!journal.seek(at)) return false;
        const auto rec = journal.read(12);
        if (rec.size() != 12) return false;
        const quint64 offset = le64(rec, 0), length = le32(rec, 8);
        if (offset > payload || length > payload - offset || at + 12 + qint64(length) > body) return false;
        const auto data = journal.read(qint64(length));
        if (quint64(data.size()) != length || !sd.seek(qint64(64 + offset)) || sd.write(data) != data.size())
            return false;
        at += 12 + qint64(length);
    }
    if (quint64(body - at) != 4 * chunks || !journal.seek(at)) return false;
    const auto table = journal.read(qint64(4 * chunks));
    if (quint64(table.size()) != 4 * chunks || !sd.seek(qint64(64 + payload)) || sd.write(table) != table.size())
        return false;
    auto header = hdr;
    for (int i = 0; i < 8; ++i) header[28 + i] = char(to >> (8 * i));
    for (int i = 24; i < 28; ++i) header[i] = 0;
    uLong hcrc = crc32(0, reinterpret_cast<const Bytef*>(header.constData()), 64);
    hcrc = crc32(hcrc, reinterpret_cast<const Bytef*>(table.constData()), uInt(table.size()));
    for (int i = 0; i < 4; ++i) header[24 + i] = char(quint32(hcrc) >> (8 * i));
    return sd.seek(0) && sd.write(header) == 64 && sd.flush();
}

// What a stopped job returns, so the caller shows no failure.
inline QString cancelledText() { return QStringLiteral("Cancelled."); }
// The core's reason for refusing a session at load, from the end of its log, as the main text of
// the failure; empty when the log has none.
inline QString refusal(const QString& log) {
    static const QString prefix = QStringLiteral("session refused: ");
    static const QString remount = QStringLiteral("failed to remount SD card: ");
    const auto lines = log.split('\n');
    for (auto i = lines.size() - 1; i >= 0; --i) {
        if (lines[i].startsWith(remount))
            return QStringLiteral("Frond couldn't open this session: its card isn't the one it was saved with.");
        if (!lines[i].startsWith(prefix)) continue;
        auto reason = lines[i].mid(prefix.size()).trimmed();
        if (reason.startsWith(QStringLiteral("linked card committed history")))
            reason = QStringLiteral("a card's saved changes are missing or don't match the session");
        return QStringLiteral("Frond couldn't open this session: %1.").arg(reason);
    }
    return {};
}
// The core's reason for refusing the machine's ROM at start, like "alphasmart-dana-wireless: this
// ROM has no serial number token", as the main text of the failure; empty when the log has none.
inline QString romRefusal(const QString& log) {
    static const QString marker = QStringLiteral(": this ROM ");
    const auto lines = log.split('\n');
    for (auto i = lines.size() - 1; i >= 0; --i) {
        const auto at = lines[i].indexOf(marker);
        if (at <= 0 || lines[i].left(at).contains(' ')) continue;
        return QStringLiteral("Frond couldn't start this machine: %1.").arg(lines[i].mid(at + 2).trimmed());
    }
    return {};
}

// The library's progress over a CopyProgress, which may be empty.
inline frondStorage::Progress storageProgress(const std::function<bool(qint64, qint64)>& progress) {
    if (!progress) return {};
    return [progress](uint64_t done, uint64_t total) { return progress(qint64(done), qint64(total)); };
}

// Called with bytes done and in total; returns false to cancel.
using CopyProgress = std::function<bool(qint64, qint64)>;

inline bool copyChunked(const QString& from, const QString& to, qint64* done, qint64 total, const CopyProgress& progress,
                        bool sparse = false) {
    QFile in(from), out(to);
    if (!in.open(QIODevice::ReadOnly)) return false;
#ifdef Q_OS_UNIX
    if (sparse && ::flock(in.handle(), LOCK_SH | LOCK_NB) != 0) return false;
#endif
    if (!out.open(QIODevice::WriteOnly | (sparse ? QIODevice::NewOnly : QIODevice::OpenMode{}))) return false;
#ifdef __linux__
    if (sparse && ::ioctl(out.handle(), FICLONE, in.handle()) == 0) {
        *done += in.size();
        return (!progress || progress(*done, total)) && out.flush();
    }
#endif
    QByteArray buffer(1 << 20, Qt::Uninitialized);
    const QByteArray zeroes(sparse ? buffer.size() : 0, '\0');
    const auto size = in.size();
    for (;;) {
#if defined(SEEK_DATA) && !defined(_WIN32)
        if (sparse && in.pos() < size) {
            const auto pos = in.pos();
            const auto data = ::lseek(in.handle(), off_t(pos), SEEK_DATA);
            const auto next = data < 0 && errno == ENXIO ? size : qint64(data);
            if (next >= pos) {
                if (!in.seek(next) || !out.seek(next)) return false;
                *done += next - pos;
                if (next > pos && progress && !progress(*done, total)) return false;
            }
        }
#endif
        const auto n = in.read(buffer.data(), buffer.size());
        if (n < 0) return false;
        if (n == 0) break;
        if (sparse && std::memcmp(buffer.constData(), zeroes.constData(), n) == 0) {
            if (!out.seek(out.pos() + n)) return false;
        } else if (out.write(buffer.constData(), n) != n) return false;
        *done += n;
        if (progress && !progress(*done, total)) return false;
    }
    return (!sparse || out.resize(out.pos())) && out.flush() && !in.error();
}

// The guest was detached while Files held the CF. Replay any finished standalone changes
// on the copy, leaving the source's files where they were if the copy is cancelled.
inline QString settleZaurusCfCopy(const QString& source, const QString& target) {
    const auto sourcePath = std::filesystem::u8path(source.toUtf8().constData());
    const auto targetPath = std::filesystem::u8path(target.toUtf8().constData());
    const auto changes = frondStorage::changesOf(sourcePath);
    auto copy = [&](const std::filesystem::path& path) {
        const auto from = QString::fromStdString(path.string());
        const auto to = QString::fromStdString((targetPath.parent_path() / path.filename()).string());
        return !QFileInfo(from).isSymLink() && QFile::copy(from, to);
    };
    for (const auto& change : changes.standalone)
        if (!copy(change.first)) return QStringLiteral("Couldn't copy the CF card's journal.");
    for (const auto& path : changes.pending)
        if (!copy(path)) return QStringLiteral("Couldn't copy the CF card's journal.");
    const auto result = frondStorage::settleChanges(targetPath);
    return result.ok ? QString() : QString::fromStdString(result.message);
}

inline QString finishZaurusCfCopy(const QString& sourceDir, const QString& frond, const SdSettle& settle, bool swapped) {
    const auto target = machineDirOf(frond) + '/' + zaurusExternalCf;
    if (settle.full.isEmpty() && settle.journal.isEmpty())
        return swapped ? settleZaurusCfCopy(sourceDir + '/' + zaurusExternalCf, target) : QString();
    const auto failed = QStringLiteral("Couldn't finish the external CF save.");
    if (!settle.journal.isEmpty() && (QFileInfo(settle.journal).isSymLink() || !applySdJournalCopy(settle.journal, target)))
        return failed;
    frondSdFile::Info info;
    if (!frondStorage::readHeader(std::filesystem::u8path(target.toUtf8().constData()), info) ||
        info.generation != sdGenerationOf(frond, nullptr, false, false, true)) return failed;
    return {};
}

struct ZaurusCfSlot {
    QByteArray identity;
    bool writeProtected{false}, inserted{false};
};

inline std::optional<ZaurusCfSlot> zaurusCfSwapOf(const QString& dir);

// Copies a machine folder's packable files into `toDir`, settling an unfinished card or NAND save
// on the way. With `packNandFile` the NAND goes in as nand.frondnand.gz, packed straight from the
// source unless a save journal has to be applied to a copy first. `progress` gets the bytes copied
// and packed as one count; false from it stops the copy with cancelledText().
inline QString copyPackable(const QString& fromDir, const QString& toDir, const QString& newName,
                            const CopyProgress& progress = {}, bool packNandFile = false, bool checkedArchive = false) {
    const auto frond = sessionFrondIn(fromDir);
    if (!checkedArchive && frondDanaSession::inspect(frond).wrapped)
        return QStringLiteral("This session has independent cards. Open it and export a portable folder.");
    const bool zaurus = frondFirmware::isZaurus(frondFirmware::deviceFromId(readHeader(frond).device));
    if (zaurus) {
        if (const auto error = checkZaurusCompanions(fromDir, true, frondFirmware::deviceFromId(readHeader(frond).device)); !error.isEmpty()) return error;
    }
    const QString failed = QStringLiteral("Couldn't save the session.");
    if (!QDir().mkpath(toDir)) return failed;
    const auto settle = sdSettleOf(fromDir, sessionFrondIn(fromDir));
    const auto nandSettle = sdSettleOf(fromDir, sessionFrondIn(fromDir), true);
    const auto sd2Settle = sdSettleOf(fromDir, frond, false, true);
    const bool cfSwap = zaurus && zaurusCfSwapOf(fromDir).has_value();
    const auto cfSettle = zaurus ? sdSettleOf(fromDir, frond, false, false, true) : SdSettle{};
    const QString nandName = QStringLiteral("nand.frondnand");
    QList<QPair<QString, QString>> jobs;  // source, destination
    QString packFrom;                     // the NAND to pack, a source file or the settled copy
    qint64 total = 0;
    const auto addNand = [&](const QString& source) {
        if (packNandFile && nandSettle.journal.isEmpty()) {
            packFrom = source;
        } else {
            jobs.append({source, toDir + '/' + nandName});
            if (packNandFile) {
                packFrom = toDir + '/' + nandName;
                total += QFileInfo(source).size();
            }
        }
        total += QFileInfo(source).size();
    };
    for (const auto& entry : QDir(fromDir).entryInfoList(QDir::Files)) {
        if (!packableName(entry.fileName()) && !(zaurus && zaurusFileName(entry.fileName()))) continue;
        if (zaurus && entry.isSymLink()) return failed;
        if (zaurus && entry.fileName().endsWith(".frond") && entry.absoluteFilePath() != frond) continue;
        if (zaurus && entry.fileName().endsWith(".frond.settings.json") && entry.absoluteFilePath() != preferencesPath(frond))
            continue;
        if (!cfSettle.full.isEmpty() && entry.fileName() == cfSettle.sibling) continue;
        if (!settle.full.isEmpty() && entry.fileName() == settle.sibling) continue;
        if (!nandSettle.full.isEmpty() && entry.fileName() == nandSettle.sibling) continue;
        if (!sd2Settle.full.isEmpty() && entry.fileName() == sd2Settle.sibling) continue;
        if (entry.fileName() == nandName) {
            addNand(entry.absoluteFilePath());
            continue;
        }
        jobs.append({entry.absoluteFilePath(), toDir + '/' + packableDestName(entry.fileName(), newName)});
        total += entry.size();
    }
    if (jobs.isEmpty() && packFrom.isEmpty()) return failed;
    if (!settle.full.isEmpty()) {
        jobs.append({settle.full, toDir + '/' + settle.sibling});
        total += QFileInfo(settle.full).size();
    }
    if (!sd2Settle.full.isEmpty()) {
        jobs.append({sd2Settle.full, toDir + '/' + sd2Settle.sibling});
        total += QFileInfo(sd2Settle.full).size();
    }
    if (!nandSettle.full.isEmpty()) addNand(nandSettle.full);
    if (!cfSettle.full.isEmpty()) {
        if (QFileInfo(cfSettle.full).isSymLink()) return failed;
        jobs.append({cfSettle.full, toDir + '/' + cfSettle.sibling});
        total += QFileInfo(cfSettle.full).size();
    }
    qint64 done = 0;
    bool cancelled = false;
    const CopyProgress watch = [&](qint64 n, qint64 all) {
        if (progress && !progress(n, all)) cancelled = true;
        return !cancelled;
    };
    for (const auto& [source, target] : jobs) {
        QFile::remove(target);
        const bool companion = zaurus && zaurusFileName(QFileInfo(target).fileName());
        if (!copyChunked(source, target, &done, total, watch, companion)) return cancelled ? cancelledText() : failed;
        if (zaurus && !QFile::setPermissions(target, QFileDevice::ReadOwner | QFileDevice::WriteOwner)) return failed;
    }
    if (!settle.journal.isEmpty() && !applySdJournalCopy(settle.journal, toDir + '/' + settle.sibling)) return failed;
    if (!nandSettle.journal.isEmpty() && !applySdJournalCopy(nandSettle.journal, toDir + '/' + nandSettle.sibling))
        return failed;
    if (!sd2Settle.journal.isEmpty() && !applySdJournalCopy(sd2Settle.journal, toDir + '/' + sd2Settle.sibling)) return failed;
    if (zaurus) {
        const auto error = finishZaurusCfCopy(fromDir, toDir + '/' + newName + ".frond", cfSettle, cfSwap);
        if (!error.isEmpty()) return error;
    }
    if (!packFrom.isEmpty()) {
        const auto plain = std::filesystem::path((toDir + '/' + nandName).toStdString());
        const qint64 base = done;
        const auto packed = frondStorage::pack(packFrom.toStdString(), frondStorage::packedPath(plain), MZ_DEFAULT_LEVEL,
                                               [&](uint64_t n, uint64_t) { return watch(base + qint64(n), total); });
        if (!packed.ok) return packed.code == "cancelled" ? cancelledText() : QStringLiteral("Couldn't export the session.");
        if (QFileInfo::exists(toDir + '/' + nandName) && !QFile::remove(toDir + '/' + nandName))
            return QStringLiteral("Couldn't export the session.");
    }
    // A card or NAND file the source doesn't have must not stay behind in an existing folder.
    for (const auto* card : {"sd.frondsd", "sd2.frondsd", "ms.frondms", "ms.frondmsp", "nand.frondnand"}) {
        const bool settled = (!settle.full.isEmpty() && QLatin1String(card) == settle.sibling) ||
                             (!sd2Settle.full.isEmpty() && QLatin1String(card) == sd2Settle.sibling) ||
                             (!nandSettle.full.isEmpty() && QLatin1String(card) == nandSettle.sibling);
        if (QFileInfo::exists(fromDir + '/' + card) || settled) continue;
        if (QFileInfo::exists(toDir + '/' + card) && !QFile::remove(toDir + '/' + card)) return failed;
    }
    return {};
}

// Unpacks `from`/nand.frondnand.gz into `to`/nand.frondnand, checked against its CRCs. Removes
// the packed file when both are the same folder.
inline QString unpackNand(const QString& from, const QString& to, const std::function<bool(qint64, qint64)>& progress = {}) {
    const auto packed = from + "/nand.frondnand.gz";
    if (!QFileInfo::exists(packed) || QFileInfo::exists(from + "/nand.frondnand")) return {};
    const auto result = frondStorage::unpack(packed.toStdString(), (to + "/nand.frondnand").toStdString(), nullptr, storageProgress(progress));
    if (!result.ok && result.code == "cancelled") return cancelledText();
    if (!result.ok)
        return QStringLiteral("The session's NAND file is damaged.");
    if (QFileInfo(from).canonicalFilePath() == QFileInfo(to).canonicalFilePath()) QFile::remove(packed);
    return {};
}

inline std::optional<ZaurusCfSlot> zaurusCfSwapOf(const QString& dir) {
    QFile file(dir + '/' + zaurusExternalCfSlot);
    if (file.size() > 4096 || !file.open(QIODevice::ReadOnly)) return {};
    const auto object = QJsonDocument::fromJson(file.readAll()).object();
    const auto identity = object.value("identity").toString().toLatin1();
    if (!object.value("swap").toBool(false) || identity.size() != 64 ||
        QByteArray::fromHex(identity).toHex() != identity ||
        !object.value("protected").isBool() || !object.value("inserted").isBool()) return {};
    return ZaurusCfSlot{identity, object.value("protected").toBool(), object.value("inserted").toBool()};
}

inline bool writeZaurusCfSwap(const QString& dir, const ZaurusCfSlot& slot) {
    if (slot.identity.size() != 64) return false;
    QSaveFile file(dir + '/' + zaurusExternalCfSlot);
    const auto bytes = QJsonDocument(QJsonObject{
        {"swap", true}, {"identity", QString::fromLatin1(slot.identity)}, {"protected", slot.writeProtected}, {"inserted", slot.inserted}
    }).toJson(QJsonDocument::Compact);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.commit();
}

inline QString locate(const QString& folder, const QString& path) {
    migrateLoose(folder);
    if (QFileInfo::exists(path) || QFileInfo::exists(markerPath(path))) return path;
    if (QFileInfo(path).isDir()) {
        const auto frond = sessionFrondIn(path);
        if (QFileInfo::exists(frond) || QFileInfo::exists(markerPath(frond))) return frond;
    }
    const auto name = QFileInfo(path).completeBaseName();
    const auto moved = filePath(folder, name);
    if (QFileInfo::exists(moved) || QFileInfo::exists(markerPath(moved))) return moved;
    return path;
}

inline QString rename(const QString& folder, const Info& info, const QString& wanted) {
    const auto name = cleanName(wanted);
    if (name.isEmpty()) return QStringLiteral("Type a name.");
    if (name == info.name) return {};
    if (taken(folder, name)) return QStringLiteral("There is already a session called %1.").arg(name);
    const auto oldDir = machineDirOf(info.path);
    const auto newDir = machineDir(folder, name);
    // Moves the files one by one into a new folder whose lock is taken first, so the session is
    // locked throughout and neither lock file is pulled out from under its QLockFile.
    QLockFile lock(info.path + ".lock");
    lock.setStaleLockTime(0);
    if (!tryLockSession(lock, info.path)) return QStringLiteral("This session is open in another Frond.");
    const auto oldFrond = QFileInfo(info.path).fileName();
    const auto newFrond = name + ".frond";
    if (!QDir().mkdir(newDir)) return QStringLiteral("Couldn't rename the session.");
    QLockFile newLock(newDir + '/' + newFrond + ".lock");
    newLock.setStaleLockTime(0);
    if (!newLock.tryLock()) {
        QDir().rmdir(newDir);
        return QStringLiteral("Couldn't rename the session.");
    }
    const auto renamed = [&](const QString& file) {
        for (const auto& suffix : {QString(), QStringLiteral(".new"), QStringLiteral(".settings.json"), QStringLiteral(".work"),
                                   QStringLiteral(".core"), QStringLiteral(".sync-id")})
            if (file == oldFrond + suffix) return newFrond + suffix;
        return file;
    };
    QList<QPair<QString, QString>> moved;
    bool ok = true;
    for (const auto& entry : QDir(oldDir).entryInfoList(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot)) {
        if (entry.fileName() == oldFrond + ".lock") continue;
        const auto to = newDir + '/' + renamed(entry.fileName());
        std::error_code error;
        std::filesystem::rename(entry.absoluteFilePath().toStdString(), to.toStdString(), error);
        if (error) { ok = false; break; }
        moved.append({entry.absoluteFilePath(), to});
    }
    if (!ok) {
        for (const auto& [from, to] : moved) {
            std::error_code back;
            std::filesystem::rename(to.toStdString(), from.toStdString(), back);
        }
        newLock.unlock();
        QDir().rmdir(newDir);
        return QStringLiteral("Couldn't rename the session.");
    }
    lock.unlock();
    QDir().rmdir(oldDir);
    return {};
}

}  // namespace frondSessions
#include "CardStore.h"
namespace frondSessions {

// Deletes a machine. Its card goes back to Cards first (an unsettled one as a settled copy); if
// that fails nothing is removed. The lock is kept until the folder is gone.
inline QString remove(const Info& info, const CopyProgress& progress = {}) {
    QLockFile lock(info.path + ".lock");
    lock.setStaleLockTime(0);
    if (!tryLockSession(lock, info.path)) return QStringLiteral("This session is open in another Frond.");
    const auto dir = machineDirOf(info.path);
    if (QFileInfo(dir).isDir() && QFileInfo(dir).fileName() == info.name) {
        // A machine that was never saved can still hold a card put in from Cards.
        if (!info.saved || !info.old)
            if (const auto error = frondCards::keepCardOf(frondCards::sessionsOf(dir), dir, progress); !error.isEmpty()) return error;
        const auto own = QFileInfo(info.path).fileName() + ".lock";
        for (const auto& entry : QDir(dir).entryInfoList(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot)) {
            if (entry.fileName() == own) continue;
            const bool gone = entry.isDir() && !entry.isSymLink() ? QDir(entry.absoluteFilePath()).removeRecursively()
                                                                  : QFile::remove(entry.absoluteFilePath());
            if (!gone) return QStringLiteral("Couldn't delete the session.");
        }
        lock.unlock();
        QFile::remove(dir + '/' + own);
        if (!QDir().rmdir(dir) && QFileInfo::exists(dir)) return QStringLiteral("Couldn't delete the session.");
        return {};
    }
    for (const auto& path : {info.path, markerPath(info.path), preferencesPath(info.path), syncIdPath(info.path)})
        if (QFileInfo::exists(path) && !QFile::remove(path)) return QStringLiteral("Couldn't delete the session.");
    return {};
}

// "Palm TX 2" gives "Palm TX" when a machine called "Palm TX" exists; "Zire 72" stays as it is.
inline QString baseNameOf(const QString& folder, const QString& name) {
    const auto space = name.lastIndexOf(' ');
    if (space <= 0 || space == name.size() - 1) return name;
    bool number = false;
    const auto digits = name.mid(space + 1);
    digits.toInt(&number);
    if (!number || digits.startsWith('-') || digits.startsWith('+')) return name;
    const auto base = name.left(space).trimmed();
    return !base.isEmpty() && taken(folder, base) ? base : name;
}
// The next free "<base> N" for a copy of `name`, counting up from 2.
inline QString copyName(const QString& folder, const QString& name) {
    const auto base = baseNameOf(folder, name);
    int n = 2;
    while (taken(folder, base + ' ' + QString::number(n))) n++;
    return base + ' ' + QString::number(n);
}

// What a copy of a machine with a card gets: the same card linked to both, a copy of the card,
// or no card.
enum class CardChoice { link, copy, none };

// Makes a copy of a machine under the next free numbered name: its session, settings and, as
// `choice` says, its card. Takes the source's lock, so a machine that is open fails. The copy is
// deleted if it fails, is cancelled or the disk is too full.
inline QString duplicate(const QString& folder, const Info& info, QString* newName = nullptr, const CopyProgress& progress = {},
                         CardChoice choice = CardChoice::copy) {
    const auto dana = frondDanaSession::inspect(info.path);
    if (dana.independent)
        return QStringLiteral("This session has independent cards. Open it and export a portable folder.");
    if (info.old) return QStringLiteral("This session was saved by an older Frond.");
    QLockFile lock(info.path + ".lock");
    lock.setStaleLockTime(0);
    if (!tryLockSession(lock, info.path)) return QStringLiteral("This session is open in another Frond.");
    const auto fromDir = machineDirOf(info.path);
    const bool zaurus = frondFirmware::isZaurus(frondFirmware::deviceFromId(info.device));
    if (zaurus) {
        if (const auto error = checkZaurusCompanions(fromDir, info.saved, frondFirmware::deviceFromId(info.device)); !error.isEmpty()) return error;
    }
    const QString failed = QStringLiteral("Couldn't duplicate the session.");
    if (!QDir().mkpath(folder)) return failed;
    const auto library = frondCards::libraryFor(folder);
    if (info.saved)
        if (const auto error = frondCards::reconcile(folder, fromDir); !error.isEmpty()) return error;
    // Each slot: its card, the card the copy links to, and whether it had one.
    struct SlotCopy {
        frondCards::Slot slot;
        frondCards::Card card;
        bool holds{false};
        QString linkTo;
    };
    SlotCopy copies[frondCards::slotCount];
    bool hadCard = false;
    for (int n = 0; n < frondCards::slotCount; ++n) {
        auto& c = copies[n];
        c.slot = info.saved ? frondCards::readSlot(fromDir, n) : frondCards::Slot{};
        const auto cardFile = info.saved ? frondCards::cardFileIn(fromDir, n) : QString();
        c.holds = !cardFile.isEmpty() && frondCards::readCard(frondCards::entryDir(library, c.slot.card), &c.card);
        if (!cardFile.isEmpty() && !c.holds) return failed;
        c.linkTo = !c.slot.link.isEmpty() ? c.slot.link : c.holds ? c.slot.card : QString();
        if (choice == CardChoice::copy && !c.holds && !c.linkTo.isEmpty())
            return QStringLiteral("Its card isn't in it. Link it or leave it out.");
        hadCard |= c.holds || !c.linkTo.isEmpty();
    }
    // No library card: copy whatever the folder has, as a load would settle it (a save that only
    // got as far as its full card copy). Reconcile moves the copy's card in.
    if (!hadCard) choice = CardChoice::copy;
    // Built in a hidden folder that list() ignores, under its own lock, and renamed into place when complete.
    const auto hidden = folder + "/.dup-" + QString::number(QCoreApplication::applicationPid()) + '-' +
                        QString::number(QDateTime::currentMSecsSinceEpoch());
    QLockFile hold(hidden + ".lock");
    hold.setStaleLockTime(0);
    if (!hold.tryLock() || !QDir().mkpath(hidden)) return failed;
    const QString dest = hidden;
    QString name = copyName(folder, info.name);
    const auto fail = [&](const QString& message) {
        QDir(dest).removeRecursively();
        hold.unlock();
        QFile::remove(hidden + ".lock");
        return message;
    };
    const auto frond = dest + '/' + name + ".frond";
    QList<QPair<QString, QString>> jobs;  // source, destination
    SdSettle settle, nandSettle, sd2Settle, cfSettle;
    qint64 total = 0;
    const bool copyCard = choice == CardChoice::copy;
    if (info.saved) {
        // frond-68k's saved changes beside a card go into its file first, so the copy has them.
        if (copyCard)
            for (int n = 0; n < frondCards::slotCount; ++n)
                if (copies[n].holds)
                    if (const auto error = frondCards::settleGenerations(library, fromDir, n); !error.isEmpty()) return fail(error);
        settle = sdSettleOf(fromDir, info.path);
        if (!copyCard) settle = {};
        nandSettle = sdSettleOf(fromDir, info.path, true);
        sd2Settle = sdSettleOf(fromDir, info.path, false, true);
        // Without the card, slot 2's card file stays out too; the copy loads as a swap with slot 2 empty.
        if (!copyCard) sd2Settle = {};
        for (const auto& entry : QDir(fromDir).entryInfoList(QDir::Files)) {
            if (!packableName(entry.fileName()) || entry.fileName() == "slot.json" || entry.fileName() == "slot2.json") continue;
            if (zaurus && entry.isSymLink()) return fail(failed);
            if ((frondCards::cardFiles.contains(entry.fileName()) || entry.fileName() == "sd2.frondsd") && !copyCard) continue;
            auto source = entry.absoluteFilePath();
            if (!settle.full.isEmpty() && entry.fileName() == settle.sibling) source = settle.full;
            if (!nandSettle.full.isEmpty() && entry.fileName() == nandSettle.sibling) source = nandSettle.full;
            if (!sd2Settle.full.isEmpty() && entry.fileName() == sd2Settle.sibling) source = sd2Settle.full;
            jobs.append({source, dest + '/' + packableDestName(entry.fileName(), name)});
            total += QFileInfo(source).size();
        }
        for (const auto* s : {&settle, &nandSettle, &sd2Settle}) {
            if (s->full.isEmpty()) continue;
            const auto card = dest + '/' + s->sibling;
            const bool listed = std::any_of(jobs.cbegin(), jobs.cend(), [&](const auto& job) { return job.second == card; });
            if (!listed) {
                jobs.append({s->full, card});
                total += QFileInfo(s->full).size();
            }
        }
        if (jobs.isEmpty()) return fail(failed);
    } else {
        QFile marker(markerPath(frond));
        if (!marker.open(QIODevice::WriteOnly) || marker.write(info.device.toUtf8()) < 0) return fail(failed);
        const auto prefs = preferencesPath(info.path);
        if (QFileInfo::exists(prefs)) jobs.append({prefs, preferencesPath(frond)});
    }
    qint64 sparseBytes = 0, allocatedBytes = 0;
    if (zaurus) {
        if (info.saved) cfSettle = sdSettleOf(fromDir, info.path, false, false, true);
        for (const auto* companion : {zaurusCf, zaurusCfId, zaurusCfCommit, zaurusNand, zaurusProm, zaurusExternalCf, zaurusExternalCfSlot}) {
            const auto source = companion == zaurusExternalCf && !cfSettle.full.isEmpty()
                ? cfSettle.full : fromDir + '/' + companion;
            const QFileInfo file(source);
            if (!file.exists()) continue;
            if (!file.isFile() || file.isSymLink()) return fail(failed);
            jobs.append({source, dest + '/' + companion});
            const auto size = file.size();
            sparseBytes += size;
#ifdef Q_OS_UNIX
            struct stat status{};
            allocatedBytes += ::stat(QFile::encodeName(source).constData(), &status) == 0
                ? std::min(qint64(status.st_blocks) * 512, size) : size;
#else
            allocatedBytes += size;
#endif
        }
    }
    const auto free = frondCards::freeSpace()(folder);
    const auto requiredBytes = total + allocatedBytes;
    if (free >= 0 && free < requiredBytes + (16 << 20))
        return fail(QStringLiteral("Not enough free space to duplicate %1. It needs %2 MB.").arg(info.name).arg(requiredBytes / 1000000 + 1));
    total += sparseBytes;
    qint64 done = 0;
    bool cancelled = false;
    const CopyProgress watch = [&](qint64 n, qint64 all) {
        if (progress && !progress(n, all)) cancelled = true;
        return !cancelled;
    };
    // The copy keeps each file's mode, so a private (0600) session stays private.
    for (const auto& [source, target] : jobs) {
        const bool companion = zaurus && zaurusFileName(QFileInfo(target).fileName());
        if (!copyChunked(source, target, &done, total, watch, companion))
            return fail(cancelled ? QStringLiteral("Duplicate cancelled.") : failed);
        if (zaurus) {
            if (!QFile::setPermissions(target, QFileDevice::ReadOwner | QFileDevice::WriteOwner)) return fail(failed);
        } else {
            QFile::setPermissions(target, QFile::permissions(source));
        }
    }
    if (!settle.journal.isEmpty() && !applySdJournalCopy(settle.journal, dest + '/' + settle.sibling)) return fail(failed);
    if (!nandSettle.journal.isEmpty() && !applySdJournalCopy(nandSettle.journal, dest + '/' + nandSettle.sibling)) return fail(failed);
    if (!sd2Settle.journal.isEmpty() && !applySdJournalCopy(sd2Settle.journal, dest + '/' + sd2Settle.sibling)) return fail(failed);
    if (zaurus) {
        const auto error = finishZaurusCfCopy(fromDir, frond, cfSettle, zaurusCfSwapOf(dest).has_value());
        if (!error.isEmpty()) return fail(error);
    }
    // Each slot of the copy: its own new card, the link, or nothing. A card the .frond still
    // describes and the copy doesn't have loads as a swap.
    frondCards::Slot copySlots[frondCards::slotCount];
    QStringList madeEntries;
    const auto dropEntries = [&] {
        for (const auto& id : madeEntries) QDir(frondCards::entryDir(library, id)).removeRecursively();
    };
    for (int n = 0; n < frondCards::slotCount; ++n) {
        const auto& c = copies[n];
        const bool had = c.holds || !c.linkTo.isEmpty();
        auto& copySlot = copySlots[n];
        copySlot.present = true;
        // A copied card gets its own serial, so the copy loads it as a swap: two cards with one
        // serial and the same change counter would look unchanged in each other's machines. A
        // frond-68k save links its cards by path into the first machine's folder, so each slot it
        // lists loads empty in the copy and the copy's own card goes in by path after start.
        const bool listed = dana.wrapped && frondCards::linkedRowFor(info.path, n);
        copySlot.swap = c.slot.swap || had || listed;
        if (choice == CardChoice::link) copySlot.link = c.linkTo;
        if (info.saved && (c.slot.present || had || listed) && !frondCards::writeSlot(dest, copySlot, n)) return fail(failed);
    }
    if (zaurus && info.saved) {
        if (const auto error = checkImportedSiblings(dest, frond, copySlots[0].swap || copySlots[1].swap,
                                                     zaurusCfSwapOf(dest).has_value()); !error.isEmpty()) return fail(error);
    }
    frondCards::LibraryLock libraryLock(library);
    if (!libraryLock.ok) return fail(frondCards::busyMessage());
    for (int n = 0; n < frondCards::slotCount; ++n) {
        const auto& c = copies[n];
        if (!copyCard || !c.holds) continue;
        auto copy = c.card;
        copy.id = frondCards::newId();
        copy.identity = frondCards::newIdentity();
        copy.name = frondCards::freeCardName(library, c.card.name);
        copy.created = frondCards::now();
        copy.machine = name;
        copySlots[n].card = copy.id;
        copySlots[n].name = copy.name;
        if (!frondCards::writeSlot(dest, copySlots[n], n) || !QDir().mkpath(frondCards::entryDir(library, copy.id)) ||
            !frondCards::writeCard(frondCards::entryDir(library, copy.id), copy)) {
            QDir(frondCards::entryDir(library, copy.id)).removeRecursively();
            dropEntries();
            return fail(failed);
        }
        madeEntries << copy.id;
    }
    if (taken(folder, name)) { dropEntries(); return fail(failed); }
    for (int n = 0; n < frondCards::slotCount; ++n) {
        const auto& c = copies[n];
        if (choice != CardChoice::link || c.slot.link == c.linkTo) continue;
        auto original = c.slot;
        original.present = true;
        original.link = c.linkTo;
        if (!frondCards::writeSlot(fromDir, original, n)) {
            // The slots already rewritten get their own links back.
            for (int k = 0; k < n; ++k)
                if (copies[k].slot.link != copies[k].linkTo) frondCards::writeSlot(fromDir, copies[k].slot, k);
            dropEntries();
            return fail(failed);
        }
    }
    const auto target = machineDir(folder, name);
    hold.unlock();
    if (!QDir().rename(hidden, target)) {
        dropEntries();
        QDir(dest).removeRecursively(); QFile::remove(hidden + ".lock");
        return failed;
    }
    QFile::remove(hidden + ".lock");
    if (newName) *newName = name;
    return {};
}

// After an import's files are copied in: a packed card becomes a new library card, named from
// slot.json or "<machine> card", with its own serial (the machine it came from may still have
// the card); links aren't carried over.
inline QString adoptImportedCard(const QString& folder, const QString& dir, bool preserveLinkedKey = false) {
    const auto library = frondCards::libraryFor(folder);
    frondCards::LibraryLock lock(library);
    if (!lock.ok) return frondCards::busyMessage();
    QStringList made;
    const auto fail = [&] {
        for (const auto& id : made) QDir(frondCards::entryDir(library, id)).removeRecursively();
        return QStringLiteral("Couldn't save the session.");
    };
    for (int n = 0; n < frondCards::slotCount; ++n) {
        auto slot = frondCards::readSlot(dir, n);
        const auto file = frondCards::cardFileIn(dir, n);
        if (file.isEmpty()) {
            if (!slot.present) continue;
            slot.card.clear(); slot.link.clear();
            if (!frondCards::writeSlot(dir, slot, n)) return fail();
            continue;
        }
        slot.present = true;
        slot.link.clear();
        frondCards::Card card;
        if (!frondCards::moveIn(library, dir, file, slot, slot.name, &card, true, n, preserveLinkedKey)) return fail();
        made << card.id;
    }
    return {};
}

// Android writes a linked wrapper with detached paths and ordinary card siblings. Only
// the siblings in this archive are eligible to attach when the imported machine starts.
inline QString checkAndroidCards(const QString& dir, const QString& frond, const frondDanaSession::Header& header,
                                 const CopyProgress& progress) {
    const auto mismatch = QStringLiteral("That archive's card files don't match the session.");
    if (header.portable || !header.valid) return mismatch;
    const auto* profile = deviceProfileNamed5(header.device.toLatin1().constData());
    if (!profile) return mismatch;
    QSet<QString> expected;
    const auto rows = frondCards::linkedRows(frond);
    if (rows.isEmpty()) return mismatch;
    for (const auto& row : rows) {
        const QString name = row.stick ? "ms.frondms" : row.n ? "sd2.frondsd" : "sd.frondsd";
        const auto slotId = row.n ? DeviceCardSlot5::sd2 : DeviceCardSlot5::sd0;
        const auto family = row.protocol == "mmc" ? DeviceCardFamily5::legacyMmc : DeviceCardFamily5::sdsc;
        if (!row.detached || row.path != "/frond-archive/" + name || !frondCards::readSlot(dir, row.n).swap ||
            (row.stick ? !deviceProfileLinkedStick5(*profile) :
             !deviceProfileCardSizeValid5(profile->deviceType, slotId, family, row.bytes))) return mismatch;
        expected.insert(name);
        const auto path = dir + '/' + name;
        if (!QFileInfo::exists(path)) continue;  // A swapped slot can be empty.
        frondSdFile::Info info;
        const auto verified = frondStorage::verify(std::filesystem::u8path(path.toUtf8().constData()), info, progress);
        if (verified.code == "cancelled") return cancelledText();
        if (!verified.ok || info.version != frondSdFile::versionV2 || info.nand || info.classic != row.stick ||
            info.stored() != row.bytes) return mismatch;
        if (row.stick) {
            qint64 bytes = 0;
            if (!frondCards::cardHeader(path, nullptr, &bytes) ||
                !deviceProfileMsSizeValid5(profile->deviceType, bytes >> 20)) return mismatch;
        }
    }
    for (const auto* name : {"sd.frondsd", "sd2.frondsd", "ms.frondms", "ms.frondmsp", "nand.frondnand", "nand.frondnand.gz"})
        if (QFileInfo::exists(dir + '/' + name) && !expected.contains(name)) return mismatch;
    return {};
}

inline QString importFolder(const QString& folder, const QString& from, QString* newName = nullptr,
                            const std::function<bool(qint64, qint64)>& progress = {}, const QString& archiveName = {}) {
    const auto frond = sessionFrondIn(from);
    const auto wrapped = frondDanaSession::inspect(frond);
    if (wrapped.wrapped && archiveName.isEmpty())
        return QStringLiteral("Importing an independent-card session isn't available yet. Keep its complete portable folder.");
    const auto header = readHeader(frond);
    if (const auto error = importError(header); !error.isEmpty()) return error;
    const bool zaurus = frondFirmware::isZaurus(frondFirmware::deviceFromId(header.device));
    QLockFile sourceLock(frond + ".lock");
    sourceLock.setStaleLockTime(0);
    if (zaurus) {
        if (!tryLockSession(sourceLock, frond) && (sourceLock.error() != QLockFile::PermissionError || coreRunning(frond)))
            return QStringLiteral("That session is open in another Frond.");
        if (const auto error = checkZaurusCompanions(from, true, frondFirmware::deviceFromId(header.device)); !error.isEmpty()) return error;
    }
    if (!QDir().mkpath(folder)) return QStringLiteral("Couldn't save the session.");
    if (wrapped.wrapped) {
        if (const auto error = checkAndroidCards(from, frond, wrapped, progress); !error.isEmpty()) return error;
    }
    auto base = cleanName(archiveName.isEmpty() ? QFileInfo(from).fileName() : archiveName);
    if (base.isEmpty()) base = frondFirmware::deviceName(frondFirmware::deviceFromId(header.device));
    const auto name = reserve(folder, base, header.device);
    if (name.isEmpty()) return QStringLiteral("Couldn't save the session.");
    const auto dest = machineDir(folder, name);
    const auto target = filePath(folder, name);
    QLockFile targetLock(target + ".lock");
    targetLock.setStaleLockTime(0);
    if (zaurus && !tryLockSession(targetLock, target)) return QStringLiteral("That session is open in another Frond.");
    QFile::remove(markerPath(target));
    // One count for the copy, then the NAND unpack.
    const qint64 packedBytes = QFileInfo::exists(from + "/nand.frondnand") ? 0 : QFileInfo(from + "/nand.frondnand.gz").size();
    qint64 copied = 0;
    const CopyProgress copyWatch = [&](qint64 done, qint64 total) {
        copied = total;
        return !progress || progress(done, total + packedBytes);
    };
    const CopyProgress unpackWatch = [&](qint64 done, qint64 total) {
        return !progress || progress(copied + done, copied + total);
    };
    if (const auto error = copyPackable(from, dest, name, copyWatch, false, wrapped.wrapped); !error.isEmpty()) {
        QDir(dest).removeRecursively();
        return error;
    }
    if (const auto error = unpackNand(dest, dest, unpackWatch); !error.isEmpty()) {
        QDir(dest).removeRecursively();
        return error;
    }
    if (const auto error = checkImportedSiblings(dest, target, frondCards::readSlot(dest).swap || frondCards::readSlot(dest, 1).swap,
                                                 zaurus && zaurusCfSwapOf(dest).has_value());
        !error.isEmpty()) {
        QDir(dest).removeRecursively();
        return error;
    }
    if (const auto error = adoptImportedCard(folder, dest, wrapped.wrapped); !error.isEmpty()) {
        QDir(dest).removeRecursively();
        return error;
    }
    if (newName) *newName = name;
    return {};
}

inline QString importArchive(const QString& folder, const QString& from, QString* newName, const CopyProgress& progress) {
    const auto invalid = QStringLiteral("Couldn't read that Frond session archive.");
    if (!QDir().mkpath(folder)) return QStringLiteral("Couldn't save the session.");
    QTemporaryDir staged(QFileInfo(folder).absolutePath() + "/.import-XXXXXX");
    if (!staged.isValid()) return QStringLiteral("Couldn't save the session.");
    mz_zip_archive zip{};
    if (!mz_zip_reader_init_file(&zip, QFile::encodeName(from).constData(), 0)) return invalid;
    struct Archive { mz_zip_archive& zip; ~Archive() { mz_zip_reader_end(&zip); } } close{zip};
    int sessions = 0;
    const auto count = mz_zip_reader_get_num_files(&zip);
    for (mz_uint i = 0; i < count; ++i) {
        mz_zip_archive_file_stat entry{};
        if (!mz_zip_reader_file_stat(&zip, i, &entry)) return invalid;
        if (mz_zip_reader_is_file_a_directory(&zip, i)) continue;
        const auto name = QString::fromUtf8(entry.m_filename);
        if (name != "session.frond" && name != "sd.frondsd" && name != "sd2.frondsd" &&
            name != "ms.frondms" && name != "ms.frondmsp" && name != "nand.frondnand" &&
            name != "slot.json" && name != "slot2.json" && name != "session.frond.settings.json" && !zaurusFileName(name)) return invalid;
        if (name == "session.frond" && ++sessions > 1) return invalid;
        const quint64 limit = name == zaurusCf ? (1ull << 37)
                            : name == zaurusCfId || name == zaurusCfCommit ? 32
                            : name == zaurusNand ? spitzLargeNandDbkSize
                            : name == zaurusProm ? 8ull << 20
                            : name.endsWith(".frond") ? 512ull << 20
                            : name.endsWith(".json") ? 1ull << 20
                            : (2048ull << 20) + (1ull << 20);
        if (entry.m_uncomp_size > limit) return invalid;
        QFile file(staged.filePath(name));
        if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly)) return invalid;
        struct Write {
            QFile& file;
            const CopyProgress& progress;
            qint64 size;
            bool sparse;
            bool cancelled = false;
        } write{file, progress, qint64(entry.m_uncomp_size), name == zaurusCf || name == zaurusExternalCf};
        const auto append = [](void* context, mz_uint64 offset, const void* bytes, size_t size) -> size_t {
            auto& state = *static_cast<Write*>(context);
            const auto limit = mz_uint64(state.size);
            if (offset > limit || size > limit - offset) return 0;
            if (state.progress && !state.progress(qint64(offset + size), state.size)) {
                state.cancelled = true;
                return 0;
            }
            const auto* data = static_cast<const char*>(bytes);
            if (state.sparse && std::all_of(data, data + size, [](char ch) { return ch == 0; }))
                return state.file.seek(qint64(offset + size)) ? size : 0;
            return state.file.write(data, qint64(size)) == qint64(size) ? size : 0;
        };
        if (!mz_zip_reader_extract_to_callback(&zip, i, append, &write, 0) ||
            (write.sparse && !file.resize(file.pos())) || !file.flush() || file.size() != write.size)
            return write.cancelled ? cancelledText() : invalid;
    }
    if (sessions != 1) return invalid;
    if (!frondFirmware::isZaurus(frondFirmware::deviceFromId(readHeader(staged.filePath("session.frond")).device))) {
        for (const auto& entry : QDir(staged.path()).entryList(QDir::Files))
            if (zaurusFileName(entry)) return invalid;
    }
    return importFolder(folder, staged.path(), newName, progress, QFileInfo(from).completeBaseName());
}

// Copies a session file or machine folder in as a new session. Returns an error message, or empty and the new name.
// `progress` follows the card copies and the NAND unpack; false stops it and gives cancelledText().
inline QString importFile(const QString& folder, const QString& from, QString* newName = nullptr,
                          const std::function<bool(qint64, qint64)>& progress = {}) {
    if (QFileInfo(from).isDir()) return importFolder(folder, from, newName, progress);
    if (QFileInfo(from).suffix().compare("zip", Qt::CaseInsensitive) == 0) return importArchive(folder, from, newName, progress);
    if (frondDanaSession::inspect(from).wrapped)
        return QStringLiteral("Importing an independent-card session isn't available yet. Keep its complete portable folder.");
    const auto header = readHeader(from);
    if (const auto error = importError(header); !error.isEmpty()) return error;
    if (frondFirmware::isZaurus(frondFirmware::deviceFromId(header.device))) {
        const auto dir = machineDirOf(from);
        if (QFileInfo(sessionFrondIn(dir)).canonicalFilePath() != QFileInfo(from).canonicalFilePath())
            return QStringLiteral("Choose the session from its complete Zaurus machine folder.");
        return importFolder(folder, dir, newName, progress);
    }
    if (!QDir().mkpath(folder)) return QStringLiteral("Couldn't save the session.");
    auto base = cleanName(QFileInfo(from).completeBaseName());
    if (base.isEmpty()) base = frondFirmware::deviceName(frondFirmware::deviceFromId(header.device));
    const auto name = reserve(folder, base, header.device);
    if (name.isEmpty()) return QStringLiteral("Couldn't save the session.");
    const auto destDir = machineDir(folder, name);
    const auto target = filePath(folder, name);
    const auto fail = [&] {
        QDir(destDir).removeRecursively();
        return QStringLiteral("Couldn't save the session.");
    };
    QFile::remove(markerPath(target));
    const auto part = target + ".part";
    QFile::remove(part);
    if (!QFile::copy(from, part) || !QFile::rename(part, target)) return fail();
    // Cards beside it are copied, settling an unfinished SD save as copyPackable does.
    const auto sourceDir = QFileInfo(from).absolutePath();
    const auto settle = sdSettleOf(sourceDir, from), nandSettle = sdSettleOf(sourceDir, from, true),
                 sd2Settle = sdSettleOf(sourceDir, from, false, true);
    // One count for the card copies, then the NAND unpack.
    QList<QPair<QString, QString>> siblings;  // source, destination
    qint64 copyTotal = 0, copied = 0;
    for (const auto* sibling : {"sd.frondsd", "sd2.frondsd", "ms.frondms", "ms.frondmsp", "nand.frondnand"}) {
        auto src = sourceDir + '/' + sibling;
        if (!settle.full.isEmpty() && QLatin1String(sibling) == settle.sibling) src = settle.full;
        if (!nandSettle.full.isEmpty() && QLatin1String(sibling) == nandSettle.sibling) src = nandSettle.full;
        if (!sd2Settle.full.isEmpty() && QLatin1String(sibling) == sd2Settle.sibling) src = sd2Settle.full;
        if (!QFileInfo::exists(src)) continue;
        siblings.append({src, destDir + '/' + sibling});
        copyTotal += QFileInfo(src).size();
    }
    const qint64 packedBytes =
        QFileInfo::exists(sourceDir + "/nand.frondnand") ? 0 : QFileInfo(sourceDir + "/nand.frondnand.gz").size();
    bool stopped = false;
    const CopyProgress copyWatch = [&](qint64 done, qint64) {
        if (progress && !progress(done, copyTotal + packedBytes)) stopped = true;
        return !stopped;
    };
    for (const auto& [src, dest] : siblings)
        if (!copyChunked(src, dest, &copied, copyTotal, copyWatch)) {
            QDir(destDir).removeRecursively();
            return stopped ? cancelledText() : QStringLiteral("Couldn't save the session.");
        }
    if (!settle.journal.isEmpty() && !applySdJournalCopy(settle.journal, destDir + '/' + settle.sibling)) return fail();
    if (!nandSettle.journal.isEmpty() && !applySdJournalCopy(nandSettle.journal, destDir + '/' + nandSettle.sibling)) return fail();
    if (!sd2Settle.journal.isEmpty() && !applySdJournalCopy(sd2Settle.journal, destDir + '/' + sd2Settle.sibling)) return fail();
    for (const auto* slotFile : {"slot.json", "slot2.json"})
        if (QFileInfo(sourceDir + '/' + slotFile).isFile() && !QFile::copy(sourceDir + '/' + slotFile, destDir + '/' + slotFile)) return fail();
    const CopyProgress unpackWatch = [&](qint64 done, qint64 total) {
        return !progress || progress(copyTotal + done, copyTotal + total);
    };
    if (const auto error = unpackNand(sourceDir, destDir, unpackWatch); !error.isEmpty()) {
        QDir(destDir).removeRecursively();
        return error;
    }
    if (const auto error = checkImportedSiblings(destDir, target, frondCards::readSlot(destDir).swap || frondCards::readSlot(destDir, 1).swap);
        !error.isEmpty()) {
        QDir(destDir).removeRecursively();
        return error;
    }
    if (const auto error = adoptImportedCard(folder, destDir); !error.isEmpty()) {
        QDir(destDir).removeRecursively();
        return error;
    }
    Preferences prefs;
    if (readPreferences(from, &prefs)) {
        if (const auto error = writePreferences(target, prefs); !error.isEmpty()) return fail();
    }
    if (newName) *newName = name;
    return {};
}

// A folder holding one real session, named <folder>.frond or session.frond, and only that
// session's own files: its settings, lock, cards and their temps and generations.
inline bool isMachineFolder(const QString& dir) {
    const QFileInfo info(dir);
    if (!info.isDir() || info.isSymLink()) return false;
    const auto entries = QDir(dir).entryInfoList(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot);
    QString stem;
    bool zaurus = false;
    for (const auto& candidate : {info.fileName(), QStringLiteral("session")}) {
        const auto file = dir + '/' + candidate + ".frond";
        const QFileInfo session(file);
        if (!session.isFile() || session.isSymLink()) continue;
        const auto header = readHeader(file);
        if (!header.readable || header.magic != magic) return false;
        zaurus = frondFirmware::isZaurus(frondFirmware::deviceFromId(header.device));
        stem = candidate;
        break;
    }
    if (stem.isEmpty()) return false;
    for (const auto& entry : entries) {
        const auto name = entry.fileName();
        if (!entry.isFile() || entry.isSymLink() || !machineFileName(name)) return false;
        if (zaurusFileName(name) && !zaurus) return false;
        if (zaurusFileName(name) || ignoredName(name) || name == "sd.frondsd" || name == "sd2.frondsd" || name == "ms.frondms" || name == "ms.frondmsp" || name == "nand.frondnand" ||
            name == "nand.frondnand.gz" ||
            name == "slot.json" || name == "slot2.json")
            continue;
        // Every .frond, settings, lock or marker file has to belong to the one session.
        const auto own = stem + ".frond";
        if (name != own && name != own + ".settings.json" && name != own + ".lock" && name != own + ".new" && name != own + ".work" &&
            name != own + ".core")
            return false;
    }
    return true;
}

// Deletes a machine folder file by file, so anything that isn't Frond's stays, and the folder with it.
inline bool removeMachineFolder(const QString& dir) {
    QDir folder(dir);
    for (const auto& entry : folder.entryInfoList(QDir::Files | QDir::Hidden | QDir::System))
        if (machineFileName(entry.fileName())) QFile::remove(entry.absoluteFilePath());
    return QDir().rmdir(dir);
}

inline bool emptyFolder(const QString& dir) {
    const QFileInfo info(dir);
    return info.isDir() && !info.isSymLink() &&
           QDir(dir).entryList(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot).isEmpty();
}

// Why `dir` can't be written as a machine folder; empty when it can. *existing is set when it
// is a session that would be replaced. An empty folder becomes the new session's folder.
inline QString exportTargetError(const QString& dir, bool* existing = nullptr) {
    if (existing) *existing = false;
    const QFileInfo info(dir);
    if (!info.exists() && !info.isSymLink()) return {};
    if (emptyFolder(dir)) return {};
    if (!isMachineFolder(dir))
        return QStringLiteral("There is already something called %1 there that isn't a Frond session.").arg(info.fileName());
    if (existing) *existing = true;
    return {};
}

// Where publishStaged keeps the session it replaces until the copy is in place. The ".old"
// suffix keeps it apart from the staged copy, which is named like the destination.
inline QString stagedOriginal(const QString& staging, const QString& dest) {
    return staging + '/' + QFileInfo(dest).fileName() + ".old";
}

// Deletes what this code put in a staging folder, then the folder. A replaced session still
// waiting in it is never deleted, so the folder stays.
inline void removeStaging(const QString& staging) {
    if (staging.isEmpty()) return;
    for (const auto& entry : QDir(staging).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden))
        if (!entry.fileName().endsWith(".old")) removeMachineFolder(entry.absoluteFilePath());
    removeMachineFolder(staging);
    QDir().rmdir(staging);
}

inline QDateTime newestIn(const QString& dir) {
    auto newest = QFileInfo(dir).lastModified();
    QDirIterator it(dir, QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        it.next();
        newest = std::max(newest, it.fileInfo().lastModified());
    }
    return newest;
}

// Staging folders for `dest` left by a Frond that stopped mid-copy: once nothing in them has
// changed for 10 minutes and `dest` isn't open, a replaced session goes back if `dest` is gone,
// and the rest is deleted. A replaced session is never deleted here.
inline void removeStaleStaging(const QString& dest) {
    const QFileInfo info(dest);
    const auto destFrond = dest + '/' + info.fileName() + ".frond";
    if (QFileInfo::exists(destFrond + ".lock") && inUse(destFrond)) return;
    const auto cutoff = QDateTime::currentDateTime().addSecs(-10 * 60);
    const auto prefix = '.' + info.fileName() + ".frond.tmp-";
    for (const auto& entry : QDir(info.absolutePath()).entryInfoList(QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot)) {
        if (!entry.fileName().startsWith(prefix) || entry.isSymLink()) continue;
        const auto staging = entry.absoluteFilePath();
        if (newestIn(staging) >= cutoff) continue;
        const auto original = stagedOriginal(staging, dest);
        if (QFileInfo(original).isDir() && !QFileInfo::exists(dest) && !QFileInfo(dest).isSymLink()) {
            std::error_code error;
            std::filesystem::rename(original.toStdString(), dest.toStdString(), error);
        }
        removeStaging(staging);
    }
}

// A new hidden folder beside `dest` that holds the copy until it is complete.
inline QString makeStaging(const QString& dest) {
    const QFileInfo info(dest);
    removeStaleStaging(dest);
    for (int tries = 0; tries < 100; tries++) {
        QString suffix;
        for (int i = 0; i < 6; i++) suffix += QChar('a' + int(QRandomGenerator::global()->bounded(26)));
        const auto staging = info.absolutePath() + "/." + info.fileName() + ".frond.tmp-" + suffix;
        if (QFileInfo::exists(staging)) continue;
        if (QDir().mkdir(staging)) return staging;
        if (!QDir().mkpath(info.absolutePath())) return {};
    }
    return {};
}

// Moves the finished copy staging/<name> to `dest`. An existing session at `dest` moves into the
// staging folder first and is deleted only once the copy is in place. If it can't be put back
// after a failed swap it stays in the staging folder and the message says where.
inline QString publishStaged(const QString& staging, const QString& dest) {
    const auto staged = staging + '/' + QFileInfo(dest).fileName();
    const auto name = QFileInfo(dest).fileName();
    std::error_code error;
    if (emptyFolder(dest) && !QDir().rmdir(dest)) return QStringLiteral("Couldn't save the session.");
    if (QFileInfo::exists(dest) || QFileInfo(dest).isSymLink()) {
        if (!isMachineFolder(dest)) return QStringLiteral("There is already something called %1 there that isn't a Frond session.").arg(name);
        const auto old = stagedOriginal(staging, dest);
        std::filesystem::rename(dest.toStdString(), old.toStdString(), error);
        if (error) return QStringLiteral("Couldn't replace %1.").arg(name);
        std::filesystem::rename(staged.toStdString(), dest.toStdString(), error);
        if (error) {
            std::error_code back;
            std::filesystem::rename(old.toStdString(), dest.toStdString(), back);
            if (back) return QStringLiteral("Couldn't replace %1. The original session is now in %2.").arg(name, QDir::toNativeSeparators(old));
            return QStringLiteral("Couldn't replace %1.").arg(name);
        }
        removeMachineFolder(old);
    } else {
        std::filesystem::rename(staged.toStdString(), dest.toStdString(), error);
        if (error) return QStringLiteral("Couldn't save the session.");
    }
    removeStaging(staging);
    return {};
}

inline QString exportDestDir(const QString& to) {
    const QFileInfo target(to);
    // <name>/<name>.frond is the machine folder itself.
    if (target.suffix() == "frond" && QFileInfo(target.absolutePath()).fileName() == target.completeBaseName())
        return target.absolutePath();
    if (target.suffix() == "frond") return target.absolutePath() + '/' + target.completeBaseName();
    return target.absoluteFilePath();
}

// Copies packable files out as a machine folder. `to` is a directory, or a .frond path whose stem
// is the folder. Only a folder that is already a Frond session is replaced. Safe off the GUI
// thread; `progress` follows the copy and the NAND pack, and false stops it, giving cancelledText().
inline QString exportFile(const Info& info, const QString& to, const std::function<bool(qint64, qint64)>& progress = {}) {
    if (frondDanaSession::inspect(info.path).wrapped)
        return QStringLiteral("This session has independent cards. Open it and export a portable folder.");
    const auto destDir = exportDestDir(to);
    const auto destName = QFileInfo(destDir).fileName();
    const auto sourceDir = machineDirOf(info.path);
    const auto sourceCanon = QFileInfo(sourceDir).canonicalFilePath();
    const auto sourceFrond = QFileInfo(info.path).canonicalFilePath();
    const QFileInfo toInfo(to);
    if (toInfo.exists() && !sourceFrond.isEmpty() && toInfo.canonicalFilePath() == sourceFrond)
        return QStringLiteral("That is the session itself.");
    const QFileInfo destInfo(destDir);
    if (destInfo.exists() && destInfo.canonicalFilePath() == sourceCanon) return QStringLiteral("That is the session itself.");
    if (const auto error = exportTargetError(destDir); !error.isEmpty()) return error;
    const auto destFrond = sessionFrondIn(destDir);
    if (QFileInfo::exists(destFrond + ".lock") && inUse(destFrond))
        return QStringLiteral("That session is open in another Frond.");
    QLockFile targetLock(destFrond + ".lock"); targetLock.setStaleLockTime(0);
    if (isMachineFolder(destDir) && !tryLockSession(targetLock, destFrond)) return QStringLiteral("That session is open in another Frond.");
    // The session's lock for the copy, so Cards and other windows leave its media alone as they do
    // for a running machine. One held already is a running machine, which they leave alone anyway.
    QLockFile sourceLock(info.path + ".lock");
    sourceLock.setStaleLockTime(0);
    const bool zaurus = frondFirmware::isZaurus(frondFirmware::deviceFromId(info.device));
    if (!tryLockSession(sourceLock, info.path) && zaurus)
        return QStringLiteral("Stop the Zaurus before exporting its session.");
    const auto staging = makeStaging(destDir);
    if (staging.isEmpty()) return QStringLiteral("Couldn't export the session.");
    const auto part = staging + '/' + destName;
    if (const auto error = copyPackable(sourceDir, part, destName, progress, true); !error.isEmpty()) {
        removeStaging(staging);
        return error;
    }
    if (zaurus) {
        const auto error = checkImportedSiblings(part, part + '/' + destName + ".frond",
                                                 frondCards::readSlot(part).swap || frondCards::readSlot(part, 1).swap,
                                                 zaurusCfSwapOf(part).has_value(), true);
        if (!error.isEmpty()) {
            removeStaging(staging);
            return error;
        }
    }
    if (QFileInfo::exists(preferencesPath(info.path))) {
        Preferences prefs;
        if (readPreferences(info.path, &prefs)) {
            if (const auto error = writePreferences(part + '/' + destName + ".frond", prefs); !error.isEmpty()) {
                removeStaging(staging);
                return error;
            }
        }
    }
    // Carry the destination lock through the folder rename. An Android folder can have a
    // different session file name, so the new name is locked until the old lock is released.
    const auto stagedLock = part + '/' + destName + ".frond.lock";
    const auto oldLockName = QFileInfo(destFrond).fileName() + ".lock";
    const auto oldNameInStage = part + '/' + oldLockName;
    if (zaurus && targetLock.isLocked() &&
        (!QFile::copy(destFrond + ".lock", stagedLock) ||
         (oldNameInStage != stagedLock && !QFile::copy(destFrond + ".lock", oldNameInStage)))) {
        removeStaging(staging);
        return QStringLiteral("Couldn't lock the exported session.");
    }
    if (const auto error = publishStaged(staging, destDir); !error.isEmpty()) {
        removeStaging(staging);
        return error;
    }
    if (zaurus && targetLock.isLocked()) {
        targetLock.unlock();
        if (oldNameInStage != stagedLock) QFile::remove(destDir + '/' + destName + ".frond.lock");
    }
    return {};
}

}
#endif
