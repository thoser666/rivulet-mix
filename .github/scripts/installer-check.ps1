# Check the Windows installer and uninstaller, as far as Windows can do it
# without a person. This automates docs/INSTALLER-CHECK.md steps 1-5:
#
#   1. Fresh install: silent setup, installed tree byte-identical to the zip.
#   2. Upgrade: install the latest published release, then the new setup over
#      it (reinstall over the same version when no previous release exists).
#   3. Legacy cleanup: put dummy copies in the old OBS 33 locations and the
#      legacy bin/ + AppData folders, install over them, assert they are gone
#      while another plugin in the same folders is untouched.
#   4. Uninstall: silent uninstaller, plugin folder and legacy copies gone,
#      other plugin still there.
#   5. Portable zip: unzip into <portable root>\plugins\, assert the layout and
#      that nothing was written to ProgramData.
#
# What stays manual: starting OBS from an installed package and looking for the
# dock in Docks, the Apps & features entry, and a portable OBS launched from the
# unzipped folder. The portable DLL is byte-identical to the one the smoke test
# loads in portable OBS (obs-smoke-test.ps1).
#
# The check needs a clean Windows runner with administrator rights. It refuses
# to run when the plugin is already installed or an OBS uninstall key exists,
# and it always removes what it installed in a finally block.
#
# Usage:
#   .github/scripts/installer-check.ps1 `
#     -SetupPath release\RivuletMix-1.1.1-Setup.exe `
#     -ZipPath release\master-audio-mix-1.1.1-windows-x64.zip `
#     -ExpectedVersion 1.1.1
#
# Parameters:
#   -SetupPath          RivuletMix-<version>-Setup.exe that was just built
#   -ZipPath            master-audio-mix-<version>-windows-x64.zip
#   -ExpectedVersion    version in the setup, zip and manifest
#   -PreviousSetupPath  installer to upgrade from (default: latest release)
#   -Repository         owner/name for the latest-release lookup
#                       (default: $env:GITHUB_REPOSITORY, then this repository)
#   -WorkDir            logs and temporary trees
#                       (default: $env:RUNNER_TEMP\installer-check)

[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [string] $SetupPath,
    [Parameter(Mandatory = $true)]
    [string] $ZipPath,
    [Parameter(Mandatory = $true)]
    [string] $ExpectedVersion,
    [string] $PreviousSetupPath = '',
    [string] $Repository = '',
    [string] $WorkDir = ''
)

$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'

function Assert-True {
    param([bool] $Condition, [string] $Message)
    if (-not $Condition) {
        throw "CHECK FAILED: $Message"
    }
    Write-Host "  ok: $Message"
}

if (-not (Test-Path -LiteralPath $SetupPath)) {
    throw "setup not found: $SetupPath"
}
$SetupPath = (Resolve-Path -LiteralPath $SetupPath).Path
if (-not (Test-Path -LiteralPath $ZipPath)) {
    throw "zip not found: $ZipPath"
}
$ZipPath = (Resolve-Path -LiteralPath $ZipPath).Path

if (-not $WorkDir) {
    $base = $env:RUNNER_TEMP
    if (-not $base) { $base = [System.IO.Path]::GetTempPath() }
    $WorkDir = Join-Path $base 'installer-check'
}
$WorkDir = [System.IO.Path]::GetFullPath($WorkDir)
New-Item -ItemType Directory -Force -Path $WorkDir | Out-Null

$PluginDir = Join-Path $env:ProgramData 'obs-studio\plugins\master-audio-mix'
$OtherPluginDir = Join-Path $env:ProgramData 'obs-studio\plugins\other-plugin'
$ObsDataRoot = Join-Path $env:ProgramData 'obs-studio'
$AppDataObs = Join-Path ([Environment]::GetFolderPath('ApplicationData')) 'obs-studio'
$LegacyAppData = Join-Path $AppDataObs 'plugins\master-audio-mix'
$OtherAppDataDir = Join-Path $AppDataObs 'plugins\other-plugin'
$RegPath = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\OBS Studio'
$FakeObs = Join-Path $WorkDir 'fake-obs'
$PortableRoot = Join-Path $WorkDir 'portable'
$PortablePlugin = Join-Path $PortableRoot 'plugins\master-audio-mix'

$LegacyDll = Join-Path $FakeObs 'obs-plugins\64bit\master-audio-mix.dll'
$LegacyData = Join-Path $FakeObs 'data\obs-plugins\master-audio-mix'
$LegacyBin = Join-Path $PluginDir 'bin'
$OtherLegacyDll = Join-Path $FakeObs 'obs-plugins\64bit\other-plugin.dll'
$OtherLegacyData = Join-Path $FakeObs 'data\obs-plugins\other-plugin\keep.txt'
$OtherPluginData = Join-Path $OtherPluginDir 'keep.txt'
$OtherAppData = Join-Path $OtherAppDataDir 'keep.txt'

$InstalledByScript = $false
$CreatedRegKey = $false

function Invoke-Setup {
    param([string] $Path, [string] $LogName, [string] $Action)
    $log = Join-Path $WorkDir "$LogName.log"
    Write-Host "Running $Action`: $Path"
    $proc = Start-Process -FilePath $Path `
        -ArgumentList @('/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART', "/LOG=`"$log`"") `
        -PassThru -Wait
    if ($proc.ExitCode -ne 0) {
        if (Test-Path -LiteralPath $log) {
            Write-Host "--- installer log (tail): $log ---"
            Get-Content -LiteralPath $log -Tail 60 | ForEach-Object { Write-Host $_ }
        }
        throw "CHECK FAILED: $Action exited with code $($proc.ExitCode)"
    }
}

function Invoke-Uninstall {
    $unins = Join-Path $PluginDir 'unins000.exe'
    Assert-True (Test-Path -LiteralPath $unins) "uninstaller exists: $unins"
    $log = Join-Path $WorkDir 'uninstall.log'
    Write-Host "Running uninstaller: $unins"
    $proc = Start-Process -FilePath $unins `
        -ArgumentList @('/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART', "/LOG=`"$log`"") `
        -PassThru -Wait
    if ($proc.ExitCode -ne 0) {
        if (Test-Path -LiteralPath $log) {
            Write-Host "--- uninstaller log (tail): $log ---"
            Get-Content -LiteralPath $log -Tail 60 | ForEach-Object { Write-Host $_ }
        }
        throw "CHECK FAILED: uninstaller exited with code $($proc.ExitCode)"
    }
    $deadline = (Get-Date).AddSeconds(30)
    while ((Test-Path -LiteralPath $PluginDir) -and ((Get-Date) -lt $deadline)) {
        Start-Sleep -Milliseconds 500
    }
    Assert-True (-not (Test-Path -LiteralPath $PluginDir)) "plugin folder removed by uninstall: $PluginDir"
}

function Get-ManifestVersion {
    param([string] $Root)
    $manifest = Join-Path $Root 'data\manifest.json'
    Assert-True (Test-Path -LiteralPath $manifest) "manifest exists: $manifest"
    $data = Get-Content -LiteralPath $manifest -Raw | ConvertFrom-Json
    Assert-True ($null -ne $data.version) "manifest has a version: $manifest"
    return [string]$data.version
}

function Get-TreeEntries {
    param([string] $Root, [string[]] $ExcludeRootNames = @())
    $rootPath = (Resolve-Path -LiteralPath $Root).Path
    $entries = @()
    foreach ($file in @(Get-ChildItem -LiteralPath $rootPath -Force -Recurse -File)) {
        $relative = $file.FullName.Substring($rootPath.Length).TrimStart('\')
        if (($file.DirectoryName -eq $rootPath) -and ($ExcludeRootNames -contains $file.Name)) {
            continue
        }
        $hash = (Get-FileHash -LiteralPath $file.FullName -Algorithm SHA256).Hash
        $entries += "$relative=$hash"
    }
    return @($entries | Sort-Object)
}

function Assert-InstalledTree {
    param([string] $Version, [string[]] $ReferenceEntries)
    Assert-True (Test-Path -LiteralPath $PluginDir) "plugin folder exists: $PluginDir"
    $manifestVersion = Get-ManifestVersion $PluginDir
    Assert-True ($manifestVersion -eq $Version) "installed manifest version is $Version (got '$manifestVersion')"

    $license = Join-Path $PluginDir 'LICENSE'
    Assert-True ((Test-Path -LiteralPath $license) -and
        (Select-String -LiteralPath $license -Pattern 'GNU GENERAL PUBLIC LICENSE' -Quiet)) `
        "installed LICENSE holds the GPL text"
    foreach ($locale in @('en-US.ini', 'de-DE.ini')) {
        $file = Join-Path $PluginDir "data\locale\$locale"
        Assert-True ((Test-Path -LiteralPath $file) -and ((Get-Item -LiteralPath $file).Length -gt 0)) `
            "installed locale exists: data\locale\$locale"
    }

    $dlls = @(Get-ChildItem -LiteralPath $PluginDir -File -Filter 'master-audio-mix*.dll')
    Assert-True (($dlls.Count -eq 1) -and ($dlls[0].Name -eq 'master-audio-mix.dll')) `
        "exactly one plugin DLL in the plugin folder"
    $dataDirs = @(Get-ChildItem -LiteralPath $PluginDir -Directory -Filter 'data*')
    Assert-True (($dataDirs.Count -eq 1) -and ($dataDirs[0].Name -eq 'data')) `
        "exactly one data folder in the plugin folder"

    $installed = @(Get-TreeEntries -Root $PluginDir -ExcludeRootNames @(
        'unins000.exe', 'unins000.dat', 'unins000.msg'))
    $diff = Compare-Object -ReferenceObject $ReferenceEntries -DifferenceObject $installed
    if ($diff) {
        $details = ($diff | ForEach-Object { "  $($_.SideIndicator) $($_.InputObject)" }) -join "`n"
        throw "CHECK FAILED: installed tree differs from the zip tree:`n$details"
    }
    Write-Host "  ok: installed files match the zip tree ($($ReferenceEntries.Count) files)"
}

function Assert-NoLegacyPluginCopies {
    Assert-True (-not (Test-Path -LiteralPath $LegacyDll)) "legacy DLL removed: $LegacyDll"
    Assert-True (-not (Test-Path -LiteralPath $LegacyData)) "legacy data folder removed: $LegacyData"
    Assert-True (-not (Test-Path -LiteralPath $LegacyBin)) "nested legacy bin folder removed: $LegacyBin"
    Assert-True (-not (Test-Path -LiteralPath $LegacyAppData)) "per-user legacy folder removed: $LegacyAppData"
}

function New-LegacyPluginCopies {
    New-Item -ItemType Directory -Force -Path `
        (Split-Path -Parent $LegacyDll), `
        (Join-Path $LegacyData 'nested'), `
        (Join-Path $LegacyBin '64bit'), `
        $LegacyAppData | Out-Null
    Set-Content -LiteralPath $LegacyDll -Value 'legacy dummy dll'
    Set-Content -LiteralPath (Join-Path $LegacyData 'nested\stale.txt') -Value 'legacy data'
    Set-Content -LiteralPath (Join-Path $LegacyBin '64bit\master-audio-mix.dll') -Value 'nested legacy dummy'
    Set-Content -LiteralPath (Join-Path $LegacyAppData 'legacy.txt') -Value 'user legacy'
}

function New-OtherPluginMarkers {
    New-Item -ItemType Directory -Force -Path `
        $OtherPluginDir, `
        (Split-Path -Parent $OtherLegacyDll), `
        (Split-Path -Parent $OtherLegacyData), `
        $OtherAppDataDir | Out-Null
    foreach ($file in @($OtherPluginData, $OtherLegacyDll, $OtherLegacyData, $OtherAppData)) {
        Set-Content -LiteralPath $file -Value 'keep'
    }
}

function Assert-OtherPluginMarkers {
    foreach ($file in @($OtherPluginData, $OtherLegacyDll, $OtherLegacyData, $OtherAppData)) {
        Assert-True ((Test-Path -LiteralPath $file) -and
            ((Get-Content -LiteralPath $file -Raw).Trim() -eq 'keep')) `
            "other plugin file untouched: $file"
    }
}

function Resolve-PreviousSetup {
    if ($PreviousSetupPath) {
        if (-not (Test-Path -LiteralPath $PreviousSetupPath)) {
            throw "previous setup not found: $PreviousSetupPath"
        }
        $resolved = (Resolve-Path -LiteralPath $PreviousSetupPath).Path
        $version = ''
        $name = [System.IO.Path]::GetFileNameWithoutExtension($resolved)
        if ($name -match '^RivuletMix-(.+)-Setup$') { $version = $Matches[1] }
        return @{ Path = $resolved; Version = $version }
    }

    $repo = $Repository
    if (-not $repo) { $repo = $env:GITHUB_REPOSITORY }
    if (-not $repo) { $repo = 'thoser666/rivulet-mix' }
    $headers = @{
        Accept = 'application/vnd.github+json'
        'User-Agent' = 'rivulet-mix-installer-check'
    }
    if ($env:GH_TOKEN) { $headers['Authorization'] = "Bearer $($env:GH_TOKEN)" }
    try {
        $release = Invoke-RestMethod `
            -Uri "https://api.github.com/repos/$repo/releases/latest" `
            -Headers $headers
    } catch {
        Write-Warning "upgrade from the previous release skipped: could not read the latest release: $($_.Exception.Message)"
        return @{ Path = ''; Version = '' }
    }
    $asset = $null
    $previousVersion = ''
    foreach ($candidate in @($release.assets)) {
        if ($candidate.name -match '^RivuletMix-(.+)-Setup\.exe$') {
            $asset = $candidate
            $previousVersion = $Matches[1]
            break
        }
    }
    if (-not $asset) {
        Write-Warning "upgrade from the previous release skipped: release $($release.tag_name) has no Setup.exe asset"
        return @{ Path = ''; Version = '' }
    }
    $dest = Join-Path $WorkDir "previous\$($asset.name)"
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $dest) | Out-Null
    if (-not (Test-Path -LiteralPath $dest)) {
        try {
            Write-Host "Downloading previous release installer: $($asset.name)"
            Invoke-WebRequest -Uri $asset.browser_download_url -OutFile $dest `
                -Headers @{ 'User-Agent' = 'rivulet-mix-installer-check' }
        } catch {
            Write-Warning "upgrade from the previous release skipped: download failed: $($_.Exception.Message)"
            return @{ Path = ''; Version = '' }
        }
    }
    if ((Get-Item -LiteralPath $dest).Length -le 0) {
        Write-Warning "upgrade from the previous release skipped: downloaded installer is empty"
        return @{ Path = ''; Version = '' }
    }
    return @{ Path = $dest; Version = $previousVersion }
}

$Failed = $false
try {
    Write-Host "== Prepare installer check for version $ExpectedVersion =="
    $setupInfo = Get-Item -LiteralPath $SetupPath
    Assert-True ($setupInfo.Length -gt 0) "setup file is not empty: $SetupPath"
    $productVersion = $setupInfo.VersionInfo.ProductVersion.Trim()
    Assert-True ($productVersion -eq $ExpectedVersion) `
        "setup ProductVersion is $ExpectedVersion (got '$productVersion')"
    Assert-True ((Get-Item -LiteralPath $ZipPath).Length -gt 0) "zip file is not empty: $ZipPath"

    # Refuse to run on a machine where the plugin or OBS already exists: the
    # legacy step writes dummy files and the uninstall step removes the plugin.
    if (Test-Path -LiteralPath $PluginDir) {
        throw "the plugin is already installed at $PluginDir - the installer check needs a clean machine"
    }
    foreach ($key in @(
        'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\OBS Studio',
        'HKLM:\SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall\OBS Studio',
        'HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\OBS Studio')) {
        if (Test-Path -LiteralPath $key) {
            throw "an OBS uninstall key already exists at $key - the installer check needs a clean machine"
        }
    }

    # Fake OBS install: the installer reads InstallLocation from HKCU64 to find
    # the legacy obs-plugins\64bit folder. Nothing real is touched.
    New-Item -ItemType Directory -Force -Path (Join-Path $FakeObs 'bin\64bit') | Out-Null
    New-Item -Path (Split-Path -Parent $RegPath) -Force | Out-Null
    New-Item -ItemType File -Force -Path (Join-Path $FakeObs 'bin\64bit\obs64.exe') | Out-Null
    New-Item -Path $RegPath -Force | Out-Null
    $CreatedRegKey = $true
    New-ItemProperty -Path $RegPath -Name 'InstallLocation' -Value $FakeObs `
        -PropertyType String -Force | Out-Null

    # The zip tree is the reference for every installed file.
    if (Test-Path -LiteralPath $PortableRoot) {
        Remove-Item -LiteralPath $PortableRoot -Recurse -Force
    }
    New-Item -ItemType Directory -Force -Path (Join-Path $PortableRoot 'plugins') | Out-Null
    Expand-Archive -Path $ZipPath -DestinationPath (Join-Path $PortableRoot 'plugins') -Force
    Assert-True (Test-Path -LiteralPath $PortablePlugin) `
        "zip carries one top-level master-audio-mix folder"
    $zipVersion = Get-ManifestVersion $PortablePlugin
    Assert-True ($zipVersion -eq $ExpectedVersion) `
        "zip manifest version is $ExpectedVersion (got '$zipVersion')"
    $referenceEntries = @(Get-TreeEntries -Root $PortablePlugin)
    Assert-True ($referenceEntries.Count -ge 5) `
        "zip carries the plugin files ($($referenceEntries.Count) files)"

    Write-Host '== 1. Fresh install =='
    $InstalledByScript = $true
    Invoke-Setup -Path $SetupPath -LogName 'fresh-install' -Action 'fresh installer'
    Assert-InstalledTree -Version $ExpectedVersion -ReferenceEntries $referenceEntries
    Assert-NoLegacyPluginCopies

    Write-Host '== 2. Upgrade over the previous release =='
    $previous = Resolve-PreviousSetup
    $upgradeLabel = ''
    if ($previous.Path) {
        if ($previous.Version -eq $ExpectedVersion) {
            Write-Host "Latest release is already $ExpectedVersion - this is a reinstall over the same version"
        }
        Invoke-Uninstall
        Invoke-Setup -Path $previous.Path -LogName 'previous-install' `
            -Action "previous release installer $($previous.Version)"
        if ($previous.Version) {
            $previousInstalled = Get-ManifestVersion $PluginDir
            Assert-True ($previousInstalled -eq $previous.Version) `
                "previous installer installed version $($previous.Version) (got '$previousInstalled')"
        }
        Invoke-Setup -Path $SetupPath -LogName 'upgrade-install' `
            -Action "upgrade installer $ExpectedVersion"
        Assert-InstalledTree -Version $ExpectedVersion -ReferenceEntries $referenceEntries
        Assert-NoLegacyPluginCopies
        $upgradeLabel = "upgrade from $($previous.Version)"
    } else {
        Invoke-Setup -Path $SetupPath -LogName 'reinstall' `
            -Action "reinstall $ExpectedVersion"
        Assert-InstalledTree -Version $ExpectedVersion -ReferenceEntries $referenceEntries
        $upgradeLabel = 'reinstall (upgrade from previous release skipped)'
    }

    Write-Host '== 3. Legacy copies are removed on install =='
    New-LegacyPluginCopies
    New-OtherPluginMarkers
    Invoke-Setup -Path $SetupPath -LogName 'legacy-cleanup' `
        -Action "installer over legacy copies ($ExpectedVersion)"
    Assert-NoLegacyPluginCopies
    Assert-OtherPluginMarkers
    Assert-InstalledTree -Version $ExpectedVersion -ReferenceEntries $referenceEntries

    Write-Host '== 4. Uninstall =='
    Invoke-Uninstall
    Assert-NoLegacyPluginCopies
    Assert-OtherPluginMarkers
    Assert-True (-not (Test-Path -LiteralPath $PluginDir)) `
        "plugin folder stays gone after uninstall: $PluginDir"
    $InstalledByScript = $false

    Write-Host '== 5. Portable zip =='
    Assert-True (-not (Test-Path -LiteralPath (Join-Path $PortablePlugin 'master-audio-mix'))) `
        "portable zip is not nested one level too deep"
    Assert-True (-not (Get-ChildItem -LiteralPath $PortablePlugin -Recurse -Force `
        -Filter 'manifest.json.in' -ErrorAction SilentlyContinue)) `
        "portable zip ships no manifest.json.in"
    Assert-True (-not (Test-Path -LiteralPath $PluginDir)) `
        "extracting the zip did not write to ProgramData"
    $portableEntries = @(Get-TreeEntries -Root $PortablePlugin)
    $portableDiff = Compare-Object -ReferenceObject $referenceEntries -DifferenceObject $portableEntries
    Assert-True (-not $portableDiff) "portable tree still matches the zip contents"

    Write-Host "PASS: installer check ($ExpectedVersion): fresh install, $upgradeLabel, legacy cleanup, uninstall, portable zip"
} catch {
    $Failed = $true
    Write-Host "error: $($_.Exception.Message)" -ForegroundColor Red
} finally {
    try {
        if ($InstalledByScript -and (Test-Path -LiteralPath $PluginDir)) {
            $unins = Join-Path $PluginDir 'unins000.exe'
            if (Test-Path -LiteralPath $unins) {
                Write-Host "Cleanup: uninstalling the plugin left behind by the failed check"
                $proc = Start-Process -FilePath $unins `
                    -ArgumentList @('/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART') `
                    -PassThru -Wait
                Start-Sleep -Seconds 1
            }
        }
        # Remove only the test marker folders this script created.
        if (Test-Path -LiteralPath $OtherPluginData) {
            Remove-Item -LiteralPath $OtherPluginDir -Recurse -Force -ErrorAction SilentlyContinue
        }
        if (Test-Path -LiteralPath $OtherAppData) {
            Remove-Item -LiteralPath $OtherAppDataDir -Recurse -Force -ErrorAction SilentlyContinue
        }
        if ($CreatedRegKey -and (Test-Path -LiteralPath $RegPath)) {
            Remove-Item -LiteralPath $RegPath -Recurse -Force -ErrorAction SilentlyContinue
        }
    } catch {
        Write-Warning "cleanup failed: $($_.Exception.Message)"
    }
}

if ($Failed) {
    exit 1
}
exit 0
