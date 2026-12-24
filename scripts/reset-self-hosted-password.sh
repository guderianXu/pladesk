#!/usr/bin/env bash
set -euo pipefail

if (($# < 2 || $# > 3)); then
    echo "Usage: $0 <server-ip-or-dns> <ssh-user> [ssh-port]" >&2
    exit 2
fi

server_host="$1"
ssh_user="$2"
ssh_port="${3:-22}"
if [[ ! "$server_host" =~ ^[A-Za-z0-9.-]+$ ]] \
    || [[ ! "$ssh_user" =~ ^[A-Za-z_][A-Za-z0-9_-]{0,31}$ ]] \
    || [[ ! "$ssh_port" =~ ^[0-9]+$ ]] \
    || ((ssh_port < 1 || ssh_port > 65535)); then
    echo "Invalid server, SSH user, or port." >&2
    exit 2
fi

echo "SSH/sudo may request authentication first; then enter the new PlaDesk owner password."
ssh -tt -p "$ssh_port" "$ssh_user@$server_host" \
    "if test -f /etc/systemd/system/remote-agent.service; then sudo -u remote-agent env REMOTE_SERVER_DATA_DIR=/var/lib/remote-server/app /opt/remote-server/current/bin/pladesk-server reset-password; else cd /opt/remote-server/current/deploy/self-hosted && sudo docker compose run --rm --no-deps remote-server reset-password; fi"
