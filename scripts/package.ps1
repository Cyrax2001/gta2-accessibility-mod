<#
.SYNOPSIS
    Packages a ready-to-install release ZIP for GTA 2 Accessibility Mod.
.DESCRIPTION
    Includes build\dplayx.dll, English & Spanish user guides, and any optional
    32-bit redistributables placed in .\redist\ (e.g., Tolk.dll,
    nvdaControllerClient32.dll, SAAPI32.dll, dolapi32.dll, dgVoodoo 2 DLLs).
#>
[CmdletBinding()]
param(
    [string]$BuildDir  = "",
    [string]$RedistDir = "",
    [string]$OutZip    = ""
)

$ErrorActionPreference = "Stop"
Add-Type -AssemblyName System.IO.Compression
Add-Type -AssemblyName System.IO.Compression.FileSystem

$repoRoot = Split-Path -Parent $PSScriptRoot
if ([string]::IsNullOrWhiteSpace($BuildDir))  { $BuildDir  = Join-Path $repoRoot "build" }
if ([string]::IsNullOrWhiteSpace($RedistDir)) { $RedistDir = Join-Path $repoRoot "redist" }
if ([string]::IsNullOrWhiteSpace($OutZip))    { $OutZip    = Join-Path $repoRoot "dist\GTA2_Accessibility_Mod.zip" }
elseif (-not [System.IO.Path]::IsPathRooted($OutZip)) { $OutZip = Join-Path (Get-Location).Path $OutZip }

$dllPath = Join-Path $BuildDir "dplayx.dll"
if (-not (Test-Path $dllPath)) {
    throw "dplayx.dll not found at $dllPath. Run scripts\build.ps1 first."
}

New-Item -ItemType Directory -Path (Split-Path -Parent $OutZip) -Force | Out-Null
$stageDir = Join-Path $env:TEMP ("gta2_stage_" + [Guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Path $stageDir -Force | Out-Null

try {
    Copy-Item $dllPath (Join-Path $stageDir "dplayx.dll") -Force
    Copy-Item (Join-Path $repoRoot "docs\CONTROLS.md")  (Join-Path $stageDir "README_EN.txt") -Force
    Copy-Item (Join-Path $repoRoot "docs\CONTROLES.md") (Join-Path $stageDir "LEEME.txt") -Force
    Copy-Item (Join-Path $repoRoot "CHANGELOG.md")      (Join-Path $stageDir "CHANGELOG.md") -Force
    Copy-Item (Join-Path $repoRoot "LICENSE")           (Join-Path $stageDir "LICENSE.txt") -Force
    $tpLic = Join-Path $repoRoot "THIRD_PARTY_LICENSES.md"
    if (Test-Path $tpLic) {
        Copy-Item $tpLic (Join-Path $stageDir "THIRD_PARTY_LICENSES.md") -Force
    }

    if (Test-Path $RedistDir) {
        Get-ChildItem $RedistDir -File | ForEach-Object {
            Copy-Item $_.FullName (Join-Path $stageDir $_.Name) -Force
        }
    }

    if (Test-Path $OutZip) { Remove-Item $OutZip -Force }
    [System.IO.Compression.ZipFile]::CreateFromDirectory(
        $stageDir, $OutZip, [System.IO.Compression.CompressionLevel]::Optimal, $false
    )

    $fi = Get-Item $OutZip
    Write-Host "PACKAGED: $($fi.FullName) ($($fi.Length) bytes)"
} finally {
    if (Test-Path $stageDir) { Remove-Item $stageDir -Recurse -Force }
}
