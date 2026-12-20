# Convenience wrapper around the CMake presets (optional; plain cmake works too).
#
# If a local CMakeUserPresets.json exists on Windows (copy
# CMakeUserPresets.json.example and fill in the Qt prefix), the
# machine-specific local-* presets are used automatically; otherwise
# (and always on Linux/WSL) the repository presets read QT_ROOT from
# the environment.

set shell := ["sh", "-cu"]
set windows-shell := ["powershell", "-NoProfile", "-Command"]

_local := if os() == "windows" { if path_exists("CMakeUserPresets.json") == "true" { "local-" } else { "" } } else { "" }
_preset := _local + "dev"

default: build

configure:
    cmake --preset {{_preset}}

build: configure
    cmake --build --preset {{_preset}}

# Windows tests get their runtime environment from CTest properties (CMakeLists.txt).
[windows]
test: build
    ctest --preset {{_preset}}

# Linux/WSL tests mirror CI: offscreen platform and mandatory symlink coverage.
[unix]
test: build
    QT_QPA_PLATFORM=offscreen GUIDANCE_REQUIRE_SYMLINK_TESTS=1 ctest --preset {{_preset}}

clean:
    cmake -E remove_directory "build/{{_preset}}"

# just writes this recipe to a local temp .ps1; RemoteSigned permits that local
# script for this process without weakening the machine-wide execution policy.
# Build and run Guidance on Windows (resolves the Qt bin directory from the CMake cache).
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
    if ($binDirs.Count -eq 0) { Write-Error "No Qt bin directory found in CMAKE_PREFIX_PATH"; exit 1 }
    $env:PATH = ($binDirs -join ';') + ';' + $env:PATH
    & $exe.FullName
    exit $LASTEXITCODE

# Build and run Guidance on Linux/WSL (resolves the Qt bin directory from the CMake cache).
[unix]
run: build
    #!/bin/sh
    set -eu
    cache="build/{{_preset}}/CMakeCache.txt"
    line=$(grep -m1 -E '^CMAKE_PREFIX_PATH(:[A-Z]+)?=' "$cache" || true)
    if [ -z "$line" ]; then
        echo "CMAKE_PREFIX_PATH not found in $cache" >&2
        exit 1
    fi
    bin_dirs=""
    old_ifs=$IFS
    IFS=';'
    for prefix in ${line#*=}; do
        [ -n "$prefix" ] || continue
        dir="${prefix%/}/bin"
        if [ -d "$dir" ]; then
            bin_dirs="${bin_dirs:+$bin_dirs:}$dir"
        fi
    done
    IFS=$old_ifs
    if [ -z "$bin_dirs" ]; then
        echo "No Qt bin directory found in CMAKE_PREFIX_PATH" >&2
        exit 1
    fi
    exe="build/{{_preset}}/Guidance"
    if [ ! -x "$exe" ]; then
        echo "Guidance executable not found at $exe" >&2
        exit 1
    fi
    PATH="$bin_dirs:$PATH"
    export PATH
    exec "$exe"
