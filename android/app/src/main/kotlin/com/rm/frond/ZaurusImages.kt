package com.rm.frond

import android.content.ContentResolver
import android.net.Uri
import java.io.File
import java.io.IOException
import java.io.InputStream
import java.io.RandomAccessFile
import java.util.Arrays

object ZaurusImages {
    const val CF = "microdrive.img"
    const val NAND = "zaurus-nand.bin"
    const val PROM = "zaurus-prom.bin"
    const val CF_ID = "microdrive.id"
    const val CF_COMMIT = "microdrive.commit"
    private const val CF_JOURNAL_PREFIX = "microdrive.journal-"
    private val cfToken = Regex("[0-9a-f]{32}")
    const val EXTERNAL_CF = "cf.frondcf"
    const val CF_SLOT = "cf-slot.json"
    const val MAX_EXTERNAL_CF_BYTES = 2L shl 30
    val companions = listOf(NAND, CF, PROM, CF_ID, CF_COMMIT, EXTERNAL_CF, CF_SLOT)

    private const val RAW_NAND_BYTES = 1024L * 32 * 528
    private const val DBK_BYTES = RAW_NAND_BYTES + 1025 * 16
    private const val LARGE_RAW_NAND_BYTES = 1024L * 64 * 2112
    private const val LARGE_DBK_BYTES = LARGE_RAW_NAND_BYTES + 1025 * 16
    private const val PROM_BYTES = 8L shl 20
    private const val MAX_CF_BYTES = (1L shl 28) * 512
    private const val C3000_NAND_ERROR = "Choose an SL-C3000 SYSTC300.DBK or a raw NAND image with spare bytes."
    private const val PROM_ERROR = "Choose an 8 MiB SL-C3000 CS0 boot PROM."
    private const val CF_ERROR = "Choose a raw CF image with 512-byte sectors."
    private const val FONT_ERROR = "Choose an 8 MiB SL-C3000 CS0 dump."

    fun limit(name: String): Long = when (name) {
        NAND -> LARGE_DBK_BYTES
        PROM -> PROM_BYTES
        CF -> MAX_CF_BYTES
        CF_ID, CF_COMMIT -> 32
        CF_SLOT -> 1024
        EXTERNAL_CF -> MAX_EXTERNAL_CF_BYTES + (1L shl 20)
        else -> 0
    }

    fun journalName(name: String) = name.startsWith(CF_JOURNAL_PREFIX) && cfToken.matches(name.removePrefix(CF_JOURNAL_PREFIX))

    fun ignoresJournal(name: String) =
        name.startsWith(CF_JOURNAL_PREFIX) || name.startsWith(".$CF_JOURNAL_PREFIX")

    fun portableError(dir: File, saved: Boolean, device: Device): String? {
        val cf = File(dir, CF)
        val check = File(dir, CF_ID)
        val commit = File(dir, CF_COMMIT)
        if (device.zaurusHasInternalCf) {
            if (!cf.isFile || cf.length() !in 512..MAX_CF_BYTES || cf.length() % 512 != 0L) return CF_ERROR
            if (saved && !check.isFile) return "Open and save the Zaurus once to link its internal CF image."
            if ((check.exists() && !validToken(check)) || (commit.exists() && !validToken(commit)))
                return "The Zaurus internal CF identity or checkpoint is invalid."
        } else if (cf.exists() || check.exists() || commit.exists()) {
            return "This Zaurus has no internal CF slot."
        }
        if (dir.list()?.any(::journalName) == true)
            return "Open the Zaurus and save it to finish the internal CF write."
        val nand = File(dir, NAND)
        if ((!saved || nand.exists()) && !validNand(nand, device)) return nandError(device)
        val prom = File(dir, PROM)
        if (prom.exists() && !validProm(prom)) return PROM_ERROR
        if (File(dir, CF_SLOT).exists() && ZaurusCfSlot.read(dir) == null)
            return "The removable CF card state is invalid."
        return null
    }

    private fun validToken(file: File) = file.isFile && file.length() == 32L && cfToken.matches(file.readText())

    private fun validProm(file: File): Boolean =
        file.isFile && file.length() == PROM_BYTES &&
            java.io.DataInputStream(file.inputStream()).use { it.readInt() != -1 }

    // Add device's Zaurus picks as document URIs. A new CF uses an HDD1 or SYSPART archive.
    data class Picks(val nand: String? = null, val cf: String? = null, val prom: String? = null,
                     val create: Boolean = false, val hdd1: String? = null, val sizeGb: Int = ZaurusCf.DEFAULT_GB) {
        fun ready(device: Device): Boolean = nand != null &&
            (!device.zaurusHasInternalCf || if (create) hdd1 != null else cf != null)

        fun putInto(json: org.json.JSONObject): org.json.JSONObject = json.put("zaurusNand", nand).put("zaurusCf", cf)
            .put("zaurusProm", prom).put("zaurusCreate", create).put("zaurusHdd1", hdd1).put("zaurusSizeGb", sizeGb)

        companion object {
            fun from(json: org.json.JSONObject, deviceId: String = Device.ZAURUS_ID): Picks {
                fun uri(name: String) = json.optString(name).takeIf(String::isNotEmpty)
                val stock = ZaurusCf.defaultSizeGb(deviceId)
                val size = json.optInt("zaurusSizeGb", stock).takeIf { it in ZaurusCf.sizes(deviceId) } ?: stock
                return Picks(uri("zaurusNand"), uri("zaurusCf"), uri("zaurusProm"), json.optBoolean("zaurusCreate"),
                    uri("zaurusHdd1"), size)
            }
        }
    }

    fun stage(resolver: ContentResolver, device: Device, picks: Picks, dir: File, cancelled: () -> Boolean,
              progress: (Long, Long) -> Unit) {
        val nand = File(dir, NAND)
        val nandError = nandError(device)
        val maxNand = if (device.id == Device.ZAURUS_ID) DBK_BYTES else LARGE_DBK_BYTES
        copy(resolver, Uri.parse(requireNotNull(picks.nand)), nand, maxNand, nandError, cancelled)
        if (!validNand(nand, device)) throw IOException(nandError)

        val fontOnly = device.id == Device.ZAURUS_ID && picks.create
        val prom = picks.prom?.let { uri ->
            val error = if (fontOnly) FONT_ERROR else PROM_ERROR
            File(dir, if (fontOnly) ".font-rom" else PROM).also { file ->
                copy(resolver, Uri.parse(uri), file, PROM_BYTES, error, cancelled)
                if (!validProm(file)) throw IOException(error)
            }
        }

        if (!device.zaurusHasInternalCf) return
        val cf = File(dir, CF)
        if (picks.create) {
            try {
                ZaurusCf.create(resolver, Uri.parse(requireNotNull(picks.hdd1)), prom.takeIf { fontOnly },
                    picks.sizeGb, cf, cancelled, progress, device.id)
            } catch (e: Throwable) {
                cf.delete()
                throw e
            } finally {
                if (fontOnly) prom?.delete()
            }
        } else {
            copy(resolver, Uri.parse(requireNotNull(picks.cf)), cf, MAX_CF_BYTES, CF_ERROR, cancelled, sparse = true,
                progress = progress)
            if (cf.length() == 0L || cf.length() % 512 != 0L) throw IOException(CF_ERROR)
        }
    }

    private fun nandError(device: Device): String =
        if (device.id == Device.ZAURUS_ID) C3000_NAND_ERROR
        else "Choose a NAND backup or a raw NAND image with spare bytes for the ${device.label.removePrefix("Sharp Zaurus ")}."

    @JvmStatic private external fun nativeNandModel(path: String): String?

    private fun validNand(file: File, device: Device): Boolean {
        if (!file.isFile) return false
        val c3000 = device.id == Device.ZAURUS_ID
        val physicalBytes = if (c3000) RAW_NAND_BYTES else LARGE_RAW_NAND_BYTES
        val backupBytes = if (c3000) DBK_BYTES else LARGE_DBK_BYTES
        val dataBlockBytes = if (c3000) 32 * 512 else 64 * 2048
        val logicalTop = if (c3000) 0x6a0000 else 0x680000
        when (file.length()) {
            physicalBytes -> Unit
            backupBytes -> if (!validDbkRecords(file, dataBlockBytes, logicalTop)) return false
            else -> return false
        }
        if (c3000) return true
        System.loadLibrary("frondcard")
        return nativeNandModel(file.path) == device.id
    }

    private fun validDbkRecords(file: File, blockDataBytes: Int, logicalTop: Int): Boolean {
        val record = ByteArray(16)
        val blockBytes = blockDataBytes + blockDataBytes / 32
        return RandomAccessFile(file, "r").use { nand ->
            fun read32() = Integer.reverseBytes(nand.readInt())
            nand.readFully(record, 0, 12)
            if (!record.copyOf(12).contentEquals("[I]JFFS2TOP:".toByteArray(Charsets.US_ASCII)) ||
                read32() != logicalTop) return@use false
            for (block in 0 until 1024) {
                nand.seek(16L + block * (16L + blockBytes))
                if (read32() != block * blockDataBytes) return@use false
                nand.readFully(record, 0, 4)
                when (String(record, 0, 4, Charsets.US_ASCII)) {
                    "[GL]", "[GP]", "[E] " -> Unit
                    else -> return@use false
                }
            }
            true
        }
    }

    private fun copy(resolver: ContentResolver, uri: Uri, target: File, maxBytes: Long, message: String,
                     cancelled: () -> Boolean, sparse: Boolean = false, progress: (Long, Long) -> Unit = { _, _ -> }) {
        if (cancelled()) throw kotlinx.coroutines.CancellationException()
        val length = HostFiles.size(resolver, uri)?.takeIf { it >= 0 }
        if (length != null && length > maxBytes) throw IOException(message)
        val source = resolver.openInputStream(uri) ?: throw IOException("Couldn't read the selected file.")
        source.use { copyImage(it, target, maxBytes, length, sparse, message, cancelled, progress) }
    }

    // Skips full zero-filled blocks in the destination so sparse CF images stay small on disk.
    fun copyImage(input: InputStream, target: File, maximum: Long, length: Long? = null, sparse: Boolean = true,
                  message: String = "The Zaurus image is too large.", cancelled: () -> Boolean = { false },
                  progress: (Long, Long) -> Unit = { _, _ -> }) {
        val bytes = ByteArray(1 shl 20)
        val zeros = if (sparse) ByteArray(bytes.size) else null
        RandomAccessFile(target, "rw").use { output ->
            output.setLength(0)
            var at = 0L
            var lastPercent = -1L
            while (true) {
                if (cancelled()) throw kotlinx.coroutines.CancellationException()
                var n = 0
                while (n < bytes.size) {
                    val count = input.read(bytes, n, bytes.size - n)
                    if (count < 0) break
                    if (count > 0) n += count
                    else {
                        val one = input.read()
                        if (one < 0) break
                        bytes[n++] = one.toByte()
                    }
                }
                if (n == 0) break
                val next = at + n
                if (next > maximum || length != null && next > length) throw IOException(message)
                val empty = zeros != null && if (n == bytes.size) Arrays.equals(bytes, zeros) else (0 until n).all { bytes[it] == 0.toByte() }
                if (empty) output.seek(next) else output.write(bytes, 0, n)
                at = next
                if (length != null && length > 0) {
                    val percent = at * 100 / length
                    if (percent != lastPercent) {
                        progress(at, length)
                        lastPercent = percent
                    }
                }
            }
            if (length != null && at != length) throw IOException("The selected file ended early.")
            output.setLength(at)
            output.fd.sync()
        }
    }
}

internal data class ZaurusCfSlot(val identity: String, val protected: Boolean, val inserted: Boolean) {
    val argument get() = identity + (if (protected) " protected" else " writable") + if (inserted) "" else " ejected"

    fun write(dir: File) = SessionMetadata.write(File(dir, ZaurusImages.CF_SLOT), org.json.JSONObject()
        .put("swap", true).put("identity", identity).put("protected", protected).put("inserted", inserted))

    companion object {
        private val hex = Regex("[0-9a-f]{64}")

        fun parse(reply: String, inserted: Boolean): ZaurusCfSlot? {
            val words = reply.split(' ')
            if (words.size != 2 || !hex.matches(words[0]) || words[1] !in listOf("protected", "writable")) return null
            return ZaurusCfSlot(words[0], words[1] == "protected", inserted)
        }

        fun read(dir: File): ZaurusCfSlot? = try {
            val file = File(dir, ZaurusImages.CF_SLOT)
            if (file.length() !in 1..ZaurusImages.limit(file.name)) return null
            val json = org.json.JSONObject(file.readText())
            val id = json.getString("identity")
            if (!json.getBoolean("swap") || !hex.matches(id)) null
            else ZaurusCfSlot(id, json.getBoolean("protected"), json.getBoolean("inserted"))
        } catch (_: Exception) {
            null
        }
    }
}
