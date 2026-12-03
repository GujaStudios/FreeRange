package studio.perl.freerange

import android.Manifest
import android.app.Activity
import android.app.AlertDialog
import android.content.Intent
import android.content.pm.PackageManager
import android.graphics.Color
import android.graphics.Typeface
import android.net.Uri
import android.os.Build
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.provider.DocumentsContract
import android.provider.Settings
import android.text.InputType
import android.view.WindowInsets
import android.widget.Button
import android.widget.CheckBox
import android.widget.EditText
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.TextView
import java.io.File
import java.nio.file.Files

class MainActivity : Activity() {
    private val prefs by lazy { getSharedPreferences("sharing", MODE_PRIVATE) }
    private val handler = Handler(Looper.getMainLooper())
    private var folder: Uri? = null
    private lateinit var folderLabel: TextView
    private lateinit var status: TextView
    private lateinit var addresses: TextView
    private lateinit var log: TextView
    private lateinit var bind: EditText
    private lateinit var port: EditText
    private lateinit var keep: CheckBox
    private lateinit var discovery: CheckBox
    private lateinit var choose: Button
    private lateinit var browseStorage: Button
    private lateinit var start: Button
    private lateinit var stop: Button

    private fun dp(value: Int) = (value * resources.displayMetrics.density).toInt()
    private val ink = Color.parseColor("#E9F0F6")
    private val muted = Color.parseColor("#AAB9CA")
    private val accent = Color.parseColor("#80DFC9")

    private fun label(text: String, size: Float, color: Int = ink, bold: Boolean = false) =
        TextView(this).apply {
            this.text = text
            textSize = size
            setTextColor(color)
            setPadding(0, dp(4), 0, dp(4))
            if (bold) setTypeface(typeface, Typeface.BOLD)
        }

    private fun button(text: String, action: () -> Unit) =
        Button(this).apply { this.text = text; isAllCaps = false; setOnClickListener { action() } }

    private fun field(label: String, value: String, type: Int) = EditText(this).apply {
        hint = label
        contentDescription = label
        setText(value)
        inputType = type
        isSingleLine = true
    }

    private fun row(vararg buttons: Button) = LinearLayout(this).apply {
        orientation = LinearLayout.HORIZONTAL
        buttons.forEach { addView(it, LinearLayout.LayoutParams(0, -2, 1f)) }
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        folder = prefs.getString("folder", null)?.let(Uri::parse)
        val scroll = ScrollView(this)
        val content = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(dp(22), dp(20), dp(22), dp(24))
        }
        if (Build.VERSION.SDK_INT >= 30) {
            scroll.setOnApplyWindowInsetsListener { view, insets ->
                val bars = insets.getInsets(WindowInsets.Type.systemBars() or WindowInsets.Type.displayCutout())
                view.setPadding(bars.left, bars.top, bars.right, bars.bottom)
                insets
            }
        }
        content.addView(label("PERL STUDIO", 12f, accent, true))
        content.addView(label("FreeRange Explorer", 29f, ink, true))
        status = label("", 16f, accent, true).also(content::addView)
        content.addView(label("Shared folder", 18f, ink, true))
        content.addView(label("Choose a folder on this phone. While sharing is on, devices on this LAN can read and write inside it.", 14f, muted))
        folderLabel = label("", 14f).also(content::addView)
        choose = button("Choose folder", ::chooseFolder)
        browseStorage = button("Browse device storage", ::browseDeviceStorage)
        if (Build.VERSION.SDK_INT >= 30) content.addView(row(choose, browseStorage))
        else content.addView(choose)
        content.addView(label("Connection settings", 18f, ink, true))
        content.addView(label("Bind IPv4", 13f, muted))
        bind = field("Bind IPv4", prefs.getString("bind", "0.0.0.0")!!, InputType.TYPE_CLASS_PHONE).also(content::addView)
        content.addView(label("TCP port", 13f, muted))
        port = field("TCP port", prefs.getInt("port", DEFAULT_PORT).toString(), InputType.TYPE_CLASS_NUMBER).also(content::addView)
        discovery = CheckBox(this).apply { text = "Allow LAN discovery"; isChecked = prefs.getBoolean("discovery", true) }
        content.addView(discovery)
        keep = CheckBox(this).apply {
            text = "Keep sharing in the background"
            isChecked = prefs.getBoolean("keep", true)
        }
        content.addView(keep)
        start = button("Start sharing", ::startSharing)
        stop = button("Stop sharing") { stopService(Intent(this, ShareService::class.java)) }
        content.addView(row(start, stop))
        content.addView(label("Connect from your computer", 18f, ink, true))
        addresses = label("", 14f, muted).also(content::addView)
        content.addView(label("Activity log", 18f, ink, true))
        log = label("No activity yet", 13f, muted).apply { setTextIsSelectable(true) }.also(content::addView)
        scroll.addView(content)
        setContentView(scroll)
        render()
    }

    private fun chooseFolder() {
        val request = Intent(Intent.ACTION_OPEN_DOCUMENT_TREE)
            .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION or Intent.FLAG_GRANT_WRITE_URI_PERMISSION or
                Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION or Intent.FLAG_GRANT_PREFIX_URI_PERMISSION)
        startActivityForResult(request, 101)
    }

    @Deprecated("Activity result for the platform folder picker")
    override fun onActivityResult(request: Int, result: Int, data: Intent?) {
        super.onActivityResult(request, result, data)
        if (request == 103) {
            if (Build.VERSION.SDK_INT >= 30 && hasAllFilesAccess()) chooseVolume()
            render()
            return
        }
        if (request != 101 || result != RESULT_OK || data == null) return
        val uri = data.data ?: return
        if (uri.authority != "com.android.externalstorage.documents") {
            Sharing.log("Choose a folder under internal storage or an SD card in Android’s picker.")
            render()
            return
        }
        val flags = Intent.FLAG_GRANT_READ_URI_PERMISSION or Intent.FLAG_GRANT_WRITE_URI_PERMISSION
        try {
            if ((data.flags and flags) != flags) throw SecurityException("Read and write access are required.")
            contentResolver.takePersistableUriPermission(uri, flags)
            rememberFolder(uri)
        } catch (_: SecurityException) {
            Sharing.log("Android did not grant read and write access to that folder.")
        }
        render()
    }

    private fun rememberFolder(uri: Uri) {
        val flags = Intent.FLAG_GRANT_READ_URI_PERMISSION or Intent.FLAG_GRANT_WRITE_URI_PERMISSION
        folder?.takeIf { it != uri && it.scheme == "content" }?.let { previous ->
            runCatching { contentResolver.releasePersistableUriPermission(previous, flags) }
        }
        folder = uri
        prefs.edit().putString("folder", uri.toString()).apply()
        Sharing.log("Shared folder selected")
        render()
    }

    private fun browseDeviceStorage() {
        if (Build.VERSION.SDK_INT < 30) return
        if (hasAllFilesAccess()) {
            chooseVolume()
            return
        }
        AlertDialog.Builder(this)
            .setTitle("Allow all files access")
            .setMessage("Android’s standard picker blocks the storage root and Downloads. " +
                "Grant FreeRange Explorer all files access to choose those folders here. " +
                "Only the folder you select will be available to devices on the LAN while sharing is on.")
            .setNegativeButton("Cancel", null)
            .setPositiveButton("Open settings") { _, _ ->
                val request = Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION,
                    Uri.fromParts("package", packageName, null))
                try {
                    startActivityForResult(request, 103)
                } catch (_: android.content.ActivityNotFoundException) {
                    startActivityForResult(Intent(Settings.ACTION_MANAGE_ALL_FILES_ACCESS_PERMISSION), 103)
                }
            }.show()
    }

    @android.annotation.TargetApi(30)
    private fun chooseVolume() {
        val volumes = runCatching { storageVolumes(this) }.getOrDefault(emptyList())
        when (volumes.size) {
            0 -> folderError("Android reported no accessible storage volumes.")
            1 -> chooseDeviceFolder(volumes[0].first, volumes[0].second, volumes[0].first)
            else -> AlertDialog.Builder(this).setTitle("Choose storage")
                .setItems(volumes.map { it.second }.toTypedArray()) { _, index ->
                    val (root, name) = volumes[index]
                    chooseDeviceFolder(root, name, root)
                }.setNegativeButton("Cancel", null).show()
        }
    }

    private fun chooseDeviceFolder(root: File, volumeName: String, directory: File) {
        val relative = root.toPath().relativize(directory.toPath())
        val folders = runCatching {
            directory.listFiles { file ->
                file.isDirectory && !Files.isSymbolicLink(file.toPath()) &&
                    !blockedAndroidFolder(root.toPath().relativize(file.toPath()))
            }?.sortedBy { it.name.lowercase() }
        }.getOrNull() ?: return folderError("Android did not allow access to this folder.")
        val entries = folders.map { it.name }.toMutableList()
        if (directory != root) entries.add(0, "‹ Parent folder")
        val title = if (directory == root) volumeName else "$volumeName / $relative"
        val dialog = AlertDialog.Builder(this).setTitle(title)
            .setItems(entries.toTypedArray()) { _, index ->
                if (directory != root && index == 0) chooseDeviceFolder(root, volumeName, directory.parentFile!!)
                else chooseDeviceFolder(root, volumeName, folders[index - if (directory == root) 0 else 1])
            }
            .setNegativeButton("Cancel", null)
            .setPositiveButton("Use this folder") { _, _ ->
                if (hasAllFilesAccess()) rememberFolder(Uri.fromFile(directory))
                else folderError("Enable All files access in Android settings.")
            }
        if (entries.isEmpty()) dialog.setMessage("No subfolders here.")
        dialog.show()
    }

    private fun folderError(message: String) {
        AlertDialog.Builder(this).setMessage(message).setPositiveButton("OK", null).show()
    }

    private fun startSharing() {
        val selected = folder ?: return
        if (selected.scheme == "file" && !hasAllFilesAccess()) return
        val selectedPort = port.text.toString().trim().toIntOrNull()
        if (selectedPort == null || selectedPort !in 1024..65535) {
            port.error = "Enter a port from 1024 to 65535"
            return
        }
        val host = bind.text.toString().trim().ifEmpty { "0.0.0.0" }
        prefs.edit().putString("bind", host).putInt("port", selectedPort)
            .putBoolean("keep", keep.isChecked).putBoolean("discovery", discovery.isChecked).apply()
        startForegroundService(Intent(this, ShareService::class.java).putExtra("folder", selected.toString())
            .putExtra("bind", host).putExtra("port", selectedPort).putExtra("discovery", discovery.isChecked))
        if (keep.isChecked && Build.VERSION.SDK_INT >= 33 &&
            checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) != PackageManager.PERMISSION_GRANTED &&
            !prefs.getBoolean("asked_notifications", false)) {
            prefs.edit().putBoolean("asked_notifications", true).apply()
            requestPermissions(arrayOf(Manifest.permission.POST_NOTIFICATIONS), 102)
        }
    }

    private fun TextView.update(value: String) {
        if (text.toString() != value) text = value
    }

    private fun render() {
        val running = Sharing.server
        val busy = running != null || Sharing.status.startsWith("Starting")
        status.update(Sharing.status)
        val selected = folder
        val permissionNeeded = selected?.scheme == "file" && !hasAllFilesAccess()
        folderLabel.update(when {
            selected == null -> "No folder selected"
            permissionNeeded -> "All files access is off. Tap Browse device storage to grant it again."
            selected.scheme == "file" -> selected.path.orEmpty()
            else -> DocumentsContract.getTreeDocumentId(selected)
        })
        val found = localAddresses()
        val activeBind = prefs.getString("bind", "0.0.0.0")
        val shown = if (busy && activeBind != "0.0.0.0") found.filter { it == activeBind } else found
        addresses.update(if (shown.isEmpty()) "No local IPv4 address. Connect to Wi-Fi or Ethernet."
            else shown.joinToString("\n") { "$it:${prefs.getInt("port", DEFAULT_PORT)}" })
        val activity = Sharing.logText()
        if (activity.isNotBlank() && log.text.toString() != activity) log.text = activity
        choose.isEnabled = !busy
        browseStorage.isEnabled = !busy
        start.isEnabled = !busy && selected != null && !permissionNeeded
        stop.isEnabled = busy
        bind.isEnabled = !busy
        port.isEnabled = !busy
        keep.isEnabled = !busy
        discovery.isEnabled = !busy
    }

    private val refresh = object : Runnable {
        override fun run() { render(); handler.postDelayed(this, 900) }
    }

    override fun onStart() {
        super.onStart()
        handler.post(refresh)
    }

    override fun onStop() {
        handler.removeCallbacks(refresh)
        if (!keep.isChecked && !isChangingConfigurations) stopService(Intent(this, ShareService::class.java))
        super.onStop()
    }
}
