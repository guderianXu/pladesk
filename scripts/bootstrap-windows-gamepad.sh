#!/usr/bin/env bash
set -euo pipefail

project_root="${REMOTE_PROJECT_ROOT:-$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)}"
dependency_root="${REMOTE_WINDOWS_GAMEPAD_ROOT:-${project_root}/.deps/windows-gamepad}"
client_commit=b66d02d57e32cc8595369c53418b843e958649b4
client_sha512=448780245fe928e91da88ad1263c8c5d9bcc573b646e2892366f6fd247ec310f794dfba2e53cf65221b319573dc31b451b9a6e5ad4e3122fb7ca2498da235579
driver_sha512=960b2cf7d3e301fc8a260ed49a136ffe8c1e30406a4eb64b7ceeaf7f56f33bbb5153825670258a2e254d3dbdb09c0f0f4abffcbb70395416f213a0e2b8061366
driver_license_sha512=df4bbacf40d2e6fed9e897993caf04f2fd4ce05f51a1baa509a3e62b0ee5094e1634224467cea14bf300e610a0ca800928d4d74157816417d3d4ee4c974801de
client_url="https://github.com/nefarius/ViGEmClient/archive/${client_commit}.tar.gz"
driver_url="https://github.com/nefarius/ViGEmBus/releases/download/v1.22.0/ViGEmBus_1.22.0_x64_x86_arm64.exe"
driver_license_url="https://raw.githubusercontent.com/nefarius/ViGEmBus/d986e1d93708ec9b11049542fa6027272cce716c/LICENSE"
client_target="${dependency_root}/ViGEmClient"
driver_target="${dependency_root}/ViGEmBus_1.22.0_x64_x86_arm64.exe"
driver_license_target="${dependency_root}/ViGEmBus-LICENSE"

die() { printf 'bootstrap-windows-gamepad: %s\n' "$*" >&2; exit 1; }
verify() {
    local expected="$1" path="$2" actual
    actual="$(sha512sum -- "$path" | awk '{print $1}')"
    [[ "$actual" == "$expected" ]] || die "SHA-512 mismatch for ${path}"
}
normalize_mingw_headers() {
    # The upstream Visual Studio project uses case-insensitive spellings.
    # Keep the pinned source otherwise unchanged while allowing Linux-hosted
    # MinGW builds on a case-sensitive filesystem.
    sed -i 's|#include <Windows.h>|#include <windows.h>|; s|#include <SetupAPI.h>|#include <setupapi.h>|' \
        "${client_target}/src/ViGEmClient.cpp"
}

if [[ -f "${client_target}/CMakeLists.txt" && -f "$driver_target" &&
      -f "$driver_license_target" ]]; then
    verify "$driver_sha512" "$driver_target"
    verify "$driver_license_sha512" "$driver_license_target"
    normalize_mingw_headers
    printf 'Windows gamepad dependencies already verified: %s\n' "$dependency_root"
    exit 0
fi

command -v curl >/dev/null 2>&1 || die 'curl is required'
command -v tar >/dev/null 2>&1 || die 'tar is required'
temporary="$(mktemp -d "${dependency_root}.candidate.XXXXXX")"
trap 'rm -rf -- "$temporary"' EXIT
curl --fail --location --retry 3 --output "${temporary}/client.tar.gz" "$client_url"
curl --fail --location --retry 3 --output "${temporary}/driver.exe" "$driver_url"
curl --fail --location --retry 3 --output "${temporary}/driver.LICENSE" "$driver_license_url"
verify "$client_sha512" "${temporary}/client.tar.gz"
verify "$driver_sha512" "${temporary}/driver.exe"
verify "$driver_license_sha512" "${temporary}/driver.LICENSE"

mkdir -p "${temporary}/extract"
tar -tzf "${temporary}/client.tar.gz" | awk '
    /^\// || /(^|\/)\.\.($|\/)/ { bad = 1 }
    END { exit bad }
' || die 'unsafe path in ViGEmClient archive'
tar -xzf "${temporary}/client.tar.gz" -C "${temporary}/extract" --strip-components=1
[[ -f "${temporary}/extract/CMakeLists.txt" && -f "${temporary}/extract/LICENSE" ]] ||
    die 'ViGEmClient archive is incomplete'

mkdir -p "$dependency_root"
rm -rf -- "$client_target"
mv -- "${temporary}/extract" "$client_target"
normalize_mingw_headers
install -m 0644 "${temporary}/driver.exe" "$driver_target"
install -m 0644 "${temporary}/driver.LICENSE" "$driver_license_target"
printf '%s\n' "$client_commit" >"${dependency_root}/ViGEmClient.commit"
printf '%s  %s\n' "$client_sha512" 'ViGEmClient.tar.gz' >"${dependency_root}/SHA512SUMS"
printf '%s  %s\n' "$driver_sha512" 'ViGEmBus_1.22.0_x64_x86_arm64.exe' >>"${dependency_root}/SHA512SUMS"
printf '%s  %s\n' "$driver_license_sha512" 'ViGEmBus-LICENSE' >>"${dependency_root}/SHA512SUMS"
printf 'Windows gamepad dependencies installed and verified: %s\n' "$dependency_root"
