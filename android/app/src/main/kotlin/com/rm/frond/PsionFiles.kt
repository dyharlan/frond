package com.rm.frond

import android.net.Uri
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import java.io.File
import java.io.IOException
import java.io.InputStream

// Files… on a Psion: its C: drive over Frond's PLP link, through the core's psion-files, psion-get,
// psion-put, psion-mkdir, psion-delete and psion-rename commands, like the desktop's. Each command takes the
// dock port for its length. Files pass through private copies in the app cache, as the core only takes paths.
// One job at a time, off the main thread; the folder is read again after each one while the view is open.
// Back up and Restore copy C: to and from a host folder through psion-backup and psion-restore.
// Back up, Restore and copies run as link jobs, as psion-sync does: the busy dialog with Cancel, which sends
// cancel-files, and the core's own job limit instead of a fixed wait here.
class PsionFiles(
    private val host: ModelHost,
    private val link: ControlLink,
    private val jobs: Jobs? = null,
    private val closed: () -> Unit,
) : FilesModel {
    class Failed(message: String, val code: String = "failed") : Exception(message)

    // The running bar's busy dialog for a job the core can cancel (RunningModel.beginLinkJob). Main thread.
    interface Jobs {
        fun beginLinkJob(label: String, cancel: () -> Unit): Boolean
        fun relabelLinkJob(label: String)
        fun endLinkJob()
    }

    override val title get() = "C:"
    override val canWrite get() = true
    // Null while the file view is closed; jobs started from the Storage sheet run without it.
    override var path by mutableStateOf<String?>(null)
        private set
    override var entries by mutableStateOf(emptyList<FatImage.Entry>())
        private set
    override var free by mutableStateOf(0L)
        private set
    override var total by mutableStateOf(0L)
        private set
    override val changed get() = false
    override var busy by mutableStateOf<String?>(null)
        private set
    override val shortcuts get() = listOf("/Documents")
    override val leaveLabel get() = "Done"
    override val prompt = ClashPrompt()
    var alert by mutableStateOf<Pair<String, String>?>(null)
    var note by mutableStateOf<String?>(null)

    private val folder = File(host.cacheDir, "psion")

    // Set by Cancel; the job's remaining commands aren't sent.
    @Volatile private var stopped = false

    private fun run(command: String, argument: String): ControlLink.Reply {
        if (stopped && command != "psion-files") throw Failed("Cancelled.", "cancelled")
        val long = command in ControlLink.FILE_COMMANDS
        val reply = link.request(command, argument, timeoutSeconds = if (long) 3600 else 600, cancelRequested = { stopped })
        if (!reply.ok) throw Failed(reply.message, reply.code)
        return reply
    }

    private fun relabel(label: String) = host.runOnUiThread {
        busy = label
        jobs?.relabelLinkJob(label)
    }

    private fun two(a: String, b: String) = ControlLink.encode(a) + "\n" + ControlLink.encode(b)
    private fun join(name: String) = (path ?: "/").let { if (it == "/") "/$name" else "$it/$name" }

    fun refresh() = work("Reading", "Couldn't read the folder") { null }

    // Opens the file view at C:\.
    fun show() = open("/")

    // Runs task off the main thread, then lists the folder again while the view is open. task returns the note to show.
    // A cancellable one runs as a link job.
    private fun work(label: String, failTitle: String, cancellable: Boolean = false, task: () -> String?) {
        if (busy != null) return
        stopped = false
        val linkJob = cancellable && jobs != null
        if (linkJob && !jobs.beginLinkJob(label) { stopped = true; link.cancelFiles() }) return
        busy = label
        val at = path
        host.lifecycleScope.launch {
            var message: String? = null
            var listing: String? = null
            val error = withContext(Dispatchers.IO) {
                val failed = try {
                    message = task()
                    null
                } catch (e: Exception) {
                    if (stopped || (e as? Failed)?.code == "cancelled") {
                        message = "Cancelled"
                        null
                    } else failure(e)
                }
                if (at != null) listing = try { run("psion-files", at).message } catch (e: Exception) { null }
                failed
            }
            busy = null
            if (linkJob) jobs.endLinkJob()
            listing?.let { text ->
                val (shown, used, size) = parse(text)
                entries = shown
                total = size
                free = size - used
            }
            if (error != null) alert = failTitle to error else if (message != null) note = message
        }
    }

    override fun open(at: String) {
        if (busy != null) return
        path = at
        refresh()
    }

    override fun up() {
        val at = path ?: return
        if (at == "/") return leaveFiles()
        open(at.substringBeforeLast('/').ifEmpty { "/" })
    }

    override fun leaveFiles() = insertEdited()
    override fun insertEdited() {
        if (busy != null) return
        path = null
        closed()
    }

    private class Source(val name: String, val open: () -> InputStream?)

    override fun addFiles(uris: List<Uri>) = put(uris.map { uri ->
        Source(HostFiles.displayName(host.contentResolver, uri) ?: "File") { host.contentResolver.openInputStream(uri) }
    })

    // A folder adds the files in it, not its subfolders.
    override fun addFolder(tree: Uri) {
        val files = try {
            FolderCard.Document.root(host.contentResolver, tree).children().filter { !it.isDirectory }
        } catch (e: Exception) {
            alert = "Couldn't add the folder" to "Couldn't read the folder."
            return
        }
        put(files.map { f -> Source(f.name) { f.open() } })
    }

    private fun put(sources: List<Source>) {
        if (sources.isEmpty()) return
        work("Copying", "Couldn't copy to the Psion", cancellable = true) {
            val result = InstallBatch.run(sources, { it.name }, { n, all ->
                if (all > 1 && !stopped) relabel("Copying $n of $all")
            }) { s -> if (!stopped) through(s.open) { copy -> run("psion-put", two(copy.path, join(s.name))) } }
            if (stopped) return@work "Cancelled"
            result.summary()?.let { throw Failed(it) }
            if (sources.size == 1) "${sources.first().name} copied" else "${sources.size} copied"
        }
    }

    // Installs picked .sis files one after another, each in its own checkpoint, keeping each file's name
    // (the Psion's Add/remove lists it by that name).
    fun install(uris: List<Uri>) {
        if (uris.isEmpty()) return
        val sources = uris.map { uri ->
            Source(HostFiles.displayName(host.contentResolver, uri) ?: "install.sis") { host.contentResolver.openInputStream(uri) }
        }
        work("Installing", "Couldn't install") {
            var last = ""
            val result = InstallBatch.run(sources, { it.name }, { n, all ->
                if (all > 1) host.runOnUiThread { busy = "Installing $n of $all" }
            }) { s -> through(s.open, s.name) { copy -> last = run("install", copy.path).message } }
            result.summary()?.let { throw Failed(it) }
            if (sources.size == 1) last else "${sources.size} installed"
        }
    }

    // Backs C: up into a new folder made in tree, named folderName: backup.txt and the files under C/, as the
    // desktop's Back up makes them.
    fun backup(tree: Uri, folderName: String) {
        work("Backing up", "Couldn't back up", cancellable = true) {
            val staged = File(host.cacheDir, "psion-backup")
            staged.deleteRecursively()
            try {
                if (!staged.mkdirs()) throw Failed("Couldn't make a folder for the backup.")
                run("psion-backup", staged.absolutePath)
                val files = copyOut(staged, DocumentHost.root(host.contentResolver, tree).folder(folderName))
                "Backed up $files files to $folderName"
            } finally {
                staged.deleteRecursively()
            }
        }
    }

    // Puts a backup folder (the one with backup.txt in it) back on C:.
    fun restore(tree: Uri) {
        work("Restoring", "Couldn't restore", cancellable = true) {
            val staged = File(host.cacheDir, "psion-restore")
            staged.deleteRecursively()
            try {
                val root = FolderCard.Document.root(host.contentResolver, tree)
                if (root.children().none { !it.isDirectory && it.name == BACKUP_LIST }) throw Failed(NOT_A_BACKUP)
                if (!staged.mkdirs()) throw Failed("Couldn't make a folder for the backup.")
                copyIn(root, staged)
                run("psion-restore", staged.absolutePath).message.ifEmpty { "Restored" }
            } finally {
                staged.deleteRecursively()
            }
        }
    }

    override fun makeFolder(name: String) =
        work("Making the folder", "Couldn't make the folder") { run("psion-mkdir", join(name)); null }

    override fun renameEntry(entry: FatImage.Entry, newName: String) =
        work("Renaming", "Couldn't rename") { run("psion-rename", two(join(entry.name), newName)); null }

    override fun paste(sources: List<String>, move: Boolean) = Unit

    // Files, and folders once they're empty.
    override fun deleteEntries(entries: List<FatImage.Entry>) {
        if (entries.isEmpty()) return
        work("Deleting", "Couldn't delete") {
            val failed = entries.mapNotNull { e ->
                try { run("psion-delete", join(e.name)); null } catch (x: Exception) { "${e.name}: ${failure(x)}" }
            }
            if (failed.isNotEmpty()) throw Failed(failed.joinToString("\n"))
            if (entries.size == 1) "${entries.first().name} deleted" else "${entries.size} deleted"
        }
    }

    override fun exportFile(entry: FatImage.Entry, to: Uri) {
        if (entry.directory) return
        work("Copying", "Couldn't export the file", cancellable = true) {
            fetch(entry.name) { copy ->
                val out = host.contentResolver.openOutputStream(to, "wt") ?: throw IOException("Couldn't write there.")
                out.use { o -> copy.inputStream().use { it.copyTo(o, 1 shl 16) } }
            }
            "${entry.name} exported"
        }
    }

    // Files only; folders are left out.
    override fun exportEntries(entries: List<FatImage.Entry>, tree: Uri) {
        val files = entries.filter { !it.directory }
        if (files.isEmpty()) return
        work("Copying", "Couldn't copy to the folder", cancellable = true) {
            val target = DocumentHost.root(host.contentResolver, tree)
            for (e in files) if (!stopped) fetch(e.name) { copy -> target.file(e.name).use { o -> copy.inputStream().use { it.copyTo(o, 1 shl 16) } } }
            if (stopped) return@work "Cancelled"
            if (files.size == 1) "1 file copied" else "${files.size} files copied"
        }
    }

    // The picked file as a private copy for the core, named name, deleted after.
    private fun through(open: () -> InputStream?, name: String = "put", use: (File) -> Unit) {
        folder.mkdirs()
        val copy = File(folder, name.map { if (it < ' ' || it in "\\/:*?\"<>|") '_' else it }.joinToString("").ifEmpty { "file" })
        try {
            val input = open() ?: throw Failed("Couldn't read that file.")
            input.use { i -> copy.outputStream().use { i.copyTo(it, 1 shl 16) } }
            use(copy)
        } finally {
            copy.delete()
        }
    }

    // The Psion's file name in the current folder as a private copy, deleted after use.
    private fun fetch(name: String, use: (File) -> Unit) {
        folder.mkdirs()
        val copy = File(folder, "get")
        try {
            run("psion-get", two(copy.path, join(name)))
            use(copy)
        } finally {
            copy.delete()
        }
    }

    companion object {
        const val BACKUP_LIST = "backup.txt"
        const val NOT_A_BACKUP = "That folder isn't a Frond Psion backup. Choose the folder with backup.txt in it."

        // A host file or folder name from the backup: no path parts.
        internal fun safeName(name: String) = name.isNotEmpty() && name != "." && name != ".." && name.none { it == '/' || it == '\u0000' }

        // Copies a folder's files and subfolders into to. Returns the number of files.
        internal fun copyOut(from: File, to: CardFiles.HostFolder): Int {
            var files = 0
            // backup.txt goes last, so a backup that fails partway has none and Restore refuses it.
            for (f in from.listFiles().orEmpty().sortedWith(compareBy({ it.name == BACKUP_LIST }, { it.name }))) {
                if (f.isDirectory) files += copyOut(f, to.folder(f.name))
                else {
                    to.file(f.name).use { o -> f.inputStream().use { it.copyTo(o, 1 shl 16) } }
                    files++
                }
            }
            return files
        }

        // Copies a picked folder's files and subfolders into to, refusing names that would leave it.
        internal fun copyIn(from: FolderCard.Node, to: File) {
            for (n in from.children()) {
                if (!safeName(n.name)) throw Failed("The backup has a file named \"${n.name}\" that can't be copied.")
                val target = File(to, n.name)
                if (n.isDirectory) {
                    if (!target.mkdir() && !target.isDirectory) throw Failed("Couldn't copy the backup.")
                    copyIn(n, target)
                } else n.open().use { i -> target.outputStream().use { i.copyTo(it, 1 shl 16) } }
            }
        }

        private fun failure(e: Exception) = when (e) {
            is Failed -> e.message ?: "Couldn't read or write the file."
            is IOException -> e.message ?: "Couldn't read or write the file."
            else -> "Couldn't read or write the file."
        }

        // psion-files' text: "space\tused\ttotal" then a line per entry, d or f, its size and its name in hex.
        fun parse(text: String): Triple<List<FatImage.Entry>, Long, Long> {
            val lines = text.lines().filter { it.isNotEmpty() }
            val space = lines.firstOrNull()?.split('\t')
            val used = space?.getOrNull(1)?.toLongOrNull() ?: 0L
            val total = space?.getOrNull(2)?.toLongOrNull() ?: 0L
            val entries = lines.drop(1).mapNotNull { line ->
                val f = line.split('\t')
                if (f.size != 3) return@mapNotNull null
                val name = ControlLink.decode(f[2])
                FatImage.Entry(name, name, f[0] == "d", f[1].toLongOrNull() ?: 0L, 0)
            }
            return Triple(entries, used, total)
        }
    }
}
