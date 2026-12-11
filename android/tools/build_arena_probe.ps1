# Cross-compiles tools/arena_probe.c (does a 64-bit Android process get 128 MB
# below 4 GB? see the file) for arm64-v8a with NDK 29.0.14206865.
#   powershell -NoProfile -ExecutionPolicy Bypass -File android\tools\build_arena_probe.ps1 [-Out <file>]
# Then, with the Quest plugged in:
#   adb push <file> /data/local/tmp/arena_probe
#   adb shell chmod 755 /data/local/tmp/arena_probe
#   adb shell /data/local/tmp/arena_probe      (exit 0 = pass)
param(
    [string]$Out = "N:\Games\Scooby_Doo_Night_of_100_Frights\Quest_Scratch\arena_probe_arm64",
    [string]$Ndk = "",
    [int]$Api = 29
)
$ErrorActionPreference = "Stop"
if (-not $Ndk) {
    $sdk = if ($env:ANDROID_HOME) { $env:ANDROID_HOME } else { Join-Path $env:LOCALAPPDATA "Android\Sdk" }
    $Ndk = Join-Path $sdk "ndk\29.0.14206865"
}
$bin = Join-Path $Ndk "toolchains\llvm\prebuilt\windows-x86_64\bin"
& (Join-Path $bin "clang.exe") "--target=aarch64-linux-android$Api" -O2 -Wall -o $Out (Join-Path $PSScriptRoot "arena_probe.c")
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
& (Join-Path $bin "llvm-readelf.exe") -h $Out | Select-String "Class|Machine|Type"
Write-Host "built $Out"
