package studio.perl.freerange

import org.json.JSONArray
import org.json.JSONObject
import java.io.BufferedInputStream
import java.io.BufferedOutputStream
import java.io.DataInputStream
import java.io.DataOutputStream
import java.io.EOFException
import java.io.IOException
import java.net.DatagramPacket
import java.net.DatagramSocket
import java.net.InetAddress
import java.net.InetSocketAddress
import java.net.SocketException
import java.nio.charset.StandardCharsets
import java.security.SecureRandom
import java.util.concurrent.ConcurrentHashMap
import java.util.concurrent.RejectedExecutionException
import java.util.concurrent.SynchronousQueue
import java.util.concurrent.ThreadPoolExecutor
import java.util.concurrent.TimeUnit
import javax.net.ssl.SSLServerSocket
import javax.net.ssl.SSLSocket

internal const val DEFAULT_PORT = 45842
private const val CHUNK = 128 * 1024

internal class LanServer(
    private val storage: SharedStorage,
    identity: Identity,
    bind: InetAddress,
    port: Int,
    discoverable: Boolean,
    private val log: (String) -> Unit
) : AutoCloseable {
    private val active = ConcurrentHashMap.newKeySet<SSLSocket>()
    private val workers = ThreadPoolExecutor(0, 8, 20, TimeUnit.SECONDS, SynchronousQueue())
    private val token = ByteArray(32).also(SecureRandom()::nextBytes).joinToString("") { "%02x".format(it) }
    @Volatile private var closed = false
    @Volatile private var udp: DatagramSocket? = null
    private val listener = (identity.tls.serverSocketFactory.createServerSocket() as SSLServerSocket).apply {
        try {
            enabledProtocols = supportedProtocols.filter { it == "TLSv1.2" || it == "TLSv1.3" }.toTypedArray()
            bind(InetSocketAddress(bind, port))
        } catch (error: Exception) {
            close()
            throw error
        }
    }

    init {
        Thread({ accept() }, "FreeRange TCP").start()
        if (discoverable) Thread({ discover(bind, port) }, "FreeRange UDP").start()
    }

    private fun verify(value: String) {
        if (closed || value != token) throw Rejected("auth", "Reconnect to Android.")
    }

    private fun accept() {
        while (!closed) {
            try {
                val client = listener.accept() as SSLSocket
                active.add(client)
                try {
                    if (closed) client.close() else workers.execute {
                        try { client.use(::serve) } finally { active.remove(client) }
                    }
                } catch (_: RejectedExecutionException) {
                    client.close()
                    active.remove(client)
                }
            } catch (error: IOException) {
                if (!closed) log("TCP listener: ${error.message}")
                return
            }
        }
    }

    private fun discover(bind: InetAddress, port: Int) {
        try {
            DatagramSocket(45843).use { socket ->
                udp = socket
                if (closed) return
                val reply = JSONObject().put("service", "FreeRange/1").put("port", port)
                    .apply { if (!bind.isAnyLocalAddress) put("host", bind.hostAddress) }
                    .toString().toByteArray()
                val data = ByteArray(64)
                while (!closed) {
                    val packet = DatagramPacket(data, data.size)
                    socket.receive(packet)
                    if (String(data, 0, packet.length, StandardCharsets.UTF_8) == "FREERANGE_DISCOVER_V1")
                        socket.send(DatagramPacket(reply, reply.size, packet.address, packet.port))
                }
            }
        } catch (error: IOException) {
            if (!closed) log("Discovery unavailable. Connect manually. ${error.message}")
        }
    }

    private fun serve(socket: SSLSocket) {
        socket.soTimeout = 20_000
        val address = socket.inetAddress.hostAddress ?: "LAN device"
        var handshakeComplete = false
        var operation = ""
        var path = ""
        try {
            socket.startHandshake()
            handshakeComplete = true
            val input = DataInputStream(BufferedInputStream(socket.inputStream))
            val output = DataOutputStream(BufferedOutputStream(socket.outputStream))
            var streaming = false
            try {
                val length = input.readInt()
                if (length !in 1..65536) throw Rejected("protocol", "Invalid control frame.")
                val command = JSONObject(String(ByteArray(length).also(input::readFully), StandardCharsets.UTF_8))
                operation = command.getString("op")
                if (operation == "connect") {
                    if (closed) throw Rejected("auth", "Start sharing on Android.")
                    log("Connected from $address")
                    output.frame(ok().put("token", token))
                    return
                }
                verify(command.optString("token"))
                path = command.getString("path")
                when (operation) {
                    "list" -> {
                        val folder = storage.stat(path)
                        val entries = storage.children(folder).map { it.json() }
                        output.frame(ok().put("root", folder.name).put("items", JSONArray(entries)))
                    }
                    "stat" -> output.frame(ok().put("item", storage.stat(path).json()))
                    "mkdir" -> {
                        storage.mkdir(path)
                        output.frame(ok())
                    }
                    "download" -> {
                        val entry = storage.stat(path)
                        if (entry.directory) throw Rejected("type", "Choose a file to download.")
                        storage.open(entry).use { file ->
                            output.frame(ok().put("size", entry.size.toString()))
                            streaming = true
                            log("Downloading $path to $address")
                            val data = ByteArray(CHUNK)
                            while (true) {
                                val requested = input.readInt()
                                if (requested !in 0..CHUNK) throw Rejected("protocol", "Invalid chunk request.")
                                val count = if (requested == 0) 0 else file.read(data, 0, requested)
                                output.writeInt(count)
                                if (count > 0) output.write(data, 0, count)
                                output.flush()
                                if (count == -1) break
                            }
                            streaming = false
                            output.frame(ok())
                        }
                    }
                    "upload" -> {
                        val lengthExpected = command.optString("size").toLongOrNull()?.takeIf { it >= 0 }
                            ?: throw Rejected("protocol", "Upload requires a valid file size.")
                        val replace = command.optBoolean("replace")
                        storage.stage(path, replace).use { staged ->
                            var received = 0L
                            staged.open().use { file ->
                                output.frame(ok())
                                streaming = true
                                log("Uploading $path from $address")
                                val data = ByteArray(CHUNK)
                                while (true) {
                                    val count = input.readInt()
                                    if (count == -1) break
                                    if (count !in 0..CHUNK || count > lengthExpected - received)
                                        throw Rejected("protocol", "Invalid upload chunk or size.")
                                    input.readFully(data, 0, count)
                                    if (count > 0) file.write(data, 0, count)
                                    received += count
                                    output.writeInt(count)
                                    output.flush()
                                }
                                streaming = false
                                if (received != lengthExpected) throw Rejected("size", "Upload ended early.")
                            }
                            staged.publish(log)
                            output.frame(ok())
                        }
                    }
                    else -> throw Rejected("protocol", "Unknown operation.")
                }
                if (operation == "download" || operation == "upload") log("Completed $operation $path")
            } catch (error: EOFException) {
                if (operation == "download" || operation == "upload") log("Interrupted $operation $path")
            } catch (error: SocketException) {
                if (operation == "download" || operation == "upload") log("Interrupted $operation $path")
            } catch (error: Exception) {
                val response = when (error) {
                    is Rejected -> error
                    is SecurityException -> Rejected("permission", "Android denied access. Select the folder again.")
                    is IOException -> Rejected("storage", error.message ?: "Android I/O error.")
                    else -> Rejected("protocol", "Android could not process the request.")
                }
                if (response.code != "auth" && operation.isNotEmpty())
                    log("$operation $path · ${response.message}")
                if (streaming) output.writeInt(-2)
                output.frame(JSONObject().put("ok", false).put("code", response.code).put("message", response.message))
            }
        } catch (error: IOException) {
            if (!closed && !handshakeComplete) android.util.Log.d("FreeRangeTLS", "Handshake failed from $address", error)
            if (!closed && (operation == "download" || operation == "upload")) log("Connection lost during $operation $path")
        }
    }

    private fun DataOutputStream.frame(value: JSONObject) {
        val data = value.toString().toByteArray(StandardCharsets.UTF_8)
        if (data.size > 8 * 1024 * 1024) throw Rejected("limit", "Folder listing is too large.")
        writeInt(data.size)
        write(data)
        flush()
    }

    private fun ok() = JSONObject().put("ok", true)

    override fun close() {
        closed = true
        runCatching { listener.close() }
        udp?.close()
        for (client in active) runCatching { client.close() }
        workers.shutdownNow()
    }
}
