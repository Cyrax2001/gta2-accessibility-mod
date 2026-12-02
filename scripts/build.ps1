<#
.SYNOPSIS
    Builds the 32-bit dplayx.dll accessibility proxy for Grand Theft Auto 2 (v9.60).
.DESCRIPTION
    Automatically detects either:
      1) clang-cl + xwin-x86 SDK (via -XwinPath, .\deps\xwin-x86, or ..\deps\xwin-x86), OR
      2) Standard Visual Studio x86 MSVC (cl.exe / link.exe) or clang-cl + Windows SDK.
.PARAMETER OutputDir
    Directory where dplayx.dll and intermediate .obj files are written (default: .\build).
.PARAMETER XwinPath
    Optional path to an xwin-x86 CRT/SDK sysroot.
.PARAMETER StrictWarnings
    Enable extra strict clang-cl warnings (-Wunused -Wunreachable-code -Wshadow).
#>
[CmdletBinding()]
param(
    [string]$OutputDir = "",
    [string]$XwinPath  = "",
    [switch]$StrictWarnings = $true
)

$ErrorActionPreference = "Stop"

$repoRoot = Split-Path -Parent $PSScriptRoot
if ([string]::IsNullOrWhiteSpace($OutputDir)) {
    $OutputDir = Join-Path $repoRoot "build"
}
$objDir = Join-Path $OutputDir "obj"
New-Item -ItemType Directory -Path $objDir -Force | Out-Null

$sources = @(
    "src\gta2_access.cpp",
    "src\i18n.cpp",
    "src\logger.cpp",
    "src\audio_cues.cpp",
    "src\scanner.cpp",
    "src\autowalk.cpp",
    "src\autodrive.cpp",
    "src\autoaim.cpp",
    "src\buffers.cpp"
)

$defFile = Join-Path $repoRoot "src\dplayx.def"
$outDll  = Join-Path $OutputDir "dplayx.dll"

# Locate clang-cl / lld-link if available
$clangCl = (Get-Command clang-cl -ErrorAction SilentlyContinue | Select-Object -ExpandProperty Source -First 1)
if (-not $clangCl) {
    foreach ($cand in @(
        "$env:LOCALAPPDATA\Programs\LLVM\bin\clang-cl.exe",
        "C:\Program Files\LLVM\bin\clang-cl.exe"
    )) {
        if (Test-Path $cand) { $clangCl = $cand; break }
    }
}
$lldLink = $null
if ($clangCl) {
    $candLink = Join-Path (Split-Path -Parent $clangCl) "lld-link.exe"
    if (Test-Path $candLink) { $lldLink = $candLink }
}

# Locate xwin-x86 if present
if ([string]::IsNullOrWhiteSpace($XwinPath)) {
    foreach ($cand in @(
        (Join-Path $repoRoot "deps\xwin-x86"),
        (Join-Path (Split-Path -Parent $repoRoot) "deps\xwin-x86")
    )) {
        if (Test-Path (Join-Path $cand "crt\include")) {
            $XwinPath = (Resolve-Path $cand).Path
            break
        }
    }
}

$objs = @()

if ($clangCl -and $lldLink -and (-not [string]::IsNullOrWhiteSpace($XwinPath))) {
    Write-Host "Toolchain: clang-cl + lld-link + xwin ($XwinPath)"
    $incs = @(
        "/imsvc", "$XwinPath\crt\include",
        "/imsvc", "$XwinPath\sdk\include\ucrt",
        "/imsvc", "$XwinPath\sdk\include\um",
        "/imsvc", "$XwinPath\sdk\include\shared"
    )
    $libPaths = @(
        "/libpath:$XwinPath\crt\lib\x86",
        "/libpath:$XwinPath\sdk\lib\ucrt\x86",
        "/libpath:$XwinPath\sdk\lib\um\x86"
    )
    $warnFlags = @("/W3")
    if ($StrictWarnings) {
        $warnFlags += @("-Wunused", "-Wunreachable-code", "-Wshadow")
    }

    foreach ($rel in $sources) {
        $src = Join-Path $repoRoot $rel
        $obj = Join-Path $objDir ([System.IO.Path]::GetFileNameWithoutExtension($rel) + ".obj")
        $objs += $obj
        Write-Host "  CC  $rel"
        & $clangCl -m32 /nologo /O2 /MT /EHsc /std:c++17 @warnFlags /DWIN32 /DNOMINMAX /D_CRT_SECURE_NO_WARNINGS /c @incs $src "/Fo$obj"
        if ($LASTEXITCODE -ne 0) { throw "Compile failed: $rel" }
    }

    Write-Host "  LD  $outDll"
    & $lldLink /nologo /machine:x86 /dll @libPaths "/def:$defFile" @objs kernel32.lib user32.lib advapi32.lib winmm.lib "/out:$outDll"
    if ($LASTEXITCODE -ne 0) { throw "Link failed" }
} else {
    # Fallback to MSVC cl.exe + link.exe (e.g. VS x86 Developer Command Prompt / GitHub Actions)
    $cl = (Get-Command cl.exe -ErrorAction SilentlyContinue | Select-Object -ExpandProperty Source -First 1)
    $lk = (Get-Command link.exe -ErrorAction SilentlyContinue | Select-Object -ExpandProperty Source -First 1)
    if (-not $cl -or -not $lk) {
        throw "No supported 32-bit toolchain found. Install LLVM + xwin-x86 or run from an x86 Visual Studio Developer Prompt."
    }
    Write-Host "Toolchain: MSVC cl.exe + link.exe"
    foreach ($rel in $sources) {
        $src = Join-Path $repoRoot $rel
        $obj = Join-Path $objDir ([System.IO.Path]::GetFileNameWithoutExtension($rel) + ".obj")
        $objs += $obj
        Write-Host "  CC  $rel"
        & $cl /nologo /O2 /MT /EHsc /std:c++17 /W3 /DWIN32 /DNOMINMAX /D_CRT_SECURE_NO_WARNINGS /c $src "/Fo$obj"
        if ($LASTEXITCODE -ne 0) { throw "Compile failed: $rel" }
    }

    Write-Host "  LD  $outDll"
    & $lk /nologo /MACHINE:X86 /DLL "/DEF:$defFile" @objs kernel32.lib user32.lib advapi32.lib winmm.lib "/OUT:$outDll"
    if ($LASTEXITCODE -ne 0) { throw "Link failed" }
}

$fi = Get-Item $outDll
Write-Host "SUCCESS: Built $($fi.FullName) ($($fi.Length) bytes)"
