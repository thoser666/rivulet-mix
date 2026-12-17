# Smoke-load the built plugin in a portable OBS Studio.
#
# Compiling and linking does not prove that OBS loads the DLL: a missing export,
# a bad dependency or a wrong plugin layout only shows up when the module is
# actually loaded. This script downloads the official OBS Studio Windows x64
# zip (pinned version and SHA256), installs the built package into its portable
# `plugins\master-audio-mix` folder, starts OBS minimized to the tray with a
# throw-away portable configuration, and waits for the plugin's lines in the
# OBS log:
#
#   [Master Audio Mix] loaded successfully
#   [Master Audio Mix] dock created
#
# `dock created` proves the frontend reached FINISHED_LOADING and the dock was
# accepted. No audio device and no user interaction is needed: the plugin runs
# with its default settings (no output device, monitoring off).
#
# Usage:
#   .github/scripts/obs-smoke-test.ps1 -PluginDir release\pkg\master-audio-mix
#
# Parameters:
#   -PluginDir        installed plugin tree (master-audio-mix.dll + data\locale)
#   -ObsStudioVersion default: the pinned 33.0.3
#   -ObsStudioHash    SHA256 of the OBS zip; only needed for another version
#   -WorkDir          keep the portable OBS, its config and logs here
#                     (default: $env:RUNNER_TEMP\obs-smoke)
#   -TimeoutSeconds   how long to wait for the load lines (default 120)

[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [string] $PluginDir,
    [string] $ObsStudioVersion = '33.0.3',
    [string] $ObsStudioHash = '',
    [string] $WorkDir = '',
    [int] $TimeoutSeconds = 120
)

$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'

# SHA256 of OBS-Studio-<version>-Windows-x64.zip from the official obs-studio
# release. Keep in step with OBS_STUDIO_VERSION in msvc-build.yml and
# release.yml: the smoke test loads the same OBS version the SDK is built from.
$PinnedObsStudioVersion = '33.0.3'
$PinnedObsStudioZipHash = '18a68c325adbda6f6082d5281021a8d1e35a6432842800618e8690b71925c107'

if (-not $ObsStudioHash) {
    if ($ObsStudioVersion -ne $PinnedObsStudioVersion) {
        throw "No -ObsStudioHash for OBS Studio $ObsStudioVersion - only $PinnedObsStudioVersion has a pinned hash"
    }
    $ObsStudioHash = $PinnedObsStudioZipHash
}

$ScriptHome = Split-Path -Parent $MyInvocation.MyCommand.Path
$ProjectRoot = (Resolve-Path (Join-Path $ScriptHome '..\..')).Path

if (-not $PluginDir) { $PluginDir = 'release\pkg\master-audio-mix' }
if (-not (Test-Path -LiteralPath $PluginDir)) {
    throw "plugin directory '$PluginDir' not found"
}
$PluginDir = (Resolve-Path -LiteralPath $PluginDir).Path
$pluginDll = Join-Path $PluginDir 'master-audio-mix.dll'
if (-not (Test-Path -LiteralPath $pluginDll)) {
    throw "missing $pluginDll - pass the installed package (release\pkg\master-audio-mix)"
}
if (-not (Test-Path -LiteralPath (Join-Path $PluginDir 'data\locale'))) {
    throw "missing data\locale next to $pluginDll"
}

if (-not $WorkDir) {
    $base = $env:RUNNER_TEMP
    if (-not $base) { $base = [System.IO.Path]::GetTempPath() }
    $WorkDir = Join-Path $base 'obs-smoke'
}
$WorkDir = [System.IO.Path]::GetFullPath($WorkDir)
New-Item -ItemType Directory -Force -Path $WorkDir | Out-Null

$DownloadDir = Join-Path $ProjectRoot '.ci-deps\downloads'
New-Item -ItemType Directory -Force -Path $DownloadDir | Out-Null
$ZipName = "OBS-Studio-$ObsStudioVersion-Windows-x64.zip"
$ZipPath = Join-Path $DownloadDir $ZipName

if (-not (Test-Path -LiteralPath $ZipPath)) {
    $url = "https://github.com/obsproject/obs-studio/releases/download/$ObsStudioVersion/$ZipName"
    Write-Host "Downloading $ZipName..."
    & curl.exe -fSL --retry 3 -o $ZipPath $url
    if ($LASTEXITCODE -ne 0) {
        throw "curl.exe exited with $LASTEXITCODE downloading $url"
    }
}
$actualHash = (Get-FileHash -Path $ZipPath -Algorithm SHA256).Hash.ToLowerInvariant()
if ($actualHash -ne $ObsStudioHash.ToLowerInvariant()) {
    # A truncated or repacked archive must not stay in the download cache.
    Remove-Item -LiteralPath $ZipPath -Force -ErrorAction SilentlyContinue
    throw "SHA256 mismatch for $ZipName`: expected $ObsStudioHash, got $actualHash"
}
Write-Host "$ZipName OK ($($actualHash.Substring(0, 12))...)"

$ObsRoot = Join-Path $WorkDir 'obs'
if (Test-Path -LiteralPath $ObsRoot) {
    Remove-Item -LiteralPath $ObsRoot -Recurse -Force
}
New-Item -ItemType Directory -Force -Path $ObsRoot | Out-Null
Write-Host "Extracting $ZipName to $ObsRoot..."
Expand-Archive -Path $ZipPath -DestinationPath $ObsRoot -Force

$exe = Join-Path $ObsRoot 'bin\64bit\obs64.exe'
if (-not (Test-Path -LiteralPath $exe)) {
    # The archive layout is flat today; accept one wrapper folder as well.
    $found = Get-ChildItem -Path $ObsRoot -Recurse -Filter obs64.exe -ErrorAction SilentlyContinue |
        Select-Object -First 1
    if (-not $found) { throw "obs64.exe not found after extracting $ZipName" }
    $exe = $found.FullName
    $ObsRoot = (Resolve-Path (Join-Path (Split-Path -Parent $found.FullName) '..\..')).Path
}

# Portable mode keeps config, plugins and logs inside the extracted tree: the
# OBS install on the runner and the user's AppData are never touched.
New-Item -ItemType Directory -Force -Path (Join-Path $ObsRoot 'plugins\master-audio-mix') | Out-Null
Copy-Item -Path (Join-Path $PluginDir '*') `
    -Destination (Join-Path $ObsRoot 'plugins\master-audio-mix') -Recurse -Force
$portableMarker = Join-Path $ObsRoot 'portable_mode.txt'
if (-not (Test-Path -LiteralPath $portableMarker)) {
    New-Item -ItemType File -Path $portableMarker | Out-Null
}

# Throw-away configuration: skip the first-run wizard and the profile OBS
# would otherwise create, the same minimal layout the headless PulseAudio test
# writes (see pulse-headless-test.sh for why a profile needs basic.ini).
$configRoot = Join-Path $ObsRoot 'config\obs-studio'
$profileDir = Join-Path $configRoot 'basic\profiles\Untitled'
$scenesDir = Join-Path $configRoot 'basic\scenes'
New-Item -ItemType Directory -Force -Path $profileDir, $scenesDir | Out-Null

$basicIni = "[Basic]`nProfile=Untitled`nProfileDir=Untitled`nSceneCollection=Untitled`nSceneCollectionFile=Untitled.json`n"
[System.IO.File]::WriteAllText((Join-Path $configRoot 'global.ini'),
    "[General]`nFirstRun=false`n`n" + $basicIni)
[System.IO.File]::WriteAllText((Join-Path $configRoot 'user.ini'), $basicIni)
[System.IO.File]::WriteAllText((Join-Path $profileDir 'basic.ini'),
    "[General]`nName=Untitled`n")
[System.IO.File]::WriteAllText((Join-Path $scenesDir 'Untitled.json'),
    '{"current_scene":"","scene_order":[],"sources":[]}' + "`n")

$logDir = Join-Path $configRoot 'logs'
$obsArgs = @(
    '--portable',
    '--minimize-to-tray',
    '--disable-shutdown-check',
    '--disable-missing-files-check',
    '--disable-updater'
)
Write-Host "Starting portable OBS: $exe $($obsArgs -join ' ')"
$proc = Start-Process -FilePath $exe -ArgumentList $obsArgs `
    -WorkingDirectory (Split-Path -Parent $exe) -PassThru

$deadline = (Get-Date).AddSeconds($TimeoutSeconds)
$ok = $false
$reason = ''
$logPath = ''
while ((Get-Date) -lt $deadline) {
    if ($proc.HasExited) {
        $reason = "OBS exited with code $($proc.ExitCode) before the plugin finished loading"
        break
    }
    $logFile = Get-ChildItem -Path $logDir -Filter '*.txt' -ErrorAction SilentlyContinue |
        Sort-Object LastWriteTime -Descending | Select-Object -First 1
    if ($logFile) {
        $logPath = $logFile.FullName
        $text = Get-Content -LiteralPath $logPath -Raw -ErrorAction SilentlyContinue
        if ($text) {
            if ($text -match 'Failed to load module|undefined symbol') {
                $reason = "OBS reported a module load failure"
                break
            }
            if ($text -match '\[Master Audio Mix\] loaded successfully' -and
                $text -match '\[Master Audio Mix\] dock created') {
                $ok = $true
                break
            }
        }
    }
    Start-Sleep -Milliseconds 500
}
if (-not $ok -and -not $reason) {
    $reason = "timed out after $TimeoutSeconds s waiting for the plugin to load"
}

# Stop OBS before reading the final log; a tray-minimized window may have no
# main window to close, so the process is terminated after a short wait.
if ($proc -and -not $proc.HasExited) {
    $null = $proc.CloseMainWindow()
    if (-not $proc.WaitForExit(10000)) {
        Stop-Process -Id $proc.Id -Force -ErrorAction SilentlyContinue
        $null = $proc.WaitForExit(5000)
    }
}

if ($ok) {
    Write-Host "PASS: portable OBS $ObsStudioVersion loaded the plugin"
    if ($logPath) {
        Select-String -LiteralPath $logPath -Pattern '\[Master Audio Mix\]' |
            ForEach-Object { Write-Host $_.Line }
    }
    exit 0
}

Write-Host "error: $reason" -ForegroundColor Red
if ($logPath) {
    Write-Host "--- OBS log (tail): $logPath ---"
    Get-Content -LiteralPath $logPath -Tail 80 -ErrorAction SilentlyContinue |
        ForEach-Object { Write-Host $_ }
}
exit 1
