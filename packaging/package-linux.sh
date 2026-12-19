#!/usr/bin/env bash
# Package Guidance as a Linux AppImage + AppDir tar.gz.
#
# linuxdeploy and its Qt plugin are pinned by release + SHA-256.
# APPIMAGE_EXTRACT_AND_RUN lets the tools (and any AppImage they
# run, such as appimagetool) execute without FUSE on the runner.
# The Qt plugin deploys the xcb platform plugin by default; the
# offscreen plugin is added only so the bundled AppRun can be
# smoke-tested headlessly. The Qt 6.10 prebuilt binaries target
# Ubuntu 22.04+, so the package's minimum glibc follows the runner.
#
# Usage:
#   packaging/package-linux.sh \
#       --executable build/Guidance \
#       --qt-prefix "$QT_PREFIX" \
#       --output-dir dist \
#       --tools-dir "$RUNNER_TEMP/linuxdeploy-tools" \
#       --stage-root "$RUNNER_TEMP" \
#       [--version <version>]
#
# Without --version the version is derived like the workflow used
# to do it: the tag name for tag refs, dev-<short sha> otherwise
# (GITHUB_REF_TYPE/GITHUB_REF_NAME/GITHUB_SHA). The repository
# root is derived from this script's location, so the desktop file
# and icon are packaging/Guidance.desktop and packaging/guidance.png
# next to it.
set -euo pipefail

# Make a path absolute against the caller's working directory.
# Every path argument goes through this before the script ever
# cds into the output directory for linuxdeploy, so relative
# paths from the usage examples above (build/Guidance, dist, ...)
# keep resolving to the files the caller meant. Nonexistent
# paths (tools/stage roots) become lexical absolute paths, which
# mkdir -p and the later steps can create and use as-is.
to_absolute_path() {
  case "$1" in
    /*) printf '%s\n' "$1" ;;
    *) printf '%s/%s\n' "$PWD" "$1" ;;
  esac
}

executable=""
qt_prefix=""
output_dir="dist"
tools_dir=""
stage_root=""
version=""

while [ "$#" -gt 0 ]; do
  case "$1" in
    --executable) executable="${2:?--executable needs a value}"; shift 2 ;;
    --qt-prefix) qt_prefix="${2:?--qt-prefix needs a value}"; shift 2 ;;
    --output-dir) output_dir="${2:?--output-dir needs a value}"; shift 2 ;;
    --tools-dir) tools_dir="${2:?--tools-dir needs a value}"; shift 2 ;;
    --stage-root) stage_root="${2:?--stage-root needs a value}"; shift 2 ;;
    --version) version="${2:?--version needs a value}"; shift 2 ;;
    *) echo "Unknown argument: $1" >&2; exit 2 ;;
  esac
done

if [ -z "$executable" ]; then
  echo "--executable is required" >&2
  exit 2
fi
if [ -z "$qt_prefix" ]; then
  echo "--qt-prefix is required" >&2
  exit 2
fi
if [ -z "$tools_dir" ]; then
  tools_dir="$(mktemp -d)"
fi
if [ -z "$stage_root" ]; then
  stage_root="$(mktemp -d)"
fi

# Absolutize every path argument now, while $PWD is still the
# caller's directory (the linuxdeploy subshell cds elsewhere).
executable="$(to_absolute_path "$executable")"
qt_prefix="$(to_absolute_path "$qt_prefix")"
output_dir="$(to_absolute_path "$output_dir")"
tools_dir="$(to_absolute_path "$tools_dir")"
stage_root="$(to_absolute_path "$stage_root")"

script_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
workspace="$(dirname "$script_dir")"

license_manifest="$workspace/packaging/license-files.txt"
if [ ! -f "$license_manifest" ]; then
    echo "License manifest not found: $license_manifest" >&2
    exit 1
fi
license_files=()
while IFS= read -r line || [ -n "$line" ]; do
    line="${line%$'\r'}"
    case "$line" in
        ''|'#'*) continue ;;
    esac
    case "$line" in
        /*|../*|*/../*|*/..)
            echo "Invalid license manifest path: $line" >&2
            exit 1
            ;;
    esac
    if [ ! -f "$workspace/$line" ] || [ ! -s "$workspace/$line" ]; then
        echo "License file missing or empty: $line" >&2
        exit 1
    fi
    license_files+=("$line")
done < "$license_manifest"
if [ "${#license_files[@]}" -eq 0 ]; then
    echo "License manifest is empty: $license_manifest" >&2
    exit 1
fi

if [ -z "$version" ]; then
  if [ "${GITHUB_REF_TYPE:-}" = "tag" ]; then
    version="${GITHUB_REF_NAME:-}"
  elif [ -n "${GITHUB_SHA:-}" ]; then
    version="dev-${GITHUB_SHA:0:7}"
  fi
fi
if [ -z "$version" ]; then
  echo "Could not determine version (pass --version or set GITHUB_REF_NAME/GITHUB_SHA)" >&2
  exit 2
fi
# The version becomes part of file and directory names
# (Guidance-<version>-linux-x86_64...). Git tags may contain
# '/', which would turn those into nested paths and break
# artifact matching, so only safe filename characters pass.
case "$version" in
  *[!A-Za-z0-9._-]*)
    echo "Invalid version '$version': only [A-Za-z0-9._-] are allowed (no path separators)" >&2
    exit 2
    ;;
esac

desktop_file="$workspace/packaging/Guidance.desktop"
icon_file="$workspace/packaging/guidance.png"
for required in "$executable" "$desktop_file" "$icon_file" "$qt_prefix/bin/qmake"; do
  if [ ! -f "$required" ]; then
    echo "Required file not found: $required" >&2
    exit 1
  fi
done

mkdir -p "$tools_dir"
mkdir -p "$output_dir"

curl -fsSL -o "$tools_dir/linuxdeploy-x86_64.AppImage" \
  "https://github.com/linuxdeploy/linuxdeploy/releases/download/1-alpha-20251107-1/linuxdeploy-x86_64.AppImage"
printf '%s  %s\n' "c20cd71e3a4e3b80c3483cef793cda3f4e990aca14014d23c544ca3ce1270b4d" "$tools_dir/linuxdeploy-x86_64.AppImage" | sha256sum -c -
curl -fsSL -o "$tools_dir/linuxdeploy-plugin-qt-x86_64.AppImage" \
  "https://github.com/linuxdeploy/linuxdeploy-plugin-qt/releases/download/1-alpha-20250213-1/linuxdeploy-plugin-qt-x86_64.AppImage"
printf '%s  %s\n' "15106be885c1c48a021198e7e1e9a48ce9d02a86dd0a1848f00bdbf3c1c92724" "$tools_dir/linuxdeploy-plugin-qt-x86_64.AppImage" | sha256sum -c -
chmod +x "$tools_dir/linuxdeploy-x86_64.AppImage" "$tools_dir/linuxdeploy-plugin-qt-x86_64.AppImage"

appdir="$stage_root/Guidance-${version}-linux-x86_64"
rm -rf "$appdir"
mkdir -p "$appdir"

license_doc_dir="$appdir/usr/share/doc/guidance/licenses"
for relative in "${license_files[@]}"; do
    install -D -m 0644 "$workspace/$relative" "$license_doc_dir/$relative"
done
for relative in "${license_files[@]}"; do
    if [ ! -s "$license_doc_dir/$relative" ]; then
        echo "License file missing from AppDir: $relative" >&2
        exit 1
    fi
done

# linuxdeploy copies the Debian copyright files of the bundled system
# libraries into usr/share/doc/<package>/copyright, but those files
# reference texts under /usr/share/common-licenses that the AppDir
# does not otherwise contain. Copy them in before linuxdeploy packs
# the AppDir so every referenced license stays available in the package.
common_licenses="/usr/share/common-licenses"
if [ ! -d "$common_licenses" ]; then
    echo "Common license directory not found: $common_licenses" >&2
    exit 1
fi
install -d "$license_doc_dir/common-licenses"
cp -a "$common_licenses/." "$license_doc_dir/common-licenses/"
if [ -z "$(ls -A "$license_doc_dir/common-licenses")" ]; then
    echo "Common license texts missing from AppDir" >&2
    exit 1
fi

export QMAKE="$qt_prefix/bin/qmake"
export PATH="$qt_prefix/bin:$PATH"
export LD_LIBRARY_PATH="$qt_prefix/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
export EXTRA_QT_MODULES="svg;"
export EXTRA_PLATFORM_PLUGINS="libqoffscreen.so;"
export APPIMAGE_EXTRACT_AND_RUN=1
export VERSION="$version"

(cd "$output_dir" && "$tools_dir/linuxdeploy-x86_64.AppImage" \
  --appdir "$appdir" \
  --executable "$executable" \
  --desktop-file "$desktop_file" \
  --icon-file "$icon_file" \
  --plugin qt \
  --output appimage)

for relative in "${license_files[@]}"; do
    if [ ! -s "$license_doc_dir/$relative" ]; then
        echo "License file missing from AppDir after linuxdeploy: $relative" >&2
        exit 1
    fi
done
if [ -z "$(ls -A "$license_doc_dir/common-licenses" 2>/dev/null)" ]; then
    echo "Common license texts missing from AppDir after linuxdeploy" >&2
    exit 1
fi

shopt -s nullglob
appimages=("$output_dir"/*.AppImage)
if [ "${#appimages[@]}" -ne 1 ]; then
  echo "Expected exactly one AppImage, found: ${appimages[*]}" >&2
  ls -la "$output_dir" >&2
  exit 1
fi
mv "${appimages[0]}" "$output_dir/Guidance-${version}-linux-x86_64.AppImage"

tar -czf "$output_dir/Guidance-${version}-linux-x86_64.tar.gz" \
  -C "$stage_root" "Guidance-${version}-linux-x86_64"

# Smoke test the bundled AppRun without a display: creating the
# window and entering the event loop should keep it running until
# timeout terminates it (exit code 124).
smoke_log="$stage_root/guidance-smoke.log"
set +e
timeout 5 env QT_QPA_PLATFORM=offscreen "$appdir/AppRun" >"$smoke_log" 2>&1
status=$?
set -e
if [ "$status" -ne 0 ] && [ "$status" -ne 124 ]; then
  cat "$smoke_log" >&2
  exit 1
fi
ls -lh "$output_dir"
