# Android / Meta Quest 3 app shell (shard s6_android_shell)

Standalone Quest 3 (Horizon OS, Android arm64-v8a) build of the PC port:
SDL2's Java half (`SDLActivity`) + `GameActivity` (storage, lifecycle) +
`libscooby.so` (the game, `app/src/main/cpp/CMakeLists.txt`). The Gradle
layout, `build_ffmpeg.sh` and the storage scheme are adapted from
[aidp2/tssm-ports](https://github.com/aidp2/tssm-ports) (`android` branch,
CC0). `pc/CMakeLists.txt` stays the Windows build and is not used here.

## Prerequisites (Tiny11 PC)

- Android SDK `%LOCALAPPDATA%\Android\Sdk` with platform `android-36`,
  build-tools `36.1.0`, NDK `29.0.14206865` (CMake 3.22.1 is fetched by the
  SDK manager on first build, or pass `-Pscooby.cmake=<version>` of one you
  have).
- JDK 17+ (`JAVA_HOME`, OpenJDK 21 from scoop works).
- No global Gradle: use the wrapper (`gradlew`, Gradle 8.11.1, pinned by
  SHA-256). Put Gradle's caches on scratch storage:
  `$env:GRADLE_USER_HOME = "N:\Games\Scooby_Doo_Night_of_100_Frights\Quest_Scratch\gradle-home"`.
- MSYS2 (`C:\msys64`, `make`, `diffutils`) for the FFmpeg build.

## Build

```powershell
cd android
# 1. FFmpeg (once): Bink video/audio only, static, LGPL.
powershell -NoProfile -ExecutionPolicy Bypass -File tools\build_ffmpeg.ps1 `
    -Prefix N:/Games/Scooby_Doo_Night_of_100_Frights/Quest_Scratch/ffmpeg-android `
    -Work   N:/Games/Scooby_Doo_Night_of_100_Frights/Quest_Scratch/ffmpeg-work
# 2. arm64 stubs (once per change in what the game still lacks): configure and
#    build libscooby.so once with the NDK's CMake (see app/src/main/cpp/
#    CMakeLists.txt, same -DSCOOBY_* values), then
#      python pc/tools/genstubs.py <that build dir>
#    and pass the stubs_gen.S it writes as scooby.stubs.
# 3. The APK (SDL2 2.32.10 is downloaded into android/build-deps on first run).
# PowerShell splits unquoted -Pa.b=c at the dot: quote every -P argument.
.\gradlew.bat assembleDebug `
    "-Pscooby.ffmpeg=N:/Games/Scooby_Doo_Night_of_100_Frights/Quest_Scratch/ffmpeg-android" `
    "-Pscooby.questvr=H:/questvr-work/dist/questvr-0.2.11" `
    "-Pscooby.stubs=<build dir>/stubs_gen.S"
# Shell-only check (shard s6 files only; works before S1-S5 land):
.\gradlew.bat assembleDebug "-Pscooby.target=shell"
```

Gradle properties (`app/build.gradle` documents each): `scooby.sdl`,
`scooby.ffmpeg`, `scooby.qvrAndroid`, `scooby.questvr`, `scooby.stubs`, `scooby.target`
(`game`/`shell`), `scooby.abis`, `scooby.cmake`.

## Install and game data (adb push storage)

```sh
adb install -r app/build/outputs/apk/debug/app-debug.apk
# Game data: the extracted disc's files/ folder becomes <root>/data
adb push <disc>/files /sdcard/Android/data/com.lokey.scoobyvr/files/data
adb push scooby.ini   /sdcard/Android/data/com.lokey.scoobyvr/files/   # optional
# Logs and crash reports
adb pull /sdcard/Android/data/com.lokey.scoobyvr/files/logs
adb logcat -s scooby questvr SDL
```

The storage root (`pc/src/platform_android.cpp`) is the first of:
`setprop debug.scoobyvr.root <dir>`; the app's external files folder above if
it holds `data/`, `game/files/` or `scooby.ini`; `/sdcard/ScoobyVR` if it does
and the app has All files access
(`adb shell appops set com.lokey.scoobyvr MANAGE_EXTERNAL_STORAGE allow`);
else the external files folder. `pc_base_path()` is that root, so
`scooby.ini`, `vr.ini`, `save/` and `logs/` live there too.

## Low-4GB probe

`tools/arena_probe.c` (from joeyballentine/bfbb `treedome`, CC0) checks that a
64-bit Android process can reserve the game's 128 MB arena below 4 GB.
`tools\build_arena_probe.ps1` builds it with the NDK; then
`adb push arena_probe_arm64 /data/local/tmp/arena_probe`,
`adb shell chmod 755 /data/local/tmp/arena_probe`,
`adb shell /data/local/tmp/arena_probe`.

## questvr wiring

`platform_android.cpp` includes `qvr_android.h` when
`-Pscooby.qvrAndroid` points at it (`PC_HAVE_QVR_ANDROID`) and calls
`qvr_android_init_ex` (JavaVM + Activity from SDL, storage root as the
external path), `qvr_android_get_paths` (vr.ini / telemetry) and
`qvr_android_set_resumed` (from `GameActivity.onResume/onPause`). The
functions are weak, so an APK without `libquestvr.so` runs flat.
`pc_android_egl_create()` makes the EGL ES 3.2 context (RGBA8, D24S8) and
`pc_android_fill_gles_binding()` fills `qvr_gles_binding` for
`qvr_create_gles`. The Android `q_init` in `vr_xr_qvr.cpp` adopts SDL's
current EGL ES 3.2 context, fills the binding (PER_EYE: two GL_TEXTURE_2D
swapchains, drawn through `qvr_acquire_eye` like on PC) and calls
`qvr_create_gles` (questvr 0.2.11+, whose prefix also carries
`qvr_android.h`, so `scooby.questvr` alone is enough). With libquestvr.so
linked the APK starts in VR (`PC_VR_DEFAULT`); `--flat` or `[vr] enabled = 0`
still turn it off.
