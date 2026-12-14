# Build the Master Audio Mix plugin for Windows with MSVC against the
# official OBS SDK.
#
# This mirrors the dependency setup used by the official obs-plugintemplate
# CI (https://github.com/obsproject/obs-plugintemplate):
#
#   1. Download pinned obs-studio sources, prebuilt obs-deps and Qt6
#      (obsproject/obs-deps releases), verifying SHA256 hashes.
#   2. Configure + build libobs/obs-frontend-api from the obs-studio sources
#      and install the "Development" component - this *is* the OBS SDK.
#   3. Configure + build this plugin against that SDK via
#      find_package(libobs CONFIG) / find_package(obs-frontend-api CONFIG).
#   4. Run the unit tests (DSP + bus -> OBS timestamp arithmetic) and
#      package the plugin in the OBS 33 third-party layout
#      (<name>/<name>.dll + <name>/data/*) as a zip artifact.
#   5. Copy the echo-scan measurement tool out of the build tree into
#      release/ as its own file.
#
# The package unzips into C:\ProgramData\obs-studio\plugins\ (machine-wide)
# or <portable root>\plugins\ (portable).
#
# Runs on Windows in GitHub Actions (windows-2022) or locally on a machine
# with VS 2022 Build Tools (MSVC) installed.

[CmdletBinding()]
param(
    # Pinned obs-studio release tag (source used to build the SDK).
    [string] $ObsStudioVersion = '33.0.3',
    # Pinned obs-deps release date; provides prebuilt deps + Qt6 for Windows.
    [string] $ObsDepsVersion = '2026-10-23',
    # SHA256 of the three archives, for a version that is not the pinned one
    # (obs-next.yml passes the digests of the release assets). Empty: the pinned
    # hash below, which only belongs to the pinned versions.
    [string] $ObsStudioHash = '',
    [string] $ObsDepsHash = '',
    [string] $Qt6Hash = '',
    [ValidateSet('Debug', 'RelWithDebInfo', 'Release', 'MinSizeRel')]
    [string] $Configuration = 'Release',
    # Empty: use the development version from CMakeLists.txt
    # (MASTER_MIX_VERSION). release.yml passes the tag's version.
    [string] $PluginVersion = '',
    # Skip the SDK download/build (used when the SDK is already present,
    # e.g. restored from the GitHub Actions cache).
    [switch] $NoSdkBuild
)

$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'

$ScriptHome = Split-Path -Parent $MyInvocation.MyCommand.Path
$ProjectRoot = (Resolve-Path (Join-Path $ScriptHome '..\..')).Path
$DepsDir = Join-Path $ProjectRoot '.ci-deps'
$DownloadsDir = Join-Path $DepsDir 'downloads'
# The release source archive extracts to obs-studio-<ver>-sources, the
# refs/tags zip to obs-studio-<ver>; accept both.
$ObsSrcCandidates = @(
    (Join-Path $DepsDir "obs-studio-$ObsStudioVersion-sources"),
    (Join-Path $DepsDir "obs-studio-$ObsStudioVersion")
)
$ObsSrc = $ObsSrcCandidates | Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1
if (-not $ObsSrc) {
    $ObsSrc = $ObsSrcCandidates[0]
}
$ObsBuild = Join-Path $ObsSrc 'build_x64'
$ObsDepsDir = Join-Path $DepsDir "obs-deps-$ObsDepsVersion-x64"
$QtDir = Join-Path $DepsDir "obs-deps-qt6-$ObsDepsVersion-x64"
$PluginBuild = Join-Path $DepsDir 'build-plugin'
$ReleaseDir = Join-Path $ProjectRoot 'release'

# SHA256 checksums for the pinned versions. The hashes are the ones published
# with the obs-deps release and the OBS Studio release assets, so the source
# archive is byte-stable (the auto-generated refs/tags zips are not).
#
# Another version ships different archives, so it has to bring its own hashes.
# obs-next.yml reads them from the release assets (GitHub publishes a digest per
# asset), which is why a weekly run against a new OBS needs no edit here.
$PinnedObsStudioVersion = '33.0.3'
$PinnedObsDepsVersion = '2026-10-23'
$PinnedObsStudioHash = '784879e4ce0c5cc69a34bb6ae0ed7f0a7c5fad59950ba04c3b43614f1df41a0c'
$PinnedObsDepsHash = '7508972a867a0ef68c26cd8bdba61fd999edd0a92fa9eb9585774de9bf51bfbe'
$PinnedQt6Hash = '78cd7a138464bb6edcdd3b85fcd63a5a7c69e369629963f3bc395bab74fb3f47'

if (-not $ObsStudioHash) {
    if ($ObsStudioVersion -ne $PinnedObsStudioVersion) {
        throw "No -ObsStudioHash for obs-studio $ObsStudioVersion - only $PinnedObsStudioVersion has a pinned hash"
    }
    $ObsStudioHash = $PinnedObsStudioHash
}
if (-not $ObsDepsHash) {
    if ($ObsDepsVersion -ne $PinnedObsDepsVersion) {
        throw "No -ObsDepsHash for obs-deps $ObsDepsVersion - only $PinnedObsDepsVersion has a pinned hash"
    }
    $ObsDepsHash = $PinnedObsDepsHash
}
if (-not $Qt6Hash) {
    if ($ObsDepsVersion -ne $PinnedObsDepsVersion) {
        throw "No -Qt6Hash for obs-deps $ObsDepsVersion - only $PinnedObsDepsVersion has a pinned hash"
    }
    $Qt6Hash = $PinnedQt6Hash
}

$SdkReady = (Test-Path (Join-Path $DepsDir 'cmake\libobsConfig.cmake')) -and
    (Test-Path (Join-Path $DepsDir 'cmake\obs-frontend-apiConfig.cmake')) -and
    (Test-Path (Join-Path $DepsDir 'include\obs.h'))

function Write-Group {
    param([string] $Title)
    Write-Host "::group::$Title"
}

function Close-Group {
    Write-Host '::endgroup::'
}

function Invoke-Checked {
    param([string] $FilePath, [string[]] $Arguments, [string] $WorkingDirectory)
    Write-Host "> $FilePath $($Arguments -join ' ')"
    if ($WorkingDirectory) {
        Push-Location $WorkingDirectory
    }
    try {
        & $FilePath @Arguments
        if ($LASTEXITCODE -ne 0) {
            throw "$FilePath exited with code $LASTEXITCODE"
        }
    }
    finally {
        if ($WorkingDirectory) {
            Pop-Location
        }
    }
}

function Get-Archive {
    param([string] $FileName, [string] $Url, [string] $ExpectedHash)
    $Dest = Join-Path $DownloadsDir $FileName
    New-Item -ItemType Directory -Force -Path $DownloadsDir | Out-Null

    if (-not (Test-Path $Dest)) {
        Write-Host "Downloading $FileName..."
        Invoke-Checked 'curl.exe' @('-fSL', '--retry', '3', '-o', $Dest, $Url)
    }

    $ActualHash = (Get-FileHash -Path $Dest -Algorithm SHA256).Hash.ToLowerInvariant()
    if ($ActualHash -ne $ExpectedHash.ToLowerInvariant()) {
        throw "SHA256 mismatch for $FileName`: expected $ExpectedHash, got $ActualHash"
    }
    Write-Host "$FileName OK ($($ActualHash.Substring(0, 12))...)"
    return $Dest
}

# ---------------------------------------------------------------------------
# 1. OBS SDK setup (skipped when the SDK is already installed)
# ---------------------------------------------------------------------------
if (-not $SdkReady) {
    if ($NoSdkBuild) {
        throw 'OBS SDK not found in .ci-deps but -NoSdkBuild was passed.'
    }

    Write-Group 'Download OBS SDK dependencies'
    $ObsDepsZip = Get-Archive -FileName "windows-deps-$ObsDepsVersion-x64.zip" `
        -Url "https://github.com/obsproject/obs-deps/releases/download/$ObsDepsVersion/windows-deps-$ObsDepsVersion-x64.zip" `
        -ExpectedHash $ObsDepsHash
    $Qt6Zip = Get-Archive -FileName "windows-deps-qt6-$ObsDepsVersion-x64.zip" `
        -Url "https://github.com/obsproject/obs-deps/releases/download/$ObsDepsVersion/windows-deps-qt6-$ObsDepsVersion-x64.zip" `
        -ExpectedHash $Qt6Hash
    $ObsStudioZip = Get-Archive -FileName "OBS-Studio-$ObsStudioVersion-Sources.tar.gz" `
        -Url "https://github.com/obsproject/obs-studio/releases/download/$ObsStudioVersion/OBS-Studio-$ObsStudioVersion-Sources.tar.gz" `
        -ExpectedHash $ObsStudioHash
    Close-Group

    Write-Group 'Extract OBS SDK dependencies'
    if (-not (Test-Path $ObsDepsDir)) {
        Expand-Archive -Path $ObsDepsZip -DestinationPath $ObsDepsDir -Force
    }
    if (-not (Test-Path $QtDir)) {
        Expand-Archive -Path $Qt6Zip -DestinationPath $QtDir -Force
    }
    if (-not (Test-Path $ObsSrc)) {
        # tar.exe ships with Windows 10 1803+ and handles .tar.gz.
        Invoke-Checked 'tar.exe' @('-xf', $ObsStudioZip, '-C', $DepsDir)
    }
    if (-not (Test-Path $ObsSrc)) {
        $ObsSrc = $ObsSrcCandidates | Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1
        if (-not $ObsSrc) {
            throw "obs-studio sources not found after extracting $ObsStudioZip"
        }
        $ObsBuild = Join-Path $ObsSrc 'build_x64'
    }
    Close-Group

    Write-Group "Configure obs-studio $ObsStudioVersion (libobs/obs-frontend-api)"
    Invoke-Checked 'cmake' @(
        '-S', $ObsSrc,
        '-B', $ObsBuild,
        '-G', 'Visual Studio 17 2022',
        '-A', 'x64',
        '-DENABLE_PLUGINS=OFF',
        '-DENABLE_FRONTEND=OFF',
        '-DENABLE_SCRIPTING=OFF',
        "-DOBS_VERSION_OVERRIDE=$ObsStudioVersion",
        "-DCMAKE_PREFIX_PATH=$ObsDepsDir;$QtDir"
    )
    Close-Group

    Write-Group "Build libobs/obs-frontend-api ($Configuration)"
    Invoke-Checked 'cmake' @(
        '--build', $ObsBuild,
        '--target', 'obs-frontend-api',
        '--config', $Configuration,
        '--parallel'
    )
    Close-Group

    Write-Group 'Install OBS SDK (Development component)'
    Invoke-Checked 'cmake' @(
        '--install', $ObsBuild,
        '--component', 'Development',
        '--config', $Configuration,
        '--prefix', $DepsDir
    )
    Close-Group
}
else {
    Write-Host "OBS SDK already present in $DepsDir - skipping SDK setup."
}

# ---------------------------------------------------------------------------
# 2. Build the plugin against the SDK
# ---------------------------------------------------------------------------
Write-Group 'Configure plugin (find_package libobs / obs-frontend-api)'
# The OBS 33 libobs package pulls in SIMDe (header-only, shipped by obs-deps),
# so the deps prefix has to be on the plugin's search path too - find_dependency
# runs in this project's scope.
$ConfigureArgs = @(
    '-S', $ProjectRoot,
    '-B', $PluginBuild,
    '-G', 'Visual Studio 17 2022',
    '-A', 'x64',
    "-DCMAKE_PREFIX_PATH=$DepsDir;$ObsDepsDir;$QtDir"
)
# The version the plugin logs and the one in data/manifest.json both come
# from this switch, so the zip's name and its contents cannot disagree.
if ($PluginVersion) {
    $ConfigureArgs += "-DMASTER_MIX_VERSION=$PluginVersion"
}
Invoke-Checked 'cmake' $ConfigureArgs
Close-Group

if (-not $PluginVersion) {
    # Nothing was passed: use the development version CMake configured with
    # instead of keeping a second default here that could drift. It is a plain
    # CMake variable, not a cache entry (a cached default would keep an old
    # release's number in a reused build tree), so it is not in CMakeCache.txt:
    # read the manifest CMake generated from it.
    $Manifest = Join-Path $PluginBuild 'data\manifest.json'
    if (-not (Test-Path -LiteralPath $Manifest)) {
        throw "$Manifest not found - cannot read the plugin version"
    }
    $PluginVersion = (Get-Content -LiteralPath $Manifest -Raw | ConvertFrom-Json).version
    if (-not $PluginVersion) {
        throw "no version in $Manifest"
    }
    Write-Host "Plugin version: $PluginVersion (from CMakeLists.txt)"
}

Write-Group "Build plugin ($Configuration)"
Invoke-Checked 'cmake' @(
    '--build', $PluginBuild,
    '--config', $Configuration,
    '--parallel'
)
Close-Group

# ---------------------------------------------------------------------------
# 3. Tests
# ---------------------------------------------------------------------------
Write-Group 'Run unit tests'
Invoke-Checked 'ctest' @(
    '--test-dir', $PluginBuild,
    '-C', $Configuration,
    '--output-on-failure'
)
Close-Group

# ---------------------------------------------------------------------------
# 4. Package (OBS install layout: bin/64bit + data/locale)
# ---------------------------------------------------------------------------
$PkgRoot = Join-Path $ReleaseDir 'pkg\master-audio-mix'
Write-Group 'Package plugin'
if (Test-Path $PkgRoot) {
    Remove-Item $PkgRoot -Recurse -Force
}
Invoke-Checked 'cmake' @(
    '--install', $PluginBuild,
    '--config', $Configuration,
    '--prefix', $PkgRoot
)
$ZipPath = Join-Path $ReleaseDir "master-audio-mix-$PluginVersion-windows-x64.zip"
if (Test-Path $ZipPath) {
    Remove-Item $ZipPath -Force
}
Compress-Archive -Path $PkgRoot -DestinationPath $ZipPath -CompressionLevel Optimal
Write-Host "Artifact: $ZipPath"
Get-ChildItem $PkgRoot -Recurse -File | Select-Object FullName, Length | Format-Table
Close-Group

# ---------------------------------------------------------------------------
# 5. The measurement tool, as its own file
# ---------------------------------------------------------------------------
# echo-scan is not a plugin: it belongs next to the packages, not inside the
# plugin folder OBS loads. Shipping it means a user does not have to build
# the tool to scan a recording. CMake builds it with the tests
# (MASTER_MIX_BUILD_TESTS defaults to ON), so it is already in the tree.
$EchoScan = Join-Path $PluginBuild "$Configuration\echo-scan.exe"
if (-not (Test-Path -LiteralPath $EchoScan)) {
    throw "$EchoScan not found - the tests, and with them echo-scan, were not built"
}
$EchoScanRelease = Join-Path $ReleaseDir "echo-scan-$PluginVersion-windows-x64.exe"
Copy-Item -LiteralPath $EchoScan -Destination $EchoScanRelease -Force
Write-Host "Artifact: $EchoScanRelease"
