PlaDesk - Windows x64 installed runtime

Run PlaDesk-Setup-x.y.z.exe and approve the Windows UAC prompt. The installer
extracts and verifies one version-coherent runtime, then copies it into the protected Program
Files directory, the host service is registered for automatic startup, and Start
Menu plus common-desktop shortcuts and a Windows Apps uninstall entry are created. The main
executable, setup and shortcuts use the same embedded multi-resolution PlaDesk icon. The installer then opens the
installed copy as the ordinary desktop user. Ordinary login and desktop control stay unelevated.

Double-click pladesk-uninstall.exe for a recoverable removal. The matching
PowerShell scripts remain available for diagnostics and recovery.

Self-hosted builds can bundle the account server address and its public CA. Enter your PlaDesk
account password; no account password or server private key is included.

This package is unsigned and intended for personal testing. A successful
cross-build or Wine startup is not Windows hardware or end-to-end validation.
PlaDesk probes Windows Media Foundation and supported vendor backends for
low-latency hardware H.264 encoding. If no usable hardware encoder is present,
it falls back to JPEG. GPU presentation is handled by Qt Quick. The active
codec/backend is shown in the application; this cross build does not claim
that every Windows GPU or driver exposes a supported hardware encoder.

This bootstrap package includes pladesk-updater.exe, pladesk-host-service.exe,
pladesk-agent-host.exe and pladesk-session-host.exe. The host service tracks active console and RDP sessions
and maintains separate ordinary-desktop and locked Winlogon helpers. The Winlogon helper can relay
the sign-in screen and bounded keyboard, text, pointer and wheel input without placing the account
or network stack in the LocalSystem process. Ctrl+Alt+Delete and general UAC consent control are not
enabled. Do not delete either host executable. After installing this package
once, complete runtime updates are downloaded as verified setup EXEs from the
personal server. The same installer stops the service, replaces the complete runtime and restarts
the ordinary-user UI. Only the short-lived maintenance helper requests administrator
permission; the daily UI remains unelevated and can be hidden in the Windows
notification area while the host service keeps running.

PlaDesk 0.7.1 and later resolve the protected installation from the registered
RemoteHostService even if the update was started from another copy.
Update failures restore the previous runtime, reopen it when possible, and write
the exact maintenance result to C:\ProgramData\PlaDesk\update.log.
The host service records child launch/authentication failures and recovery in
C:\ProgramData\PlaDesk\host-service.log. The per-user Agent Host records account
and session activity under the user's LocalAppData PlaDesk directory.

PlaDesk captures up to four local XInput controllers and links the MIT-licensed
ViGEmClient directly. On the controlled computer it creates native Xbox 360
virtual devices and forwards vibration back to the physical controller. The
installer includes the official production-signed ViGEmBus 1.22.0 setup and
installs it only if the shared system driver is absent. A Windows restart may
be required after its first installation. PlaDesk does not remove this shared
driver during uninstall because other controller software may use it.

ViGEmBus was retired by its publisher in 2023 and receives no further security
or compatibility updates. It remains the no-license Windows 10/11 backend used
by this personal build; the pinned installer and ViGEmClient source are verified
with SHA-512 by scripts/bootstrap-windows-gamepad.sh. Driver state is recorded in
gamepad-driver-status.txt, and the session toolbar shows whether the controlled
computer is ready.

Official components: https://github.com/nefarius/ViGEmBus/releases/tag/v1.22.0
and https://github.com/nefarius/ViGEmClient

Independent Windows resolution requires the publisher-signed RemoteIdd UMDF/
IddCx package under drivers\RemoteIdd. The installer verifies its catalog before
staging it with pnputil. If the package is absent or invalid, PlaDesk continues in
physical-mirror mode and does not advertise virtual-display support. The Host
service owns the software device; stopping/uninstalling PlaDesk removes that
device, and uninstall removes only PlaDesk's own display package.

After installation, open an elevated PowerShell in the PlaDesk Host directory
and run:

  .\verify-pladesk-capabilities.ps1 -RequireSecureDesktop -RequireVirtualDisplay

The check only succeeds when the current Host service cycle authenticated both
the Default and Winlogon desktop helpers, the signed driver exists in the
Driver Store, and Windows reports a healthy PlaDesk Virtual Display device.

Third-party notices are in licenses/. Libraries are dynamically linked; keep
their notices when redistributing. Corresponding dependency versions and build
instructions are in the project's pinned vcpkg manifest and local overlays.
