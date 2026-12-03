# FreeRange Explorer

FreeRange Explorer is a Perl Studio file browser and transfer tool for a shared LAN. The desktop uses C++20, Qt 6 Widgets and CMake on Windows, Linux and macOS. The Android companion uses Kotlin and supports the Android folder picker and optional All files access. The apps communicate directly over IPv4 and TLS, including when the router has no internet connection.

| Path | Purpose |
| --- | --- |
| `desktop/` | Desktop UI, discovery, TCP client and transfer worker |
| `android/` | Companion UI, foreground service, SAF backend and Gradle wrapper |
| `packaging/` | Windows build and NSIS installer scripts |
| [`docs/protocol.md`](docs/protocol.md) | FreeRange/1 framing, discovery, authentication and file commands |
| `tests/transfer_smoke.cpp` | Integration test against a running companion |
| `version.txt` | Shared desktop, APK and launcher version |

## Windows build

Open **Developer PowerShell for VS** with the **Desktop development with C++** workload, CMake 3.24+ and an MSVC x64 kit for Qt 6.8 or newer. Run these commands from the repository root. This example uses Visual Studio 2026 and the local Qt 6.11.1 kit. For VS 2022, use `-G 'Visual Studio 17 2022'` and a fresh build directory.

```powershell
$qt = 'C:/Qt/6.11.1/msvc2022_64'
cmake -S . -B build/desktop -G 'Visual Studio 18 2026' -A x64 "-DCMAKE_PREFIX_PATH=$qt"
cmake --build build/desktop --config Release --parallel
$stage = Join-Path $PWD 'dist/windows-portable'
cmake --install build/desktop --config Release --prefix $stage
& (Join-Path $stage 'FreeRangeExplorer.exe')
```

For a Windows x64 setup executable, install NSIS 3 and run `.\packaging\build-windows.ps1 -QtPrefix $qt` from the same shell. The output is `dist/FreeRangeExplorer-<version>-win-x64-setup.exe`. The default install directory is `%ProgramFiles%\Perl Studio\FreeRange Explorer`. The installer and portable stage place `version.txt` directly beside `FreeRangeExplorer.exe`. The launcher catalog values are `install_dir_name = FreeRange Explorer` and `executable_name = FreeRangeExplorer.exe`.

## Linux and macOS build

Install CMake 3.24+, a C++20 compiler and Qt 6.8+ with Widgets, Network and Concurrent. On macOS the Xcode Command Line Tools provide the compiler. Substitute your Qt kit path, or omit the prefix argument if your distribution puts Qt on the system CMake search path.

```sh
cmake -S . -B build/desktop -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH="/path/to/qt/kit"
cmake --build build/desktop --parallel
cmake --install build/desktop --prefix "$PWD/dist/desktop"
```

Start `./dist/desktop/bin/FreeRangeExplorer` on Linux or run `open dist/desktop/FreeRangeExplorer.app` on macOS. Linux needs a working Qt TLS backend and its compatible OpenSSL runtime.

## Android build

1. Install Android Studio, Android SDK Platform 36, Build Tools 36.0.0, Platform Tools and JDK 17 or 21. Android 8.0 (API 26) or newer can run the APK.
2. Open `android/` in Android Studio and select its embedded JDK for Gradle. For a command-line build, set `JAVA_HOME` and `ANDROID_HOME` to your JDK and SDK directories, or let Android Studio configure `android/local.properties` for the SDK.
3. Build from the project root. Use `.\android\gradlew.bat --project-dir android :app:assembleDebug` in PowerShell or `sh ./android/gradlew --project-dir android :app:assembleDebug` on Linux or macOS.
4. Use the same release version on desktop and Android for direct connection. Install the Android output at `android/app/build/outputs/apk/debug/app-debug.apk` using Android Studio or `adb install -r <apk>`. See the [release guide](docs/RELEASING.md) for signing, GitHub Releases and Google Play. The first build may download tooling and dependencies.

## Use FreeRange Explorer

See the [user guide](docs/GUIDE.md) for connecting, transferring files, and troubleshooting. See the [release guide](docs/RELEASING.md) for GitHub, website, and Google Play distribution.

## Integration smoke test

Configure CMake with `-DFREERANGE_BUILD_SMOKE=ON` and build `freerange_smoke`. Share a disposable test directory on Android. Run the binary with the phone's IPv4 address and port as arguments with no other input. On Windows, put the Qt kit's `bin` on `PATH` and set `QT_PLUGIN_PATH` to its `plugins` directory, or use the deployed runtime folders. The test creates a unique QA subfolder, checks connection state, pause and cancel, and verifies upload/download bytes and both collision modes. Delete that subfolder through Android's file manager once finished.
