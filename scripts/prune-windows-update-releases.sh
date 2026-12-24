#!/usr/bin/env bash
set -euo pipefail

directory="${1:-}"
keep_releases="${2:-2}"

if [[ ! -d "$directory" ]]; then
    echo "Update directory does not exist: $directory" >&2
    exit 2
fi
if [[ ! "$keep_releases" =~ ^[0-9]+$ ]] || ((keep_releases < 1 || keep_releases > 10)); then
    echo "Invalid release retention count." >&2
    exit 2
fi

mapfile -t releases < <(
    find "$directory" -maxdepth 1 -type f -regextype posix-extended \
        -regex '.*/PlaDesk-Setup-[0-9]+\.[0-9]+\.[0-9]+\.exe' -printf '%f\n' |
        sort -V
)

remove_count=$((${#releases[@]} - keep_releases))
if ((remove_count > 0)); then
    for ((index = 0; index < remove_count; ++index)); do
        rm -- "$directory/${releases[index]}"
    done
fi

# During the first installer release, retain only the newest schema-v2 ZIP as
# a bounded migration rollback. Once two installers exist, installer-only
# current/rollback retention is complete and every valid legacy ZIP is removed.
mapfile -t legacy_archives < <(
    find "$directory" -maxdepth 1 -type f -regextype posix-extended \
        -regex '.*/remote-runtime-[0-9]+\.[0-9]+\.[0-9]+\.zip' -printf '%f\n' |
        sort -V
)
legacy_keep=0
if ((${#releases[@]} < 2 && ${#legacy_archives[@]} > 0)); then
    legacy_keep=1
fi
legacy_remove_count=$((${#legacy_archives[@]} - legacy_keep))
for ((index = 0; index < legacy_remove_count; ++index)); do
    rm -- "$directory/${legacy_archives[index]}"
done

# Schema-v1 single-EXE releases cannot update the service or runtime and are no
# longer referenced after an installer manifest is published.
find "$directory" -maxdepth 1 -type f -regextype posix-extended \
    -regex '.*/remote-[0-9]+\.[0-9]+\.[0-9]+\.exe' -delete

printf 'Retained Windows releases:'
for ((index = remove_count > 0 ? remove_count : 0; index < ${#releases[@]}; ++index)); do
    printf ' %s' "${releases[index]}"
done
if ((legacy_keep)); then
    printf ' (temporary rollback: %s)' "${legacy_archives[-1]}"
fi
printf '\n'
