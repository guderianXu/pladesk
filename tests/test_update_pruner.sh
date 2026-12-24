#!/usr/bin/env bash
set -euo pipefail

project_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
test_directory="$(mktemp -d /tmp/remote-update-pruner-test.XXXXXX)"
cleanup() {
    cmake -E remove_directory "$test_directory"
}
trap cleanup EXIT

touch "$test_directory/remote-runtime-0.2.9.zip"
touch "$test_directory/remote-runtime-0.2.10.zip"
touch "$test_directory/remote-runtime-1.0.0.zip"
touch "$test_directory/remote-runtime-invalid.zip"
touch "$test_directory/PlaDesk-Setup-1.1.0.exe"
touch "$test_directory/remote-0.5.1.exe"
touch "$test_directory/manifest.json"

"$project_root/scripts/prune-windows-update-releases.sh" "$test_directory" 2

[[ ! -e "$test_directory/remote-runtime-0.2.9.zip" ]]
[[ ! -e "$test_directory/remote-runtime-0.2.10.zip" ]]
[[ -e "$test_directory/remote-runtime-1.0.0.zip" ]]
[[ -e "$test_directory/remote-runtime-invalid.zip" ]]
[[ -e "$test_directory/PlaDesk-Setup-1.1.0.exe" ]]
[[ ! -e "$test_directory/remote-0.5.1.exe" ]]
[[ -e "$test_directory/manifest.json" ]]

# Re-running is idempotent and invalid retention values fail closed.
"$project_root/scripts/prune-windows-update-releases.sh" "$test_directory" 2

# The second installer establishes native current+rollback coverage and removes
# the last valid legacy archive. Invalid/unmanaged names remain untouched.
touch "$test_directory/PlaDesk-Setup-1.2.0.exe"
"$project_root/scripts/prune-windows-update-releases.sh" "$test_directory" 2
[[ -e "$test_directory/PlaDesk-Setup-1.1.0.exe" ]]
[[ -e "$test_directory/PlaDesk-Setup-1.2.0.exe" ]]
[[ ! -e "$test_directory/remote-runtime-1.0.0.zip" ]]
[[ -e "$test_directory/remote-runtime-invalid.zip" ]]
if "$project_root/scripts/prune-windows-update-releases.sh" "$test_directory" 0; then
    echo "Invalid retention count was accepted." >&2
    exit 1
fi
