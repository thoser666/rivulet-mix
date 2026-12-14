# Writes the CycloneDX SBOM that ships with a release.
#
# The question it has to answer: "a CVE was published for one of the libraries
# this module uses - is the release affected?" For that it names the build
# inputs a release actually depends on, not every file in the repository:
#
#   obs-studio  - the SDK the Windows module is built and linked against
#   obs-deps    - the prebuilt Windows dependencies of that SDK (Qt 6, FFmpeg
#                 and SIMDe are inside this release, so a CVE in one of them is
#                 looked up in that release's file list)
#
# plus the released files with their SHA-256. The Linux module links against the
# obs-studio and libpulse of the pinned docker/ image; that image is named in
# docs/RELEASE.md and the job prints the OBS version it found.
#
# Not a scanner: this does not read the DLL's import table for library versions.
# It records what the build was told to use, which is what the workflow knows.

[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string] $Version,
    [Parameter(Mandatory = $true)][string] $Tag,
    [Parameter(Mandatory = $true)][string] $Commit,
    [Parameter(Mandatory = $true)][string] $ObsStudio,
    [Parameter(Mandatory = $true)][string] $ObsDeps,
    [Parameter(Mandatory = $true)][string] $ReleaseDir,
    [Parameter(Mandatory = $true)][string] $Out
)

$ErrorActionPreference = 'Stop'

function Get-Component { # file name, description
    param([string] $FileName, [string] $Description)
    $path = Join-Path $ReleaseDir $FileName
    if (-not (Test-Path -LiteralPath $path)) {
        throw "missing release file: $path"
    }
    $hash = (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash.ToLowerInvariant()
    return [ordered]@{
        type         = 'file'
        'bom-ref'    = "urn:rivulet-mix:file:$FileName"
        name         = $FileName
        description  = $Description
        hashes       = @([ordered]@{ alg = 'SHA-256'; content = $hash })
        properties   = @([ordered]@{ name = 'rivulet-mix:release-file'; value = $FileName })
    }
}

$bom = [ordered]@{
    bomFormat   = 'CycloneDX'
    specVersion = '1.6'
    version     = 1
    metadata    = [ordered]@{
        timestamp = (Get-Date).ToUniversalTime().ToString('yyyy-MM-ddTHH:mm:ssZ')
        tools     = @([ordered]@{
                vendor  = 'Rivulet Mix'
                name    = 'write-sbom.ps1'
                version = '1'
            })
        component = [ordered]@{
            type       = 'application'
            'bom-ref'  = "pkg:github/thoser666/rivulet-mix@$Tag"
            name       = 'master-audio-mix'
            version    = $Version
            purl       = "pkg:github/thoser666/rivulet-mix@$Tag"
            licenses   = @([ordered]@{ license = [ordered]@{ id = 'GPL-2.0-or-later' } })
            properties = @(
                [ordered]@{ name = 'rivulet-mix:commit'; value = $Commit },
                [ordered]@{ name = 'rivulet-mix:tag'; value = $Tag },
                [ordered]@{
                    name  = 'rivulet-mix:scope'
                    value = "Windows module: built against obs-studio $ObsStudio and obs-deps $ObsDeps. Linux module: linked against the obs-studio and libpulse of the pinned docker/ image."
                }
            )
        }
    }
    components  = @(
        [ordered]@{
            type        = 'framework'
            'bom-ref'   = "pkg:github/obsproject/obs-studio@$ObsStudio"
            name        = 'obs-studio'
            version     = $ObsStudio
            purl        = "pkg:github/obsproject/obs-studio@$ObsStudio"
            scope       = 'required'
            description = 'OBS SDK (libobs and obs-frontend-api) the Windows module is built and linked against.'
        },
        [ordered]@{
            type        = 'framework'
            'bom-ref'   = "pkg:github/obsproject/obs-deps@$ObsDeps"
            name        = 'obs-deps'
            version     = $ObsDeps
            purl        = "pkg:github/obsproject/obs-deps@$ObsDeps"
            scope       = 'required'
            description = 'Prebuilt Windows dependencies of that OBS SDK. Qt 6, FFmpeg and SIMDe ship inside this release, so a CVE in one of them is looked up in that release.'
        },
        (Get-Component "RivuletMix-$Version-Setup.exe" 'Windows installer for OBS 33.'),
        (Get-Component "master-audio-mix-$Version-windows-x64.zip" 'Windows plugin folder (DLL, LICENSE, locales).'),
        (Get-Component "echo-scan-$Version-windows-x64.exe" 'echo-scan, the tool that measures a late copy of the audio in a recording. Standalone, not part of the plugin.'),
        (Get-Component "master-audio-mix-$Version-linux-x86_64.tar.gz" 'Linux plugin folder.')
    )
}

$json = $bom | ConvertTo-Json -Depth 10
# One line ending, no BOM, and a trailing newline: diffable and readable by jq.
$json = ($json -replace "`r`n", "`n") + "`n"
[System.IO.File]::WriteAllText((Join-Path (Get-Location) $Out), $json,
    (New-Object System.Text.UTF8Encoding $false))
Write-Host "SBOM: $Out ($($json.Length) characters, $($bom.components.Count) components)"
