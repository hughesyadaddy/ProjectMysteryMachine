# Windows front end for android/tools/build_ffmpeg.sh: runs it in MSYS2's bash
# with the NDK (29.0.14206865) and a host compiler found.
#   powershell -NoProfile -ExecutionPolicy Bypass -File android\tools\build_ffmpeg.ps1 `
#       [-Prefix N:/.../ffmpeg-android] [-Work N:/.../ffmpeg-work]
# Then build the APK with -Pscooby.ffmpeg=<Prefix>.
param(
    [string]$Prefix = "",
    [string]$Work = "",
    [string]$Ndk = "",
    [string]$Msys = "C:\msys64",
    [string]$Abi = "arm64-v8a"
)
$ErrorActionPreference = "Stop"
if (-not $Ndk) {
    $sdk = if ($env:ANDROID_HOME) { $env:ANDROID_HOME } else { Join-Path $env:LOCALAPPDATA "Android\Sdk" }
    $Ndk = Join-Path $sdk "ndk\29.0.14206865"
}
if (-not (Test-Path $Ndk)) { throw "NDK not found at $Ndk (pass -Ndk)" }
$bash = Join-Path $Msys "usr\bin\bash.exe"
if (-not (Test-Path $bash)) { throw "MSYS2 bash not found at $bash (pass -Msys)" }
$script = (Join-Path $PSScriptRoot "build_ffmpeg.sh") -replace '\\', '/'
$env:MSYSTEM = "MSYS"
$env:CHERE_INVOKING = "1"
$env:ANDROID_NDK_HOME = $Ndk -replace '\\', '/'
$env:ABI = $Abi
if ($Work) { $env:WORK = $Work -replace '\\', '/' }
$args2 = @("-lc", "sh '$script' $(if ($Prefix) { "'" + ($Prefix -replace '\\', '/') + "'" })")
& $bash @args2
exit $LASTEXITCODE
