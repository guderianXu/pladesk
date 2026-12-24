#!/usr/bin/env bash
set -euo pipefail

usage() {
    echo "Usage: $0 --installer <PlaDesk-Setup-x.y.z.exe> --version <x.y.z> --host <IPv4-or-DNS> --user <ssh-user> [--signing-key <Ed25519.pem>] [--port <ssh-port>] [--notes <text>] [--keep-releases <1-10>]" >&2
}

installer=""
version=""
server_host=""
ssh_user=""
ssh_port="22"
notes="稳定性和体验更新"
runtime_abi="remote-win64-runtime-2026.09-host-v2"
keep_releases="2"
signing_key="${XDG_CONFIG_HOME:-$HOME/.config}/remote/release-signing-ed25519.pem"
while (($#)); do
    case "$1" in
        --installer) installer="${2:-}"; shift 2 ;;
        --version) version="${2:-}"; shift 2 ;;
        --host) server_host="${2:-}"; shift 2 ;;
        --user) ssh_user="${2:-}"; shift 2 ;;
        --port) ssh_port="${2:-}"; shift 2 ;;
        --notes) notes="${2:-}"; shift 2 ;;
        --keep-releases) keep_releases="${2:-}"; shift 2 ;;
        --signing-key) signing_key="${2:-}"; shift 2 ;;
        -h|--help) usage; exit 0 ;;
        *) echo "Unknown argument: $1" >&2; usage; exit 2 ;;
    esac
done

if [[ ! -f "$installer" ]]; then echo "Windows installer does not exist: $installer" >&2; exit 2; fi
if [[ ! -f "$signing_key" ]]; then echo "Ed25519 signing key does not exist: $signing_key" >&2; exit 2; fi
if [[ ! "$version" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]]; then echo "Invalid version." >&2; exit 2; fi
if [[ ! "$server_host" =~ ^[A-Za-z0-9.-]+$ ]] || [[ -z "$server_host" ]]; then echo "Invalid host." >&2; exit 2; fi
if [[ ! "$ssh_user" =~ ^[A-Za-z_][A-Za-z0-9_-]{0,31}$ ]]; then echo "Invalid SSH user." >&2; exit 2; fi
if [[ ! "$ssh_port" =~ ^[0-9]+$ ]] || ((ssh_port < 1 || ssh_port > 65535)); then echo "Invalid SSH port." >&2; exit 2; fi
if [[ ! "$keep_releases" =~ ^[0-9]+$ ]] || ((keep_releases < 1 || keep_releases > 10)); then echo "Invalid release retention count." >&2; exit 2; fi

project_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
working_directory="$(mktemp -d remote-windows-update.XXXXXX)"
control_path="$working_directory/control"
artifact="$working_directory/PlaDesk-Setup-$version.exe"
manifest="$working_directory/manifest.json"
pruner="$working_directory/remote-prune-windows-updates.sh"
target="$ssh_user@$server_host"
master_started=0
ssh_options=(-p "$ssh_port" -o "ControlPath=$control_path" -o ControlMaster=auto -o ControlPersist=120)
scp_options=(-P "$ssh_port" -o "ControlPath=$control_path" -o ControlMaster=auto -o ControlPersist=120)
cleanup() {
    if ((master_started)); then ssh "${ssh_options[@]}" -O exit "$target" >/dev/null 2>&1 || true; fi
    rm -rf -- "$working_directory"
}
trap cleanup EXIT

if [[ "$(basename -- "$installer")" != "PlaDesk-Setup-$version.exe" ]]; then
    echo "Installer must be named PlaDesk-Setup-$version.exe" >&2
    exit 2
fi
cp -- "$installer" "$artifact"
cp -- "$project_root/scripts/prune-windows-update-releases.sh" "$pruner"
cmake -DINSTALLER="$artifact" -DVERSION="$version" -DRUNTIME_ABI="$runtime_abi" \
      -DNOTES="$notes" -DOUTPUT="$manifest" -DSIGNING_KEY="$signing_key" \
      -P "$project_root/scripts/create-windows-update-manifest.cmake"

echo "Connecting to $target. OpenSSH will request the SSH password if needed."
ssh "${ssh_options[@]}" -o ControlMaster=yes -Nf "$target"
master_started=1
scp "${scp_options[@]}" "$artifact" "$manifest" "$pruner" "$target:/tmp/"
directory=/var/www/remote-agent-updates/windows-x64
# Keep the remote command separate from stdin: sudo must retain exclusive access
# to the TTY for a safely masked password prompt.
ssh -tt "${ssh_options[@]}" "$target" \
    "sudo install -d -m 0755 '$directory' && \
     sudo install -m 0644 '/tmp/PlaDesk-Setup-$version.exe' '$directory/PlaDesk-Setup-$version.exe.new' && \
     sudo install -m 0644 /tmp/manifest.json '$directory/manifest.json.new' && \
     sudo mv -f '$directory/PlaDesk-Setup-$version.exe.new' '$directory/PlaDesk-Setup-$version.exe' && \
     sudo mv -f '$directory/manifest.json.new' '$directory/manifest.json' && \
     rm -f -- '/tmp/PlaDesk-Setup-$version.exe' /tmp/manifest.json"

curl --noproxy '*' --fail --silent --show-error --cacert "$project_root/assets/certs/personal-server-ca.pem" \
    "https://$server_host/updates/windows-x64/manifest.json" >"$working_directory/served.json"
cmp --silent "$manifest" "$working_directory/served.json"
served_hash="$(curl --noproxy '*' --fail --silent --show-error --cacert "$project_root/assets/certs/personal-server-ca.pem" \
    "https://$server_host/updates/windows-x64/PlaDesk-Setup-$version.exe" | sha256sum | awk '{print $1}')"
expected_hash="$(sha256sum "$artifact" | awk '{print $1}')"
if [[ "$served_hash" != "$expected_hash" ]]; then
    echo "Published installer hash verification failed." >&2
    exit 1
fi
# Prune only after the new manifest and artifact have passed public HTTPS
# verification. The current release plus one rollback release are retained by
# default, so interrupted/in-flight clients remain recoverable.
ssh -tt "${ssh_options[@]}" "$target" \
    "sudo bash /tmp/remote-prune-windows-updates.sh '$directory' '$keep_releases' && \
     rm -f -- /tmp/remote-prune-windows-updates.sh"
echo "Published PlaDesk $version; SHA-256 $expected_hash; retained latest $keep_releases release(s)"
