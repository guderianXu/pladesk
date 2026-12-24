# Ubuntu Wayland system-host boundary

PlaDesk has two deliberately separate Wayland host paths. They must never share
or overstate capabilities.

## Logged-in desktop path

The desktop application uses `org.freedesktop.portal.ScreenCast` and
`org.freedesktop.portal.RemoteDesktop`. It captures PipeWire frames and sends
input through the Portal-provided EIS file descriptor. `AvailableSourceTypes`
is queried at runtime; the `VIRTUAL` bit enables a compositor-created virtual
monitor, while its absence keeps the UI on physical mirroring.

This path is scoped to the current user session. A restore token can reduce
repeated selection work, but it is not a system authorization and must not be
used to claim GDM or locked-session access.

## Login and locked-session path

GDM is owned by a different user, D-Bus session, compositor and PipeWire
security domain. A normal desktop process and a root process that merely opens
the user's sockets are both invalid designs. The production system path needs:

1. a small root-owned broker with no video codec, account password or UI;
2. one least-privilege helper launched inside the selected graphical session;
3. an authenticated, versioned local IPC handshake bound to the session id and
   peer process identity;
4. a compositor-supported login surface. On GNOME this should integrate with
   GNOME Remote Desktop's system Remote Login facility, or an equivalent
   audited compositor component; it must not scrape GDM sockets;
5. an explicit transition from the login helper to the user's Portal helper
   after authentication, with all pressed input released and old frame/input
   handles revoked.

PlaDesk account credentials authenticate PlaDesk's signalling service. They are
not Linux login credentials and are never forwarded to GDM. The controller
types the operating-system password into the real login surface.

Until the system helper and compositor bridge complete their authenticated IPC
handshake, `secureDesktopCapability` remains false and the device UI must state
that login/lock control is unavailable. Falling back to XTest, opening another
user's Wayland socket, or reporting a black frame as a secure desktop is
forbidden.

GNOME Remote Login can already create and hand over a GDM greeter for RDP clients,
but it does not expose raw frames or input handles to an unrelated Agent protocol.
PlaDesk must either implement an audited GNOME/GRD integration accepted by that
component or tunnel a complete authenticated RDP connection. Merely detecting
`grdctl --system status` is a prerequisite diagnostic, not an implementation.

## Acceptance gate

- cold boot at GDM can be viewed and controlled without a locally logged-in
  user;
- lock, unlock, logout and user switch preserve one authenticated PlaDesk
  session without reusing stale input handles;
- the helper cannot capture or inject into a session other than the one named
  by the broker;
- uninstall removes the broker, helpers and policy files;
- Ubuntu LTS packages declare the exact supported GNOME/Mutter versions and
  fail closed elsewhere.
