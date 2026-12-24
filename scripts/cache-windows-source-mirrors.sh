#!/usr/bin/env bash
set -euo pipefail

usage() {
    printf 'Usage: %s [DOWNLOADS_DIR]\n' "${0##*/}"
    printf 'Cache four exact-hash source mirrors for the pinned Windows vcpkg build.\n'
    printf 'Default: project .deps/vcpkg/downloads. Existing mismatched files are never replaced.\n'
}

if [[ "${1:-}" == --help || "${1:-}" == -h ]]; then
    usage
    exit 0
fi
if (( $# > 1 )); then
    usage >&2
    exit 2
fi

REMOTE_PROJECT_ROOT="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
REMOTE_MIRROR_DOWNLOADS="${1:-${REMOTE_PROJECT_ROOT}/.deps/vcpkg/downloads}"
REMOTE_MIRROR_TEMP=""

cleanup() {
    if [[ -n "$REMOTE_MIRROR_TEMP" && -f "$REMOTE_MIRROR_TEMP" ]]; then
        rm -f -- "$REMOTE_MIRROR_TEMP"
    fi
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM

for tool in curl sha512sum mktemp; do
    if ! command -v "$tool" >/dev/null 2>&1; then
        printf 'Required tool not found: %s\n' "$tool" >&2
        exit 1
    fi
done
mkdir -p -- "$REMOTE_MIRROR_DOWNLOADS"
REMOTE_MIRROR_DOWNLOADS="$(cd -- "$REMOTE_MIRROR_DOWNLOADS" && pwd -P)"

matches_hash() {
    local path="$1" expected="$2" actual
    [[ -f "$path" && ! -L "$path" ]] || return 1
    # Hash stdin so filenames containing whitespace or backslashes cannot affect parsing.
    actual="$(sha512sum < "$path")" || return 1
    [[ "${actual%% *}" == "$expected" ]]
}

cache_archive() {
    local filename="$1" expected="$2" url="$3"
    local destination="${REMOTE_MIRROR_DOWNLOADS}/${filename}"
    if [[ -e "$destination" || -L "$destination" ]]; then
        if matches_hash "$destination" "$expected"; then
            printf 'Verified cached source: %s\n' "$filename"
            return
        fi
        printf 'Refusing to replace existing mismatched or non-regular cache file: %s\n' "$destination" >&2
        printf 'Review that file and the pinned port hash before retrying.\n' >&2
        exit 1
    fi

    # The temporary file shares the destination filesystem for atomic publication.
    REMOTE_MIRROR_TEMP="$(mktemp "${REMOTE_MIRROR_DOWNLOADS}/.remote-source-XXXXXX")"
    printf 'Downloading source mirror: %s\n' "$filename"
    curl --fail --location --silent --show-error \
        --proto '=https' --proto-redir '=https' \
        --connect-timeout 20 --max-time 120 --retry 2 --retry-max-time 180 \
        --output "$REMOTE_MIRROR_TEMP" "$url"
    if ! matches_hash "$REMOTE_MIRROR_TEMP" "$expected"; then
        printf 'SHA512 mismatch from %s; cache was not changed.\n' "$url" >&2
        exit 1
    fi

    # A hard link publishes a complete file atomically and cannot clobber a file
    # created by a concurrent downloader. In that race, accept only the exact hash.
    if ! ln -- "$REMOTE_MIRROR_TEMP" "$destination" 2>/dev/null; then
        if ! matches_hash "$destination" "$expected"; then
            printf 'Could not publish verified source without replacing an existing file: %s\n' "$destination" >&2
            exit 1
        fi
    fi
    cleanup
    REMOTE_MIRROR_TEMP=""
    printf 'Verified source ready: %s\n' "$filename"
}

# These versions, cache filenames, and SHA512 values match the project's pinned
# vcpkg baseline e55144c5a465b53bc71bd0b59111ea0b8bb039a5.
# Review ALL entries against their portfiles on a baseline upgrade;
# never change a pinned hash merely to accept a mirror's different archive.
# FreeType is an official mirror; fontconfig/dbus are unofficial mirrors whose
# downloaded archives match the trusted vcpkg SHA512 byte-for-byte.
cache_archive freetype-freetype-VER-2-14-3.tar.gz \
    c3b6b0cc4b428c9c647ab2148386901dfd315273b68051940e8fea6010d46fdd2913467c3ef58be0d499b8e2ef5a0f1a4cc5e739756155587f4f7dff08ef9695 \
    https://github.com/freetype/freetype/archive/refs/tags/VER-2-14-3.tar.gz
cache_archive fontconfig-fontconfig-2.17.1.tar.gz \
    8e05cad63cd0c5ca15d1359e19a605912198fcc0ec6ecc11d5a0ef596d72e795cd8128e4d350716e63cbc01612c3807b1455b8153901333790316170c9ef8e75 \
    https://github.com/arthenica/fontconfig/archive/refs/tags/2.17.1.tar.gz
cache_archive dbus-dbus-dbus-1.16.2.tar.gz \
    8ad3ab55bf6e2bbe6ff871302c2840c0cb82b4ec785b05f146c577ca1e931825084012ac90251e28c30e44d111e5ca5711b29349f4f0e68a09ba49392e63ac89 \
    https://github.com/mix-mirror/dbus/archive/refs/tags/dbus-1.16.2.tar.gz
cache_archive gperf-3.3.tar.gz \
    246b75b8ce7d77d6a8725cd15f1cf2e68da404812573af1d5bf32dbe6ad4228f48757baefc77bcb1f5597c2397043c04d31d8a04ab507bfa7a80f85e1ab6045f \
    https://mirrors.kernel.org/gnu/gperf/gperf-3.3.tar.gz
