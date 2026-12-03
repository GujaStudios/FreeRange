# Release FreeRange Explorer

## GitHub source

Choose the project license before making the repository public. Create an empty GitHub repository, then commit and push the staged source from the project root.

    git commit -m "Import FreeRange Explorer"
    git remote add origin https://github.com/OWNER/REPO.git
    git push -u origin main

Set the release version in [version.txt](../version.txt). Desktop and Android read this file, and Android derives its version code from it. Increase the version for updates.

## Desktop and Android downloads

1. Build the Windows installer using the instructions in the [README](../README.md#windows-build). The installer is written to dist/FreeRangeExplorer-&lt;version&gt;-win-x64-setup.exe.
2. Open android/ in Android Studio and choose **Build → Generate Signed App Bundle / APK → APK**. Choose the release variant and the production app signing key. Save the signed file as **FreeRangeExplorer-Android.apk** and check it with apksigner verify --verbose --print-certs.
3. Test the installer and APK together on a trusted LAN. Select a disposable folder, connect, transfer a file in each direction, and stop sharing. Verify that an update installs over the previous public APK when applicable.
4. Create a GitHub Release tagged with the version, such as v0.1.1. Attach the installer and signed APK and list their SHA-256 digests in the release notes. In PowerShell, Get-FileHash -Algorithm SHA256 &lt;file&gt; prints the digest. [GitHub Releases](https://docs.github.com/en/repositories/releasing-projects-on-github/about-releases)

## Website download

Use **Download APK for Android** and link to the published release asset.

    https://github.com/OWNER/REPO/releases/download/v0.1.1/FreeRangeExplorer-Android.apk

Update the tag with each Android release. Link to the release notes for the checksum. Android may ask for permission to install from the browser or file manager used to open the APK. [GitHub release links](https://docs.github.com/en/repositories/releasing-projects-on-github/linking-to-releases)

## Google Play

To support in-place updates from the GitHub APK to Google Play, sign the first APK with a production app signing key you can provide to Play App Signing. Keep it and its backup outside the repository. Keep the application ID **studio.perl.freerange**, increase the version code, and use a separate upload key for the Play AAB. Build the signed app bundle from Android Studio and verify the upgrade in Play internal testing. [Android app signing](https://developer.android.com/studio/publish/app-signing)

Before submission, check the current target API requirement and complete the privacy policy, Data safety, and foreground-service declarations. The app declares **All files access** for its optional device-storage browser. Google Play requires a permission declaration and approval for this access. Explain why the folder picker cannot cover the required file-management workflows, or provide a folder-picker-only Play build if broad access is unnecessary for that release. [Target API requirements](https://support.google.com/googleplay/android-developer/answer/11926878) · [All files access policy](https://support.google.com/googleplay/android-developer/answer/10467955)

When the listing is live, change the website button to **Get it on Google Play** and use this destination.

    https://play.google.com/store/apps/details?id=studio.perl.freerange
