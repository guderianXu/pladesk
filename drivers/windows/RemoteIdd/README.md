# PlaDesk Indirect Display Driver

`RemoteIdd` is the Windows UMDF/IddCx component that gives the PlaDesk Agent an
independent desktop surface. It deliberately exposes no video transport: Windows
composes the virtual monitor and the existing Agent capture/codec pipeline consumes
that monitor through DXGI.

## Build and release boundary

Build on an x64 Windows 11 machine with Visual Studio 2022 and the matching Windows
Driver Kit installed:

```powershell
.\build-driver.ps1 -Configuration Release -Platform x64
```

The script builds the driver and stages `RemoteIddDriver.dll`,
`RemoteIddDriver.inf` and the generated catalog in `package\x64`. A production
package **must** have its catalog signed with the publisher's trusted code-signing
certificate before it is copied into the application installer. Test-signed output
is for an isolated development machine only and is never accepted by the release
packager.

The LocalSystem `RemoteHostService` creates the `RemoteVirtualDisplay` software
device. The Agent then uses the narrow RMVD v1 query/set-mode IOCTL contract from
`src/platform/WindowsVirtualDisplayProtocol.h`. A monitor is announced only after an
explicit activation request, and identical requests are idempotent.

This implementation follows Microsoft's MIT-licensed Indirect Display Driver sample
for the IddCx lifecycle and swap-chain draining pattern, with PlaDesk-specific mode,
security and hot-plug ownership.
