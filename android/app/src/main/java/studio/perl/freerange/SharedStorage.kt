package studio.perl.freerange

import android.net.Uri
import org.json.JSONObject
import java.io.InputStream
import java.io.OutputStream

internal interface SharedStorage {
    data class Entry(val uri: Uri, val name: String, val directory: Boolean, val size: Long, val modified: Long) {
        fun json() = JSONObject().put("name", name).put("type", if (directory) "directory" else "file")
            .put("size", if (directory) "-1" else size.toString()).put("modified", modified.toString())
    }

    interface Upload : AutoCloseable {
        fun open(): OutputStream
        fun publish(onWarning: (String) -> Unit)
    }

    fun stat(path: String): Entry
    fun children(entry: Entry): List<Entry>
    fun mkdir(path: String)
    fun open(entry: Entry): InputStream
    fun stage(path: String, replace: Boolean): Upload
}

internal fun pathParts(path: String): List<String> {
    if (path == "/") return emptyList()
    if (!path.startsWith('/') || path.length > 16384) throw Rejected("path", "Invalid shared path.")
    val elements = path.drop(1).split('/')
    if (elements.size > 256 || elements.any { it.isEmpty() || it == "." || it == ".." || '\u0000' in it }) {
        throw Rejected("path", "Invalid shared path.")
    }
    return elements
}
