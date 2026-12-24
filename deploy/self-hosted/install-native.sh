#!/usr/bin/env bash
# Run as root from an uploaded, versioned release when Docker registries are unavailable.
set -euo pipefail
public_host="${1:-}"
owner_user="${2:-owner}"
if [[ $EUID != 0 || ! "$public_host" =~ ^[0-9]+\.[0-9]+\.[0-9]+\.[0-9]+$ \
    || ! "$owner_user" =~ ^[A-Za-z0-9._-]{3,64}$ ]]; then
    echo "Usage (root): install-native.sh <public-IPv4> <owner-username>" >&2
    exit 2
fi
release_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
data_root=/var/lib/remote-server
service_user=remote-agent
if [[ -e /etc/nginx/sites-enabled/remote-agent && ! -f /etc/systemd/system/remote-agent.service ]]; then
    echo "Unmanaged remote-agent nginx configuration exists; refusing to replace it." >&2
    exit 1
fi
if ! command -v nginx >/dev/null; then
    echo "Native deployment requires an existing nginx installation." >&2
    exit 1
fi
if ! test -f /etc/systemd/system/remote-agent.service; then
    if ss -H -lntu | awk '{print $5}' | grep -Eq ':(443|28480|3478)$'; then
        echo "A required port (443, 28480, 3478) is already occupied." >&2
        exit 1
    fi
fi
turn_preinstalled=0
command -v turnserver >/dev/null && turn_preinstalled=1
export DEBIAN_FRONTEND=noninteractive NEEDRESTART_MODE=l
apt-get update -qq
apt-get install -y --no-install-recommends cmake g++ ninja-build libboost-dev \
    libboost-system-dev libssl-dev libsqlite3-dev coturn openssl ca-certificates
if (( ! turn_preinstalled )); then
    systemctl disable --now coturn
fi
cmake -S "$release_root/server" -B "$release_root/build-native" -G Ninja \
    -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON
cmake --build "$release_root/build-native" --parallel 1
ctest --test-dir "$release_root/build-native" --output-on-failure
if ! id "$service_user" >/dev/null 2>&1; then
    useradd --system --no-create-home --shell /usr/sbin/nologin "$service_user"
fi
install -d -m 0700 "$data_root" "$data_root/tls"
chown "root:$service_user" "$data_root"
chmod 0710 "$data_root"
install -d -m 0700 -o "$service_user" -g "$service_user" "$data_root/app" "$data_root/turn"
install -d -m 0755 "$release_root/bin"
install -m 0755 "$release_root/build-native/pladesk-server" "$release_root/bin/pladesk-server"
if [[ ! -s "$data_root/turn/secret" ]]; then
    openssl rand -hex -out "$data_root/turn/secret" 32
fi
chown "$service_user:$service_user" "$data_root/turn/secret"
chmod 0400 "$data_root/turn/secret"
turn_secret="$(<"$data_root/turn/secret")"
cat > "$data_root/turn/turnserver.conf" <<TURN
listening-port=3478
min-port=49160
max-port=49200
fingerprint
use-auth-secret
static-auth-secret=$turn_secret
realm=$public_host
external-ip=$public_host
no-multicast-peers
no-loopback-peers
no-cli
no-tls
no-dtls
stale-nonce=600
pidfile=/run/remote-agent-turn/turnserver.pid
userdb=/run/remote-agent-turn/turndb
log-file=stdout
TURN
unset turn_secret
chown "$service_user:$service_user" "$data_root/turn/turnserver.conf"
chmod 0400 "$data_root/turn/turnserver.conf"
if [[ ! -s "$data_root/tls/ca.crt" ]]; then
    openssl req -x509 -newkey rsa:3072 -nodes -sha256 -days 3650 \
        -keyout "$data_root/tls/ca.key" -out "$data_root/tls/ca.crt" \
        -subj '/CN=PlaDesk Personal Account CA' \
        -addext 'basicConstraints=critical,CA:TRUE,pathlen:0' \
        -addext 'keyUsage=critical,keyCertSign,cRLSign'
fi
if [[ ! -s "$data_root/tls/server.crt" ]] \
    || ! openssl x509 -checkend 2592000 -noout -in "$data_root/tls/server.crt"; then
    openssl req -new -newkey rsa:3072 -nodes -keyout "$data_root/tls/server.key" \
        -out "$data_root/tls/server.csr" -subj "/CN=$public_host"
    openssl x509 -req -in "$data_root/tls/server.csr" -CA "$data_root/tls/ca.crt" \
        -CAkey "$data_root/tls/ca.key" -CAcreateserial -days 365 -sha256 \
        -out "$data_root/tls/server.crt" \
        -extfile <(printf 'subjectAltName=IP:%s\nbasicConstraints=critical,CA:FALSE\nkeyUsage=critical,digitalSignature,keyEncipherment\nextendedKeyUsage=serverAuth\n' "$public_host")
fi
chmod 0600 "$data_root/tls/ca.key" "$data_root/tls/server.key"
export REMOTE_SERVER_DATA_DIR="$data_root/app"
if ! runuser -u "$service_user" -- "$release_root/bin/pladesk-server" has-owner; then
    runuser -u "$service_user" -- "$release_root/bin/pladesk-server" init-owner --username "$owner_user"
fi
cat > /etc/systemd/system/remote-agent.service <<UNIT
[Unit]
Description=PlaDesk personal account service
After=network.target
[Service]
User=$service_user
Group=$service_user
Environment=REMOTE_SERVER_BIND=127.0.0.1
Environment=REMOTE_SERVER_PORT=28480
Environment=REMOTE_SERVER_DATA_DIR=$data_root/app
Environment=REMOTE_SERVER_WORKERS=2
Environment=REMOTE_TURN_PUBLIC_HOST=$public_host
Environment=REMOTE_TURN_SECRET_FILE=$data_root/turn/secret
ExecStart=$release_root/bin/pladesk-server serve
Restart=on-failure
RestartSec=3
NoNewPrivileges=true
ProtectSystem=strict
ProtectHome=true
PrivateTmp=true
ReadWritePaths=$data_root/app
[Install]
WantedBy=multi-user.target
UNIT
cat > /etc/systemd/system/remote-agent-turn.service <<UNIT
[Unit]
Description=PlaDesk authenticated TURN relay
After=network.target
[Service]
User=$service_user
Group=$service_user
ExecStart=/usr/bin/turnserver -c $data_root/turn/turnserver.conf
RuntimeDirectory=remote-agent-turn
Restart=on-failure
RestartSec=3
NoNewPrivileges=true
ProtectSystem=strict
ProtectHome=true
PrivateTmp=true
[Install]
WantedBy=multi-user.target
UNIT
# The data root contains private material; services need traversal, not listing.
chown "root:$service_user" "$data_root"
chmod 0710 "$data_root"
cat > /etc/nginx/sites-available/remote-agent <<NGINX
server {
    listen 443 ssl;
    server_name $public_host;
    ssl_certificate $data_root/tls/server.crt;
    ssl_certificate_key $data_root/tls/server.key;
    ssl_protocols TLSv1.2 TLSv1.3;
    client_max_body_size 1m;
    add_header X-Content-Type-Options nosniff always;
    location = /updates/windows-x64/manifest.json {
        alias /var/www/remote-agent-updates/windows-x64/manifest.json;
        default_type application/json;
        add_header Cache-Control "no-store" always;
        add_header X-Content-Type-Options nosniff always;
    }
    location ~ ^/updates/windows-x64/((?:PlaDesk-Setup-[0-9]+\.[0-9]+\.[0-9]+\.exe)|(?:remote-runtime-[0-9]+\.[0-9]+\.[0-9]+\.zip))$ {
        alias /var/www/remote-agent-updates/windows-x64/\$1;
        default_type application/octet-stream;
        add_header Cache-Control "public, max-age=31536000, immutable" always;
        add_header X-Content-Type-Options nosniff always;
    }
    location / {
        proxy_pass http://127.0.0.1:28480;
        proxy_http_version 1.1;
        proxy_set_header Host \$host;
        # Replace, never append to, untrusted client forwarding headers.
        proxy_set_header X-Forwarded-For \$remote_addr;
        proxy_set_header X-Forwarded-Proto https;
        proxy_set_header Connection "";
    }
}
NGINX
install -d -m 0755 /var/www/remote-agent-updates/windows-x64
ln -sfn /etc/nginx/sites-available/remote-agent /etc/nginx/sites-enabled/remote-agent
nginx -t
systemctl daemon-reload
systemctl enable --now remote-agent remote-agent-turn
systemctl restart remote-agent remote-agent-turn
systemctl reload nginx
ln -sfn "$release_root" /opt/remote-server/current
if command -v ufw >/dev/null && ufw status | grep -q '^Status: active'; then
    ufw allow 443/tcp
    ufw allow 3478/tcp
    ufw allow 3478/udp
    ufw allow 49160:49200/udp
fi
echo "Native deployment complete; public CA: $data_root/tls/ca.crt"
echo "Preserve the entire data directory during migration. Re-deploy before the 1-year leaf certificate expires."
systemctl is-active remote-agent remote-agent-turn nginx
