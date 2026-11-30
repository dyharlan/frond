package com.rm.frond

import android.content.Context
import android.net.Uri
import java.io.File
import java.io.IOException
import java.io.RandomAccessFile

// Firmware images in app storage, one folder per device: files/firmware/<device id>/.
object Firmware {
    fun folder(context: Context, device: Device) = File(File(context.filesDir, "firmware"), device.id)
    fun primaryFirmware(context: Context, device: Device) =
        File(folder(context, device), if (device.nandBoot) "boot-nand.bin" else "nor.bin")
    fun nand(context: Context, device: Device) = File(folder(context, device), "nand.bin")
    // Present when the firmware was imported with "Allow other firmware" on; launches then pass --any-firmware.
    fun anyFirmwareMarker(context: Context, device: Device) = File(folder(context, device), "any-firmware")
    fun storedAnyFirmware(context: Context, device: Device) = device.rx1950 && anyFirmwareMarker(context, device).isFile

    // The rx1950's files are checked by SHA-256 at import only (HP's size alone with other firmware allowed);
    // here by size, and the core checks their CRC-32 at start.
    fun ready(context: Context, device: Device): Boolean =
        ready(device, primaryFirmware(context, device), nand(context, device))

    internal fun ready(device: Device, primary: File, secondary: File): Boolean {
        if (device.rx1950) return primary.length() == RX1950_CEBL.bytes && rx1950SizeFits(secondary.length())
        val nand = secondary.takeIf { !device.nandBoot && it.isFile }
        return primary.isFile && (!device.hasSecondaryNand || !device.nandRequired || nand != null) &&
            check(device, primary, nand) == null
    }

    // A firmware file Frond takes only as it is, by size and SHA-256 (core/src/common/device_profile5.h).
    data class KnownFile(val name: String, val bytes: Long, val sha256: String)

    val RX1950_CEBL = KnownFile("CEBL.nbf", 264794L, "33807007a49ab40e8190f2fdb20080d1d7efe6d3a56a6b551422373271a94b3f")
    val RX1950_CEOS = KnownFile("CEOS.nbf", 67095130L, "764807c7aacd780876462b62a9ca2555226d2f11acccc69e0785fc159be20f6e")

    fun matches(file: File, expected: KnownFile): Boolean =
        file.length() == expected.bytes && sha256(file) == expected.sha256

    fun sha256(file: File): String? = digest(file, "SHA-256")

    // The NBF layout rx1950NandImage takes: a header, then 512-byte sectors each with 8 bytes of SectorInfo,
    // at most as many as the NAND holds after its reserved blocks.
    private const val NBF_HEADER = 0xa5aL
    private const val NBF_SECTOR = 520L
    private const val NBF_MAX_SECTORS = (4096L - 21) * 32
    internal const val RX1950_NBF_MAX = NBF_HEADER + NBF_MAX_SECTORS * NBF_SECTOR
    internal fun rx1950SizeFits(size: Long) =
        size >= NBF_HEADER && (size - NBF_HEADER) % NBF_SECTOR == 0L && (size - NBF_HEADER) / NBF_SECTOR <= NBF_MAX_SECTORS

    // Whether every sector's logical sector number is erased or inside the NAND, which a raw dump's isn't.
    private fun rx1950SectorInfoFits(file: File): Boolean = try {
        file.inputStream().buffered(1 shl 20).use { input ->
            var ok = input.skip(NBF_HEADER) == NBF_HEADER
            val sector = ByteArray(NBF_SECTOR.toInt())
            var sectors = 0L
            while (ok && sectors < NBF_MAX_SECTORS) {
                var n = 0
                while (n < sector.size) {
                    val got = input.read(sector, n, sector.size - n)
                    if (got < 0) break
                    n += got
                }
                if (n == 0) break
                val logical = (sector[512].toLong() and 0xff) or ((sector[513].toLong() and 0xff) shl 8) or
                    ((sector[514].toLong() and 0xff) shl 16) or ((sector[515].toLong() and 0xff) shl 24)
                ok = n == sector.size && (logical == 0xffffffffL || logical < NBF_MAX_SECTORS)
                sectors++
            }
            ok
        }
    } catch (e: IOException) {
        false
    }

    enum class Rx1950Os { UNUSABLE, HP, OTHER }

    // The OS image: HP's CEOS.nbf by size and SHA-256, any other .nbf rx1950NandImage can lay out, or neither.
    internal fun rx1950Os(file: File, hp: KnownFile = RX1950_CEOS): Rx1950Os = when {
        !rx1950SizeFits(file.length()) -> Rx1950Os.UNUSABLE
        matches(file, hp) -> Rx1950Os.HP
        rx1950SectorInfoFits(file) -> Rx1950Os.OTHER
        else -> Rx1950Os.UNUSABLE
    }

    const val RX1950_OS_MISSING = "Choose the OS image (CEOS.nbf) for the HP iPAQ rx1950."
    const val RX1950_OS_UNUSABLE = "The OS image isn't a usable .nbf (512-byte sectors with SectorInfo). Choose CEOS.nbf or another OS .nbf."
    const val RX1950_ANY_SIZE = "The NOR image must be a 264,794-byte CEBL.nbf."
    const val RX1950_ANY_NO_NOR = "Choose a NOR image (CEBL.nbf). There's no earlier one to reuse."
    const val RX1950_OS_WARNING = "This OS image isn't HP's tested CEOS.nbf, so it may not boot."

    // The warning for the rx1950's stored OS image when it isn't HP's, or null. Hashes 67 MB, so off the main thread.
    fun importWarning(context: Context, device: Device, anyFirmware: Boolean = false): String? =
        if (!anyFirmware && device.rx1950 && rx1950Os(nand(context, device)) == Rx1950Os.OTHER) RX1950_OS_WARNING else null

    // The rx1950 takes HP's WM5 ROM 1.01.00 ENG CEBL.nbf as the NOR and an OS .nbf as the NAND, HP's CEOS.nbf
    // or another that lays out the same. An OS image picked as the NOR is caught before the NAND is asked for.
    // cebl and hp are for tests, which have no firmware.
    // With anyFirmware on, a NOR of HP's size is enough.
    internal fun checkRx1950(nor: File, nand: File?, cebl: KnownFile = RX1950_CEBL, hp: KnownFile = RX1950_CEOS,
                             anyFirmware: Boolean = false): String? {
        if (!anyFirmware && nor.length() != cebl.bytes && rx1950Os(nor, hp) != Rx1950Os.UNUSABLE) return RX1950_SWAPPED
        if (nand == null) return RX1950_OS_MISSING
        if (anyFirmware && nor.length() != cebl.bytes) return RX1950_ANY_SIZE
        if (!anyFirmware && !matches(nor, cebl)) return "The NOR image must be CEBL.nbf from HP's WM5 ROM 1.01.00 ENG."
        if (rx1950Os(nand, hp) == Rx1950Os.UNUSABLE) return RX1950_OS_UNUSABLE
        return null
    }

    // What the NOR's Palm card header says, found the way the core looks for it: every 32 KiB.
    // A Zire 72 NOR has a small card at 0x0 and a big card at 0x20000 to the end, both PalmCard aZ72.
    enum class Header { NONE, E2, E2_WRONG_PLACE, ZIRE72, ZIRE72_BAD_LAYOUT, OTHER }

    data class NorInfo(val device: Device? = null, val hasHeader: Boolean = false, val validLayout: Boolean = true,
                       val variant: FirmwareVariant? = null)

    fun inspect(nor: File, devices: List<Device> = Device.entries): NorInfo = RandomAccessFile(nor, "r").use { file ->
        inspect(file.length(), devices) { at, count ->
            if (at < 0 || at > file.length() - count) null else {
                file.seek(at)
                ByteArray(count).also { file.readFully(it) }
            }
        }
    }

    internal fun inspect(size: Long, devices: List<Device> = Device.entries,
                         read: (Long, Int) -> ByteArray?): NorInfo {
        fun read32(at: Long): Long? {
            if (at < 0 || at > size - 4) return null
            val bytes = read(at, 4) ?: return null
            return bytes.indices.fold(0L) { value, i -> value or ((bytes[i].toLong() and 0xff) shl (8 * i)) }
        }
        fun palmCard(at: Long): Boolean {
            if (at < 0 || at > size - 0x19) return false
            val bytes = read(at + 0x10, 9) ?: return false
            return bytes.contentEquals("PalmCard\u0000".toByteArray(Charsets.US_ASCII))
        }
        fun text(at: Long, expected: String): Boolean {
            if (at < 0 || at > size - 32) return false
            val bytes = read(at, 32) ?: return false
            val wanted = (expected + "\u0000").toByteArray(Charsets.US_ASCII)
            return wanted.size <= bytes.size && bytes.copyOfRange(0, wanted.size).contentEquals(wanted)
        }
        var at = 0L
        while (at + 12 <= size) {
            if (read32(at + 8) == 0xfeedbeefL) {
                val company = read32(at + 0x80) ?: return NorInfo()
                val hal = read32(at + 0x84) ?: return NorInfo()
                val device = devices.firstOrNull {
                    it.detectKind == 0 && (it.companyId == 0L || it.companyId == company) && it.halId == hal
                } ?: return NorInfo(hasHeader = true)
                var valid = device.norLayout == 0 || at == device.headerOffset
                if (device.norLayout == 2) {
                    val big = device.bigCardOffset
                    val length = read32(big + 0x6c)
                    valid = valid && palmCard(at) && palmCard(big) && read32(big + 8) == 0xfeedbeefL &&
                        read32(big + 0x80) == company && read32(big + 0x84) == hal &&
                        length != null && big + length == size
                }
                val variant = device.firmwareVariants.firstOrNull {
                    it.norSize == size && it.headerOffset == at &&
                        it.companyId == company && it.halId == hal &&
                        text(at + 0x10, it.cardName) && text(at + 0x30, it.manufacturer) &&
                        (!it.cardEndsAtEof || read32(at + 0x6c)?.let { length -> at + length == size } == true)
                }
                return NorInfo(device, true, valid, variant)
            }
            at += 32768
        }
        return NorInfo()
    }

    // Compatibility diagnostics for the original devices; detection uses the profile inventory.
    fun header(nor: File): Header {
        val info = inspect(nor)
        return when (info.device) {
            Device.E2 -> if (info.validLayout) Header.E2 else Header.E2_WRONG_PLACE
            Device.ZIRE72 -> if (info.validLayout) Header.ZIRE72 else Header.ZIRE72_BAD_LAYOUT
            else -> if (info.hasHeader) Header.OTHER else Header.NONE
        }
    }

    private const val Z22_NAND_BYTES = 65_536L * 528
    // The IPL and SPL signatures include the spare bytes in their raw offsets.
    private fun z22Nand(image: File): Boolean {
        if (image.length() != Z22_NAND_BYTES) return false
        return try {
            RandomAccessFile(image, "r").use { file ->
                fun matches(at: Long, bytes: ByteArray): Boolean {
                    file.seek(at)
                    val found = ByteArray(bytes.size)
                    file.readFully(found)
                    return found.contentEquals(bytes)
                }
                matches(0, byteArrayOf(0x18, 0xf0.toByte(), 0x9f.toByte(), 0xe5.toByte())) &&
                    matches(0x40, "sectIPL1".toByteArray()) && matches(0x58, "TIGA".toByteArray()) &&
                    matches(0x1a0, byteArrayOf(0x04, 0, 0, 0x4c)) &&
                    matches(0x5a4, byteArrayOf(0x0c, 0, 0, 0x4e)) &&
                    matches(0x14a10, "sectSPL1".toByteArray())
            }
        } catch (e: IOException) { false }
    }

    fun detect(nor: File): Device? {
        if (z22Nand(nor)) return Device.byId("palm-z22")
        when (try { epocRom(nor) } catch (e: IOException) { return null }) {
            EpocRom.REVO -> return Device.byId(EPOC_REVO)
            EpocRom.SIXTEEN -> return Device.byId(EPOC_618C)
            EpocRom.NONE -> {}
        }
        val info = try { inspect(nor) } catch (e: IOException) { return null }
        info.device?.let { return it }
        val rom = try { inspectRom68k(nor) } catch (e: IOException) { return null }
        return rom.device ?: Device.entries.firstOrNull { it.detectKind == 1 && nor.length() == it.norSize }
    }

    const val NOT_DETECTED = "Frond can't tell which device this firmware is for. Choose the device."

    // A Psion Revo family ROM image, read like common/device_profile5.h's deviceProfileEpocRom5: the reset and
    // undefined branches at 0, the ROM base 0x50000000 at 0x8c and the image size at 0x90. The 8 MiB images run
    // on the Revo and Revo Plus (detected as the Revo), the 16 MiB ones on the 618c.
    enum class EpocRom { NONE, REVO, SIXTEEN }
    private const val EPOC_REVO = "psion-revo"
    private const val EPOC_PLUS = "psion-revo-plus"
    private const val EPOC_618C = "psion-revo-618c"
    fun takesEpocRom(device: Device, rom: EpocRom): Boolean = when (rom) {
        EpocRom.REVO -> device.id == EPOC_REVO || device.id == EPOC_PLUS
        EpocRom.SIXTEEN -> device.id == EPOC_618C
        EpocRom.NONE -> false
    }

    fun epocRom(rom: File): EpocRom = RandomAccessFile(rom, "r").use { file ->
        epocRom(file.length()) { at, count ->
            file.seek(at)
            ByteArray(count).also { file.readFully(it) }
        }
    }

    internal fun epocRom(size: Long, read: (Long, Int) -> ByteArray): EpocRom {
        if (size != 8L shl 20 && size != 16L shl 20) return EpocRom.NONE
        fun word(at: Long) = read(at, 4).let { b -> b.indices.fold(0L) { v, i -> v or ((b[i].toLong() and 0xff) shl (8 * i)) } }
        if (word(0) != 0xea00003eL || word(4) != 0xea0003ccL || word(0x8c) != 0x50000000L || word(0x90) != size) return EpocRom.NONE
        return if (size == 8L shl 20) EpocRom.REVO else EpocRom.SIXTEEN
    }

    // Which device to choose for an EPOC ROM another device was picked for, as the desktop says it.
    private fun epocChoice(rom: EpocRom): String =
        if (rom == EpocRom.SIXTEEN) "This is a Psion Revo 618c ROM. Choose Psion Revo 618c."
        else "This is a Psion Revo ROM. Choose Psion Revo or Psion Revo Plus."

    private fun checkEpoc(device: Device, rom: File, nand: File?): String? {
        if (!rom.canRead()) return "Couldn't read the ROM image."
        val kind = try { epocRom(rom) } catch (e: IOException) { return "Couldn't read the ROM image." }
        return when {
            kind == EpocRom.NONE -> "This file isn't a ${device.label} ROM."
            !takesEpocRom(device, kind) -> epocChoice(kind)
            nand != null -> "The ${device.label} has no NAND. Leave the NAND image empty."
            else -> null
        }
    }
    const val RX1950_SWAPPED = "That's the OS image. Choose CEBL.nbf as the NOR image for the HP iPAQ rx1950."

    // A 68k ROM's big-endian card header, read like common/device_profile5.h's deviceProfileInspect68kRom5:
    // only the header, so frond-68k still checks the ROM properly when it starts.
    data class Rom68kInfo(val device: Device? = null, val hasHeader: Boolean = false)

    // Card flags: 0x0001 RAM only, 0x0020 runs on the 68EZ328. The IIIx's flash part holds 2 MiB from 0x10c00000.
    private const val ROM68K_EZ_BASE = 0x10c00000L
    private const val ROM68K_MAX_SIZE = 2L shl 20
    private const val DANA_BASE = 0x10000000L
    // VZ ROMs run from 0x10000000 too; the m5xx series has the largest, 4 MiB.
    private const val ROM68K_VZ_MAX_SIZE = 4L shl 20

    fun inspectRom68k(rom: File, devices: List<Device> = Device.entries): Rom68kInfo = RandomAccessFile(rom, "r").use { file ->
        var size = file.length()
        if (size < 0x100) return@use Rom68kInfo()
        val h = ByteArray(0x100)
        file.readFully(h)
        fun be16(at: Int) = ((h[at].toInt() and 0xff) shl 8) or (h[at + 1].toInt() and 0xff)
        fun be32(at: Int) = (be16(at).toLong() shl 16) or be16(at + 2).toLong()
        if (!h.copyOfRange(0x10, 0x19).contentEquals("PalmCard\u0000".toByteArray(Charsets.US_ASCII))) return@use Rom68kInfo()
        if (be32(8) != 0xfeedbeefL) return@use Rom68kInfo()
        val version = be16(0x0c)
        val flags = be16(0x0e)
        val reset = be32(4)
        val cardBytes = be32(0x6c)
        val company = if (version >= 5) be32(0x7e) else 0L
        val hal = if (version >= 5) be32(0x82) else 0L
        val header = Rom68kInfo(hasHeader = true)
        if (version == 1) {
            val manufacturer = "Palm Computing\u0000".toByteArray(Charsets.US_ASCII)
            if (flags != 0 || size > ROM68K_MAX_SIZE || size % 0x1000 != 0L ||
                reset < ROM68K_EZ_BASE || reset - ROM68K_EZ_BASE >= size ||
                !h.copyOfRange(0x30, 0x30 + manufacturer.size).contentEquals(manufacturer)) return@use header
            val id = when {
                !hasText(file, size, "PADHTAL Library".toByteArray(Charsets.US_ASCII)) -> "pilot-1000"
                hasText(file, size, "Net Library".toByteArray(Charsets.US_ASCII)) -> "pilot-professional"
                else -> "pilot-personal"
            }
            return@use Rom68kInfo(devices.firstOrNull { it.id == id }, true)
        }
        val dana = devices.firstOrNull { it.id == "alphasmart-dana" }
        if (dana != null && version == 5 && company == dana.companyId && hal == dana.halId) {
            // A VZ small card with a second card at 32 KiB and padding after it; flag 0x0040 is the VZ.
            if (flags and 0x0040 == 0 || flags and 0x0001 != 0 || size != dana.norSize ||
                cardBytes < 0x100 || cardBytes > 0x8000 ||
                reset < DANA_BASE || reset - DANA_BASE >= cardBytes) return@use header
            val big = ByteArray(0x100)
            file.seek(0x8000)
            file.readFully(big)
            fun bword(at: Int) = (0 until 4).fold(0L) { v, i -> (v shl 8) or (big[at + i].toLong() and 0xff) }
            val length = bword(0x6c)
            val bigReset = bword(4)
            if (!big.copyOfRange(0x10, 0x19).contentEquals("PalmCard\u0000".toByteArray(Charsets.US_ASCII)) ||
                bword(8) != 0xfeedbeefL || big[0x0c].toInt() != 0 || big[0x0d].toInt() != 5 ||
                big[0x0f].toInt() and 0x40 == 0 || big[0x0f].toInt() and 1 != 0 ||
                bword(0x7e) != company || bword(0x82) != hal ||
                length < 0x100 || length > size - 0x8000 ||
                bigReset < DANA_BASE + 0x8000 || bigReset - DANA_BASE - 0x8000 >= length) return@use header
            return@use Rom68kInfo(dana, true)
        }
        // 0x0040 runs on the 68VZ328: a version 5 header whose company and HAL IDs name the device.
        if (version == 5 && flags and 0x0040 != 0 && flags and 0x0021 == 0) {
            val mirroredT415 = size > ROM68K_VZ_MAX_SIZE
            if (mirroredT415) {
                val t415 = devices.firstOrNull { it.id == "sony-clie-t415" }
                if (size != 2 * ROM68K_VZ_MAX_SIZE || t415 == null ||
                    company != t415.companyId || hal != t415.halId) return@use header
                // The retail T415 dump can contain two copies of its 4 MiB flash.
                val first = ByteArray(0x10000)
                val mirror = ByteArray(first.size)
                var at = 0L
                while (at < ROM68K_VZ_MAX_SIZE) {
                    file.seek(at)
                    file.readFully(first)
                    file.seek(at + ROM68K_VZ_MAX_SIZE)
                    file.readFully(mirror)
                    if (!first.contentEquals(mirror)) return@use header
                    at += first.size
                }
                size = ROM68K_VZ_MAX_SIZE
            }
            if (size % 0x1000 != 0L || cardBytes > size) return@use header
            if (reset < DANA_BASE || reset - DANA_BASE >= size) return@use header
            // A ROM split into a small card and a big one (m515, m130, m520) names its device in the big
            // card's header; the m520's small card carries the m505's IDs.
            var vzCompany = company
            var vzHal = hal
            val bigAt = be32(0x68) - DANA_BASE
            if (bigAt >= cardBytes && bigAt <= size - 0x100) {
                val big = ByteArray(0x100)
                file.seek(bigAt)
                file.readFully(big)
                fun bword(at: Int) = (0 until 4).fold(0L) { v, i -> (v shl 8) or (big[at + i].toLong() and 0xff) }
                if (big.copyOfRange(0x10, 0x19).contentEquals("PalmCard\u0000".toByteArray(Charsets.US_ASCII)) &&
                    bword(8) == 0xfeedbeefL && big[0x0c].toInt() == 0 && big[0x0d].toInt() == 5) {
                    vzCompany = bword(0x7e)
                    vzHal = bword(0x82)
                }
            }
            val device = devices.firstOrNull {
                it.detectKind == 3 && isVzPalm(it) && (!mirroredT415 || it.id == "sony-clie-t415") && it.companyId == vzCompany && it.halId == vzHal
            }
            return@use Rom68kInfo(device, true)
        }
        // The Palm III's ROMs have no EZ, VZ or 0x0080 flag: header version 2, 3 or 5, with its HAL ID from version 5.
        // Symbol's scanner ROMs carry ScanMgr and the Palm VII's carry "RAM NetIF"; the Palm III has neither.
        if ((version == 2 || version == 3 || version == 5) && flags and 0x00e1 == 0) {
            val iii = devices.firstOrNull { it.id == PALM_III } ?: return@use header
            if (version == 5 && (company != iii.companyId || hal != iii.halId)) return@use header
            if (size > ROM68K_MAX_SIZE || size % 0x1000 != 0L || cardBytes > size) return@use header
            if (reset < ROM68K_EZ_BASE || reset - ROM68K_EZ_BASE >= size) return@use header
            if (hasText(file, size, "ScanMgr".toByteArray(Charsets.US_ASCII)) ||
                hasText(file, size, "RAM NetIF".toByteArray(Charsets.US_ASCII))) return@use header
            if (version == 2 && flags == 0 && cardBytes == 0x128000L &&
                hasText(file, size, "16C650A Serial Driver".toByteArray(Charsets.US_ASCII)) &&
                hasText(file, size, "IrSerial Library".toByteArray(Charsets.US_ASCII)))
                return@use Rom68kInfo(devices.firstOrNull { it.id == "pilot-2mb-upgrade" }, true)
            return@use Rom68kInfo(iii, true)
        }
        if (version !in 3..5 || flags and 0x0001 != 0 || flags and 0x0020 == 0) return@use header
        if (size > ROM68K_MAX_SIZE || size % 0x1000 != 0L || cardBytes > size) return@use header
        if (reset < ROM68K_EZ_BASE || reset - ROM68K_EZ_BASE >= size) return@use header
        // The m100 and m105 ROMs have a version 4 header with no HAL ID. Their family is told by the clock
        // database only they carry (as in Cloudpilot), the m100 until the m105 is chosen.
        if (version < 5 && hasText(file, size, "cclkPalmClock".toByteArray(Charsets.US_ASCII)))
            return@use Rom68kInfo(devices.firstOrNull { it.id == "palm-m100" }, true)
        val device = devices.firstOrNull { it.detectKind == 3 && isEz(it) && it.id != PALM_III && (version < 5 || (it.companyId == company && it.halId == hal)) }
        Rom68kInfo(device, true)
    }

    private fun hasText(file: RandomAccessFile, size: Long, text: ByteArray): Boolean {
        val buffer = ByteArray(0x10000 + text.size)
        var at = 0L
        while (at < size) {
            val count = minOf(buffer.size.toLong(), size - at).toInt()
            file.seek(at)
            file.readFully(buffer, 0, count)
            for (i in 0..count - text.size) {
                var j = 0
                while (j < text.size && buffer[i + j] == text[j]) j++
                if (j == text.size) return true
            }
            at += 0x10000
        }
        return false
    }

    // The EZ devices (IIIx, IIIe, IIIxe, V, Vx, m100, m105) share the board and ROM format and the header
    // can't tell them all apart, so any of them takes their ROMs; frond-68k's full check decides. The IIIc
    // (its own HAL ID) takes only its own ROM and no other device takes it.
    private const val IIIC = "palm-iiic"
    private const val PALM_III = "palm-iii"
    private fun isEz(device: Device) = device.cohort == "ez68k-rom" && !device.id.startsWith("pilot-")
    // The VZ Palms (m125, m500, WorkPad c500) take a ROM with their company and HAL IDs, so the c500 takes
    // the m500's.
    private fun isVzPalm(device: Device) = device.cohort == "vz68k-rom" && !device.isDana()

    // A picked NOR is copied here first, so the device can be found before the import.
    fun picked(context: Context) = File(File(context.filesDir, "firmware"), "picked-nor.bin")

    // Bigger than any NOR the app takes; anything past it is refused while copying. With the rx1950 chosen the
    // limit is the biggest OS .nbf, so one picked as the NOR gets its own message from check().
    internal fun pickLimit(device: Device?) =
        if (device?.rx1950 == true) RX1950_NBF_MAX else Z22_NAND_BYTES
    // The message for a picked file over pickLimit: the rx1950's NOR is CEBL.nbf, other devices can't be told.
    internal fun tooBig(device: Device?, anyFirmware: Boolean = false) =
        if (device?.rx1950 == true && anyFirmware) RX1950_ANY_SIZE
        else if (device?.rx1950 == true) "The NOR image must be CEBL.nbf from HP's WM5 ROM 1.01.00 ENG."
        else if (device?.nandBoot == true) "Choose a raw 34,603,008-byte Palm Z22 NAND image with spare bytes."
        else NOT_DETECTED

    // Copies a picked NOR into picked(). Returns an error message or null. Runs off the main thread.
    // For the Zodiac (or when `device` is not chosen yet) Tapwave's Zodiac 1.1 update, the zip or the PRC, is
    // swapped for the ROM it holds; any other file is kept as it is.
    fun pick(context: Context, uri: Uri, device: Device? = null, anyFirmware: Boolean = false): String? {
        val to = picked(context)
        to.parentFile?.mkdirs()
        try {
            val input = context.contentResolver.openInputStream(uri) ?: throw IOException("no stream")
            input.use { i ->
                to.outputStream().use { o ->
                    val buffer = ByteArray(1 shl 20)
                    var total = 0L
                    val limit = pickLimit(device)
                    while (true) {
                        val n = i.read(buffer)
                        if (n < 0) break
                        total += n
                        if (total > limit) {
                            to.delete()
                            return tooBig(device, anyFirmware)
                        }
                        o.write(buffer, 0, n)
                    }
                }
            }
            if (device == null || device.zodiac) {
                val rom = File(to.path + ".rom")
                try {
                    when (val made = ZodiacRom.make(to, rom)) {
                        is ZodiacRom.Result.Made -> if (!rom.renameTo(to)) throw IOException("rename")
                        is ZodiacRom.Result.Failed -> {
                            to.delete()
                            return made.message
                        }
                        is ZodiacRom.Result.NotUpdate -> {}
                    }
                } finally {
                    rom.delete()
                }
            }
            return null
        } catch (e: Exception) {
            to.delete()
            return "Couldn't read the ${device?.firmwareLabel ?: "firmware image"}."
        }
    }

    private fun mib(bytes: Long) = if (bytes % (1L shl 20) == 0L) "${bytes shr 20} MiB" else "%,d bytes".format(bytes)

    // The same checks as desktop/FirmwareInput.h: the header names this device and the sizes fit.
    // Returns a message to show, or null when the files are fine. nand is null when none was chosen.
    fun check(device: Device, nor: File, nand: File?, anyFirmware: Boolean = false): String? {
        val bootNand = z22Nand(nor)
        if (device.nandBoot || bootNand) return when {
            !device.nandBoot -> "This is a Palm Z22 NAND image. Choose Palm Z22."
            !bootNand -> "Choose a raw 34,603,008-byte Palm Z22 NAND image with spare bytes."
            nand != null -> "The Palm Z22 takes one NAND image."
            else -> null
        }
        if (nand != null && z22Nand(nand)) return "This NAND image is for the Palm Z22."
        if (device.epoc) return checkEpoc(device, nor, nand)
        val epoc = try { epocRom(nor) } catch (e: IOException) { EpocRom.NONE }
        if (epoc != EpocRom.NONE) return epocChoice(epoc)
        if (device.runs68k) return checkRom68k(device, nor, nand)
        if (!nor.canRead()) return "Couldn't read the NOR image."
        if (device.rx1950) return checkRx1950(nor, nand, anyFirmware = anyFirmware)
        val rom = try { inspectRom68k(nor) } catch (e: IOException) { return "Couldn't read the NOR image." }
        if (rom.device != null) return "This is a ${rom.device.label} ROM. Choose ${rom.device.label}."
        val header = try { header(nor) } catch (e: IOException) { return "Couldn't read the NOR image." }
        val info = try { inspect(nor, Device.entries + device) } catch (e: IOException) { return "Couldn't read the NOR image." }
        val detected = info.device
        val takesRom = detected == device || (device.zodiac && detected?.zodiac == true)
        if (detected != null && !takesRom && detected != Device.E2 && detected != Device.ZIRE72)
            return "This is a ${detected.label} NOR image. Choose ${detected.label}."
        val norSize = nor.length()
        val nandSize = nand?.length()
        when (device) {
            Device.TX -> {
                if (header == Header.E2 || header == Header.E2_WRONG_PLACE)
                    return "This is a Tungsten E2 NOR image. Choose Tungsten E2."
                if (header == Header.ZIRE72 || header == Header.ZIRE72_BAD_LAYOUT)
                    return "This is a Zire 72 NOR image. Choose Zire 72."
                if (nand == null) return "Choose a NAND image for the Palm TX."
                if (norSize == device.nandSize && nandSize == device.norSize)
                    return "The NOR and NAND images are the wrong way round."
                if (norSize != device.norSize) return "The Palm TX NOR image must be ${mib(device.norSize)}. This one is ${mib(norSize)}."
                if (nandSize != device.nandSize) return "The Palm TX NAND image must be a raw ${mib(device.nandSize)} file. This one is ${mib(nandSize!!)}."
            }
            Device.E2 -> {
                when (header) {
                    Header.E2 -> {}
                    Header.E2_WRONG_PLACE -> return "This E2 NOR image doesn't have its header at 0x20000."
                    Header.ZIRE72, Header.ZIRE72_BAD_LAYOUT -> return "This is a Zire 72 NOR image. Choose Zire 72."
                    Header.OTHER -> return if (info.device != null) "This is a ${info.device.label} NOR image. Choose ${info.device.label}."
                        else "This NOR image isn't for a Tungsten E2."
                    Header.NONE -> return if (norSize == Device.TX.norSize) "This looks like a Palm TX NOR image. Choose a Tungsten E2 one."
                        else "This NOR image has no Tungsten E2 header."
                }
                if (norSize != (info.variant?.norSize ?: device.norSize)) return "Choose an 8 MiB NOR image or a supported de-NVFS image for the Tungsten E2."
                if (nandSize != null && nandSize != device.nandSize)
                    return "The Tungsten E2 NAND image must be a raw ${mib(device.nandSize)} file. This one is ${mib(nandSize)}."
            }
            Device.ZIRE72 -> {
                if (norSize != device.norSize) return "Choose a 14,942,208-byte NOR image for the Zire 72."
                when (header) {
                    Header.ZIRE72 -> {}
                    Header.ZIRE72_BAD_LAYOUT -> return "This Zire 72 NOR image doesn't have a small card at 0x0 and a big card at 0x20000."
                    Header.NONE -> return "This NOR image has no Zire 72 header. Check the device choice."
                    else -> return "This NOR image is not for a Zire 72."
                }
                if (nand != null) return "The Zire 72 has no NAND. Leave the NAND image empty."
            }
            else -> {
                if (info.device == Device.E2) return "This is a Tungsten E2 NOR image. Choose Tungsten E2."
                if (norSize != device.norSize) return "The ${device.label} NOR image must be ${mib(device.norSize)}."
                if (device.detectKind == 0 && !takesRom) return "This NOR image has no ${device.label} header."
                if (!info.validLayout) return "This ${device.label} NOR image has an invalid card layout."
                if (!device.hasNand && nand != null) return "This device has no NAND. Leave the NAND image empty."
                if (device.nandRequired && nand == null) return "Choose a NAND image for the ${device.label}."
                if (nand != null && nandSize != device.nandSize) return "The ${device.label} NAND image must be a raw ${mib(device.nandSize)} file."
            }
        }
        return null
    }

    // A 68k device takes one ROM file and no NAND, as in desktop/FirmwareInput.h.
    private fun checkRom68k(device: Device, rom: File, nand: File?): String? {
        if (!rom.canRead()) return "Couldn't read the ROM image."
        val info = try { inspectRom68k(rom, Device.entries + device) } catch (e: IOException) { return "Couldn't read the ROM image." }
        if (!info.hasHeader) return "This file isn't a ${device.label} ROM."
        if (info.device == null) return "This ROM isn't one the ${device.label} can run."
        // The Dana Wireless runs the Dana's ROM, whose header still says Dana.
        val danaRom = device.id == "alphasmart-dana-wireless" && info.device.id == "alphasmart-dana"
        val ezRom = isEz(device) && isEz(info.device) && device.id != IIIC && info.device.id != IIIC &&
            device.id != PALM_III && info.device.id != PALM_III
        val vzRom = isVzPalm(device) && isVzPalm(info.device) &&
            device.companyId == info.device.companyId && device.halId == info.device.halId
        val pilotRom = device.id == "pilot-5000" && info.device.id == "pilot-1000"
        val gordonRom = device.id == "pilot-original-2mb-upgrade" && info.device.id == "pilot-2mb-upgrade"
        if (info.device != device && !danaRom && !ezRom && !vzRom && !pilotRom && !gordonRom)
            return "This is a ${info.device.label} ROM. Choose ${info.device.label}."
        if (nand != null) return "The ${device.label} has no NAND. Leave the NAND image empty."
        return null
    }

    // Puts back a firmware file left as *.old by an import that was stopped between its renames.
    // All or nothing per device: when any file with an .old is missing, the import was stopped, so the
    // new files go and every .old comes back. Otherwise the import finished and the .old files go.
    fun recover(context: Context) = synchronized(lock) {
        for (device in Device.entries) recover(listOf(primaryFirmware(context, device), nand(context, device)))
    }

    internal fun recover(targets: List<File>) {
        val olds = targets.map { File(it.path + ".old") }.filter { it.isFile }
        if (olds.isEmpty()) return
        if (targets.all { t -> !File(t.path + ".old").isFile || t.exists() }) {
            olds.forEach { it.delete() }
            return
        }
        // A target with no .old yet is still the old file (the stop came during the first renames).
        olds.forEach { File(it.path.removeSuffix(".old")).delete() }
        olds.forEach { it.renameTo(File(it.path.removeSuffix(".old"))) }
    }

    // Held by import and recover so one can't run in the middle of the other.
    private val lock = Any()

    // Puts the picked NOR (see pick) and NAND into app storage. Checks them first and keeps the old
    // ones on any error. Returns an error message, or null when the new firmware is in place. Runs off
    // the main thread.
    // With anyFirmware on for the rx1950 and no NOR chosen (norChosen false), the stored one stays.
    // A NOR that was chosen but failed to load blocks the import.
    fun import(context: Context, device: Device, nandUri: Uri?, anyFirmware: Boolean = false, norChosen: Boolean? = null): String? = synchronized(lock) {
        return importLocked(context, device, picked(context), nandUri, anyFirmware && device.rx1950, norChosen)
    }

    private fun importLocked(context: Context, device: Device, pickedNor: File, nandUri: Uri?, anyFirmware: Boolean = false, norChosen: Boolean? = null): String? {
        val folder = folder(context, device)
        folder.mkdirs()
        recover(listOf(primaryFirmware(context, device), nand(context, device)))
        val newNor = File(primaryFirmware(context, device).path + ".new")
        val newNand = File(folder, "nand.bin.new")
        try {
            val keepNor = anyFirmware && !(norChosen ?: pickedNor.isFile)
            if (keepNor && !primaryFirmware(context, device).isFile) return RX1950_ANY_NO_NOR
            if (!keepNor && !pickedNor.isFile) return "Couldn't read the ${device.firmwareLabel}."
            // A copy, so the pick stays for another try after an error.
            if (!keepNor && !copyFile(pickedNor, newNor)) return "Couldn't read the ${device.firmwareLabel}."
            if (nandUri != null && !copy(context, nandUri, newNand)) return "Couldn't read the NAND image."
            check(device, if (keepNor) primaryFirmware(context, device) else newNor, if (nandUri != null) newNand else null, anyFirmware)?.let { return it }
            // The old pair moves to *.old first, so a failed rename puts it back and never leaves
            // a NOR from one pair with the NAND from the other.
            val pairs = listOfNotNull(if (keepNor) null else newNor to primaryFirmware(context, device), if (nandUri != null) newNand to nand(context, device) else null)
            // A device whose NAND is optional loses the old one when the new firmware has none.
            val dropped = if (nandUri == null && !device.nandRequired) nand(context, device).takeIf { it.exists() } else null
            // The marker goes first, so a failed write stops the import before any file changes.
            val marker = anyFirmwareMarker(context, device)
            val hadMarker = marker.exists()
            fun setMarker(on: Boolean) = if (on) (marker.exists() || runCatching { marker.createNewFile() }.getOrDefault(false)) else (marker.delete() || !marker.exists())
            if (!setMarker(anyFirmware)) { setMarker(hadMarker); return "Couldn't save the firmware." }
            val moved = mutableListOf<File>()
            val placed = mutableListOf<File>()
            fun undo(): String {
                placed.forEach { it.delete() }
                moved.forEach { File(it.path + ".old").renameTo(it) }
                setMarker(hadMarker)
                return "Couldn't save the firmware."
            }
            for (target in pairs.map { it.second } + listOfNotNull(dropped)) {
                val old = File(target.path + ".old")
                old.delete()
                if (target.exists()) {
                    if (!target.renameTo(old)) return undo()
                    moved += target
                }
            }
            for ((from, target) in pairs) {
                if (!from.renameTo(target)) return undo()
                placed += target
            }
            (pairs.map { it.second } + listOfNotNull(dropped)).forEach { File(it.path + ".old").delete() }
            pickedNor.delete()
            return null
        } finally {
            newNor.delete()
            newNand.delete()
        }
    }

    private fun copyFile(from: File, to: File): Boolean = try {
        from.copyTo(to, overwrite = true)
        true
    } catch (e: IOException) {
        to.delete()
        false
    }

    // Resolve once at machine start. Saved machines use their embedded NOR, including older named sessions.
    fun runningDevice(device: Device, session: File?, nor: File): Device {
        if (device.firmwareVariants.none { !it.powerSupported }) return device
        val info = try {
            if (session != null && (session.isFile || session.isDirectory)) Sessions.firmwareInfo(session, device)
            else if (nor.length() in (device.firmwareVariants.map { it.norSize } + device.norSize))
                inspect(nor, listOf(device)).takeIf { it.validLayout && (nor.length() == device.norSize || it.variant != null) }
            else null
        } catch (e: Exception) { null }
        return if (info?.device?.id == device.id) device.withFirmware(info.variant) else device.unresolvedFirmware()
    }

    // Whether the core accepts low-latency audio: the device has a qualified NOR and the one it runs
    // (inside a saved session, else the installed one) matches. Reads the NOR, so not on the UI thread.
    fun fastAudioQualified(device: Device, session: File?, nor: File): Boolean {
        if (device.id == "sony-clie-tg50") return false
        val fingerprints = listOfNotNull(device.fastAudioNorMd5) + device.firmwareVariants.mapNotNull { it.fastAudioNorMd5 }
        if (fingerprints.isEmpty()) return false
        val md5 = if (session != null && (session.isFile || session.isDirectory)) Sessions.norMd5(session, (device.firmwareVariants.map { it.norSize } + device.norSize).toSet()) else md5(nor)
        return md5 != null && md5 in fingerprints
    }

    fun md5(file: File): String? = digest(file, "MD5")

    private fun digest(file: File, algorithm: String): String? = try {
        val digest = java.security.MessageDigest.getInstance(algorithm)
        file.inputStream().use { input ->
            val buffer = ByteArray(1 shl 20)
            while (true) {
                val n = input.read(buffer)
                if (n < 0) break
                digest.update(buffer, 0, n)
            }
        }
        digest.digest().joinToString("") { "%02x".format(it) }
    } catch (e: IOException) {
        null
    }

    fun copy(context: Context, uri: Uri, to: File): Boolean = try {
        val input = context.contentResolver.openInputStream(uri) ?: throw IOException("no stream")
        input.use { i -> to.outputStream().use { o -> i.copyTo(o, 1 shl 20) } }
        true
    } catch (e: Exception) {
        to.delete()
        false
    }
}
