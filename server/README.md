# PlaDesk self-hosted server

This directory is an independently buildable C++20 control plane for the
native Agent connection mode. Desktop payloads travel peer-to-peer (or through
TURN), never through this HTTP service.

Implemented control-plane endpoints:

- `GET /healthz`
- `GET /v1/server/info`
- `POST /v1/auth/login`
- `POST /v1/auth/logout`
- `POST/GET /v1/devices` (owner enrollment and listing)
- `PATCH/DELETE /v1/devices/{id}` (owner rename and revoke)
- `POST /v1/device/heartbeat` and `GET /v1/device/sessions`
- `GET /v1/agent/ice-config` (short-lived STUN/TURN configuration)
- `POST/GET/DELETE /v1/agent/sessions[/{id}]`
- `POST /v1/agent/sessions/{id}/answer`
- `POST /v1/agent/sessions/{id}/candidates`

The JSON contract and authentication schemes are documented in
[`../protocol/agent-control-api.md`](../protocol/agent-control-api.md). Offers
and answers carry Ed25519 signatures over ephemeral X25519 keys and the
complete libdatachannel SDP descriptions, including DTLS fingerprints. The
server verifies them before persisting a state change. ICE candidates are
structured candidate/media-id pairs. The service relays identity, presence and
connection metadata only; it does not relay desktop pixels, input, clipboard
or audio.

The service binds to loopback by default. The deployment bundle places it on a
private Docker network behind Caddy HTTPS. Never publish port 8080 directly.

## Local build

Ubuntu 24.04 dependencies:

```bash
sudo apt install cmake ninja-build g++ libboost-dev libboost-system-dev \
  libssl-dev libsqlite3-dev
cmake -S server -B build-server -G Ninja
cmake --build build-server
ctest --test-dir build-server --output-on-failure
```

Initialize a local owner account and start the API:

```bash
export REMOTE_SERVER_DATA_DIR="$PWD/.local-server-data"
./build-server/pladesk-server init-owner --username owner
./build-server/pladesk-server serve
```

The optional setup API accepts a random 256-bit code stored as `owner-setup-code` in the data
directory. `POST /v1/setup/owner` is accepted only while no owner exists and only with that code;
successful binding deletes the code and returns the first login session. The bundled personal
client does not expose this path because the one-command deployment initializes its owner account
once on the server before clients log in.

`GET /v1/setup/status` reveals only whether initialization is required, the stable server ID and
the password-length policy. It never returns the setup code.

Passwords are derived with OpenSSL scrypt using a random salt. Session tokens
are random, stored only as SHA-256 digests, expire after 24 hours, and are all
revoked by a password reset. The Ed25519 server identity is stored separately
in `server-identity.pem`; copying the complete data directory preserves that
identity when the public IP changes.

## Account recovery

There is deliberately no unauthenticated Internet password-reset endpoint.
Run this from the server console instead:

```bash
pladesk-server reset-password
```

The command reads the new password without terminal echo, invalidates all
owner login sessions, and cancels offered/accepted Agent sessions while
retaining enrolled devices and their public-key identities.

## Deployment

From the repository root:

```bash
./scripts/deploy-self-hosted.sh --host 203.0.113.10 --user ubuntu --owner owner
```

OpenSSH requests the server password if a key is unavailable. It is never
passed as an argument or stored by the deployment script. The separate PlaDesk
owner password is requested interactively inside the new server container.

The deployment also creates a private TURN REST secret, configures coturn, and
starts it without exposing that secret to clients. In addition to TCP 443,
allow TCP/UDP 3478 and UDP 49160-49200 in the VM provider's security group.

Back up a running deployment:

```bash
./scripts/backup-self-hosted.sh 203.0.113.10 ubuntu
```

Restore the resulting archive while deploying a new, empty server:

```bash
./scripts/deploy-self-hosted.sh --host 203.0.113.20 --user ubuntu \
  --restore remote-server-backup-YYYYMMDDTHHMMSSZ.tar.gz
```

The backup contains password hashes, session token hashes, the private server
identity and the private deployment CA. Store it like a password. Restoring it
keeps the server identity stable while Caddy issues a new leaf certificate for
the new address. The restore command accepts regular files and directories only;
links and special files are rejected before anything is uploaded.
# Native deployment fallback

When Docker Hub cannot be reached, an Ubuntu/Debian server with existing nginx can use:

```bash
./scripts/deploy-self-hosted.sh --host <server-ip> --user <ssh-user> --owner <PlaDesk-user> --native
```

This prompts for SSH/sudo and, only on first deployment, the PlaDesk owner password. It builds and tests the server with one compiler job, installs `remote-agent` and `remote-agent-turn` systemd services, and adds a dedicated nginx HTTPS site without replacing existing sites. TCP 443/3478 and UDP 3478/49160–49200 must be allowed in the cloud security group. The private backend listens only on `127.0.0.1:28480`.

Native deployment also creates the read-only `/updates/windows-x64/` HTTPS namespace. The manifest
is served with `Cache-Control: no-store`; versioned single-file installer artifacts are immutable. Publish a
Windows release with `scripts/publish-windows-update.sh`. The publisher installs the setup EXE
before atomically replacing the manifest and verifies the public download through the deployment CA.
The manifest is an Ed25519-signed envelope: deployment creates the private release key at
`$XDG_CONFIG_HOME/remote/release-signing-ed25519.pem` (or `~/.config/remote/`) with mode 0600,
and the generated client trust bundle contains only its public key. Preserve this private key during
workstation migration; losing it requires importing a newly generated trust bundle on every client.
After verification it keeps the newest two installers by default (current plus rollback) and
deletes older matching artifacts; during the first installer release only, the newest legacy ZIP is
kept as a migration rollback. Use `--keep-releases` to select a bounded retention count of 1–10.

Obtain **only** `/var/lib/remote-server/tls/ca.crt` through authenticated SSH and save it as `assets/certs/personal-server-ca.pem`. Configure `assets/config/remote-server.json` as described in the [client setup guide](../README.md#自托管-agent-配置) before running CMake. Do not copy the CA private key or disable TLS verification. The leaf certificate lasts one year; rerun deployment before expiry (it renews when less than 30 days remain). Keep the CA and complete data directory during server migration so existing clients and device identities remain valid.

Status/logs: `sudo systemctl status remote-agent remote-agent-turn` and `sudo journalctl -u remote-agent`. The password-reset script detects this native mode. For a consistent native backup, stop `remote-agent`, archive `/var/lib/remote-server` with root permissions to a protected destination, and start it again. Native restore is a manual, explicit migration; the Docker backup/restore workflow must not be used against a native deployment.
