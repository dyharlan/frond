package com.rm.frond

import android.content.Context
import org.json.JSONArray
import org.json.JSONObject
import java.io.File
import java.io.IOException

internal object SyncNative {
    init { System.loadLibrary("frondsync") }

    private external fun exchange(root: ByteArray, request: ByteArray): ByteArray

    fun root(context: Context) = File(context.filesDir, "sync")
    fun deviceKey(id: String) = "machine:$id"

    fun call(context: Context, operation: String, vararg args: Pair<String, Any>): JSONObject {
        val request = JSONObject().put("op", operation)
        args.forEach { (key, value) -> request.put(key, value) }
        val response = JSONObject(exchange(root(context).path.toByteArray(), request.toString().toByteArray()).decodeToString())
        if (response.has("error")) throw IOException(response.getString("error"))
        return response
    }
}

internal fun JSONObject.rows(): List<JSONObject> = optJSONArray("rows")?.objects().orEmpty()
internal fun JSONArray.objects() = (0 until length()).map(::getJSONObject)

internal enum class SyncProtocol(val label: String, val startCommand: String) {
    HOT_SYNC("HotSync", "sync-start"),
    ACTIVE_SYNC("ActiveSync", "activesync-start"),
    PSION("Sync", "psion-sync");

    companion object {
        // HotSync on a Palm OS device over USB, serial or infrared, ActiveSync on the rx1950. The
        // Dana's ROM has no IR connection for HotSync, so it has neither. A Psion syncs its Contacts and Agenda over the PLP link.
        fun forDevice(device: Device): SyncProtocol? = when {
            cradleHotSync(device) || usbHotSync(device) || device.palmOs && device.infrared && !device.isDana() -> HOT_SYNC
            device.rx1950 && device.usb -> ACTIVE_SYNC
            device.epoc -> PSION
            else -> null
        }

        // HotSync over the serial or USB cradle, started with the HotSync button.
        fun cradleHotSync(device: Device): Boolean = device.palmOs && device.hotSyncButton && (device.serialPort || device.usb)

        fun usbHotSync(device: Device): Boolean = device.usb && (cradleHotSync(device) || device.nandBoot)

        // Whether the device can start a sync from the bar.
        fun startsFromBar(device: Device): Boolean = cradleHotSync(device) || forDevice(device).let { it == ACTIVE_SYNC || it == PSION }

        // The kind an assignment records for the device.
        fun deviceKind(protocol: SyncProtocol?): String = when (protocol) {
            HOT_SYNC -> "palm"
            ACTIVE_SYNC -> "winmo"
            PSION -> "psion"
            null -> ""
        }
    }
}

// ActiveSync's first-connect question: the core waits at this stage until the app answers.
internal object PartnershipQuestion {
    const val START_ARGUMENT = "ask"
    const val ANSWER_COMMAND = "activesync-answer"

    fun open(syncState: String): Boolean {
        val words = syncState.substringBefore("; profile ").split(' ')
        return words.size >= 3 && words[0] == "syncing" && words[2] == "partnership-question"
    }

    fun answer(setUp: Boolean) = if (setUp) "set-up" else "guest"
}

internal fun Device.supportsNetworkHotSync() = when (id) {
    "pilot-1000", "pilot-5000", "pilot-personal", "pilot-professional" -> false
    else -> SyncProtocol.cradleHotSync(this) &&
        (id == "palm-tx" || modem || irPhone || usbWifi || builtInWifi)
}

internal enum class SyncKind(val wire: String, val label: String) {
    CONTACTS("contacts", "Contacts"),
    CALENDAR("calendar", "Calendar"),
    TASKS("tasks", "Tasks"),
    MEMOS("memos", "Memos")
}
