<#
.SYNOPSIS
    Build the portable Windows ZIP for Guidance.

.DESCRIPTION
    Copies the given Guidance executable into a clean staging
    directory, re-runs windeployqt there (so test binaries and PDBs
    from the build tree never reach the package; unused generic touch
    plugin, Mesa software OpenGL and D3D/DXC compilers are skipped),
    adds the ICU runtime DLLs, the Microsoft.VC143.CRT redistributable
    and the license/notice bundle listed in packaging/license-files.txt, and
    archives the staging directory as
    Guidance-<Version>-windows-x64.zip in OutputDir.

    7-Zip is used when found (CI passes -SevenZipPath explicitly);
    otherwise the script falls back to Compress-Archive so a local
    dry run works without extra tools.

.PARAMETER Executable
    Path to the built Guidance.exe (build\Release\Guidance.exe on
    the multi-config CI generator, build\Guidance.exe with Ninja).
.PARAMETER QtDir
    Qt install directory containing bin\windeployqt.exe.
.PARAMETER IcuBinDir
    Directory containing the icu*.dll runtime libraries.
.PARAMETER Version
    Package version string, e.g. a tag name or dev-<short sha>.
    Only [A-Za-z0-9._-] is accepted: the version becomes part of
    the staging directory and ZIP names, and Git tags may
    contain '/' path separators.
.PARAMETER OutputDir
    Directory the ZIP is written to. Defaults to .\dist.
.PARAMETER StageRoot
    Parent directory for the clean staging folder. Defaults to
    the system temporary directory.
.PARAMETER SevenZipPath
    Explicit path to 7z.exe. When given it must exist (CI does
    this); when omitted 7-Zip is auto-detected and
    Compress-Archive is the fallback.
.PARAMETER VcRedistDir
    Explicit Microsoft.VC143.CRT directory. When omitted it is
    located under the Visual Studio installation (via vswhere).
.PARAMETER VsRoot
    Visual Studio installation root override for the CRT search.
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [string]$Executable,
    [Parameter(Mandatory = $true)]
    [string]$QtDir,
    [Parameter(Mandatory = $true)]
    [string]$IcuBinDir,
    [Parameter(Mandatory = $true)]
    [string]$Version,
    [string]$OutputDir = "dist",
    [string]$StageRoot = "",
    [string]$SevenZipPath = "",
    [string]$VcRedistDir = "",
    [string]$VsRoot = ""
)
$ErrorActionPreference = "Stop"

if ($Version -notmatch '^[A-Za-z0-9._-]+$') {
    throw "Invalid version '$Version': only [A-Za-z0-9._-] are allowed (no path separators)"
}

function Resolve-MaybeRelativePath([string]$Path) {
    if ([System.IO.Path]::IsPathRooted($Path)) { return $Path }
    return (Join-Path (Get-Location).Path $Path)
}

if (-not (Test-Path -LiteralPath $Executable -PathType Leaf)) {
    throw "Executable not found: $Executable"
}
$windeployqt = Join-Path $QtDir "bin\windeployqt.exe"
if (-not (Test-Path -LiteralPath $windeployqt -PathType Leaf)) {
    throw "windeployqt.exe not found: $windeployqt"
}
if (-not (Test-Path -LiteralPath $IcuBinDir -PathType Container)) {
    throw "ICU runtime directory not found: $IcuBinDir"
}
$icuDlls = @(Get-ChildItem -LiteralPath $IcuBinDir -Filter "icu*.dll" -File)
if ($icuDlls.Count -eq 0) {
    throw "ICU runtime DLLs not found in $IcuBinDir"
}

if ([string]::IsNullOrWhiteSpace($VcRedistDir)) {
    if ([string]::IsNullOrWhiteSpace($VsRoot)) {
        $vswhere = Join-Path "${env:ProgramFiles(x86)}" `
            "Microsoft Visual Studio\Installer\vswhere.exe"
        if (-not (Test-Path -LiteralPath $vswhere -PathType Leaf)) {
            throw "vswhere.exe not found: $vswhere (pass -VcRedistDir to override)"
        }
        $VsRoot = & $vswhere -latest -products * `
            -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 `
            -property installationPath
        if (-not $VsRoot) { throw "Visual Studio C++ tools not found via vswhere" }
    }
    $VcRedistDir = Get-ChildItem (Join-Path $VsRoot "VC\Redist\MSVC") -Directory `
        -ErrorAction Stop |
        Sort-Object Name -Descending |
        ForEach-Object { Join-Path $_.FullName "x64\Microsoft.VC143.CRT" } |
        Where-Object { Test-Path -LiteralPath $_ } |
        Select-Object -First 1
    if (-not $VcRedistDir) {
        throw "MSVC runtime redistributable directory not found under $VsRoot"
    }
}
$crtDlls = @(Get-ChildItem -LiteralPath $VcRedistDir -Filter "*.dll" -File)
if ($crtDlls.Count -eq 0) {
    throw "MSVC runtime DLLs not found in $VcRedistDir"
}
foreach ($required in @("vcruntime140.dll", "msvcp140.dll")) {
    if (-not (Test-Path -LiteralPath (Join-Path $VcRedistDir $required))) {
        throw "Expected VC143 CRT DLL missing: $required in $VcRedistDir"
    }
}

$workspace = Split-Path -Parent $PSScriptRoot
$licenseManifest = Join-Path $PSScriptRoot "license-files.txt"
if (-not (Test-Path -LiteralPath $licenseManifest -PathType Leaf)) {
    throw "License manifest not found: $licenseManifest"
}
$licenseFiles = @(
    Get-Content -LiteralPath $licenseManifest |
        ForEach-Object { $_.Trim() } |
        Where-Object { $_ -and -not $_.StartsWith("#") }
)
if ($licenseFiles.Count -eq 0) {
    throw "License manifest is empty: $licenseManifest"
}
foreach ($relative in $licenseFiles) {
    if ($relative.StartsWith("/") -or $relative.StartsWith("\") -or
        $relative -match '(^|[\\/])\.\.([\\/]|$)') {
        throw "Invalid license manifest path: $relative"
    }
    $licenseSource = Join-Path $workspace ($relative -replace '/', '\')
    if (-not (Test-Path -LiteralPath $licenseSource -PathType Leaf)) {
        throw "License file not found: $relative ($licenseSource)"
    }
    if ((Get-Item -LiteralPath $licenseSource).Length -eq 0) {
        throw "License file is empty: $relative"
    }
}

if ([string]::IsNullOrWhiteSpace($StageRoot)) {
    $StageRoot = [System.IO.Path]::GetTempPath()
}
$stageName = "Guidance-$Version-windows-x64"
$stage = Join-Path $StageRoot $stageName
if (Test-Path -LiteralPath $stage) { Remove-Item -Recurse -Force $stage }
New-Item -ItemType Directory -Path $stage | Out-Null
Copy-Item -LiteralPath $Executable -Destination (Join-Path $stage "Guidance.exe") `
    -Force

& $windeployqt --release --no-translations --no-opengl-sw `
    --no-system-d3d-compiler --no-system-dxc-compiler `
    --skip-plugin-types generic (Join-Path $stage "Guidance.exe")
if ($LASTEXITCODE -ne 0) { throw "windeployqt failed with exit code $LASTEXITCODE" }

$icuDlls | Copy-Item -Destination $stage
if (@(Get-ChildItem -LiteralPath $stage -Filter "icu*.dll" -File).Count -eq 0) {
    throw "ICU DLLs missing from staging directory $stage after copy"
}
$crtDlls | Copy-Item -Destination $stage
foreach ($required in @("vcruntime140.dll", "msvcp140.dll")) {
    if (-not (Test-Path -LiteralPath (Join-Path $stage $required))) {
        throw "Expected VC143 CRT DLL missing from staging directory: $required"
    }
}

$licenseRoot = Join-Path $stage "licenses"
foreach ($relative in $licenseFiles) {
    $normalized = $relative -replace '/', '\'
    $licenseSource = Join-Path $workspace $normalized
    $licenseDestination = Join-Path $licenseRoot $normalized
    New-Item -ItemType Directory -Path (Split-Path -Parent $licenseDestination) `
        -Force | Out-Null
    Copy-Item -LiteralPath $licenseSource -Destination $licenseDestination -Force
    if (-not (Test-Path -LiteralPath $licenseDestination -PathType Leaf) -or
        (Get-Item -LiteralPath $licenseDestination).Length -eq 0) {
        throw "License file missing from staging directory: $relative"
    }
}

$resolvedOutputDir = Resolve-MaybeRelativePath $OutputDir
New-Item -ItemType Directory -Path $resolvedOutputDir -Force | Out-Null
$zip = Join-Path $resolvedOutputDir "$stageName.zip"
if (Test-Path -LiteralPath $zip) { Remove-Item -Force $zip }

$sevenZip = ""
if (-not [string]::IsNullOrWhiteSpace($SevenZipPath)) {
    if (-not (Test-Path -LiteralPath $SevenZipPath -PathType Leaf)) {
        throw "7-Zip not found: $SevenZipPath"
    }
    $sevenZip = $SevenZipPath
} else {
    $candidate = Join-Path $env:ProgramFiles "7-Zip\7z.exe"
    if (Test-Path -LiteralPath $candidate -PathType Leaf) {
        $sevenZip = $candidate
    } elseif ($cmd = Get-Command "7z.exe" -ErrorAction SilentlyContinue) {
        $sevenZip = $cmd.Source
    }
}

if ($sevenZip) {
    Push-Location $StageRoot
    try {
        & $sevenZip a -tzip $zip $stageName | Out-Host
        if ($LASTEXITCODE -ne 0) { throw "7-Zip failed with exit code $LASTEXITCODE" }
    } finally {
        Pop-Location
    }
} else {
    Write-Host "7-Zip not found; falling back to Compress-Archive"
    Compress-Archive -Path $stage -DestinationPath $zip -CompressionLevel Optimal
}
if (-not (Test-Path -LiteralPath $zip -PathType Leaf)) {
    throw "Package ZIP was not created: $zip"
}
Write-Host "Packaged $zip"
