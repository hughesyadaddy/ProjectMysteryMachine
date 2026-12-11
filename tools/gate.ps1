# Quest port gate: run in a shard worktree before every push.
#   powershell -ExecutionPolicy Bypass -File tools\gate.ps1 [-Shard s1_x64_core] [-SkipBuild] [-X64Strict]
# Checks: 1) every changed file is owned by this shard (SHARDS.toml),
#         2) the worktree is clean (all work committed),
#         3) x86 (mingw32) build still compiles, 4) x64 (mingw64) compile check.
# Exit code 0 = pass. x64 failures are reported but only fail with -X64Strict
# until the 64-bit shards land.
# CPU-only: never takes tools\gpu-lock.ps1. Each worktree gets its own build
# dirs under scratch_root (NAS) so parallel gates never share a locked dir;
# ccache (if installed) is shared under scratch_root\ccache.
param(
    [string]$Shard = "",
    [string]$Base = "origin/main",
    [switch]$SkipBuild,
    [switch]$X64Strict,
    [switch]$AllowDirty,
    [string]$BuildRoot = "",
    [string]$Msys = "C:\msys64",
    [string]$QuestVrDir = "H:/questvr-work/dist/questvr-0.2.11",
    [string]$FfmpegX86 = "H:/vr-builds/no100f/src/build/ffmpeg/install"
)
$ErrorActionPreference = "Stop"
$root = (git rev-parse --show-toplevel).Trim()
Set-Location $root
$fail = @()

# ---- SHARDS.toml (tiny parser: [[shard]] tables, key = "x", key = [ "a", ... ]) ----
function Read-Shards([string]$path) {
    $shards = @(); $meta = @{}; $cur = $null; $arrKey = $null
    foreach ($raw in Get-Content $path) {
        $line = ($raw -replace '\s+#.*$', '').Trim()
        if ($line -eq '' -or $line.StartsWith('#')) { continue }
        if ($arrKey) {
            if ($line -match '^\]') { $arrKey = $null; continue }
            if ($line -match '^"([^"]*)"') { $cur[$arrKey] += @($Matches[1]) }
            continue
        }
        if ($line -eq '[meta]') { $cur = $meta; continue }
        if ($line -eq '[[shard]]') { $cur = @{}; $shards += $cur; continue }
        if ($line -match '^(\w+)\s*=\s*\[\s*\]$') { $cur[$Matches[1]] = @(); continue }
        if ($line -match '^(\w+)\s*=\s*\[$') { $arrKey = $Matches[1]; $cur[$arrKey] = @(); continue }
        if ($line -match '^(\w+)\s*=\s*"([^"]*)"$') { $cur[$Matches[1]] = $Matches[2]; continue }
    }
    return @{ meta = $meta; shards = $shards }
}
function GlobRx([string]$g) {
    $rx = [regex]::Escape($g) -replace '\\\*\\\*', '.*' -replace '\\\*', '[^/]*' -replace '\\\?', '.'
    return "^$rx$"
}
function Matches-Any([string]$f, $globs) {
    foreach ($g in @($globs)) { if ($g -and $f -match (GlobRx $g)) { return $true } }
    return $false
}

$cfg = Read-Shards (Join-Path $root "SHARDS.toml")
if (-not $BuildRoot) {
    $sr = $cfg.meta.scratch_root
    if ($sr -and (Test-Path (Split-Path $sr -Qualifier))) { $BuildRoot = Join-Path $sr "gate-build" }
    else { $BuildRoot = "H:\vr-builds\no100f-quest\gate-build" }
}
$wtName = Split-Path $root -Leaf
$branch = (git rev-parse --abbrev-ref HEAD).Trim()
if (-not $Shard) {
    $s = $cfg.shards | Where-Object { $_.branch -eq $branch } | Select-Object -First 1
    if ($s) { $Shard = $s.id }
}
Write-Host "gate: branch $branch, shard $(if ($Shard) { $Shard } else { '(none: orchestrator)' })"

# ---- 1) ownership ----
git fetch -q origin 2>$null
$mb = (git merge-base $Base HEAD).Trim()
$changed = @(git diff --name-only $mb) + @(git ls-files --others --exclude-standard) | Sort-Object -Unique | Where-Object { $_ }
if ($Shard) {
    $me = $cfg.shards | Where-Object { $_.id -eq $Shard } | Select-Object -First 1
    if (-not $me) { throw "unknown shard $Shard" }
    foreach ($f in $changed) {
        if (Matches-Any $f $cfg.meta.contracts) { $fail += "contract file changed (orchestrator only): $f"; continue }
        $ok = (Matches-Any $f $me.owns) -and -not (Matches-Any $f $me.excludes)
        if (-not $ok -and $me.win32_guard_files -and (Matches-Any $f $me.win32_guard_files)) { $ok = $true; Write-Host "  note: $f is a win32 guard file (guards only)" }
        if (-not $ok) {
            $owner = ($cfg.shards | Where-Object { (Matches-Any $f $_.owns) -and -not (Matches-Any $f $_.excludes) } | ForEach-Object { $_.id }) -join ','
            $fail += "not owned by ${Shard}: $f (owner: $(if ($owner) { $owner } else { 'orchestrator' }))"
        }
    }
}
Write-Host "  changed vs $Base ($($mb.Substring(0,7))): $($changed.Count) files"

# ---- 2) status ----
$dirty = @(git status --porcelain)
if ($dirty.Count -and -not $AllowDirty) { $fail += "worktree not clean ($($dirty.Count) entries); commit first" }

# ---- 3/4) compile checks ----
function Build([string]$name, [string]$bin, [string[]]$extra) {
    $ErrorActionPreference = 'Continue' # cmake warnings on stderr are not failures
    $gpp = Join-Path $bin "g++.exe"
    if (-not (Test-Path $gpp)) { return "skip: $gpp missing" }
    $dir = Join-Path $BuildRoot "$wtName-$name"
    $log = "$dir.log"
    New-Item -ItemType Directory -Force $dir | Out-Null
    $old = $env:PATH; $env:PATH = "$bin;$env:PATH"
    try {
        $cfgArgs = @("-S", "pc", "-B", $dir, "-G", "Ninja", "-DCMAKE_C_COMPILER=$bin/gcc.exe", "-DCMAKE_CXX_COMPILER=$gpp") + $extra
        $cc = Join-Path $bin "ccache.exe"
        if (Test-Path $cc) {
            $env:CCACHE_DIR = Join-Path (Split-Path $BuildRoot) "ccache"
            # Preprocessor mode: direct mode misses __has_include of a header that
            # appears later (fmv.cpp FFmpeg detection) and serves a stale object.
            $env:CCACHE_NODIRECT = "1"
            $cfgArgs += @("-DCMAKE_C_COMPILER_LAUNCHER=$cc", "-DCMAKE_CXX_COMPILER_LAUNCHER=$cc")
        }
        & cmake @cfgArgs *> $log
        if ($LASTEXITCODE -ne 0) { return "FAIL configure (see $log)" }
        & cmake --build $dir *>> $log
        if ($LASTEXITCODE -ne 0) {
            $n = @(Select-String $log -Pattern 'error:').Count
            return "FAIL build, $n errors (see $log)"
        }
        return "ok"
    } finally { $env:PATH = $old }
}
if (-not $SkipBuild) {
    $x86extra = @("-DPC_EXE_NAME=scooby_vr")
    if (Test-Path $QuestVrDir) { $x86extra += "-DPC_QUESTVR_DIR=$QuestVrDir" }
    if (Test-Path $FfmpegX86) { $x86extra += "-DPC_FFMPEG_DIR=$FfmpegX86" }
    $r86 = Build "x86" "$Msys\mingw32\bin" $x86extra
    Write-Host "  x86 build: $r86"
    if ($r86 -notmatch '^ok') { $fail += "x86 build: $r86" }
    # x64 links questvr too (scooby_vr.exe) when the dist has mingw64 libraries (0.2.11+).
    $x64extra = @("-DPC_EXPERIMENTAL_64BIT=ON")
    if (Test-Path (Join-Path $QuestVrDir "lib/x64-mingw/libquestvr.a")) { $x64extra += @("-DPC_EXE_NAME=scooby_vr", "-DPC_QUESTVR_DIR=$QuestVrDir") }
    $r64 = Build "x64" "$Msys\mingw64\bin" $x64extra
    Write-Host "  x64 build: $r64"
    if ($X64Strict -and $r64 -notmatch '^ok') { $fail += "x64 build: $r64" }
}

if ($fail.Count) {
    Write-Host "GATE FAIL" -ForegroundColor Red
    $fail | ForEach-Object { Write-Host "  - $_" }
    exit 1
}
Write-Host "GATE PASS" -ForegroundColor Green
exit 0
