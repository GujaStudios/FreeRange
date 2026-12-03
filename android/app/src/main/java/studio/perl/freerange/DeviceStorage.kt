package studio.perl.freerange

import android.content.Context
import android.net.Uri
import android.os.Build
import android.os.Environment
import android.os.storage.StorageManager
import android.annotation.TargetApi
import java.io.File
import java.nio.file.FileAlreadyExistsException
import java.nio.file.Files
import java.nio.file.LinkOption.NOFOLLOW_LINKS
import java.nio.file.NoSuchFileException
import java.nio.file.Path
import java.nio.file.StandardCopyOption.ATOMIC_MOVE
import java.nio.file.StandardCopyOption.REPLACE_EXISTING
import java.nio.file.StandardOpenOption.WRITE
import java.nio.file.attribute.BasicFileAttributes
import java.util.concurrent.ConcurrentHashMap

internal fun hasAllFilesAccess() = Build.VERSION.SDK_INT >= 30 && Environment.isExternalStorageManager()

@TargetApi(30)
internal fun storageVolumes(context: Context): List<Pair<File, String>> =
    context.getSystemService(StorageManager::class.java).storageVolumes.mapNotNull { volume ->
        val dir = volume.directory ?: return@mapNotNull null
        dir.canonicalFile to if (volume.isPrimary) "Internal storage" else volume.getDescription(context)
    }.distinctBy { it.first }

internal fun blockedAndroidFolder(relative: Path): Boolean =
    relative.nameCount >= 2 && relative.getName(0).toString().equals("Android", ignoreCase = true) &&
        relative.getName(1).toString().lowercase() in setOf("data", "obb")

internal class DeviceStorage(context: Context, selected: File) : SharedStorage {
    private val root = selected.toPath().toAbsolutePath().normalize()
    private val volume: Path
    private val hidden = ConcurrentHashMap.newKeySet<Path>()

    init {
        if (!hasAllFilesAccess() || Build.VERSION.SDK_INT < 30)
            throw Rejected("permission", "Enable All files access in Android settings.")
        volume = storageVolumes(context).map { it.first.toPath() }
            .filter { root.startsWith(it) }.maxByOrNull { it.nameCount }
            ?: throw Rejected("permission", "Choose a folder on a mounted storage volume.")
        if (!attributes(root).isDirectory)
            throw Rejected("type", "Choose a shared folder.")
    }

    private fun check(path: Path) {
        if (!hasAllFilesAccess()) throw Rejected("permission", "Enable All files access in Android settings.")
        if (!path.startsWith(root) || blockedAndroidFolder(volume.relativize(path)))
            throw Rejected("permission", "Android restricts access to this folder.")
        var current = volume
        for (part in volume.relativize(path)) {
            current = current.resolve(part)
            if (Files.isSymbolicLink(current))
                throw Rejected("path", "Symbolic links are outside the shared folder scope.")
        }
    }

    private fun attributes(path: Path): BasicFileAttributes {
        check(path)
        return try {
            Files.readAttributes(path, BasicFileAttributes::class.java, NOFOLLOW_LINKS)
        } catch (_: NoSuchFileException) {
            throw Rejected("missing", "Path not found: ${path.fileName}")
        }
    }

    private fun entry(path: Path): SharedStorage.Entry {
        val info = attributes(path)
        if (!info.isRegularFile && !info.isDirectory) throw Rejected("type", "Unsupported file type.")
        val name = if (path == volume && volume.toString().startsWith("/storage/emulated/"))
            "Internal storage" else path.fileName.toString()
        return SharedStorage.Entry(Uri.fromFile(path.toFile()), name, info.isDirectory,
            info.size(), info.lastModifiedTime().toMillis())
    }

    private fun resolve(path: String): Path = pathParts(path).fold(root) { parent, name -> parent.resolve(name) }

    private fun target(path: String): Path {
        val result = resolve(path)
        if (result == root) throw Rejected("path", "Choose a path inside the shared folder.")
        check(result)
        if (!attributes(result.parent).isDirectory)
            throw Rejected("type", "The parent path is not a folder.")
        if (result in hidden) throw Rejected("permission", "This file is in use.")
        return result
    }

    private fun local(entry: SharedStorage.Entry) = File(requireNotNull(entry.uri.path)).toPath()

    override fun stat(path: String): SharedStorage.Entry {
        val local = resolve(path)
        if (local in hidden) throw Rejected("missing", "Path not found.")
        return entry(local)
    }

    override fun children(entry: SharedStorage.Entry): List<SharedStorage.Entry> {
        val folder = local(entry)
        if (!attributes(folder).isDirectory) throw Rejected("type", "This path is not a folder.")
        return Files.newDirectoryStream(folder).use { stream ->
            buildList {
                for (file in stream) {
                    if (file in hidden || blockedAndroidFolder(volume.relativize(file)) || Files.isSymbolicLink(file))
                        continue
                    if (!Files.isDirectory(file, NOFOLLOW_LINKS) && !Files.isRegularFile(file, NOFOLLOW_LINKS)) continue
                    if (size == 20000) throw Rejected("limit", "This folder exceeds 20,000 entries.")
                    add(entry(file))
                }
            }
        }
    }

    override fun open(entry: SharedStorage.Entry) = Files.newInputStream(local(entry).also(::check), NOFOLLOW_LINKS)

    @Synchronized
    override fun mkdir(path: String) {
        val folder = target(path)
        try {
            Files.createDirectory(folder)
        } catch (_: FileAlreadyExistsException) {
            if (!Files.isDirectory(folder, NOFOLLOW_LINKS)) throw Rejected("type", "A file occupies $path.")
        }
    }

    private fun checkCollision(file: Path, replace: Boolean) {
        if (!Files.exists(file, NOFOLLOW_LINKS)) return
        if (!Files.isRegularFile(file, NOFOLLOW_LINKS)) throw Rejected("type", "This name is already in use.")
        if (!replace) throw Rejected("exists", "File already exists: ${file.fileName}")
    }

    @Synchronized
    override fun stage(path: String, replace: Boolean): SharedStorage.Upload {
        val file = target(path)
        checkCollision(file, replace)
        val staged = Files.createTempFile(file.parent, ".freerange-upload-", ".tmp")
        hidden.add(staged)
        return object : SharedStorage.Upload {
            override fun open() = Files.newOutputStream(staged.also(::check), WRITE, NOFOLLOW_LINKS)

            override fun publish(onWarning: (String) -> Unit) = synchronized(this@DeviceStorage) {
                val destination = target(path)
                check(staged)
                checkCollision(destination, replace)
                try {
                    if (replace) Files.move(staged, destination, ATOMIC_MOVE, REPLACE_EXISTING)
                    else Files.move(staged, destination)
                } catch (_: FileAlreadyExistsException) {
                    throw Rejected("exists", "File already exists: ${destination.fileName}")
                }
                Unit
            }

            override fun close() {
                try {
                    runCatching { check(staged); Files.deleteIfExists(staged) }
                } finally {
                    hidden.remove(staged)
                }
            }
        }
    }
}
