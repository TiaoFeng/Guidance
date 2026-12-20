#!/usr/bin/env bash
# Package Guidance as a Linux AppImage + AppDir tar.gz.
#
# linuxdeploy and its Qt plugin are pinned by release + SHA-256.
# APPIMAGE_EXTRACT_AND_RUN lets the tools (and any AppImage they
# run, such as appimagetool) execute without FUSE on the runner.
# The Qt plugin deploys the xcb platform plugin by default; the
# offscreen plugin is kept so the final AppDir and AppImage can be
# smoke-tested headlessly. The Qt 6.10 prebuilt binaries target
# Ubuntu 22.04+, so the package's minimum glibc follows the runner.
#
# Packaging runs in two linuxdeploy stages:
#   1. Deploy the executable, Qt plugins, icons and desktop file into
#      an AppDir without creating the AppImage.
#   2. Remove unused Qt translations and orphaned runtime libraries
#      not referenced by any ELF left in the AppDir (libXau, libXdmcp,
#      libbrotli, libbz2, libpng) plus their Debian copyright files,
#      then pack that pruned AppDir as the AppImage.
# The parent linuxdeploy invocation receives --exclude-library and
# LINUXDEPLOY_EXCLUDED_LIBRARIES, but the pinned Qt plugin's bundled
# liblinuxdeploy supports neither, so pruning below is the
# authoritative removal step. The AppImage and tar.gz are both
# produced from the pruned AppDir and checked for the removed paths.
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
shopt -s nullglob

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

# Runtime libraries that linuxdeploy copies even though no remaining
# ELF file in the AppDir references them, plus the AppDir-relative
# paths to remove: Qt translations and the Debian copyright directories
# of their source packages. Package names that change across Ubuntu
# releases (such as libpng16-16t64 vs libpng16-16) are matched with
# globs. The library patterns are also passed to both linuxdeploy
# stages so the parent tool avoids copying them where supported.
pruned_library_patterns=(
  'libXau.so.*'
  'libXdmcp.so.*'
  'libbrotlicommon.so.*'
  'libbrotlidec.so.*'
  'libbz2.so.*'
  'libpng16.so.*'
)
pruned_paths=(
  'usr/translations'
  'usr/share/doc/libxau6'
  'usr/share/doc/libxdmcp6'
  'usr/share/doc/libbrotli1'
)
pruned_path_patterns=(
  'usr/share/doc/libbz2-*'
  'usr/share/doc/libpng16-*'
)
exclude_library_args=()
for pattern in "${pruned_library_patterns[@]}"; do
  exclude_library_args+=(--exclude-library "$pattern")
done
# The parent linuxdeploy reads this semicolon-separated list in
# addition to --exclude-library. The Qt plugin pinned above bundles an
# older liblinuxdeploy that ignores both options, so it may still copy
# some of these libraries; prune_appdir removes them afterwards.
LINUXDEPLOY_EXCLUDED_LIBRARIES="$(IFS=';'; printf '%s' "${pruned_library_patterns[*]}")"
export LINUXDEPLOY_EXCLUDED_LIBRARIES

assert_licenses_present() {
  local root="$1"
  local context="$2"
  local license_doc_dir="$root/usr/share/doc/guidance/licenses"
  local relative

  for relative in "${license_files[@]}"; do
    if [ ! -s "$license_doc_dir/$relative" ]; then
      echo "License file missing from $context: $relative" >&2
      exit 1
    fi
  done
  if [ -z "$(ls -A "$license_doc_dir/common-licenses" 2>/dev/null)" ]; then
    echo "Common license texts missing from $context" >&2
    exit 1
  fi
}

prune_appdir() {
  local appdir="$1"
  local path pattern
  local matches=()

  for path in "${pruned_paths[@]}"; do
    rm -rf -- "$appdir/$path"
  done
  for pattern in "${pruned_path_patterns[@]}"; do
    matches=("$appdir"/$pattern)
    for path in "${matches[@]}"; do
      rm -rf -- "$path"
    done
  done
  for pattern in "${pruned_library_patterns[@]}"; do
    matches=("$appdir"/usr/lib/$pattern)
    for path in "${matches[@]}"; do
      rm -f -- "$path"
    done
  done
}

assert_appdir_pruned() {
  local root="$1"
  local context="$2"
  local path pattern matched file dynamic needed
  local matches=()

  if ! command -v readelf >/dev/null 2>&1; then
    echo "readelf is required to verify bundled ELF dependencies" >&2
    exit 1
  fi

  for path in "${pruned_paths[@]}"; do
    if [ -e "$root/$path" ] || [ -L "$root/$path" ]; then
      echo "Pruned path still present in $context: $path" >&2
      exit 1
    fi
  done
  for pattern in "${pruned_path_patterns[@]}"; do
    matches=("$root"/$pattern)
    if [ "${#matches[@]}" -ne 0 ]; then
      echo "Pruned path still present in $context: ${matches[0]#"$root/"}" >&2
      exit 1
    fi
  done
  for pattern in "${pruned_library_patterns[@]}"; do
    matched="$(find "$root" \( -type f -o -type l \) -name "$pattern" -print -quit)"
    if [ -n "$matched" ]; then
      echo "Pruned library still present in $context: ${matched#"$root/"}" >&2
      exit 1
    fi
  done

  # Exclusions can hide a real dependency: make sure no remaining ELF
  # file in the AppDir still requires one of the pruned libraries.
  while IFS= read -r -d '' file; do
    dynamic="$(readelf -d "$file" 2>/dev/null)" || continue
    while IFS= read -r needed; do
      for pattern in "${pruned_library_patterns[@]}"; do
        if [[ "$needed" == $pattern ]]; then
          echo "Remaining ELF in $context requires pruned library $needed: ${file#"$root/"}" >&2
          exit 1
        fi
      done
    done < <(printf '%s\n' "$dynamic" | sed -n 's/.*(NEEDED).*\[\(.*\)\].*/\1/p')
  done < <(find "$root" -type f -print0)
}

assert_appimage_pruned() {
  local appimage_path="$1"
  local check_root="$stage_root/guidance-appimage-check"
  local extracted_root="$check_root/squashfs-root"

  rm -rf -- "$check_root"
  mkdir -p -- "$check_root"
  (cd "$check_root" && "$appimage_path" --appimage-extract >/dev/null)
  assert_appdir_pruned "$extracted_root" "AppImage"
  assert_licenses_present "$extracted_root" "AppImage"
  rm -rf -- "$check_root"
}

smoke_test() {
  local label="$1"
  local timeout_seconds="$2"
  local log="$stage_root/guidance-smoke-${label}.log"
  local smoke_home="$stage_root/guidance-smoke-home-${label}"
  local status
  shift 2

  rm -rf -- "$smoke_home"
  mkdir -p -- "$smoke_home"
  set +e
  timeout --kill-after=5 "$timeout_seconds" env \
    HOME="$smoke_home" \
    XDG_CONFIG_HOME="$smoke_home/.config" \
    XDG_DATA_HOME="$smoke_home/.local/share" \
    XDG_CACHE_HOME="$smoke_home/.cache" \
    QT_QPA_PLATFORM=offscreen \
    "$@" >"$log" 2>&1
  status=$?
  set -e
  rm -rf -- "$smoke_home"
  if [ "$status" -ne 124 ]; then
    echo "Smoke test for $label failed: expected timeout exit code 124, got $status" >&2
    cat "$log" >&2
    exit 1
  fi
}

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

# Stage 1: deploy the executable, Qt plugins and desktop integration
# into the AppDir, but do not create the AppImage yet.
(cd "$output_dir" && "$tools_dir/linuxdeploy-x86_64.AppImage" \
  --appdir "$appdir" \
  --executable "$executable" \
  --desktop-file "$desktop_file" \
  --icon-file "$icon_file" \
  --plugin qt \
  "${exclude_library_args[@]}")

assert_licenses_present "$appdir" "AppDir after deployment"

# Remove Qt translations and the orphaned runtime libraries that
# linuxdeploy may still have copied, then verify they are gone.
prune_appdir "$appdir"
assert_appdir_pruned "$appdir" "AppDir after pruning"

# The offscreen plugin is intentionally kept for the smoke tests.
offscreen_plugin="$appdir/usr/plugins/platforms/libqoffscreen.so"
if [ ! -f "$offscreen_plugin" ]; then
  echo "Offscreen platform plugin missing from AppDir: $offscreen_plugin" >&2
  exit 1
fi

# Stage 2: pack the already pruned AppDir as an AppImage. Do not load
# the Qt plugin again (it would redeploy translations). linuxdeploy
# still scans existing ELF files for dependencies in this stage, so
# repeat the exclusions and assert afterwards that nothing returned.
(cd "$output_dir" && "$tools_dir/linuxdeploy-x86_64.AppImage" \
  --appdir "$appdir" \
  "${exclude_library_args[@]}" \
  --output appimage)

assert_appdir_pruned "$appdir" "AppDir after AppImage packaging"
assert_licenses_present "$appdir" "AppDir after AppImage packaging"

appimages=("$output_dir"/*.AppImage)
if [ "${#appimages[@]}" -ne 1 ]; then
  echo "Expected exactly one AppImage, found: ${appimages[*]}" >&2
  ls -la "$output_dir" >&2
  exit 1
fi
appimage_path="$output_dir/Guidance-${version}-linux-x86_64.AppImage"
mv "${appimages[0]}" "$appimage_path"

# Smoke test the bundled AppRun and the AppImage without a display:
# creating the window and entering the event loop should keep them
# running until timeout terminates them (exit code 124). The AppImage
# gets a longer timeout to cover its extract-and-run startup, and each
# test uses an isolated HOME so the two launches share no lock or data.
smoke_test appdir 5 "$appdir/AppRun"
assert_appimage_pruned "$appimage_path"
smoke_test appimage 15 "$appimage_path"

tar -czf "$output_dir/Guidance-${version}-linux-x86_64.tar.gz" \
  -C "$stage_root" "Guidance-${version}-linux-x86_64"

# Verify the archive really contains the pruned AppDir, including the
# license material and the absence of every removed path.
tar_check_root="$stage_root/guidance-tar-check"
rm -rf -- "$tar_check_root"
mkdir -p -- "$tar_check_root"
tar -xzf "$output_dir/Guidance-${version}-linux-x86_64.tar.gz" \
  -C "$tar_check_root"
tar_root="$tar_check_root/Guidance-${version}-linux-x86_64"
assert_appdir_pruned "$tar_root" "tar.gz"
assert_licenses_present "$tar_root" "tar.gz"
rm -rf -- "$tar_check_root"

ls -lh "$output_dir"
