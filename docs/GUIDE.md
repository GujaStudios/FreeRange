# FreeRange Explorer user guide

## Connect and transfer

1. Connect the phone via Wi-Fi and the PC via Wi-Fi or Ethernet to the same trusted router.
2. On Android, use **Choose folder** for folders allowed by the system picker. For **Downloads** or a storage root on Android 11 or newer, tap **Browse device storage**, grant **All files access** in Android settings, and select **Use this folder**. Android still restricts app-private directories such as other apps' `Android/data` and `Android/obb`. [Android storage access guide](https://developer.android.com/training/data-storage/manage-all-files)
3. Tap **Start sharing** on Android, then open **Connect…** on desktop and double-click your phone. You can also enter the phone's IPv4 address and TCP port. While sharing is active, devices that can reach the phone on the network can read and write the selected folder. Use **Stop sharing** in the app or its foreground notification to close access.
4. Double-click a folder in the Android grid to open it. Supported photos get thumbnails as you scroll. Use **Details** to see file sizes and modification dates, or **Grid** to switch back.
5. On Windows, drag Android files or folders directly to the desktop or into File Explorer. Windows handles the copy and any name conflicts. You can also drop files or folders from your computer onto the Android grid. Dropping onto a folder targets that folder.
6. Use **Download to…** to pick a destination, or toggle **Local computer** to browse both locations and transfer between them. On macOS and Linux, use **Prepare desktop drag…** before dragging the selection to the system file manager. The activity log shows where those staged copies are stored.

The queue runs transfers in the background and shows bytes, speed and ETA. **Pause** holds the active transfer at a chunk boundary. **Cancel** abandons the current uncommitted file or removes a selected waiting job. Completed files and folders stay in place. Requeue with **Skip existing** to copy the remainder. Timestamps are shown while browsing and copies receive the destination's normal timestamps.

## Network and storage troubleshooting

- Connect to the phone's actual IPv4 address, such as `192.168.1.20`. The `0.0.0.0` bind setting listens on the phone's local interfaces. A specific bind IP must be active on the phone. The default TCP port is `45842` and can be changed before starting.
- Discovery uses UDP `45843` and is optional. Manual TCP connection works wherever the two IPv4 devices can reach one another.
- Allow Windows or other desktop outbound TCP to the phone on its configured port. If discovery is blocked, allow app UDP traffic and replies on the private network or enter the address manually. The desktop has no inbound TCP listener. Check any phone or router firewall for the companion TCP port and optional discovery UDP port.
- Guest Wi-Fi, client isolation, VLANs or VPNs can block peer connections. Use a network that permits traffic between the PC and phone. No router port forwarding is needed.
- Only the chosen device-storage tree is shared. Choose the folder again if Android revokes access. Uploads skip local symbolic links and junctions. Downloads reject symbolic links and junctions along the destination path. A name incompatible with the destination filesystem produces a transfer error.
