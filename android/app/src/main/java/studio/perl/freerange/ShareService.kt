package studio.perl.freerange

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.app.Service
import android.content.Intent
import android.net.Uri
import android.os.IBinder
import java.io.File
import java.net.Inet4Address
import java.net.InetAddress
import java.net.NetworkInterface
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale
import java.util.concurrent.Executors

internal object Sharing {
    @Volatile var server: LanServer? = null
    @Volatile var status = "Sharing is off"
    private val messages = ArrayDeque<String>()

    @Synchronized
    fun log(message: String) {
        val time = SimpleDateFormat("HH:mm:ss", Locale.ROOT).format(Date())
        if (messages.size >= 120) messages.removeFirst()
        messages.addLast("$time  $message")
    }

    @Synchronized
    fun logText() = messages.joinToString("\n")
}

internal fun localAddresses(): List<String> = runCatching {
    NetworkInterface.getNetworkInterfaces().toList()
        .filter { it.isUp && !it.isLoopback }
        .flatMap { it.inetAddresses.toList() }
        .filterIsInstance<Inet4Address>()
        .mapNotNull { it.hostAddress }.distinct().sorted()
}.getOrDefault(emptyList())

class ShareService : Service() {
    private val worker = Executors.newSingleThreadExecutor()
    private val lock = Any()
    private var stopped = false
    private var starting = false
    private var current: LanServer? = null

    override fun onBind(intent: Intent?): IBinder? = null

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        if (intent?.action == "stop") {
            stopSelf()
            return START_NOT_STICKY
        }
        if (starting) return START_NOT_STICKY
        starting = true
        notification()
        Sharing.status = "Starting LAN sharing…"
        worker.execute {
            try {
                val folder = intent?.getStringExtra("folder") ?: error("Choose a shared folder.")
                val host = intent.getStringExtra("bind") ?: "0.0.0.0"
                val port = intent.getIntExtra("port", DEFAULT_PORT)
                if (host != "0.0.0.0" && host !in localAddresses())
                    error("Bind IPv4 must be an address currently shown on the phone.")
                val selected = Uri.parse(folder)
                val storage = if (selected.scheme == "file")
                    DeviceStorage(this, File(requireNotNull(selected.path))) else Storage(contentResolver, selected)
                val root = storage.stat("/")
                val identity = Identity()
                synchronized(lock) {
                    if (stopped) return@execute
                    val server = LanServer(storage, identity, InetAddress.getByName(host), port,
                        intent.getBooleanExtra("discovery", true), Sharing::log)
                    current = server
                    Sharing.status = "Sharing ${root.name} on TCP $port"
                    Sharing.server = server
                    Sharing.log("Listening on $host:$port")
                }
            } catch (error: Exception) {
                synchronized(lock) {
                    if (!stopped) {
                        Sharing.status = "Start failed · ${error.message ?: "Android could not open the server."}"
                        Sharing.log(Sharing.status)
                        stopSelf(startId)
                    }
                }
            }
        }
        return START_NOT_STICKY
    }

    private fun notification() {
        val manager = getSystemService(NotificationManager::class.java)
        manager.createNotificationChannel(NotificationChannel("share", "LAN file sharing", NotificationManager.IMPORTANCE_LOW))
        val options = PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT
        val open = PendingIntent.getActivity(this, 0, Intent(this, MainActivity::class.java), options)
        val stop = PendingIntent.getService(this, 1, Intent(this, ShareService::class.java).setAction("stop"), options)
        startForeground(1, Notification.Builder(this, "share")
            .setContentTitle("FreeRange Explorer")
            .setContentText("Your selected folder is available to devices on this LAN")
            .setContentIntent(open).setSmallIcon(android.R.drawable.stat_sys_upload)
            .setOngoing(true).addAction(Notification.Action.Builder(null, "Stop sharing", stop).build())
            .build())
    }

    override fun onDestroy() {
        synchronized(lock) {
            stopped = true
            current?.close()
            if (current != null) {
                Sharing.server = null
                Sharing.status = "Sharing is off"
                Sharing.log("Sharing stopped")
            } else if (Sharing.status.startsWith("Starting")) {
                Sharing.status = "Sharing is off"
            }
        }
        worker.shutdownNow()
        super.onDestroy()
    }
}
