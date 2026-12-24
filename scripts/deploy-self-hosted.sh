#!/usr/bin/env bash
set -euo pipefail

usage() {
    echo "Usage: $0 --host <IPv4-or-DNS> --user <ssh-user> [--port <ssh-port>] [--owner <PlaDesk-user>] [--native] [--restore <backup.tar.gz>]" >&2
}

server_host=""
ssh_user=""
ssh_port="22"
owner_user="owner"
restore_backup=""
native_deployment=0
release_signing_key="${XDG_CONFIG_HOME:-$HOME/.config}/remote/release-signing-ed25519.pem"

while (($#)); do
    case "$1" in
        --host) server_host="${2:-}"; shift 2 ;;
        --user) ssh_user="${2:-}"; shift 2 ;;
        --port) ssh_port="${2:-}"; shift 2 ;;
        --owner) owner_user="${2:-}"; shift 2 ;;
        --restore) restore_backup="${2:-}"; shift 2 ;;
        --native) native_deployment=1; shift ;;
        -h|--help) usage; exit 0 ;;
        *) echo "Unknown argument: $1" >&2; usage; exit 2 ;;
    esac
done

if [[ ! "$server_host" =~ ^[A-Za-z0-9.-]+$ ]] || [[ -z "$server_host" ]]; then
    echo "--host must be an IPv4 address or DNS name." >&2
    exit 2
fi
if [[ ! "$ssh_user" =~ ^[A-Za-z_][A-Za-z0-9_-]{0,31}$ ]]; then
    echo "--user is not a valid SSH user name." >&2
    exit 2
fi
if [[ ! "$owner_user" =~ ^[A-Za-z0-9._-]{3,64}$ ]]; then
    echo "--owner must contain 3-64 ASCII letters, digits, '.', '_' or '-'." >&2
    exit 2
fi
if [[ ! "$ssh_port" =~ ^[0-9]+$ ]] || ((ssh_port < 1 || ssh_port > 65535)); then
    echo "--port must be between 1 and 65535." >&2
    exit 2
fi
if [[ -n "$restore_backup" && ! -f "$restore_backup" ]]; then
    echo "Restore backup does not exist: $restore_backup" >&2
    exit 2
fi
if ((native_deployment)) && [[ -n "$restore_backup" ]]; then
    echo "Native restore requires an explicit data migration; --restore is Docker-only." >&2
    exit 2
fi
for required_tool in openssl xxd; do
    if ! command -v "$required_tool" >/dev/null 2>&1; then
        echo "Local deployment tool is missing: $required_tool" >&2
        exit 2
    fi
done

project_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
release_name="$(date -u +%Y%m%dT%H%M%SZ)"
remote_archive="/tmp/remote-server-${release_name}.tar.gz"
remote_restore="/tmp/remote-server-${release_name}-restore.tar.gz"
archive="$(mktemp --suffix=.tar.gz remote-server-deploy.XXXXXX)"
control_directory="$(mktemp -d remote-server-ssh.XXXXXX)"
control_path="$control_directory/control"
target="$ssh_user@$server_host"
master_started=0

ssh_options=(-p "$ssh_port" -o "ControlPath=$control_path" -o ControlMaster=auto -o ControlPersist=300)
scp_options=(-P "$ssh_port" -o "ControlPath=$control_path" -o ControlMaster=auto -o ControlPersist=300)

cleanup() {
    if ((master_started)); then
        ssh "${ssh_options[@]}" -O exit "$target" >/dev/null 2>&1 || true
    fi
    rm -f -- "$archive"
    rmdir -- "$control_directory" 2>/dev/null || true
}
trap cleanup EXIT

write_client_configuration() {
    local certificate_path="$1"
    local server_id="$2"
    local update_public_key="$3"
    if [[ ! "$server_id" =~ ^[0-9a-f]{64}$ ]]; then
        echo "The deployed server returned an invalid identity." >&2
        exit 1
    fi
    if [[ ! "$update_public_key" =~ ^[0-9a-f]{64}$ ]]; then
        echo "The release signing public key is invalid." >&2
        exit 1
    fi
    local configuration_path="${certificate_path%.crt}.json"
    local certificate_name
    certificate_name="$(basename "$certificate_path")"
    printf '{\n    "schemaVersion": 2,\n    "origin": "https://%s",\n    "caFile": "%s",\n    "serverId": "%s",\n    "updateSigningPublicKey": "%s"\n}\n' \
        "$server_host" "$certificate_name" "$server_id" "$update_public_key" \
        >"$configuration_path"
    chmod 0644 "$configuration_path"
    echo "Client trust bundle: $configuration_path"
    echo "Import with: pladesk --install-server-config '$configuration_path'"
}

install -d -m 0700 "$(dirname "$release_signing_key")"
if [[ ! -s "$release_signing_key" ]]; then
    openssl genpkey -algorithm ED25519 -out "$release_signing_key"
    chmod 0600 "$release_signing_key"
    echo "Created release signing key: $release_signing_key"
fi
release_public_key="$(openssl pkey -in "$release_signing_key" -pubout -outform DER | tail -c 32 | xxd -p -c 64)"
if [[ ! "$release_public_key" =~ ^[0-9a-f]{64}$ ]]; then
    echo "Unable to derive the Ed25519 release signing public key." >&2
    exit 1
fi

echo "Creating a versioned deployment bundle..."
tar -C "$project_root" -czf "$archive" server protocol deploy/self-hosted

if [[ -n "$restore_backup" ]]; then
    while IFS= read -r entry; do
        if [[ "$entry" != remote-server && "$entry" != remote-server/* ]] \
            || [[ "$entry" == *".."* ]] || [[ "$entry" == /* ]]; then
            echo "Backup contains an unsafe path: $entry" >&2
            exit 1
        fi
    done < <(tar -tzf "$restore_backup")
    while IFS= read -r listing; do
        entry_type="${listing:0:1}"
        if [[ "$entry_type" != "d" && "$entry_type" != "-" ]]; then
            echo "Backup contains a link or special file and cannot be restored safely." >&2
            exit 1
        fi
    done < <(LC_ALL=C tar -tvzf "$restore_backup")
fi

echo "Connecting to $target. OpenSSH will request the SSH password if no key is configured."
ssh "${ssh_options[@]}" -o ControlMaster=yes -Nf "$target"
master_started=1
scp "${scp_options[@]}" "$archive" "$target:$remote_archive"
if ((native_deployment)); then
    native_release="/opt/remote-server/releases/$release_name"
    ssh -tt "${ssh_options[@]}" "$target" \
        "sudo bash -c 'install -d -m 0755 $native_release && tar -xzf $remote_archive -C $native_release && bash $native_release/deploy/self-hosted/install-native.sh $server_host $owner_user'"
    certificate_output="$project_root/remote-server-${server_host}-ca-${release_name}.crt"
    ssh "${ssh_options[@]}" "$target" "sudo cat /var/lib/remote-server/tls/ca.crt" \
        >"$certificate_output"
    chmod 0644 "$certificate_output"
    server_id="$(ssh "${ssh_options[@]}" "$target" \
        "sudo -u remote-agent env REMOTE_SERVER_DATA_DIR=/var/lib/remote-server/app /opt/remote-server/current/bin/remote-server server-info" \
        | awk '/^Server ID: / {print $3}')"
    write_client_configuration "$certificate_output" "$server_id" "$release_public_key"
    echo "Deployment complete."
    exit 0
fi
if [[ -n "$restore_backup" ]]; then
    scp "${scp_options[@]}" "$restore_backup" "$target:$remote_restore"
fi

echo "Preparing Docker and building the server on $server_host..."
ssh "${ssh_options[@]}" "$target" bash -s -- "$release_name" "$server_host" "$remote_archive" \
    "${restore_backup:+$remote_restore}" <<'REMOTE_SETUP'
set -euo pipefail
release_name="$1"
public_host="$2"
remote_archive="$3"
restore_archive="${4:-}"
install_root=/opt/remote-server
data_root=/var/lib/remote-server
release_root="$install_root/releases/$release_name"

if ! command -v apt-get >/dev/null 2>&1; then
    echo "The first deployment currently supports Ubuntu/Debian servers with apt-get." >&2
    exit 1
fi
if ! command -v docker >/dev/null 2>&1 || ! sudo docker compose version >/dev/null 2>&1; then
    sudo apt-get update
    sudo DEBIAN_FRONTEND=noninteractive apt-get install -y docker.io docker-compose-v2
    sudo systemctl enable --now docker
fi
if ! command -v openssl >/dev/null 2>&1; then
    sudo apt-get update
    sudo DEBIAN_FRONTEND=noninteractive apt-get install -y openssl
fi

sudo install -d -m 0755 "$install_root/releases"
sudo install -d -m 0755 "$release_root"
sudo tar -xzf "$remote_archive" -C "$release_root"
rm -f -- "$remote_archive"

sudo install -d -m 0700 "$data_root"
if [[ -n "$restore_archive" ]]; then
    if sudo find "$data_root" -mindepth 1 -print -quit | grep -q .; then
        echo "Refusing to restore over existing PlaDesk server data in $data_root." >&2
        exit 1
    fi
    sudo tar --no-same-owner --no-same-permissions -xzf "$restore_archive" -C /var/lib
    rm -f -- "$restore_archive"
fi
sudo install -d -m 0700 -o 10001 -g 10001 "$data_root/app"
sudo chown -R 10001:10001 "$data_root/app"
sudo install -d -m 0700 "$data_root/caddy-data" "$data_root/caddy-config"
sudo install -d -m 0750 "$data_root/turn"

turn_secret_file="$data_root/turn/secret"
if [[ ! -s "$turn_secret_file" ]]; then
    openssl rand -hex 32 | sudo tee "$turn_secret_file" >/dev/null
fi
sudo chown 10001:10001 "$turn_secret_file"
sudo chmod 0400 "$turn_secret_file"
turn_secret="$(sudo cat "$turn_secret_file")"
external_ipv4="$(getent ahostsv4 "$public_host" | awk 'NR==1 {print $1}')"
if [[ -z "$external_ipv4" ]]; then
    echo "Unable to resolve a public IPv4 address for TURN: $public_host" >&2
    exit 1
fi
turn_config="$data_root/turn/turnserver.conf"
sudo tee "$turn_config" >/dev/null <<TURN_CONFIG
listening-port=3478
min-port=49160
max-port=49200
fingerprint
use-auth-secret
static-auth-secret=$turn_secret
realm=$public_host
external-ip=$external_ipv4
no-multicast-peers
no-loopback-peers
no-cli
no-tls
no-dtls
stale-nonce=600
pidfile=/tmp/turnserver.pid
log-file=stdout
TURN_CONFIG
unset turn_secret
sudo chown 10002:10002 "$turn_config"
sudo chmod 0400 "$turn_config"

environment_file="$release_root/deploy/self-hosted/.env"
printf 'REMOTE_PUBLIC_HOST=%s\nREMOTE_HTTPS_PORT=443\nREMOTE_DATA_ROOT=%s\nREMOTE_SERVER_WORKERS=2\nREMOTE_TURN_PUBLIC_HOST=%s\n' \
    "$public_host" "$data_root" "$public_host" | sudo tee "$environment_file" >/dev/null
sudo chmod 0600 "$environment_file"

cd "$release_root/deploy/self-hosted"
sudo docker compose build remote-server turn

if command -v ufw >/dev/null 2>&1 && sudo ufw status | grep -q '^Status: active'; then
    sudo ufw allow 443/tcp
    sudo ufw allow 3478/tcp
    sudo ufw allow 3478/udp
    sudo ufw allow 49160:49200/udp
fi
REMOTE_SETUP

release_directory="/opt/remote-server/releases/$release_name/deploy/self-hosted"
owner_exists="$(ssh "${ssh_options[@]}" "$target" \
    "cd '$release_directory' && if sudo docker compose run --rm --no-deps remote-server has-owner >/dev/null 2>&1; then echo yes; else echo no; fi")"

if [[ "$owner_exists" != "yes" ]]; then
    echo "Initialize the PlaDesk owner account once on the server. This is not the SSH password."
    ssh -tt "${ssh_options[@]}" "$target" \
        "cd '$release_directory' && sudo docker compose run --rm --no-deps remote-server init-owner --username '$owner_user'"
else
    echo "Existing PlaDesk owner account and device data were preserved."
fi

ssh "${ssh_options[@]}" "$target" \
    "cd '$release_directory' && sudo docker compose up -d && sudo ln -sfn '/opt/remote-server/releases/$release_name' /opt/remote-server/current && sudo docker compose ps"

echo "Waiting for the private deployment CA..."
for _ in $(seq 1 30); do
    if ssh "${ssh_options[@]}" "$target" \
        "cd '$release_directory' && sudo docker compose exec -T gateway test -f /data/caddy/pki/authorities/local/root.crt"; then
        break
    fi
    sleep 1
done

certificate_output="$project_root/remote-server-${server_host}-ca-${release_name}.crt"
ssh "${ssh_options[@]}" "$target" \
    "cd '$release_directory' && sudo docker compose exec -T gateway cat /data/caddy/pki/authorities/local/root.crt" \
    >"$certificate_output"
chmod 0644 "$certificate_output"
server_id="$(ssh "${ssh_options[@]}" "$target" \
    "cd '$release_directory' && sudo docker compose run --rm --no-deps remote-server server-info" \
    | awk '/^Server ID: / {print $3}')"
write_client_configuration "$certificate_output" "$server_id" "$release_public_key"

echo "Deployment complete."
echo "Endpoint: https://$server_host"
echo "Public CA certificate: $certificate_output"
if command -v openssl >/dev/null 2>&1; then
    openssl x509 -in "$certificate_output" -noout -fingerprint -sha256
fi
echo "If this is a cloud VM, also allow inbound TCP/443 in its security group."
echo "Also allow TURN TCP/UDP 3478 and UDP 49160-49200 in the cloud security group."
