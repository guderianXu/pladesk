# Agent control API v1

The Agent control plane is JSON over HTTPS. The bundled deployment exposes it
only through Caddy on TCP 443; the internal HTTP port must remain private.
Request bodies are limited to 128 KiB and sensitive responses use `no-store`.

This API exchanges device identity, presence and connection negotiation. It
does not carry screen, input, clipboard, audio or gamepad bytes; after
signaling, those bytes (where implemented) use the authenticated peer
DataChannels described below.

## Authentication

- Owner endpoints use `Authorization: Bearer <login-token>`. Login tokens
  expire after 24 hours and their plaintext is never stored by the server.
- Agent endpoints use `Authorization: Device <device-token>`. A device token is
  returned only once during enrollment and the server stores only its SHA-256
  digest. Clients must place it in the operating-system credential store.
- The owner password authorizes enrollment but is never a device identity and
  never appears in the Agent protocol.

## Device lifecycle

1. `POST /v1/auth/login` with `username` and `password` obtains an owner token.
2. The client generates an Ed25519 key pair locally. It sends only the 32-byte
   public key, base64 encoded, to `POST /v1/devices` with `displayName`,
   `platform`, `protocolVersion: 1`, and `capabilities`.
3. The enrollment response contains the stable 32-hex-character device `id`
   and one-time `deviceToken`.
4. An Agent sends `POST /v1/device/heartbeat` with its current capabilities.
   Heartbeats form a 45-second lease; “online” is derived rather than stored as
   a permanent flag.
5. The owner can list, rename or revoke devices with `GET /v1/devices`,
   `PATCH /v1/devices/{id}` and `DELETE /v1/devices/{id}`. Revocation makes the
   device token unusable and cancels its active signaling sessions.

Each device in `GET /v1/devices` includes derived `online` and `busy` booleans.
`busy` is true only when the device is online and participates in an accepted,
non-expired Agent session. Offered, rejected, cancelled or expired sessions do
not make a device busy; lease expiry clears both `online` and `busy` without a
schema flag or background cleanup job.

Supported capability fields are `screenCapture`, `audioPlayback`,
`audioCapture`, `clipboard`, `fileTransfer`, `nativeGamepad`, and
`monitorCount` (0–32). Platform names are lowercase ASCII identifiers.

## Session signaling

The controller creates an offer with `POST /v1/agent/sessions`:

```json
{
  "controlledDeviceId": "32 lowercase hexadecimal characters",
  "ephemeralPublicKey": "base64 encoded 32-byte key",
  "nonce": "base64 encoded 32-byte random nonce",
  "signature": "base64 encoded 64-byte Ed25519 signature",
  "transportType": "offer",
  "transportDescription": "libdatachannel SDP offer",
  "candidates": [{"candidate": "ICE candidate", "mid": "0"}]
}
```

The target must currently be online. Offers expire after 120 seconds. The
controlled Agent polls `GET /v1/device/sessions`, then answers exactly once at
`POST /v1/agent/sessions/{id}/answer` with `accepted`, an ephemeral public key
when accepted, a 64-byte Ed25519 `signature`, `transportType: "answer"`, its
SDP `transportDescription`, and its initial candidates. A
rejection is also signed and uses an all-zero 32-byte answer key in its
transcript. Either participant can trickle more
candidates through `POST /v1/agent/sessions/{id}/candidates` and fetch the
current state with `GET /v1/agent/sessions/{id}`. Only the controller can
cancel with `DELETE /v1/agent/sessions/{id}`.

Every session object returned by the create, incoming-session and get-session
endpoints also contains `controllerPublicKey` and `controlledPublicKey`. Each
field is the base64-encoded, exactly 32-byte Ed25519 public key enrolled for
the immutable participant device ID. These are response-only values: clients
cannot supply or override them. Peers must verify the offer and answer
signatures against the corresponding stored key before accepting the session;
missing, revoked or malformed participant identities make the session
unavailable.

Session state transitions are:

```text
offered -> accepted -> cancelled
       \-> rejected
       \-> cancelled
```

Only the named controller and controlled device can read or mutate a session.
Candidate values and media IDs are relayed as `{candidate, mid}` objects.
Candidate values are bounded to 1024 bytes, media IDs to 64 bytes, and neither
may contain line breaks. Repeated candidates are idempotently ignored.

Signatures cover domain-separated, 32-bit big-endian length-prefixed fields.
The offer transcript is `remote-agent-offer-v2`, controller ID, controlled ID,
offer X25519 public key, nonce, transport type and complete SDP offer. The answer transcript is
`remote-agent-answer-v2`, session ID, both device IDs, the offer public key and
nonce, a one-byte accepted flag, the answer public key, both transport types,
and both complete SDP descriptions. This binds the DTLS fingerprints in SDP to
the enrolled Ed25519 device identities. The server verifies
the signature against the public key stored at enrollment before changing
session state. After verification, both peers derive the X25519 secret and a
32-byte HKDF-SHA256 key bound to the complete answer transcript.

## ICE and TURN

An authenticated Agent obtains current relay configuration with
`GET /v1/agent/ice-config`. The response contains standard `iceServers`, an
absolute `expiresAt`, and `ttlSeconds`. TURN usernames use
`<expiry-unix>:<device-id>` and expire after ten minutes. The credential is
derived by the control server from a deployment-only secret; the static secret
is never returned by the API or stored by an Agent.

Clients refresh this response before creating an ICE transport rather
than persisting TURN passwords. ICE candidates are still exchanged through the
session endpoints above.

## Recovery boundary

`remote-server reset-password` revokes owner login tokens and cancels all
offered or accepted Agent sessions in one recovery operation. Enrolled device
records and public keys remain, so password recovery does not silently delete
the user's machines. A separately revoked device cannot authenticate again.

The native client uses libdatachannel for ICE, DTLS and SCTP. It creates a
reliable ordered `remote.control.v1` DataChannel, an unordered zero-retry
`remote.video.v1` DataChannel, an unordered latest-state `remote.gamepad.v1`
DataChannel and a reliable ordered `remote.clipboard.v1` bulk DataChannel.
Application packets use AES-256-GCM with
direction-specific HKDF keys, per-channel sequence numbers and a fixed
1024-packet replay window derived from the authenticated X25519 media key.
Authentication is verified before replay state changes, and the window is
independent for every channel and direction. DTLS therefore is not
the only binding between the peer connection and the enrolled devices.

## Native desktop-video media core

The Agent media/runtime slice is bounded and authenticated, but it is not a
cross-platform end-user-ready product:

- AVF1 version 1 and its 52-byte header remain unchanged. JPEG keeps numeric
  codec ID `1`; H.264 is ID `2` and HEVC is ID `3`. H.264/HEVC payloads are
  complete, non-empty Annex-B access units. Frame dimensions, encoded bytes,
  fragment count and latest-frame replacement remain bounded.
- The codec abstraction performs a real runtime initialization and encode probe
  before selecting Linux VAAPI H.264 or HEVC. The active codec/backend and
  hardware flag are reported; a failed or unavailable probe falls back to
  bounded JPEG with an explicit diagnostic. The Qt compatibility capture path
  remains available on supported desktop paths.
- Authenticated Agent account/session orchestration, the bounded host-input
  protocol and platform injector, Agent runtime lifecycle, and desktop/Android
  UI management are implemented. Media and input start only after the signed
  session reaches the authenticated transport handoff.
- Ubuntu Wayland capture uses a user-approved ScreenCast/RemoteDesktop Portal
  session, PipeWire frames and a persistent EIS/libei input connection. The
  host queries `AvailableSourceTypes`; when the compositor reports the
  `VIRTUAL` bit, the authenticated session can switch between physical mirror
  and a compositor-created virtual monitor. The controller receives `applied`
  only after the replacement Portal session becomes active. This remains
  limited to the logged-in user session; lock/GDM control requires the separate
  system/compositor boundary in `docs/wayland-system-host.md`.
- Agent clipboard now synchronizes bounded UTF-8 text, HTML and normalized PNG
  in both directions. Transfers are fragmented, authenticated per fragment and
  protected against clipboard reflection loops. Agent audio and explicit file
  transfer are still not implemented and must not be advertised.
- Non-Linux hardware codecs and Android controlled-side capture remain
  unverified and must report fallback or unavailable rather than inferring
  capability from a platform name.
