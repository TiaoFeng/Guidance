# Convenience wrapper around the CMake presets (optional; plain cmake works too).
#
# If a local CMakeUserPresets.json exists (copy CMakeUserPresets.json.example
# and fill in the Qt/ICU prefixes), the machine-specific local-* presets are
# used automatically; otherwise the repository presets read QT_ROOT/ICU_ROOT
# from the environment.

set shell := ["sh", "-cu"]
set windows-shell := ["powershell", "-NoProfile", "-Command"]

_local := if path_exists("CMakeUserPresets.json") == "true" { "local-" } else { "" }
_preset := _local + "dev"

default: build

configure:
    cmake --preset {{_preset}}

build: configure
    cmake --build --preset {{_preset}}

test: build
    ctest --preset {{_preset}}

clean:
    cmake -E remove_directory "build/{{_preset}}"

# just writes this recipe to a local temp .ps1; RemoteSigned permits that local
# script for this process without weakening the machine-wide execution policy.
# Build and run Guidance on Windows (resolves Qt/ICU bin directories from the CMake cache).
[windows]
[script("powershell", "-NoProfile", "-ExecutionPolicy", "RemoteSigned", "-Command")]
run: build
    $exe = Get-ChildItem "build/{{_preset}}" -Recurse -Filter Guidance.exe | Select-Object -First 1
    if (-not $exe) { Write-Error "Guidance.exe not found under build/{{_preset}}"; exit 1 }
    $cachePath = "build/{{_preset}}/CMakeCache.txt"
    $line = Get-Content $cachePath | Where-Object { $_ -match '^CMAKE_PREFIX_PATH(:[A-Z]+)?=' } | Select-Object -First 1
    if (-not $line) { Write-Error "CMAKE_PREFIX_PATH not found in $cachePath"; exit 1 }
    $prefixes = (($line -split '=', 2)[1] -split ';') | Where-Object { $_ }
    $binDirs = @()
    foreach ($prefix in $prefixes) {
        $root = $prefix.Trim().TrimEnd('/', '\')
        $bin = Join-Path $root 'bin'
        if (Test-Path -LiteralPath $bin -PathType Container) { $binDirs += $bin }
    }
    if ($binDirs.Count -eq 0) { Write-Error "No Qt/ICU bin directory found in CMAKE_PREFIX_PATH"; exit 1 }
    $env:PATH = ($binDirs -join ';') + ';' + $env:PATH
    & $exe.FullName
    exit $LASTEXITCODE
