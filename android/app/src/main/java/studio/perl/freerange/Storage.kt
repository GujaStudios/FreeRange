package studio.perl.freerange

import android.content.ContentResolver
import android.net.Uri
import android.provider.DocumentsContract as Saf
import android.provider.DocumentsContract.Document as Doc
import java.io.IOException
import java.util.UUID

internal class Rejected(val code: String, message: String) : IOException(message)

internal class Storage(private val resolver: ContentResolver, private val tree: Uri) : SharedStorage {
    private val hidden = java.util.concurrent.ConcurrentHashMap.newKeySet<Uri>()
    private val root = Saf.buildDocumentUriUsingTree(tree, Saf.getTreeDocumentId(tree))
    private val columns = arrayOf(Doc.COLUMN_DOCUMENT_ID, Doc.COLUMN_DISPLAY_NAME, Doc.COLUMN_MIME_TYPE,
        Doc.COLUMN_SIZE, Doc.COLUMN_LAST_MODIFIED)

    private fun query(uri: Uri): List<SharedStorage.Entry> {
        val cursor = resolver.query(uri, columns, null, null, null)
            ?: throw Rejected("storage", "Android could not open the selected folder.")
        return cursor.use {
            buildList {
                while (it.moveToNext()) {
                    if (size == 20000) throw Rejected("limit", "This folder exceeds 20,000 entries.")
                    add(SharedStorage.Entry(Saf.buildDocumentUriUsingTree(tree, it.getString(0)),
                        it.getString(1), it.getString(2) == Doc.MIME_TYPE_DIR, if (it.isNull(3)) -1 else it.getLong(3),
                        if (it.isNull(4)) 0 else it.getLong(4)))
                }
            }
        }
    }

    override fun children(entry: SharedStorage.Entry): List<SharedStorage.Entry> {
        if (!entry.directory) throw Rejected("type", "This path is not a folder.")
        return query(Saf.buildChildDocumentsUriUsingTree(tree, Saf.getDocumentId(entry.uri))).filter { it.uri !in hidden }
    }

    private fun find(parent: SharedStorage.Entry, name: String): SharedStorage.Entry? {
        val matches = children(parent).filter { it.name == name }
        if (matches.size > 1) throw Rejected("name", "Android returned duplicate names for this path.")
        return matches.singleOrNull()
    }

    private fun resolve(parts: List<String>): SharedStorage.Entry {
        var entry = query(root).singleOrNull() ?: throw Rejected("storage", "Select the shared folder again.")
        for (name in parts) entry = find(entry, name) ?: throw Rejected("missing", "Path not found: $name")
        return entry
    }

    override fun stat(path: String): SharedStorage.Entry = resolve(pathParts(path))

    private fun location(path: String): Pair<SharedStorage.Entry, String> {
        val names = pathParts(path)
        if (names.isEmpty()) throw Rejected("path", "Choose a path inside the shared folder.")
        val parent = resolve(names.dropLast(1))
        return parent to names.last()
    }

    @Synchronized
    override fun mkdir(path: String) {
        val (parent, name) = location(path)
        val existing = find(parent, name)
        if (existing != null) {
            if (!existing.directory) throw Rejected("type", "A file occupies $path.")
            return
        }
        val created = Saf.createDocument(resolver, parent.uri, Doc.MIME_TYPE_DIR, name)
            ?: throw Rejected("permission", "Could not create $path.")
        if (query(created).singleOrNull()?.name != name) {
            Saf.deleteDocument(resolver, created)
            throw Rejected("name", "Android changed the requested folder name: $name")
        }
    }

    private fun replaceable(parent: SharedStorage.Entry, name: String, replace: Boolean): SharedStorage.Entry? {
        val previous = find(parent, name) ?: return null
        if (previous.directory) throw Rejected("type", "A folder occupies $name.")
        if (!replace) throw Rejected("exists", "File already exists: $name")
        return previous
    }

    override fun open(entry: SharedStorage.Entry) = resolver.openInputStream(entry.uri)
        ?: throw Rejected("permission", "Could not read ${entry.name}.")

    @Synchronized
    override fun stage(path: String, replace: Boolean): Upload {
        val (parent, name) = location(path)
        replaceable(parent, name, replace)
        val id = UUID.randomUUID().toString()
        val uri = Saf.createDocument(resolver, parent.uri, "application/octet-stream", ".freerange-upload-$id")
            ?: throw Rejected("permission", "Could not stage $name in the shared folder.")
        hidden.add(uri)
        return Upload(path, replace, id, uri)
    }

    inner class Upload(
        private val path: String,
        private val replace: Boolean,
        private val id: String,
        private var staged: Uri
    ) : SharedStorage.Upload {
        private var committed = false
        private val initial = staged

        override fun open() = resolver.openOutputStream(staged, "w")
            ?: throw Rejected("permission", "Could not write $path.")

        override fun publish(onWarning: (String) -> Unit) = synchronized(this@Storage) {
            val (parent, name) = location(path)
            val previous = replaceable(parent, name, replace)
            var backup: Uri? = null
            try {
                if (previous != null) {
                    backup = Saf.renameDocument(resolver, previous.uri, ".freerange-backup-$id")
                        ?: throw Rejected("permission", "Could not replace $name.")
                    hidden.add(backup)
                }
                staged = Saf.renameDocument(resolver, staged, name)
                    ?: throw Rejected("permission", "Could not publish $name.")
                if (query(staged).singleOrNull()?.name != name)
                    throw Rejected("name", "Android changed the requested file name: $name")
                committed = true
            } finally {
                backup?.let {
                    if (!committed) {
                        runCatching { Saf.deleteDocument(resolver, staged) }
                        val restored = runCatching { Saf.renameDocument(resolver, it, name) }.getOrNull()
                        if (restored == null) onWarning("Previous copy retained as .freerange-backup-$id")
                    } else if (!runCatching { Saf.deleteDocument(resolver, it) }.getOrDefault(false)) {
                        onWarning("Previous copy retained as .freerange-backup-$id")
                    }
                    hidden.remove(it)
                }
            }
        }

        override fun close() {
            if (!committed) runCatching { Saf.deleteDocument(resolver, staged) }
            hidden.remove(initial)
        }
    }
}
