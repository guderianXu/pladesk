#!/usr/bin/env bash
set -euo pipefail

if (($# < 2 || $# > 4)); then
    echo "Usage: $0 <server-ip-or-dns> <ssh-user> [ssh-port] [output.tar.gz]" >&2
    exit 2
fi

server_host="$1"
ssh_user="$2"
ssh_port="${3:-22}"
output="${4:-remote-server-backup-$(date -u +%Y%m%dT%H%M%SZ).tar.gz}"
if [[ ! "$server_host" =~ ^[A-Za-z0-9.-]+$ ]] \
    || [[ ! "$ssh_user" =~ ^[A-Za-z_][A-Za-z0-9_-]{0,31}$ ]] \
    || [[ ! "$ssh_port" =~ ^[0-9]+$ ]] \
    || ((ssh_port < 1 || ssh_port > 65535)); then
    echo "Invalid server, SSH user, or port." >&2
    exit 2
fi
if [[ -e "$output" ]]; then
    echo "Refusing to overwrite existing backup: $output" >&2
    exit 1
fi

partial="$output.partial"
remote_backup="/tmp/remote-server-backup-$(date -u +%Y%m%dT%H%M%SZ).tar.gz"
control_directory="$(mktemp -d remote-server-backup-ssh.XXXXXX)"
control_path="$control_directory/control"
target="$ssh_user@$server_host"
master_started=0
ssh_options=(-p "$ssh_port" -o "ControlPath=$control_path" -o ControlMaster=auto -o ControlPersist=300)
scp_options=(-P "$ssh_port" -o "ControlPath=$control_path" -o ControlMaster=auto -o ControlPersist=300)

cleanup() {
    rm -f -- "$partial"
    if ((master_started)); then
        ssh "${ssh_options[@]}" -O exit "$target" >/dev/null 2>&1 || true
    fi
    rmdir -- "$control_directory" 2>/dev/null || true
}
trap cleanup EXIT

echo "Stopping the PlaDesk services briefly to create a consistent sensitive-data backup..." >&2
ssh "${ssh_options[@]}" -o ControlMaster=yes -Nf "$target"
master_started=1
ssh "${ssh_options[@]}" "$target" bash -s -- "$remote_backup" <<'REMOTE_BACKUP'
set -euo pipefail
remote_backup="$1"
cd /opt/remote-server/current/deploy/self-hosted
restart() { sudo docker compose start >/dev/null; }
trap restart EXIT
sudo docker compose stop >/dev/null
sudo tar -C /var/lib -czf "$remote_backup" remote-server
REMOTE_BACKUP

scp "${scp_options[@]}" "$target:$remote_backup" "$partial"
ssh "${ssh_options[@]}" "$target" "sudo rm -f -- '$remote_backup'"

mv -- "$partial" "$output"
chmod 0600 "$output"
echo "Backup written to $output (contains private server identity and password hashes; keep it secret)." >&2
