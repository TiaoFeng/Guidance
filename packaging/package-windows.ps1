<#
.SYNOPSIS
    Build the portable Windows ZIP for Guidance.

.DESCRIPTION
    Copies the given Guidance executable into a clean staging
    directory, re-runs windeployqt there (so test binaries and PDBs
    from the build tree never reach the package; unused generic touch
    plugin, Mesa software OpenGL and D3D/DXC compilers are skipped,
    while the offscreen platform plugin is kept for the smoke test),
    adds the Microsoft.VC143.CRT redistributable and the
    license/notice bundle listed in packaging/license-files.txt,
    verifies every staged PE import is present in staging or System32,
    starts Guidance.exe offscreen in an isolated home to prove the
    runtime loads, and archives the staging directory as
    Guidance-<Version>-windows-x64.zip in OutputDir.

    7-Zip is used when found (CI passes -SevenZipPath explicitly);
    otherwise the script falls back to Compress-Archive so a local
    dry run works without extra tools.

.PARAMETER Executable
    Path to the built Guidance.exe (build\Release\Guidance.exe on
    the multi-config CI generator, build\Guidance.exe with Ninja).
.PARAMETER QtDir
    Qt install directory containing bin\windeployqt.exe.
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
    Visual Studio installation root override for the CRT search and
    dumpbin.exe lookup.
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [string]$Executable,
    [Parameter(Mandatory = $true)]
    [string]$QtDir,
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

function Find-Dumpbin([string]$VsRoot) {
    $roots = @()
    if (-not [string]::IsNullOrWhiteSpace($VsRoot)) {
        $roots += $VsRoot
    } else {
        $vswhere = Join-Path "${env:ProgramFiles(x86)}" `
            "Microsoft Visual Studio\Installer\vswhere.exe"
        if (Test-Path -LiteralPath $vswhere -PathType Leaf) {
            $found = & $vswhere -latest -products * `
                -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 `
                -property installationPath
            if ($found) { $roots += $found }
        }
    }
    $cmd = Get-Command "dumpbin.exe" -ErrorAction SilentlyContinue
    if ($cmd) { return $cmd.Source }
    foreach ($root in $roots) {
        $msvcRoot = Join-Path $root "VC\Tools\MSVC"
        if (-not (Test-Path -LiteralPath $msvcRoot -PathType Container)) { continue }
        $tool = Get-ChildItem -LiteralPath $msvcRoot -Directory |
            Sort-Object Name -Descending |
            ForEach-Object {
                $host64 = Join-Path $_.FullName "bin\Hostx64\x64\dumpbin.exe"
                $host32 = Join-Path $_.FullName "bin\Hostx86\x64\dumpbin.exe"
                if (Test-Path -LiteralPath $host64 -PathType Leaf) { $host64 }
                elseif (Test-Path -LiteralPath $host32 -PathType Leaf) { $host32 }
            } | Select-Object -First 1
        if ($tool) { return $tool }
    }
    throw "dumpbin.exe not found (pass -VsRoot or run from a Visual Studio developer prompt)"
}

function Get-PeDependencies([string[]]$Lines) {
    $result = New-Object 'System.Collections.Generic.List[string]'
    $inDeps = $false
    foreach ($raw in $Lines) {
        $line = $raw.ToString().Trim()
        if ($line -match '^Image has the following (delay load )?dependencies:$') {
            $inDeps = $true
            continue
        }
        if (-not $inDeps) { continue }
        if ($line -eq '') { continue }
        if ($line -eq 'Summary' -or $line -match '^File Type:') {
            $inDeps = $false
            continue
        }
        if ($line -match '^[^\s]+\.dll$') {
            $result.Add($line)
            continue
        }
        $inDeps = $false
    }
    return $result
}

function Assert-StagingDependencies([string]$Stage, [string]$VsRoot) {
    $dumpbin = Find-Dumpbin $VsRoot
    # API-set forwarders (api-ms-win-crt-*.dll and friends) live in
    # System32 on some Windows versions and in System32\downlevel on others.
    $systemDirs = @(
        (Join-Path $env:SystemRoot "System32"),
        (Join-Path $env:SystemRoot "System32\downlevel")
    )
    $files = @(Get-ChildItem -LiteralPath $Stage -Recurse -File |
        Where-Object { $_.Extension -ieq ".exe" -or $_.Extension -ieq ".dll" })
    if ($files.Count -eq 0) {
        throw "No PE files found in staging directory: $Stage"
    }
    $stagedNames = New-Object 'System.Collections.Generic.HashSet[string]' `
        ([System.StringComparer]::OrdinalIgnoreCase)
    foreach ($file in $files) { [void]$stagedNames.Add($file.Name) }

    $missing = New-Object 'System.Collections.Generic.List[string]'
    foreach ($file in $files) {
        $output = @(& $dumpbin /nologo /dependents $file.FullName 2>&1 |
            ForEach-Object { $_.ToString() })
        if ($LASTEXITCODE -ne 0) {
            throw "dumpbin failed for $($file.FullName) (exit $LASTEXITCODE):`n$($output -join "`n")"
        }
        foreach ($dep in (Get-PeDependencies $output)) {
            if ($stagedNames.Contains($dep)) { continue }
            # API-set contracts are resolved by the Windows loader through
            # the OS schema, not as physical files in System32.
            if ($dep -match '^(api|ext)-ms-win-') { continue }
            $isSystem = $false
            foreach ($dir in $systemDirs) {
                if (Test-Path -LiteralPath (Join-Path $dir $dep) -PathType Leaf) {
                    $isSystem = $true
                    break
                }
            }
            if ($isSystem) { continue }
            $missing.Add("$($file.Name) -> $dep")
        }
    }
    if ($missing.Count -gt 0) {
        throw "Staging dependency check failed:`n  - $($missing -join "`n  - ")"
    }
    Write-Host "Verified $($files.Count) staged PE files; all dependencies are staged or system DLLs."
}

function Invoke-StagingSmokeTest([string]$Stage, [string]$StageRoot) {
    $smokeHome = Join-Path $StageRoot "guidance-smoke-home"
    if (Test-Path -LiteralPath $smokeHome) {
        Remove-Item -Recurse -Force -LiteralPath $smokeHome
    }
    New-Item -ItemType Directory -Path $smokeHome -Force | Out-Null
    foreach ($sub in @("AppData\Roaming", "AppData\Local", "Temp")) {
        New-Item -ItemType Directory -Path (Join-Path $smokeHome $sub) -Force |
            Out-Null
    }
    $proc = $null
    try {
        $psi = New-Object System.Diagnostics.ProcessStartInfo
        $psi.FileName = Join-Path $Stage "Guidance.exe"
        $psi.WorkingDirectory = $Stage
        $psi.UseShellExecute = $false
        $psi.CreateNoWindow = $true
        $psi.RedirectStandardOutput = $true
        $psi.RedirectStandardError = $true
        $psi.EnvironmentVariables["QT_QPA_PLATFORM"] = "offscreen"
        $psi.EnvironmentVariables["QT_PLUGIN_PATH"] = $Stage
        $psi.EnvironmentVariables["PATH"] = "$Stage;$env:PATH"
        $psi.EnvironmentVariables["USERPROFILE"] = $smokeHome
        $psi.EnvironmentVariables["HOME"] = $smokeHome
        $psi.EnvironmentVariables["APPDATA"] = Join-Path $smokeHome "AppData\Roaming"
        $psi.EnvironmentVariables["LOCALAPPDATA"] = Join-Path $smokeHome "AppData\Local"
        $psi.EnvironmentVariables["TEMP"] = Join-Path $smokeHome "Temp"
        $psi.EnvironmentVariables["TMP"] = Join-Path $smokeHome "Temp"
        try {
            $proc = [System.Diagnostics.Process]::Start($psi)
        } catch {
            throw "Guidance.exe failed to start during the staging smoke test: $($_.Exception.Message)"
        }
        if ($proc.WaitForExit(8000)) {
            $stdout = $proc.StandardOutput.ReadToEnd()
            $stderr = $proc.StandardError.ReadToEnd()
            throw "Guidance.exe exited during the staging smoke test (exit code $($proc.ExitCode)).`n$stdout`n$stderr"
        }
    } finally {
        if ($proc) {
            if (-not $proc.HasExited) {
                try { $proc.Kill() } catch {}
                try { [void]$proc.WaitForExit(5000) } catch {}
            }
            $proc.Dispose()
        }
        if (Test-Path -LiteralPath $smokeHome) {
            Remove-Item -Recurse -Force -LiteralPath $smokeHome -ErrorAction SilentlyContinue
        }
    }
    Write-Host "Staging smoke test passed (Guidance.exe stayed running offscreen)."
}

if (-not (Test-Path -LiteralPath $Executable -PathType Leaf)) {
    throw "Executable not found: $Executable"
}
$windeployqt = Join-Path $QtDir "bin\windeployqt.exe"
if (-not (Test-Path -LiteralPath $windeployqt -PathType Leaf)) {
    throw "windeployqt.exe not found: $windeployqt"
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
    --skip-plugin-types generic --include-plugins qoffscreen `
    (Join-Path $stage "Guidance.exe")
if ($LASTEXITCODE -ne 0) { throw "windeployqt failed with exit code $LASTEXITCODE" }

$crtDlls | Copy-Item -Destination $stage
foreach ($required in @("vcruntime140.dll", "msvcp140.dll")) {
    if (-not (Test-Path -LiteralPath (Join-Path $stage $required))) {
        throw "Expected VC143 CRT DLL missing from staging directory: $required"
    }
}
# Formula preview links Qt6::Qml (QJSEngine); Qt6Qml in turn imports
# Qt6Network. A portable package without them cannot start.
foreach ($required in @("Qt6Qml.dll", "Qt6Network.dll")) {
    if (-not (Test-Path -LiteralPath (Join-Path $stage $required))) {
        throw "Expected Qt runtime DLL missing from staging directory: $required"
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

# Static import-graph check first (precise missing-DLL report), then a real
# offscreen startup to catch runtime-loaded plugins (platform/QML) that an
# import scan cannot see. The qoffscreen plugin is deployed above for this.
Assert-StagingDependencies -Stage $stage -VsRoot $VsRoot
Invoke-StagingSmokeTest -Stage $stage -StageRoot $StageRoot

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
