package com.rm.frond

import android.content.Context
import android.net.ConnectivityManager
import android.os.ParcelFileDescriptor
import android.system.ErrnoException
import android.system.Os
import android.system.OsConstants
import android.util.Log
import java.io.IOException
import java.net.Inet4Address
import java.net.InetAddress
import java.net.InetSocketAddress
import java.net.NetworkInterface
import java.net.ServerSocket
import java.net.Socket
import java.nio.channels.ServerSocketChannel
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow

// How a relayed endpoint (USB HotSync, the debugger) reaches another machine on the network.
sealed class BeamMode {
    object Off : BeamMode()
    data class Listen(val port: Int, val allowNetwork: Boolean = false) : BeamMode()
    data class Connect(val host: String, val port: Int) : BeamMode()

    // Stored as off, listen-local:PORT, listen-network:PORT or connect:HOST:PORT. listen:PORT is what older
    // versions saved, when listening took network peers.
    fun encode(): String = when (this) {
        Off -> "off"
        is Listen -> if (allowNetwork) "listen-network:$port" else "listen-local:$port"
        is Connect -> "connect:${NetRelay.hostPort(host, port)}"
    }

    companion object {
        fun decode(text: String?): BeamMode? = when {
            text == null -> null
            text == "off" -> Off
            text.startsWith("listen:") -> NetRelay.port(text.removePrefix("listen:"))?.let { Listen(it, allowNetwork = true) }
            text.startsWith("listen-local:") -> NetRelay.port(text.removePrefix("listen-local:"))?.let { Listen(it) }
            text.startsWith("listen-network:") -> NetRelay.port(text.removePrefix("listen-network:"))?.let { Listen(it, allowNetwork = true) }
            // Saved modes always carry a port; the 1 never applies.
            text.startsWith("connect:") -> NetRelay.address(text.removePrefix("connect:"), 1)?.let { Connect(it.first, it.second) }
            else -> null
        }
    }
}

// Joins one of the core's tcp:PORT endpoints (127.0.0.1, one client at a time) to a peer on the network: another
// Frond running the same relay, or a desktop through tools/link-irda.py, socat and the like. Bytes pass both ways
// unchanged. Runs in the emulator's process. The core saves none of these endpoints in sessions, so each emulator
// process starts with them off. modeCommand and stateCommand are the core's, such as irda-mode and irda-state.
abstract class NetRelay(
    val defaultPort: Int,
    private val modeCommand: String,
    private val stateCommand: String,
    // Preferences file for the last mode set.
    private val prefs: String,
    // For logs and thread names.
    private val what: String,
) {
    enum class Phase { OFF, WAITING, CONNECTING, CONNECTED, DISCONNECTED }

    data class Status(
        val mode: BeamMode = BeamMode.Off,
        val phase: Phase = Phase.OFF,
        // The peer's address while connected.
        val peer: String? = null,
        val error: String? = null,
        val listenAddresses: String = "",
    )

    // Reads the core's stateCommand reply: null while its endpoint is still tcp on port, otherwise the reason
    // it left, to show.
    abstract fun coreLeftReason(state: String, port: Int): String?

    // What the peer is called in messages.
    protected open val closedMessage = "The other side closed the connection."
    protected open val stoppedMessage = "Stopped waiting for connections."
    protected open val coreClosedMessage = "The emulator closed the connection."
    // What happens when a new peer sends more than HELD_MAX before the core side first connects: true drops the
    // peer, false discards what's held and keeps holding the newest bytes.
    protected open val dropPeerOnEarlyOverflow = true
    // True ends the peer when the core closes its side (the debugger, where that means gdb detached), false
    // connects to the core again and keeps the peer.
    protected open val coreCloseEndsPeer = false

    // HOST:PORT, [IPv6]:PORT, or a host alone for this relay's default port.
    fun address(text: String): Pair<String, Int>? = address(text, defaultPort)

    private val state = MutableStateFlow(Status())
    val status: StateFlow<Status> get() = state

    // Held for a whole change, so changes and turning off after a failure run one at a time. Taken
    // before lock, never after.
    private val changing = Any()
    private val lock = Any()
    // Bumped on every change; threads from an older setting stop.
    @Volatile private var generation = 0
    private var corePort = 0
    private var listeners = emptyList<ServerSocketChannel>()
    private var session: Session? = null
    // FrondActivity's control link, for asking the core whether its endpoint is still on our port.
    @Volatile private var link: ControlLink? = null

    // The last mode set, for the choices shown next time.
    fun last(context: Context): BeamMode? =
        BeamMode.decode(context.getSharedPreferences(prefs, Context.MODE_PRIVATE).getString("mode", null))

    private fun remember(context: Context, mode: BeamMode) {
        val p = context.getSharedPreferences(prefs, Context.MODE_PRIVATE)
        p.edit().putString("mode", mode.encode()).apply()
    }

    // Sets the core's endpoint and the relay. Blocks on the control link, so never on the main thread.
    // Returns an error to show, or null.
    fun set(context: Context, link: ControlLink, mode: BeamMode): String? {
        synchronized(changing) {
            stop()
            this.link = link
            if (mode == BeamMode.Off) {
                val reply = link.request(modeCommand, "off", timeoutSeconds = 30)
                return if (reply.ok) null else reply.message
            }
            val port = try {
                ServerSocket(0, 1, LOOPBACK).use { it.localPort }
            } catch (e: IOException) {
                return "Couldn't find a free port."
            }
            val reply = link.request(modeCommand, coreMode(port), timeoutSeconds = 30)
            if (!reply.ok) return reply.message
            remember(context, mode)
            val failed = startRelay(mode, port)
            if (failed != null) {
                link.request(modeCommand, "off", timeoutSeconds = 30)
                return failed
            }
            return null
        }
    }

    // Relays a peer to an endpoint the core opened at launch on corePort, such as the debugger, which has no
    // mode command. Returns an error to show, or null.
    fun relay(mode: BeamMode, corePort: Int): String? {
        synchronized(changing) {
            stop()
            return startRelay(mode, corePort)?.also { state.value = Status(error = it) }
        }
    }

    // Under changing, after stop().
    private fun startRelay(mode: BeamMode, port: Int): String? {
        var failed: String? = null
        synchronized(lock) {
            val gen = ++generation
            corePort = port
            when (mode) {
                is BeamMode.Listen -> {
                    listeners = try {
                        TcpListeners.open(mode.port, mode.allowNetwork, 4)
                    } catch (e: IOException) {
                        emptyList()
                    }
                    if (listeners.isEmpty()) {
                        ++generation
                        failed = "Couldn't wait on port ${mode.port}. Another app may be using it."
                    } else {
                        state.value = waiting(mode)
                        for (listener in listeners) {
                            Thread({ accept(gen, mode, listener.socket()) }, "FrondRelayWait-$what").apply { isDaemon = true }.start()
                        }
                    }
                }
                is BeamMode.Connect -> connectLater(gen, mode)
                BeamMode.Off -> {}
            }
        }
        if (failed == null) Log.i(TAG, "$what: ${mode.encode()}, core on 127.0.0.1:$port")
        return failed
    }

    // Connects again after a Connect peer was lost.
    fun retry() {
        synchronized(lock) {
            val mode = state.value.mode as? BeamMode.Connect ?: return
            if (state.value.phase != Phase.DISCONNECTED) return
            connectLater(++generation, mode)
        }
    }

    // Closes the relay without touching the core, for an emulator that's ending or a new setting.
    fun stop() {
        synchronized(lock) {
            ++generation
            closeListeners()
            session?.close()
            session = null
            link = null
            state.value = Status()
        }
    }

    private fun connectLater(gen: Int, mode: BeamMode.Connect) {
        state.value = Status(mode, Phase.CONNECTING)
        Thread({
            val peer = Socket()
            val error = try {
                peer.connect(InetSocketAddress(mode.host, mode.port), 10_000)
                null
            } catch (e: Exception) {
                try { peer.close() } catch (_: IOException) {}
                "Couldn't connect to ${hostPort(mode.host, mode.port)}."
            }
            synchronized(lock) {
                if (gen != generation) {
                    try { peer.close() } catch (_: IOException) {}
                    return@Thread
                }
                if (error != null) state.value = Status(mode, Phase.DISCONNECTED, error = error)
                else begin(gen, mode, peer)
            }
        }, "FrondRelayConnect-$what").apply { isDaemon = true }.start()
    }

    // Under lock.
    private fun closeListeners() {
        for (listener in listeners) try { listener.close() } catch (_: IOException) {}
        listeners = emptyList()
    }

    private fun waiting(mode: BeamMode.Listen) = Status(
        mode, Phase.WAITING, listenAddresses = TcpListeners.addresses(listeners),
    )

    private fun accept(gen: Int, mode: BeamMode.Listen, listener: ServerSocket) {
        var failures = 0
        while (gen == generation) {
            val peer = try {
                listener.accept().also { failures = 0 }
            } catch (e: IOException) {
                if (gen != generation) return
                if (acceptFailed(e, ++failures)) {
                    Log.w(TAG, "$what: stopped waiting for peers: $e")
                    fail(gen, stoppedMessage)
                    return
                }
                continue
            }
            synchronized(lock) {
                // One peer at a time, like the core. A new peer replaces the old one, which may have
                // vanished without closing (a phone leaving the network).
                if (gen != generation) {
                    try { peer.close() } catch (_: IOException) {}
                } else {
                    session?.let {
                        Log.i(TAG, "$what: a new peer replaces ${it.peer.inetAddress?.hostAddress}")
                        it.close()
                    }
                    session = null
                    begin(gen, mode, peer)
                }
            }
        }
    }

    // Turns the relay off with the reason shown, unless a newer setting has replaced gen. Holding changing
    // keeps a set() from starting between the check and the core going off.
    private fun fail(gen: Int, reason: String) {
        synchronized(changing) {
            if (gen != generation) return
            try { link?.request(modeCommand, "off", timeoutSeconds = 30) } catch (_: Exception) {}
            synchronized(lock) {
                if (gen != generation) return
                ++generation
                closeListeners()
                session?.close()
                session = null
                link = null
                state.value = Status(error = reason)
            }
        }
    }

    // Under lock.
    private fun begin(gen: Int, mode: BeamMode, peer: Socket) {
        val s = Session(gen, mode, peer, corePort)
        session = s
        state.value = Status(mode, Phase.CONNECTED, peer = peer.inetAddress?.hostAddress)
        Log.i(TAG, "$what: peer ${peer.inetAddress?.hostAddress} connected")
        s.start()
    }

    private fun ended(s: Session, reason: String?) {
        synchronized(lock) {
            if (session !== s) return
            session = null
            if (s.generation != generation) return
            Log.i(TAG, "$what: peer ended (${reason ?: "closed"})")
            state.value = when (val mode = s.mode) {
                is BeamMode.Listen -> waiting(mode)
                is BeamMode.Connect -> Status(mode, Phase.DISCONNECTED, error = reason)
                BeamMode.Off -> Status()
            }
        }
    }

    // The core's endpoint left our port (turned off, or for infrared a loaded session restored the keyboard):
    // the relay is off and the reason shows.
    private fun coreLeft(s: Session, reason: String) {
        synchronized(lock) {
            if (session !== s) return
            session = null
            if (s.generation != generation) return
            ++generation
            closeListeners()
            Log.i(TAG, "$what: off, $reason")
            state.value = Status(error = reason)
        }
    }

    // Asks the core whether its endpoint is still tcp on this port. Null means yes or can't tell yet (a busy
    // core); otherwise the reason it isn't.
    private fun coreGone(port: Int): String? {
        // An endpoint opened at launch lasts as long as the core.
        if (stateCommand.isEmpty()) return null
        val l = link ?: return "The emulator stopped."
        val reply = l.request(stateCommand, timeoutSeconds = 10)
        if (!reply.ok) return if (reply.code == "timeout") null else reply.message
        return coreLeftReason(reply.message, port)
    }

    // One network peer joined to the core's endpoint. The core can drop its side (infrared on reset, a loaded
    // session, and while the Palm sleeps); this keeps the network peer and connects to the core again for as
    // long as the core's endpoint stays tcp on this port.
    private inner class Session(val generation: Int, val mode: BeamMode, val peer: Socket, val corePort: Int) {
        @Volatile private var core: Socket? = null
        @Volatile private var closed = false
        // Peer bytes from before the core side first connects (session start, or a replaced peer the core
        // hasn't let go of yet), sent once it does. Null after that. core and held change under heldLock.
        private var held: HeldBytes? = HeldBytes(HELD_MAX)
        private val heldLock = Any()

        fun start() {
            try { peer.tcpNoDelay = true } catch (_: IOException) {}
            keepAlive(peer)
            Thread(::fromPeer, "FrondRelayIn-$what").apply { isDaemon = true }.start()
            Thread(::fromCore, "FrondRelayOut-$what").apply { isDaemon = true }.start()
        }

        fun close() {
            closed = true
            try { peer.close() } catch (_: IOException) {}
            try { core?.close() } catch (_: IOException) {}
        }

        private fun finish(reason: String?) {
            if (closed) return
            close()
            ended(this, reason)
        }

        // Network to core. Bytes from before the core side first connects are held (up to HELD_MAX); bytes
        // that arrive while it reconnects later are dropped, as on a wire with nothing at the other end.
        private fun fromPeer() {
            val buffer = ByteArray(CHUNK)
            try {
                val input = peer.getInputStream()
                while (!closed) {
                    val n = input.read(buffer)
                    if (n < 0) break
                    var overflow = false
                    val c = synchronized(heldLock) {
                        val h = held
                        if (h != null && !h.offer(buffer, n)) {
                            overflow = dropPeerOnEarlyOverflow
                            h.clear()
                            h.offer(buffer, n)
                        }
                        core
                    }
                    if (overflow) {
                        Log.w(TAG, "$what: peer sent over $HELD_MAX bytes before the core connected")
                        finish("The emulator wasn't ready for that much data.")
                        return
                    }
                    try { c?.getOutputStream()?.write(buffer, 0, n) } catch (_: IOException) {}
                }
                finish(closedMessage)
            } catch (e: IOException) {
                finish("The connection was lost.")
            }
        }

        // Core to network, connecting to the core again when it drops its side.
        private fun fromCore() {
            val buffer = ByteArray(CHUNK)
            var failures = 0
            while (!closed) {
                val c = try {
                    Socket().apply {
                        connect(InetSocketAddress(LOOPBACK, corePort), 2_000)
                        tcpNoDelay = true
                    }
                } catch (e: IOException) {
                    // A sleeping Palm keeps the core's infrared port closed until it wakes, which can be any time.
                    if (++failures % 10 == 0) {
                        val gone = coreGone(corePort)
                        if (gone != null) {
                            Log.w(TAG, "$what: core left 127.0.0.1:$corePort: $gone")
                            if (!closed) {
                                close()
                                coreLeft(this, gone)
                            }
                            return
                        }
                    }
                    Thread.sleep(300)
                    continue
                }
                failures = 0
                synchronized(heldLock) {
                    held?.let {
                        try { c.getOutputStream().write(it.drain()) } catch (_: IOException) {}
                    }
                    held = null
                    core = c
                }
                if (closed) {
                    try { c.close() } catch (_: IOException) {}
                    return
                }
                try {
                    val input = c.getInputStream()
                    val output = peer.getOutputStream()
                    while (true) {
                        val n = try { input.read(buffer) } catch (e: IOException) { -1 }
                        if (n < 0) break
                        output.write(buffer, 0, n)
                    }
                } catch (e: IOException) {
                    finish("The connection was lost.")
                    return
                } finally {
                    core = null
                    try { c.close() } catch (_: IOException) {}
                }
                if (coreCloseEndsPeer) {
                    finish(coreClosedMessage)
                    return
                }
                if (!closed) Thread.sleep(200)
            }
        }
    }

    companion object {
        private const val TAG = "Frond"
        private const val CHUNK = 4096
        // Peer bytes held before the core side first connects: a few seconds of serial at 115200, or a
        // HotSync burst.
        const val HELD_MAX = 64 * 1024
        // The core listens on IPv4 only; Android's getLoopbackAddress() is ::1.
        val LOOPBACK: InetAddress = TcpListeners.ipv4Loopback

        // "1".."65535", or null.
        fun port(text: String): Int? = text.trim().toIntOrNull()?.takeIf { it in 1..65535 }

        // HOST:PORT, [IPv6]:PORT, or a host alone for defaultPort. Null when it can't be used.
        fun address(text: String, defaultPort: Int): Pair<String, Int>? {
            val t = text.trim()
            if (t.isEmpty() || t.any { it.isWhitespace() || it.isISOControl() }) return null
            // Brackets only go round a whole IPv6 host, so hostPort's text reads back the same.
            val brackets = if (t.startsWith("[")) 1 else 0
            if (t.count { it == '[' } != brackets || t.count { it == ']' } != brackets) return null
            if (t.startsWith("[")) {
                val close = t.indexOf(']')
                if (close < 2) return null
                val host = t.substring(1, close)
                val rest = t.substring(close + 1)
                if (rest.isEmpty()) return host to defaultPort
                if (!rest.startsWith(":")) return null
                return port(rest.substring(1))?.let { host to it }
            }
            return when (t.count { it == ':' }) {
                0 -> t to defaultPort
                1 -> {
                    val host = t.substringBefore(':')
                    if (host.isEmpty()) null else port(t.substringAfter(':'))?.let { host to it }
                }
                // A bare IPv6 address, without a port.
                else -> t to defaultPort
            }
        }

        fun hostPort(host: String, port: Int) = if (':' in host) "[$host]:$port" else "$host:$port"

        // The core's *-mode argument for a loopback port, or off.
        fun coreMode(port: Int?) = if (port == null) "off" else "tcp:$port"

        // For a listener whose accept() threw: false to try again after a moment, true when it won't work again.
        // A peer that gave up mid-handshake (ECONNABORTED), a signal or running short of descriptors or memory
        // passes; a closed or broken descriptor, or 50 failures in a row (about 10 s), doesn't.
        fun acceptFailed(e: IOException, failures: Int): Boolean {
            var cause: Throwable? = e
            while (cause != null && cause !is ErrnoException) cause = cause.cause
            val errno = if (cause is ErrnoException) cause.errno else null
            if (errno == OsConstants.EBADF || errno == OsConstants.EINVAL || errno == OsConstants.ENOTSOCK) return true
            val message = e.message ?: ""
            if (listOf("closed", "EBADF", "Bad file descriptor").any { message.contains(it, ignoreCase = true) }) return true
            if (failures >= 50) return true
            try { Thread.sleep(200) } catch (_: InterruptedException) { return true }
            return false
        }

        // TCP keepalive, so a peer that vanished without closing is noticed in about two minutes. The idle
        // and interval options are Linux's TCP_KEEPIDLE (4), TCP_KEEPINTVL (5) and TCP_KEEPCNT (6) in seconds
        // and counts, which OsConstants doesn't name.
        fun keepAlive(socket: Socket) {
            try { socket.keepAlive = true } catch (_: IOException) {}
            try {
                ParcelFileDescriptor.fromSocket(socket).use { pfd ->
                    Os.setsockoptInt(pfd.fileDescriptor, OsConstants.IPPROTO_TCP, 4, 60)
                    Os.setsockoptInt(pfd.fileDescriptor, OsConstants.IPPROTO_TCP, 5, 15)
                    Os.setsockoptInt(pfd.fileDescriptor, OsConstants.IPPROTO_TCP, 6, 4)
                }
            } catch (e: Exception) {
                Log.w(TAG, "keepalive times not set: $e")
            }
        }

        // This device's IPv4 addresses, for the other side to connect to. Walks the network interfaces, so never
        // on the main thread.
        fun addresses(context: Context): List<String> {
            val found = mutableListOf<String>()
            try {
                val connectivity = context.getSystemService(ConnectivityManager::class.java)
                connectivity?.activeNetwork?.let { connectivity.getLinkProperties(it) }?.linkAddresses?.forEach {
                    val a = it.address
                    if (a is Inet4Address && !a.isLoopbackAddress) found += a.hostAddress ?: return@forEach
                }
            } catch (e: RuntimeException) {
            }
            if (found.isEmpty()) {
                try {
                    NetworkInterface.getNetworkInterfaces()?.toList()?.filter { it.isUp && !it.isLoopback }?.forEach { i ->
                        i.inetAddresses.toList().filterIsInstance<Inet4Address>().forEach { found += it.hostAddress ?: "" }
                    }
                } catch (e: Exception) {
                }
            }
            return found.filter { it.isNotEmpty() }.distinct()
        }
    }
}

// USB HotSync on the TX, E2, Zire 31 and Zire 72. usb-state is "tcp 127.0.0.1:PORT waiting|connected PHASE" or "off[ reason]"; the
// core keeps the client through reset, Palm sleep and loads, which only replug the cable.
object UsbLink : NetRelay(5034, "usb-mode", "usb-state", "usb", "usb") {
    const val DEFAULT_PORT = 5034

    override fun coreLeftReason(state: String, port: Int): String? =
        tcpLeftReason(state, port, "The emulator's USB stopped.")
}

// Serial and infrared Wait for a peer (CoreLink with a listen choice), as the desktop's tcp:PORT: pilot-link,
// scripts or a terminal reach the port on this device. Listen only; the ports are the desktop's defaults.
// serial-state and irda-state name the core's 127.0.0.1:PORT while it's still there.
object SerialRelay : NetRelay(5023, "serial-mode", "serial-state", "serial-relay", "serial") {
    override fun coreLeftReason(state: String, port: Int): String? =
        if (tcpStillOn(state, port)) null else tcpLeftReason(state, port, "The emulator's serial port stopped.")
}

object IrRelay : NetRelay(5030, "irda-mode", "irda-state", "ir-relay", "ir") {
    override fun coreLeftReason(state: String, port: Int): String? =
        if (tcpStillOn(state, port)) null else tcpLeftReason(state, port, "The emulator's infrared stopped.")
}

// The core's state still names its loopback tcp endpoint on port: "tcp 127.0.0.1:PORT waiting", or
// "tcp:PORT 127.0.0.1:PORT connected" for ARM infrared.
internal fun tcpStillOn(state: String, port: Int): Boolean =
    !state.startsWith("off") && state.split(' ').any { it == "127.0.0.1:$port" }

// The core's gdb server (--gdb PORT, 127.0.0.1 only), turned on in Settings and opened at launch, so it has no mode
// or state command. The core waits for the first gdb before it runs the Palm, stops the Palm whenever gdb connects
// and closes its side when gdb detaches, which ends the peer here too. Only waits for gdb, never connects out.
object DebugLink : NetRelay(3333, "", "", "debugger", "debugger") {
    const val DEFAULT_PORT = 3333
    override val closedMessage = "gdb closed the connection."
    override val stoppedMessage = "Stopped waiting for gdb."
    override val coreClosedMessage = "gdb detached."
    override val coreCloseEndsPeer = true

    override fun coreLeftReason(state: String, port: Int): String? = null

    // Holds a free loopback port for --gdb, or null when there's none: a socket bound with SO_REUSEADDR that never
    // listens. The core's own SO_REUSEADDR bind and listen can share the port, while other binds and outgoing
    // connections can't take it before the core gets there. Close it once the core is gone.
    fun reservePort(): Socket? {
        val socket = Socket()
        return try {
            socket.reuseAddress = true
            socket.bind(InetSocketAddress(LOOPBACK, 0))
            socket
        } catch (e: IOException) {
            try { socket.close() } catch (_: IOException) {}
            null
        }
    }

    // Lets a core that's still waiting for its first gdb go on: connecting and closing at once is a gdb that
    // came and went. A core that's already running takes it the same way and carries on. False when nothing
    // answered on port. With the port held by reservePort() nothing but the core can be listening on it.
    fun release(port: Int): Boolean = try {
        Socket().use { it.connect(InetSocketAddress(LOOPBACK, port), 1_000) }
        true
    } catch (e: IOException) {
        false
    }
}

// For usb-state: null while still tcp on port, otherwise the core's reason or fallback.
fun tcpLeftReason(state: String, port: Int, fallback: String): String? {
    if (state.startsWith("tcp 127.0.0.1:$port ")) return null
    // "off REASON" after a failed switch; anything else (plain off, another port, a pty) has no reason to show.
    return if (state.startsWith("off ")) state.removePrefix("off ").trim().ifEmpty { fallback } else fallback
}

// A capped byte buffer for NetRelay's early peer bytes.
class HeldBytes(private val max: Int) {
    private var data = ByteArray(0)
    private var size = 0

    val length get() = size

    // Appends n bytes; false, appending nothing, when that would pass max.
    fun offer(bytes: ByteArray, n: Int): Boolean {
        if (size + n > max) return false
        if (size + n > data.size) data = data.copyOf(maxOf(size + n, minOf(max, data.size * 2 + 1024)))
        System.arraycopy(bytes, 0, data, size, n)
        size += n
        return true
    }

    fun clear() { size = 0 }

    // Everything held, emptying it.
    fun drain(): ByteArray = data.copyOf(size).also { size = 0 }
}
