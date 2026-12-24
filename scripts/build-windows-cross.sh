#!/usr/bin/env bash
# Restore and cross-build Windows without ever reusing the legacy prefix.
set -euo pipefail

project_root="${REMOTE_PROJECT_ROOT:-$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)}"
vcpkg_root="${VCPKG_ROOT:-${project_root}/.deps/vcpkg}"
legacy_prefix="${project_root}/.deps/windows-x64"
install_prefix="${REMOTE_WINDOWS_QT_PREFIX:-${project_root}/.deps/windows-x64-qt6111}"
build_dir="${REMOTE_WINDOWS_BUILD_DIR:-${project_root}/build-windows-cross-0.5.0}"
binary_cache="${REMOTE_VCPKG_BINARY_CACHE:-${HOME}/.cache/vcpkg/archives}"
overlay_triplets="${REMOTE_WINDOWS_OVERLAY_TRIPLETS:-${project_root}/cmake/triplets}"
target_triplet="x64-mingw-dynamic-release"
host_triplet="x64-linux-dynamic-release"
jobs="${REMOTE_WINDOWS_BUILD_JOBS:-10}"

die() { printf 'build-windows-cross: %s\n' "$*" >&2; exit 1; }
require_file() { [[ -f "$1" && ! -L "$1" ]] || die "required file is missing: $1"; }
require_command() { command -v "$1" >/dev/null 2>&1 || die "required command is missing: $1"; }
prefix_snapshot() {
    local root="$1"
    [[ -d "$root" ]] || return 0
    (cd "$root" && find . -type f -printf '%P\n' | LC_ALL=C sort | while IFS= read -r path; do sha256sum -- "$path"; done)
}
verify_qt_install() {
    local root="$1" package status="${1}/vcpkg/status"
    require_file "$status"
    for package in qtbase qtdeclarative qtshadertools qtsvg qtlanguageserver qttools; do
        awk -v package="$package" -v architecture="$target_triplet" '
            BEGIN { RS = ""; FS = "\n"; found = 0 }
            {
                name = version = arch = state = ""
                for (i = 1; i <= NF; ++i) {
                    if ($i ~ /^Package: /) name = substr($i, 10)
                    else if ($i ~ /^Version: /) version = substr($i, 10)
                    else if ($i ~ /^Architecture: /) arch = substr($i, 15)
                    else if ($i ~ /^Status: /) state = substr($i, 9)
                }
                if (name == package && version == "6.11.1" && arch == architecture && state == "install ok installed") found = 1
            }
            END { exit(found ? 0 : 1) }
        ' "$status" || die "${package} 6.11.1 is not installed for ${target_triplet}"
    done
    awk -v architecture="$target_triplet" '
        BEGIN { RS = ""; FS = "\n"; found = 0 }
        {
            name = arch = state = ""
            for (i = 1; i <= NF; ++i) {
                if ($i ~ /^Package: /) name = substr($i, 10)
                else if ($i ~ /^Architecture: /) arch = substr($i, 15)
                else if ($i ~ /^Status: /) state = substr($i, 9)
            }
            if (name == "qtkeychain-qt6" && arch == architecture && state == "install ok installed") found = 1
        }
        END { exit(found ? 0 : 1) }
    ' "$status" || die "qtkeychain-qt6 is not installed for ${target_triplet}"
    require_file "${root}/${target_triplet}/bin/Qt6Core.dll"
    require_file "${root}/${host_triplet}/share/Qt6/Qt6Config.cmake"
    require_file "${root}/${host_triplet}/tools/Qt6/bin/qmltime"
}

[[ "$install_prefix" != "$legacy_prefix" && "$install_prefix" != "${legacy_prefix}/"* ]] || die 'refusing legacy .deps/windows-x64 prefix'
[[ ! -e "$install_prefix" ]] || die "isolated prefix already exists: $install_prefix"
[[ ! -e "$build_dir" ]] || die "build directory already exists: $build_dir"
require_command cmake; require_command ninja; require_command x86_64-w64-mingw32-g++
"${project_root}/scripts/bootstrap-windows-gamepad.sh"
require_file "${vcpkg_root}/vcpkg"
require_file "${overlay_triplets}/${target_triplet}.cmake"
require_file "${overlay_triplets}/${host_triplet}.cmake"
[[ -d "$binary_cache" ]] || die "read-only vcpkg binary cache is missing: $binary_cache"

# Keep the community triplet cache key independent of a transient terminal PATH.
# REMOTE_WINDOWS_TOOL_PATH is a test seam; production leaves it unset.
base_path=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin
if [[ -n "${REMOTE_WINDOWS_TOOL_PATH:-}" ]]; then
    export PATH="${REMOTE_WINDOWS_TOOL_PATH}:${base_path}"
else
    export PATH="$base_path"
fi
export VCPKG_MAX_CONCURRENCY="$jobs"
export VCPKG_BINARY_SOURCES="clear;files,${binary_cache},read"

candidate="$(mktemp -d "${project_root}/.deps/windows-x64-qt6111-candidate.XXXXXX")"
cleanup_candidate=1
dependencies_installed=0
cleanup() {
    if [[ "$cleanup_candidate" == 1 && -d "$candidate" ]]; then
        if [[ "$dependencies_installed" == 1 ]]; then
            printf 'build-windows-cross: preserving verified-build candidate after a final validation failure: %s\n' "$candidate" >&2
        else
            rm -rf -- "$candidate"
        fi
    fi
}
trap cleanup EXIT

# Classic mode keeps the full Windows dependency set explicit and offline.
"${vcpkg_root}/vcpkg" install --classic --no-downloads \
    --overlay-triplets="$overlay_triplets" \
    --triplet="$target_triplet" --host-triplet="$host_triplet" --x-install-root="$candidate" \
    'libdatachannel[srtp]' 'qtbase[gui,jpeg,network,opengl,openssl,png,testlib,thread]' \
    qtdeclarative qtshadertools qtsvg qtlanguageserver qttools qtkeychain-qt6 openssl 'freerdp[client,ffmpeg]'
dependencies_installed=1
verify_qt_install "$candidate"

# Candidate and destination share .deps, so this is an atomic rename.
mv -- "$candidate" "$install_prefix"
cleanup_candidate=0

export PKG_CONFIG_LIBDIR="${install_prefix}/${target_triplet}/lib/pkgconfig:${install_prefix}/${target_triplet}/share/pkgconfig"
export PKG_CONFIG_PATH="$PKG_CONFIG_LIBDIR"
unset PKG_CONFIG_SYSROOT_DIR
cmake -S "$project_root" -B "$build_dir" -G Ninja \
    -DCMAKE_BUILD_TYPE=Release -DREMOTE_BUILD_TESTS=ON \
    -DCMAKE_TOOLCHAIN_FILE="${vcpkg_root}/scripts/buildsystems/vcpkg.cmake" \
    -DVCPKG_MANIFEST_INSTALL=OFF -DVCPKG_INSTALLED_DIR="$install_prefix" \
    -DVCPKG_OVERLAY_TRIPLETS="$overlay_triplets" \
    -DVCPKG_TARGET_TRIPLET="$target_triplet" -DVCPKG_HOST_TRIPLET="$host_triplet" \
    -DVCPKG_TARGET_ARCHITECTURE=x64 \
    -DVCPKG_CHAINLOAD_TOOLCHAIN_FILE="${vcpkg_root}/scripts/toolchains/mingw.cmake" \
    -DQT_HOST_PATH="${install_prefix}/${host_triplet}"
cmake --build "$build_dir" --parallel "$jobs" --target pladesk pladesk-updater pladesk-host-service pladesk-agent-host pladesk-session-host pladesk-install pladesk-uninstall
cmake --build "$build_dir" --parallel "$jobs"
ctest --test-dir "$build_dir" -N
printf 'Isolated prefix SHA-256 snapshot:\n'
prefix_snapshot "$install_prefix"
