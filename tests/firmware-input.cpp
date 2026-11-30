#include <QtTest>
#include <QTemporaryDir>
#include "FirmwareStore.h"

using frondFirmware::Device;
// Sparse synthetic E2 NOR: card header at 'at' with the Palm company id and the E2 HAL id.
static void e2Nor(QFile& nor, qint64 size, qint64 at, quint32 hal = 0x68737072) {
    nor.resize(0); nor.resize(size);
    auto put = [&](qint64 offset, quint32 value) {
        const char bytes[4] = {char(value), char(value >> 8), char(value >> 16), char(value >> 24)};
        nor.seek(offset); nor.write(bytes, 4);
    };
    put(at + 8, 0xfeedbeef); put(at + 0x80, 0x50616c6d); put(at + 0x84, hal);
    nor.flush();
}

// Sparse synthetic Zire 72 NOR: PalmCard small card at 0x0 and big card at 'bigAt' running
// 'bigLength' bytes, both with the Palm company id and 'hal'.
static void zireNor(QFile& nor, qint64 size = 14942208, quint32 hal = 0x615a3732, qint64 smallAt = 0,
                    qint64 bigAt = 0x20000, qint64 bigLength = 14942208 - 0x20000) {
    nor.resize(0); nor.resize(size);
    auto put = [&](qint64 offset, quint32 value) {
        const char bytes[4] = {char(value), char(value >> 8), char(value >> 16), char(value >> 24)};
        nor.seek(offset); nor.write(bytes, 4);
    };
    for (auto [at, length] : {std::pair<qint64, qint64>{smallAt, 0x10000}, {bigAt, bigLength}}) {
        if (at + 0x90 > size) continue;
        put(at + 8, 0xfeedbeef); nor.seek(at + 0x10); nor.write("PalmCard", 9);
        put(at + 0x6c, quint32(length)); put(at + 0x80, 0x50616c6d); put(at + 0x84, hal);
    }
    nor.flush();
}

// Sparse synthetic 68k ROM: the big-endian card header at 0 with the reset vector in the ROM at 0x10c00000.
static void rom68k(QFile& rom, qint64 size, quint16 version, quint16 flags = 0x0020, quint32 company = 0, quint32 hal = 0,
                   quint32 resetOffset = 0x822a, quint32 base = 0x10c00000) {
    rom.resize(0); rom.resize(size);
    auto be = [&](qint64 at, quint32 value, int bytes) {
        char out[4];
        for (int i = 0; i < bytes; ++i) out[i] = char(value >> (8 * (bytes - 1 - i)));
        rom.seek(at); rom.write(out, bytes);
    };
    be(0, 0x3000, 4); be(4, base + resetOffset, 4); be(8, 0xfeedbeef, 4);
    be(0x0c, version, 2); be(0x0e, flags, 2);
    rom.seek(0x10); rom.write("PalmCard", 9);
    be(0x6c, quint32(size), 4);
    if (version >= 5) { be(0x7e, company, 4); be(0x82, hal, 4); }
    rom.flush();
}

class FirmwareInputTest : public QObject {
    Q_OBJECT
 private slots:
    // Each group lists its devices oldest first; the Zodiac 1 comes before the Zodiac 2, the E3 straight after the E2.
    void pickerGroupOrder() {
        const auto ids = [](DeviceGroup5 group) {
            QStringList result;
            for (auto d : frondFirmware::devicesInGroup(group)) result << frondFirmware::deviceId(d);
            return result;
        };
        QCOMPARE(ids(DeviceGroup5::palmOs5), QStringList({"palm-zire-31", "palm-zire-72", "palm-e2", "palm-e2-franken", "palm-tx", "palm-z22"}));
        QCOMPARE(ids(DeviceGroup5::palmClassic), QStringList({"pilot-1000", "pilot-5000", "pilot-professional", "pilot-personal",
            "pilot-2mb-upgrade", "pilot-original-2mb-upgrade", "palm-iii", "palm-iiix",
            "palm-v", "palm-iiie", "palm-vx", "palm-iiixe", "palm-iiic",
            "palm-m100", "palm-m105", "palm-m500", "palm-m505", "palm-m125", "palm-m515", "palm-m130", "palm-m520"}));
        QCOMPARE(ids(DeviceGroup5::sonyClie), QStringList({"sony-clie-t415", "sony-clie-tg50"}));
        QCOMPARE(ids(DeviceGroup5::tapwave), QStringList({"tapwave-zodiac-1", "tapwave-zodiac-2"}));
        QCOMPARE(ids(DeviceGroup5::hp), QStringList({"hp-ipaq-rx1950"}));
        QCOMPARE(ids(DeviceGroup5::alphaSmart), QStringList({"alphasmart-dana", "alphasmart-dana-wireless"}));
        QCOMPARE(ids(DeviceGroup5::ibm), QStringList({"ibm-workpad-c500"}));
        QCOMPARE(ids(DeviceGroup5::sharp), QStringList({"sharp-zaurus-sl-c3000", "sharp-zaurus-sl-c1000",
            "sharp-zaurus-sl-c3100", "sharp-zaurus-sl-c3200"}));
        size_t total = 0;
        for (auto group : deviceGroups5) total += frondFirmware::devicesInGroup(group).size();
        QCOMPARE(total, frondFirmware::devices.size());
    }
    // The last 3 devices, newest first; a repeat moves to the front.
    void recentDevices() {
        QStringList recent;
        for (const char* id : {"palm-tx", "palm-e2", "palm-v"}) recent = frondFirmware::pushRecentDevice(recent, id);
        QCOMPARE(recent, QStringList({"palm-v", "palm-e2", "palm-tx"}));
        recent = frondFirmware::pushRecentDevice(recent, "palm-tx");
        QCOMPARE(recent, QStringList({"palm-tx", "palm-v", "palm-e2"}));
        recent = frondFirmware::pushRecentDevice(recent, "palm-m515");
        QCOMPARE(recent, QStringList({"palm-m515", "palm-tx", "palm-v"}));
        QCOMPARE(frondFirmware::pushRecentDevice(recent, QString()), recent);
    }
    void palmZ22() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath("synthetic-z22");
        QFile nand(path);
        QVERIFY(nand.open(QIODevice::ReadWrite));
        QVERIFY(nand.resize(palmZ22NandBytes5));
        auto put = [&](qint64 offset, const QByteArray& bytes) {
            QVERIFY(nand.seek(offset));
            QCOMPARE(nand.write(bytes), qint64(bytes.size()));
        };
        put(0, QByteArray::fromHex("18f09fe5"));
        put(0x40, "sectIPL1");
        put(0x58, "TIGA");
        put(0x1a0, QByteArray::fromHex("0400004c"));
        put(0x5a4, QByteArray::fromHex("0c00004e"));
        put(0x14a10, "sectSPL1");
        QVERIFY(nand.flush());
        QCOMPARE(frondFirmware::detectDevice(path), Device::z22);
        QCOMPARE(frondFirmware::deviceFromId("palm-z22"), Device::z22);
        QVERIFY(frondFirmware::serialAbsent(Device::z22) && frondFirmware::serialAbsent(Device::zire31));
        QVERIFY(!frondFirmware::serialAbsent(Device::e2));
        Device resolved = Device::automatic;
        QVERIFY(frondFirmware::validateFiles(Device::automatic, path, {}, &resolved).isEmpty());
        QCOMPARE(resolved, Device::z22);
        QVERIFY(frondFirmware::validateFiles(Device::z22, path, {}, &resolved).isEmpty());
        const auto store = dir.filePath("firmware");
        QVERIFY(frondFirmware::importImages(store, Device::automatic, path, {}, &resolved).isEmpty());
        QCOMPARE(resolved, Device::z22);
        QVERIFY(frondFirmware::ready(store, Device::z22));
        QVERIFY(frondFirmware::storedNand(store, Device::z22).isEmpty());
        QVERIFY(frondFirmware::storedPrimaryFirmware(store, Device::z22).endsWith("/palm-z22/boot-nand.bin"));
        QVERIFY(frondFirmware::validateFiles(Device::z22, path, path).contains("one NAND"));
        QVERIFY(frondFirmware::validateFiles(Device::e2, path, {}).contains("Choose Palm Z22"));
        const auto e2Path = dir.filePath("synthetic-e2");
        QFile e2(e2Path);
        QVERIFY(e2.open(QIODevice::ReadWrite));
        e2Nor(e2, 8 << 20, 0x20000);
        QVERIFY(frondFirmware::validateFiles(Device::e2, e2Path, path).contains("for the Palm Z22"));
        put(0x14a10, "sectIPL1");
        QVERIFY(nand.flush());
        QCOMPARE(frondFirmware::detectDevice(path), Device::automatic);
        QVERIFY(!frondFirmware::importImages(store, Device::z22, path, {}).isEmpty());
        QVERIFY(frondFirmware::ready(store, Device::z22));
    }

    void zodiac() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath("synthetic-zodiac");
        QFile nor(path);
        QVERIFY(nor.open(QIODevice::ReadWrite));
        zireNor(nor, 8192000, 0x4d583161, 0, 0x20000, 8192000 - 0x20000);
        const char company[] = {0x76, 0x77, 0x70, 0x54};
        for (qint64 at : {qint64(0x80), qint64(0x20080)}) {
            QVERIFY(nor.seek(at));
            QCOMPARE(nor.write(company, 4), qint64(4));
        }
        nor.flush();
        // The same NOR serves both models. Auto still selects the Zodiac 2.
        const auto zodiac = frondFirmware::deviceFromId("tapwave-zodiac-2");
        const auto zodiac1 = frondFirmware::deviceFromId("tapwave-zodiac-1");
        QVERIFY(frondFirmware::isZodiac(zodiac) && frondFirmware::isZodiac(zodiac1));
        QCOMPARE(frondFirmware::detectDevice(path), zodiac);
        for (Device selected : {Device::automatic, zodiac, zodiac1}) {
            Device resolved = Device::automatic;
            QCOMPARE(frondFirmware::validateFiles(selected, path, {}, &resolved), QString());
            QCOMPARE(resolved, selected == Device::automatic ? zodiac : selected);
        }
        for (Device selected : {Device::tx, Device::e2})
            QCOMPARE(frondFirmware::validateFiles(selected, path, {}),
                     QStringLiteral("This is a Tapwave Zodiac 2 NOR image. Choose Tapwave Zodiac 2."));
        QVERIFY(!frondFirmware::validateFiles(Device::zire72, path, {}).isEmpty());
        QCOMPARE(frondFirmware::validateFiles(zodiac, path, path), QStringLiteral("This device has no NAND. Leave the NAND image empty."));
        // Install, application list and hard reset, with no 68k-only controls.
        QVERIFY(frondFirmware::guestServices(zodiac) && frondFirmware::guestServices(Device::tx) && !frondFirmware::runs68k(zodiac));
    }
    // The rx1950 by CEBL.nbf's size, then both files by SHA-256; these are the right sizes with the wrong bytes.
    void rx1950() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto ceblPath = dir.filePath("CEBL.nbf"), ceosPath = dir.filePath("CEOS.nbf");
        QFile cebl(ceblPath), ceos(ceosPath);
        QVERIFY(cebl.open(QIODevice::WriteOnly) && cebl.resize(qint64(rx1950Cebl5.bytes)));
        QVERIFY(ceos.open(QIODevice::WriteOnly) && ceos.resize(qint64(rx1950Ceos5.bytes)));
        cebl.close(); ceos.close();
        const auto rx1950 = frondFirmware::deviceFromId("hp-ipaq-rx1950");
        QVERIFY(rx1950 != Device::automatic);
        QCOMPARE(frondFirmware::detectDevice(ceblPath), rx1950);
        QCOMPARE(frondFirmware::validateFiles(Device::automatic, ceblPath, {}),
                 QStringLiteral("Choose the OS image (CEOS.nbf) for the HP iPAQ rx1950."));
        QCOMPARE(frondFirmware::validateFiles(rx1950, ceblPath, ceosPath),
                 QStringLiteral("The NOR image must be CEBL.nbf from HP's WM5 ROM 1.01.00 ENG."));
        // Allow other firmware: HP's size is enough, and an empty NOR reuses the stored one.
        {
            QFile other(dir.filePath("other.nbf"));
            QVERIFY(other.open(QIODevice::WriteOnly) && other.resize(264794));
            other.close();
            QFile wrong(dir.filePath("wrong.nbf"));
            QVERIFY(wrong.open(QIODevice::WriteOnly) && wrong.resize(264793));
            wrong.close();
            const auto otherPath = other.fileName(), wrongPath = wrong.fileName();
            QCOMPARE(frondFirmware::validateFiles(rx1950, otherPath, ceosPath, nullptr, true), QString());
            QCOMPARE(frondFirmware::validateFiles(rx1950, wrongPath, ceosPath, nullptr, true),
                     QStringLiteral("The NOR image must be a 264,794-byte CEBL.nbf."));
            QCOMPARE(frondFirmware::validateFiles(rx1950, QString(), ceosPath, nullptr, true, otherPath), QString());
            QCOMPARE(frondFirmware::validateFiles(rx1950, QString(), ceosPath, nullptr, true, dir.filePath("none")),
                     QStringLiteral("Choose a NOR image (CEBL.nbf). There's no earlier one to reuse."));
            QCOMPARE(frondFirmware::importWarning(rx1950, ceosPath, true), QString());
            // Off: the same files fail as before.
            QCOMPARE(frondFirmware::validateFiles(rx1950, otherPath, ceosPath),
                     QStringLiteral("The NOR image must be CEBL.nbf from HP's WM5 ROM 1.01.00 ENG."));
            QVERIFY(!frondFirmware::validateFiles(rx1950, QString(), ceosPath, nullptr, false, otherPath).isEmpty());
        }
        QVERIFY(!frondFirmware::firmwareFileMatches(ceosPath, rx1950Ceos5));
        // The OS image: HP's by hash, any other .nbf that lays out, and the rest refused.
        QCOMPARE(int(frondFirmware::rx1950OsImage(ceosPath)), int(frondFirmware::Rx1950Os::other));
        QVERIFY(frondFirmware::importWarning(rx1950, ceosPath).contains("isn't HP's tested CEOS.nbf"));
        QVERIFY(frondFirmware::importWarning(Device::tx, ceosPath).isEmpty());
        QFile raw(dir.filePath("raw.nb0"));
        QVERIFY(raw.open(QIODevice::WriteOnly) && raw.write(QByteArray(100000, '\x12')) > 0);
        raw.close();
        QCOMPARE(int(frondFirmware::rx1950OsImage(raw.fileName())), int(frondFirmware::Rx1950Os::unusable));
        QCOMPARE(int(frondFirmware::rx1950OsImage(dir.filePath("missing"))), int(frondFirmware::Rx1950Os::unusable));
        QFile bad(dir.filePath("bad.nbf"));
        QVERIFY(bad.open(QIODevice::WriteOnly) && bad.write(QByteArray(0xa5a + 520, '\x12')) > 0);  // logical sector 0x12121212
        bad.close();
        QCOMPARE(int(frondFirmware::rx1950OsImage(bad.fileName())), int(frondFirmware::Rx1950Os::unusable));
        QVERIFY(!frondFirmware::firmwareFileMatches(dir.filePath("missing"), rx1950Cebl5));
        QVERIFY(!frondFirmware::palmOs(rx1950) && frondFirmware::palmOs(Device::tx) && frondFirmware::fastByDefault(rx1950));
        for (const auto zaurus : {Device::zaurus, Device::zaurusC1000, Device::zaurusC3100, Device::zaurusC3200})
            QVERIFY(frondFirmware::coreDefaultsFast(zaurus) && !frondFirmware::fastByDefault(zaurus));
        QVERIFY(frondFirmware::installsToCard(rx1950) && frondFirmware::ceHardReset(rx1950) && frondFirmware::usbNetwork(rx1950));
        QVERIFY(!frondFirmware::installsToCard(Device::tx) && !frondFirmware::usbNetwork(Device::tx));
    }
    void txFiles() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto norPath = dir.filePath("synthetic-nor");
        const auto nandPath = dir.filePath("synthetic-nand");
        QVERIFY(!frondFirmware::validateTxFiles(norPath, nandPath).isEmpty());
        QFile nor(norPath), nand(nandPath);
        QVERIFY(nor.open(QIODevice::ReadWrite)); QVERIFY(nand.open(QIODevice::ReadWrite));
        QVERIFY(nor.resize(16u << 20)); QVERIFY(nand.resize(2112u * 64 * 1024));
        // Sparse synthetic files exercise geometry without firmware data.
        QVERIFY(frondFirmware::validateTxFiles(norPath, nandPath).isEmpty());
        QVERIFY(nand.resize(128u << 20)); // NAND without spare bytes.
        QVERIFY(!frondFirmware::validateTxFiles(norPath, nandPath).isEmpty());
        QVERIFY(nand.resize(2112u * 64 * 1024));
        QVERIFY(nor.resize((16u << 20) - 1));
        QVERIFY(!frondFirmware::validateTxFiles(norPath, nandPath).isEmpty());
        QVERIFY(!frondFirmware::validateTxFiles(dir.path(), nandPath).isEmpty());
        QVERIFY(!frondFirmware::validateTxFiles(nandPath, norPath).isEmpty());
    }
    void e2Files() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto norPath = dir.filePath("synthetic-nor"), nandPath = dir.filePath("synthetic-nand");
        QFile nor(norPath), nand(nandPath);
        QVERIFY(nor.open(QIODevice::ReadWrite)); QVERIFY(nand.open(QIODevice::ReadWrite));
        e2Nor(nor, 8 << 20, 0x20000);
        QVERIFY(nand.resize(34603008));
        Device device = Device::automatic;
        // NAND is optional for the E2; when given it must be the raw size.
        QVERIFY(frondFirmware::validateFiles(Device::e2, norPath, nandPath, &device).isEmpty());
        QCOMPARE(device, Device::e2);
        QVERIFY(frondFirmware::validateFiles(Device::e2, norPath, {}).isEmpty());
        QVERIFY(frondFirmware::validateFiles(Device::automatic, norPath, nandPath, &device).isEmpty());
        QCOMPARE(device, Device::e2);
        QCOMPARE(frondFirmware::detectDevice(norPath), Device::e2);
        QVERIFY(nand.resize(34603008 - 528));
        QVERIFY(!frondFirmware::validateFiles(Device::e2, norPath, nandPath).isEmpty());
        QVERIFY(!frondFirmware::validateFiles(Device::e2, norPath, dir.filePath("missing")).isEmpty());
        // Wrong NOR size or header place.
        e2Nor(nor, 16 << 20, 0x20000);
        QVERIFY(!frondFirmware::validateFiles(Device::e2, norPath, {}).isEmpty());
        e2Nor(nor, 8 << 20, 0x40000);
        QVERIFY(frondFirmware::validateFiles(Device::e2, norPath, {}).contains("0x20000"));
        e2Nor(nor, 8 << 20, 0);
        QVERIFY(!frondFirmware::validateFiles(Device::automatic, norPath, {}).isEmpty());
        // No header, or a header for another device.
        QVERIFY(nor.resize(0)); QVERIFY(nor.resize(8 << 20));
        QVERIFY(!frondFirmware::validateFiles(Device::e2, norPath, {}).isEmpty());
        QCOMPARE(frondFirmware::detectDevice(norPath), Device::automatic);
        QVERIFY(!frondFirmware::validateFiles(Device::automatic, norPath, {}).isEmpty());
        e2Nor(nor, 8 << 20, 0x20000, 0x446d4752);
        QVERIFY(!frondFirmware::validateFiles(Device::e2, norPath, {}).isEmpty());
    }
    void e2DenvfsFiles() {
        QTemporaryDir dir;
        const auto path = dir.filePath("denvfs"), nandPath = dir.filePath("nand");
        QFile nor(path), nand(nandPath);
        QVERIFY(nor.open(QIODevice::ReadWrite)); QVERIFY(nand.open(QIODevice::ReadWrite));
        auto make = [&] {
            e2Nor(nor, 6 << 20, 0x20000);
            nor.seek(0x20010); nor.write("rePalm", 7);
            nor.seek(0x20030); nor.write("Dmitry.GR", 10);
            const quint32 length = (6 << 20) - 0x20000;
            const char bytes[4] = {char(length), char(length >> 8), char(length >> 16), char(length >> 24)};
            nor.seek(0x2006c); nor.write(bytes, 4); nor.flush();
        };
        make();
        Device resolved = Device::automatic;
        QCOMPARE(frondFirmware::detectDevice(path), Device::e2);
        QVERIFY(frondFirmware::validateFiles(Device::automatic, path, {}, &resolved).isEmpty());
        QCOMPARE(resolved, Device::e2);
        QVERIFY(frondFirmware::validateFiles(Device::e2, path, {}).isEmpty());
        QVERIFY(!frondFirmware::validateFiles(Device::tx, path, {}).isEmpty());
        const auto e3 = frondFirmware::deviceFromId("palm-e2-franken");
        const auto chosenE3 = frondFirmware::validateFiles(e3, path, {});
        QVERIFY(chosenE3.contains("This is a") && chosenE3.contains("Choose Tungsten E2"));
        QVERIFY(!chosenE3.contains("must be"));
        QVERIFY(nand.resize(34603008));
        QVERIFY(frondFirmware::validateFiles(Device::e2, path, nandPath).isEmpty());
        QVERIFY(nand.resize(34603008 - 528));
        QVERIFY(frondFirmware::validateFiles(Device::e2, path, nandPath).contains("NAND"));
        // Every field of the alternate geometry must match, including string terminators.
        for (qint64 at : {0x20010, 0x20016, 0x20030, 0x20039, 0x2006c, 0x20080, 0x20084}) {
            make(); nor.seek(at); nor.write("x", 1); nor.flush();
            QVERIFY(!frondFirmware::validateFiles(Device::e2, path, {}).isEmpty());
            QVERIFY(!frondFirmware::validateFiles(Device::automatic, path, {}).isEmpty());
        }
        make(); QVERIFY(nor.resize((6 << 20) - 1));
        QVERIFY(!frondFirmware::validateFiles(Device::e2, path, {}).isEmpty());
        make();
        nor.seek(0x20000); const auto header = nor.read(0x88);
        nor.seek(0x20000); nor.write(QByteArray(0x88, '\0'));
        nor.seek(0x40000); nor.write(header); nor.flush();
        QVERIFY(!frondFirmware::validateFiles(Device::e2, path, {}).isEmpty());
        e2Nor(nor, 6 << 20, 0x20000);
        QVERIFY(!frondFirmware::validateFiles(Device::e2, path, {}).isEmpty());
    }
    void e3Files() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto e3 = frondFirmware::deviceFromId("palm-e2-franken");
        QVERIFY(e3 != Device::automatic);
        QCOMPARE(frondFirmware::deviceId(e3), QString("palm-e2-franken"));
        QCOMPARE(frondFirmware::deviceName(e3), QString("Tungsten E3"));
        const auto& profile = frondFirmware::profile(e3);
        QCOMPARE(profile.frontend.width, uint16_t(320));
        QCOMPARE(profile.frontend.height, uint16_t(480));
        QCOMPARE(profile.frontend.silkscreenHeight, uint16_t(0));
        QVERIFY(!QString::fromLatin1(profile.frontend.buttons).split('|').contains("power"));
        const auto caps = frondFirmware::capabilities(e3);
        QVERIFY(caps.sound && caps.serial && caps.keyboard && caps.usb && caps.infrared);
        QVERIFY(!caps.network && !caps.bluetooth && !caps.irPhone && caps.fastAudio && !caps.microphone);
        QCOMPARE(QString::fromLatin1(profile.frontend.fastAudioNorMd5), QString("a79f98bddd50c61e7eb89eee46eb81bd"));
        QVERIFY(frondFirmware::hasHotSyncButton(e3));
        for (auto device : {Device::tx, Device::e2, frondFirmware::deviceFromId("palm-iiix")})
            QVERIFY(frondFirmware::hasHotSyncButton(device));
        QVERIFY(!frondFirmware::hasHotSyncButton(Device::automatic));
        QVERIFY(!frondFirmware::hasHotSyncButton(frondFirmware::deviceFromId("sony-clie-tg50")));
        const auto norPath = dir.filePath("synthetic-e3"), nandPath = dir.filePath("synthetic-nand");
        QFile nor(norPath), nand(nandPath);
        QVERIFY(nor.open(QIODevice::ReadWrite)); QVERIFY(nand.open(QIODevice::ReadWrite));
        e2Nor(nor, 8 << 20, 0x20000, 0x446d4752);
        QCOMPARE(frondFirmware::detectDevice(norPath), e3);
        Device resolved = Device::automatic;
        QVERIFY(frondFirmware::validateFiles(Device::automatic, norPath, {}, &resolved).isEmpty());
        QCOMPARE(resolved, e3);
        QVERIFY(frondFirmware::validateFiles(e3, norPath, {}).isEmpty());
        QVERIFY(nand.resize(34603008));
        QVERIFY(frondFirmware::validateFiles(e3, norPath, nandPath).isEmpty());
        QVERIFY(nand.resize(34603008 - 528));
        QVERIFY(!frondFirmware::validateFiles(e3, norPath, nandPath).isEmpty());
        QVERIFY(!frondFirmware::validateFiles(e3, norPath, dir.filePath("missing")).isEmpty());
        QVERIFY(frondFirmware::validateFiles(Device::tx, norPath, {}).contains("Choose Tungsten E3"));
        QVERIFY(frondFirmware::validateFiles(Device::e2, norPath, {}).contains("Choose Tungsten E3"));
        e2Nor(nor, 16 << 20, 0x20000, 0x446d4752);
        QVERIFY(!frondFirmware::validateFiles(e3, norPath, {}).isEmpty());
        e2Nor(nor, 8 << 20, 0x40000, 0x446d4752);
        QVERIFY(frondFirmware::validateFiles(e3, norPath, {}).contains("invalid card layout"));
        e2Nor(nor, 8 << 20, 0x20000);
        QVERIFY(frondFirmware::validateFiles(e3, norPath, {}).contains("Choose Tungsten E2"));
        QVERIFY(nor.resize(0)); QVERIFY(nor.resize(8 << 20));
        QVERIFY(!frondFirmware::validateFiles(e3, norPath, {}).isEmpty());
    }
    void zire72Files() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto norPath = dir.filePath("zire-nor"), nandPath = dir.filePath("nand");
        QFile nor(norPath), nand(nandPath);
        QVERIFY(nor.open(QIODevice::ReadWrite)); QVERIFY(nand.open(QIODevice::ReadWrite)); QVERIFY(nand.resize(34603008));
        zireNor(nor);
        Device device = Device::automatic;
        QVERIFY(frondFirmware::validateFiles(Device::zire72, norPath, {}, &device).isEmpty());
        QCOMPARE(device, Device::zire72);
        device = Device::automatic;
        QVERIFY(frondFirmware::validateFiles(Device::automatic, norPath, {}, &device).isEmpty());
        QCOMPARE(device, Device::zire72);
        QCOMPARE(frondFirmware::detectDevice(norPath), Device::zire72);
        // No NAND, and no other device takes it.
        QVERIFY(frondFirmware::validateFiles(Device::zire72, norPath, nandPath).contains("no NAND"));
        QVERIFY(frondFirmware::validateFiles(Device::tx, norPath, nandPath).contains("Choose Zire 72"));
        QVERIFY(frondFirmware::validateFiles(Device::e2, norPath, {}).contains("Choose Zire 72"));
        // Wrong sizes, a misplaced small card, a big card that doesn't reach the end or isn't
        // there, and another device's HAL are refused.
        zireNor(nor, 14942208 - 0x10000);
        QVERIFY(frondFirmware::validateFiles(Device::zire72, norPath, {}).contains("14,942,208"));
        zireNor(nor, 16 << 20);
        QVERIFY(!frondFirmware::validateFiles(Device::zire72, norPath, {}).isEmpty());
        zireNor(nor, 14942208, 0x615a3732, 0x8000);
        QVERIFY(frondFirmware::validateFiles(Device::zire72, norPath, {}).contains("0x20000"));
        zireNor(nor, 14942208, 0x615a3732, 0, 0x20000, 0x10000);
        QVERIFY(frondFirmware::validateFiles(Device::zire72, norPath, {}).contains("0x20000"));
        zireNor(nor, 14942208, 0x615a3732, 0, 0x40000);
        QVERIFY(!frondFirmware::validateFiles(Device::zire72, norPath, {}).isEmpty());
        zireNor(nor, 14942208, 0x68737072);
        QVERIFY(!frondFirmware::validateFiles(Device::zire72, norPath, {}).isEmpty());
        // An E2 NOR isn't a Zire's.
        e2Nor(nor, 8 << 20, 0x20000);
        QVERIFY(!frondFirmware::validateFiles(Device::zire72, norPath, {}).isEmpty());
        QCOMPARE(frondFirmware::detectDevice(norPath), Device::e2);
    }
    void noFallbackBetweenDevices() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto e2Path = dir.filePath("e2-nor"), txPath = dir.filePath("tx-nor"), nandPath = dir.filePath("nand");
        QFile e2(e2Path), tx(txPath), nand(nandPath);
        QVERIFY(e2.open(QIODevice::ReadWrite)); QVERIFY(tx.open(QIODevice::ReadWrite)); QVERIFY(nand.open(QIODevice::ReadWrite));
        e2Nor(e2, 8 << 20, 0x20000);
        QVERIFY(tx.resize(16u << 20)); QVERIFY(nand.resize(2112u * 64 * 1024));
        QCOMPARE(frondFirmware::detectDevice(txPath), Device::tx);
        Device device = Device::automatic;
        QVERIFY(frondFirmware::validateFiles(Device::automatic, txPath, nandPath, &device).isEmpty());
        QCOMPARE(device, Device::tx);
        // A TX choice with an E2 NOR, and an E2 choice with a TX NOR, are refused.
        QVERIFY(frondFirmware::validateFiles(Device::tx, e2Path, nandPath).contains("Tungsten E2"));
        QVERIFY(!frondFirmware::validateFiles(Device::e2, txPath, {}).isEmpty());
        // The TX NAND size is not an E2 NAND, and the E2 NAND size is not a TX NAND.
        QVERIFY(!frondFirmware::validateFiles(Device::e2, e2Path, nandPath).isEmpty());
        QVERIFY(nand.resize(34603008));
        QVERIFY(!frondFirmware::validateFiles(Device::tx, txPath, nandPath).isEmpty());
        QVERIFY(!frondFirmware::validateFiles(Device::tx, txPath, {}).isEmpty());
    }
    // The Dana Wireless takes the Dana's ROM, which names the Dana; the Dana still can't take another device's.
    void danaWirelessRom() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto dana = frondFirmware::deviceFromId("alphasmart-dana"), wireless = frondFirmware::deviceFromId("alphasmart-dana-wireless");
        QVERIFY(dana != Device::automatic && wireless != Device::automatic && dana != wireless);
        QVERIFY(frondFirmware::isDana(dana) && frondFirmware::isDana(wireless) && !frondFirmware::isDana(Device::tx));
        QVERIFY(frondFirmware::runs68k(wireless));
        QCOMPARE(frondFirmware::deviceName(wireless), QString("AlphaSmart Dana Wireless"));
        const auto romPath = dir.filePath("rom");
        QFile rom(romPath);
        QVERIFY(rom.open(QIODevice::ReadWrite)); QVERIFY(rom.resize(6 << 20));
        auto be = [&](qint64 at, quint32 value, int bytes) {
            char out[4];
            for (int i = 0; i < bytes; ++i) out[i] = char(value >> (8 * (bytes - 1 - i)));
            rom.seek(at); rom.write(out, bytes);
        };
        // A small card at 0 and the big card at 0x8000, both for the Dana's company and HAL IDs.
        for (qint64 base : {qint64(0), qint64(0x8000)}) {
            be(base, 0x3000, 4); be(base + 4, base ? 0x1000c80a : 0x100002a2, 4); be(base + 8, 0xfeedbeef, 4);
            be(base + 0x0c, 5, 2); be(base + 0x0e, 0x40, 2);
            rom.seek(base + 0x10); rom.write("PalmCard", 9);
            be(base + 0x6c, base ? 0x5c8000 : 0x6000, 4);
            be(base + 0x7e, 0x61736d74, 4); be(base + 0x82, 0x44616e61, 4);
        }
        rom.flush();
        Device resolved = Device::automatic;
        QVERIFY(frondFirmware::validateFiles(dana, romPath, {}, &resolved).isEmpty());
        QCOMPARE(resolved, dana);
        QCOMPARE(frondFirmware::detectDevice(romPath), dana);
        resolved = Device::automatic;
        QVERIFY2(frondFirmware::validateFiles(wireless, romPath, {}, &resolved).isEmpty(),
                 qPrintable(frondFirmware::validateFiles(wireless, romPath, {})));
        QCOMPARE(resolved, wireless);
        QVERIFY(frondFirmware::validateFiles(wireless, romPath, dir.filePath("nand")).contains("no NAND"));
        QVERIFY(!frondFirmware::validateFiles(Device::tx, romPath, {}).isEmpty());
    }
    void pilotRoms() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath("pilot.rom");
        QFile rom(path);
        QVERIFY(rom.open(QIODevice::ReadWrite));
        rom68k(rom, 512 << 10, 1, 0);
        QVERIFY(rom.seek(0x30));
        QCOMPARE(rom.write("Palm Computing", 15), 15);
        QVERIFY(rom.flush());
        const auto pilot = frondFirmware::deviceFromId("pilot-1000");
        const auto pilot5000 = frondFirmware::deviceFromId("pilot-5000");
        const auto personal = frondFirmware::deviceFromId("pilot-personal");
        const auto professional = frondFirmware::deviceFromId("pilot-professional");
        QVERIFY(pilot != Device::automatic && pilot5000 != Device::automatic &&
                personal != Device::automatic && professional != Device::automatic);
        QCOMPARE(frondFirmware::detectDevice(path), pilot);
        QVERIFY(frondFirmware::validateFiles(pilot5000, path, {}).isEmpty());
        QVERIFY(!frondFirmware::validateFiles(professional, path, {}).isEmpty());
        QVERIFY(rom.seek(0x200));
        QCOMPARE(rom.write("PADHTAL Library", 16), 16);
        QVERIFY(rom.flush());
        QCOMPARE(frondFirmware::detectDevice(path), personal);
        QVERIFY(rom.seek(0x300));
        QCOMPARE(rom.write("Net Library", 12), 12);
        QVERIFY(rom.flush());
        QCOMPARE(frondFirmware::detectDevice(path), professional);
        QVERIFY(!frondFirmware::validateFiles(personal, path, {}).isEmpty());
    }
    void pilotUpgradeRoms() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath("gordon.rom");
        QFile rom(path);
        QVERIFY(rom.open(QIODevice::ReadWrite));
        rom68k(rom, 0x128000, 2, 0, 0, 0, 0x8226);
        const auto palmPilot = frondFirmware::deviceFromId("pilot-2mb-upgrade");
        const auto pilot = frondFirmware::deviceFromId("pilot-original-2mb-upgrade");
        const auto palmIII = frondFirmware::deviceFromId("palm-iii");
        QVERIFY(palmPilot != Device::automatic && pilot != Device::automatic);
        QCOMPARE(frondFirmware::detectDevice(path), palmIII);
        QVERIFY(!frondFirmware::validateFiles(palmPilot, path, {}).isEmpty());
        QVERIFY(!frondFirmware::validateFiles(pilot, path, {}).isEmpty());
        QVERIFY(rom.seek(0x200));
        QCOMPARE(rom.write("16C650A Serial Driver", 22), 22);
        QVERIFY(rom.seek(0x300));
        QCOMPARE(rom.write("IrSerial Library", 17), 17);
        QVERIFY(rom.flush());
        QCOMPARE(frondFirmware::detectDevice(path), palmPilot);
        QVERIFY(frondFirmware::validateFiles(palmPilot, path, {}).isEmpty());
        QVERIFY(frondFirmware::validateFiles(pilot, path, {}).isEmpty());
        QVERIFY(!frondFirmware::validateFiles(palmIII, path, {}).isEmpty());
    }
    // The IIIx takes one ROM file, told from its big-endian card header: the 3.1 retail and debug
    // ROMs, the generic OS 3.5 EZ ROMs and the IIIx/V 4.1 ROM.
    void iiixRoms() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto iiix = frondFirmware::deviceFromId("palm-iiix");
        QVERIFY(iiix != Device::automatic && frondFirmware::runs68k(iiix));
        QVERIFY(std::find(frondFirmware::devices.begin(), frondFirmware::devices.end(), iiix) != frondFirmware::devices.end());
        for (auto other : {Device::tx, Device::e2, Device::zire72, frondFirmware::deviceFromId("sony-clie-tg50")})
            QVERIFY(!frondFirmware::runs68k(other));
        const auto romPath = dir.filePath("rom"), nandPath = dir.filePath("nand");
        QFile rom(romPath), nand(nandPath);
        QVERIFY(rom.open(QIODevice::ReadWrite)); QVERIFY(nand.open(QIODevice::ReadWrite)); QVERIFY(nand.resize(34603008));
        struct Kind { const char* name; qint64 size; quint16 version; quint32 company, hal, reset; };
        const Kind kinds[] = {
            {"3.1 retail", 0x128000, 3, 0, 0, 0x822a}, {"3.1 debug", 0x128000, 3, 0, 0, 0x8236},
            {"3.5 EZ", 0x178000, 4, 0, 0, 0x90e0}, {"3.5 EZ debug", 0x178000, 4, 0, 0, 0x9184},
            {"4.1", 0x1a8000, 5, 0x70616c6d, 0x73756d6f, 0xc6ea}};
        for (const auto& kind : kinds) {
            rom68k(rom, kind.size, kind.version, 0x0020, kind.company, kind.hal, kind.reset);
            QCOMPARE(frondFirmware::detectDevice(romPath), iiix);
            Device device = Device::automatic;
            QVERIFY2(frondFirmware::validateFiles(Device::automatic, romPath, {}, &device).isEmpty(), kind.name);
            QCOMPARE(device, iiix);
            device = Device::automatic;
            QVERIFY2(frondFirmware::validateFiles(iiix, romPath, {}, &device).isEmpty(), kind.name);
            QCOMPARE(device, iiix);
            // No NAND, and no ARM device takes it.
            QVERIFY(frondFirmware::validateFiles(iiix, romPath, nandPath).contains("no NAND"));
            for (auto other : {Device::tx, Device::e2, Device::zire72})
                QVERIFY2(frondFirmware::validateFiles(other, romPath, {}).contains("Choose Palm IIIx"), kind.name);
        }
        // A RAM-only ROM, a header version 1 ROM and another 4.1 device's IDs have the header but can't run.
        rom68k(rom, 0x128000, 3, 0x0001);
        QVERIFY(frondFirmware::validateFiles(iiix, romPath, {}).contains("can run"));
        QCOMPARE(frondFirmware::detectDevice(romPath), Device::automatic);
        rom68k(rom, 0x128000, 1, 0);
        QVERIFY(frondFirmware::validateFiles(iiix, romPath, {}).contains("can run"));
        // A ROM with no EZ flag (OS 3.0 is header version 2, 3.3 version 3, 4.1 version 5 with the "rcky" HAL)
        // is the Palm III's alone.
        const auto iii = frondFirmware::deviceFromId("palm-iii");
        QVERIFY(iii != Device::automatic);
        for (int version : {2, 3, 5}) {
            rom68k(rom, 0x200000, version, 0x0000, 0x70616c6d, 0x72636b79, 0x8226);
            Device device = Device::automatic;
            QVERIFY(frondFirmware::validateFiles(Device::automatic, romPath, {}, &device).isEmpty());
            QCOMPARE(device, iii);
            QCOMPARE(frondFirmware::detectDevice(romPath), iii);
            QVERIFY(frondFirmware::validateFiles(iii, romPath, {}).isEmpty());
            QVERIFY(!frondFirmware::validateFiles(iiix, romPath, {}).isEmpty());
            QVERIFY(!frondFirmware::validateFiles(frondFirmware::deviceFromId("palm-iiie"), romPath, {}).isEmpty());
        }
        // Not the Palm III's: HandEra (v4, 0x0040), Palm VII (v4, 0x0010), Symbol (v2 and v3 with ScanMgr).
        auto refusedRom = [&](int version, quint16 flags, const char* text) {
            rom68k(rom, 0x200000, version, flags);
            if (text) { rom.seek(0x1000); rom.write(text); rom.flush(); }
            QCOMPARE(frondFirmware::detectDevice(romPath), Device::automatic);
            QVERIFY(frondFirmware::validateFiles(iiix, romPath, {}).contains("can run"));
        };
        refusedRom(4, 0x0040, nullptr);
        refusedRom(4, 0x0010, "RAM NetIF");
        refusedRom(2, 0x0000, "ScanMgr");
        refusedRom(3, 0x0010, "ScanMgr");
        rom68k(rom, 0x1a8000, 5, 0x0020, 0x70616c6d, 0x12345678);
        QVERIFY(frondFirmware::validateFiles(iiix, romPath, {}).contains("can run"));
        // Over the 2 MiB flash part, or truncated.
        rom68k(rom, (2 << 20) + 0x1000, 3);
        QVERIFY(!frondFirmware::validateFiles(iiix, romPath, {}).isEmpty());
        rom68k(rom, 0x128000, 3); QVERIFY(rom.resize(0x127000));
        QVERIFY(!frondFirmware::validateFiles(iiix, romPath, {}).isEmpty());
        // ARM NOR images aren't IIIx ROMs.
        e2Nor(rom, 8 << 20, 0x20000);
        QVERIFY(frondFirmware::validateFiles(iiix, romPath, {}).contains("isn't a Palm IIIx ROM"));
        QCOMPARE(frondFirmware::detectDevice(romPath), Device::e2);
        e2Nor(rom, 0x128000, 0);
        QVERIFY(frondFirmware::validateFiles(iiix, romPath, {}).contains("isn't a Palm IIIx ROM"));
        // Its hardware: the piezo, the cradle serial port and IrDA.
        const auto caps = frondFirmware::capabilities(iiix);
        QVERIFY(caps.sound && caps.serial && caps.infrared);
        QVERIFY(!caps.network && !caps.keyboard && !caps.usb && !caps.bluetooth && !caps.microphone && !caps.fastAudio);
        QCOMPARE(frondFirmware::profile(iiix).nandSize, size_t(0));
    }
    // The IIIe, IIIxe, V, Vx, m100 and m105 share the IIIx's ROM format. Any of them may be chosen for an EZ ROM
    // (the IIIe has no ROM of its own and runs the IIIx 3.1 one); an m100 series ROM is told by its clock database.
    void ezRoms() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const char* ids[] = {"palm-iiie", "palm-iiixe", "palm-v", "palm-vx", "palm-m100", "palm-m105"};
        const auto iiix = frondFirmware::deviceFromId("palm-iiix");
        const auto romPath = dir.filePath("rom"), nandPath = dir.filePath("nand");
        QFile rom(romPath), nand(nandPath);
        QVERIFY(rom.open(QIODevice::ReadWrite)); QVERIFY(nand.open(QIODevice::ReadWrite)); QVERIFY(nand.resize(34603008));
        for (auto id : ids) {
            const auto device = frondFirmware::deviceFromId(id);
            QVERIFY2(device != Device::automatic && frondFirmware::runs68k(device) && device != iiix, id);
            QVERIFY(std::find(frondFirmware::devices.begin(), frondFirmware::devices.end(), device) != frondFirmware::devices.end());
            QCOMPARE(frondFirmware::deviceId(device), QString(id));
            QVERIFY(frondFirmware::capabilities(device).serial && frondFirmware::capabilities(device).infrared);
            // The 3.1 retail header, the 4.1 header with its IDs, and the version 4 header of the 3.5 ROMs.
            for (auto version : {3, 4, 5}) {
                rom68k(rom, 0x178000, quint16(version), 0x0020, 0x70616c6d, 0x73756d6f, 0x90e0);
                Device resolved = Device::automatic;
                QVERIFY2(frondFirmware::validateFiles(device, romPath, {}, &resolved).isEmpty(), id);
                QCOMPARE(resolved, device);
                QCOMPARE(frondFirmware::detectDevice(romPath), iiix);
                QVERIFY(frondFirmware::validateFiles(device, romPath, nandPath).contains("no NAND"));
                for (auto other : {Device::tx, Device::e2, Device::zire72})
                    QVERIFY(!frondFirmware::validateFiles(other, romPath, {}).isEmpty());
            }
            rom68k(rom, 0x178000, 3, 0x0001);
            QVERIFY(frondFirmware::validateFiles(device, romPath, {}).contains("can run"));
        }
        // An m100 series ROM names the m100, which the m105 may also be chosen for; a name only in the
        // last bytes still counts.
        rom68k(rom, 0x200000, 4, 0x0020, 0, 0, 0xa06a);
        for (qint64 at : {qint64(0x150000), qint64(0x1fffff - 13)}) {
            rom68k(rom, 0x200000, 4, 0x0020, 0, 0, 0xa06a);
            QCOMPARE(frondFirmware::detectDevice(romPath), iiix);
            rom.seek(at); rom.write("cclkPalmClock", 14); rom.flush();
            const auto m100 = frondFirmware::deviceFromId("palm-m100");
            QCOMPARE(frondFirmware::detectDevice(romPath), m100);
            Device resolved = Device::automatic;
            QVERIFY(frondFirmware::validateFiles(Device::automatic, romPath, {}, &resolved).isEmpty());
            QCOMPARE(resolved, m100);
            QVERIFY(frondFirmware::validateFiles(frondFirmware::deviceFromId("palm-m105"), romPath, {}).isEmpty());
        }
    }
    // The m125 and m500 are told by the header's HAL ID; the WorkPad c500 takes the m500's ROM when chosen.
    void vzRoms() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto romPath = dir.filePath("rom");
        QFile rom(romPath);
        QVERIFY(rom.open(QIODevice::ReadWrite));
        const auto m125 = frondFirmware::deviceFromId("palm-m125"), m500 = frondFirmware::deviceFromId("palm-m500"),
                   c500 = frondFirmware::deviceFromId("ibm-workpad-c500"), iiix = frondFirmware::deviceFromId("palm-iiix");
        for (auto device : {m125, m500, c500}) {
            QVERIFY(device != Device::automatic && frondFirmware::runs68k(device) && frondFirmware::linkedCards(device));
            QVERIFY(frondFirmware::hasHotSyncButton(device) && frondFirmware::capabilities(device).usb);
        }
        QVERIFY(frondFirmware::linkedCards(frondFirmware::deviceFromId("alphasmart-dana")) && !frondFirmware::linkedCards(iiix));
        rom68k(rom, 0x300000, 5, 0x0040, 0x70616c6d, 0x76737475, 0x2a2, 0x10000000);
        QCOMPARE(frondFirmware::detectDevice(romPath), m125);
        Device resolved = Device::automatic;
        QVERIFY(frondFirmware::validateFiles(Device::automatic, romPath, {}, &resolved).isEmpty());
        QCOMPARE(resolved, m125);
        QVERIFY(frondFirmware::validateFiles(m500, romPath, {}).contains("Choose Palm m125"));
        QVERIFY(frondFirmware::validateFiles(iiix, romPath, {}).contains("Choose Palm m125"));
        rom68k(rom, 0x250000, 5, 0x0040, 0x70616c6d, 0x7674726e, 0x14772, 0x10000000);
        QCOMPARE(frondFirmware::detectDevice(romPath), m500);
        QVERIFY(frondFirmware::validateFiles(m500, romPath, {}).isEmpty());
        QVERIFY(frondFirmware::validateFiles(c500, romPath, {}, &resolved).isEmpty());
        QCOMPARE(resolved, c500);
        QVERIFY(frondFirmware::validateFiles(m125, romPath, {}).contains("Choose Palm m500"));
        // An EZ ROM isn't one for a VZ Palm.
        rom68k(rom, 0x178000, 3, 0x0020);
        QVERIFY(frondFirmware::validateFiles(m125, romPath, {}).contains("Choose Palm IIIx"));
    }
    // The colour Palms: the IIIc by its EZ header, the m520 by the big card at 64 KiB, as its small card has the
    // m505's IDs. Only the grey LCDs have a contrast setting.
    void colourRoms() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto romPath = dir.filePath("rom");
        QFile rom(romPath);
        QVERIFY(rom.open(QIODevice::ReadWrite));
        const auto iiic = frondFirmware::deviceFromId("palm-iiic"), m505 = frondFirmware::deviceFromId("palm-m505"),
                   m520 = frondFirmware::deviceFromId("palm-m520"), m515 = frondFirmware::deviceFromId("palm-m515"),
                   m130 = frondFirmware::deviceFromId("palm-m130"), iiix = frondFirmware::deviceFromId("palm-iiix");
        for (auto device : {iiic, m505, m515, m130, m520})
            QVERIFY(device != Device::automatic && frondFirmware::runs68k(device) && !frondFirmware::lcdContrast(device));
        QVERIFY(frondFirmware::lcdContrast(iiix) && frondFirmware::lcdContrast(frondFirmware::deviceFromId("palm-m125")));
        QVERIFY(!frondFirmware::lcdContrast(Device::tx));
        rom68k(rom, 0x1a8000, 5, 0x0020, 0x70616c6d, 0x6173746e, 0xc6e6);
        QCOMPARE(frondFirmware::detectDevice(romPath), iiic);
        // The IIIc takes only its own ROM, and no other EZ device takes it.
        QVERIFY(frondFirmware::validateFiles(iiic, romPath, {}).isEmpty());
        QVERIFY(frondFirmware::validateFiles(iiix, romPath, {}).contains("Choose Palm IIIc"));
        QVERIFY(frondFirmware::validateFiles(frondFirmware::deviceFromId("palm-v"), romPath, {}).contains("Choose Palm IIIc"));
        rom68k(rom, 0x178000, 3, 0x0020);
        QVERIFY(frondFirmware::validateFiles(iiic, romPath, {}).contains("Choose Palm IIIx"));
        QVERIFY(frondFirmware::validateFiles(frondFirmware::deviceFromId("palm-iiie"), romPath, {}).isEmpty());
        rom68k(rom, 0x1a8000, 5, 0x0020, 0x70616c6d, 0x6173746e, 0xc6e6);
        rom68k(rom, 0x400000, 5, 0x0040, 0x70616c6d, 0x65637479, 0x2a2, 0x10000000);
        QCOMPARE(frondFirmware::detectDevice(romPath), m505);
        // The big card's header at 64 KiB, pointed to from 0x68 past the 32 KiB small card.
        auto put = [&](qint64 at, quint32 value) {
            char out[4];
            for (int i = 0; i < 4; ++i) out[i] = char(value >> (8 * (3 - i)));
            rom.seek(at); rom.write(out, 4);
        };
        put(0x6c, 0x8000); put(0x68, 0x10010000);
        put(0x10008, 0xfeedbeef); rom.seek(0x1000c); rom.write("\x00\x05", 2);
        rom.seek(0x10010); rom.write("PalmCard", 9);
        put(0x1007e, 0x70616c6d); put(0x10082, 0x7366676f);
        rom.flush();
        QCOMPARE(frondFirmware::detectDevice(romPath), m520);
        QVERIFY(frondFirmware::validateFiles(m505, romPath, {}).contains("Choose Palm m520"));
        put(0x10082, 0x766c6974);
        rom.flush();
        QCOMPARE(frondFirmware::detectDevice(romPath), m515);
    }
    void deviceNames() {
        // Settings and the core get the fixed name; it round-trips, and other names detect.
        for (auto device : {Device::tx, Device::e2, Device::zire72})
            QCOMPARE(frondFirmware::deviceFromId(frondFirmware::deviceId(device)), device);
        QCOMPARE(frondFirmware::deviceId(Device::zire72), QString("palm-zire-72"));
        QCOMPARE(frondFirmware::deviceId(Device::tx), QString("palm-tx"));
        QCOMPARE(frondFirmware::deviceId(Device::e2), QString("palm-e2"));
        QVERIFY(frondFirmware::deviceId(Device::automatic).isEmpty());
        for (const char* other : {"", "1", "tungsten-e2", "palm-zire72", "staged-fixture"})
            QCOMPARE(frondFirmware::deviceFromId(other), Device::automatic);
        QCOMPARE(frondFirmware::deviceId(frondFirmware::deviceFromId("sony-clie-tg50")), QString("sony-clie-tg50"));
        QVERIFY(frondFirmware::capabilities(Device::e2).serial && !frondFirmware::capabilities(Device::e2).network && frondFirmware::capabilities(Device::tx).network);
        // The Zire 72 has no serial port or network but has low-latency audio; its camera isn't a setting.
        const auto zire = frondFirmware::capabilities(Device::zire72);
        QVERIFY(!zire.serial && !zire.network && zire.fastAudio && zire.usb && zire.infrared && zire.keyboard && zire.bluetooth);
    }
};
QTEST_GUILESS_MAIN(FirmwareInputTest)
#include "firmware-input.moc"
