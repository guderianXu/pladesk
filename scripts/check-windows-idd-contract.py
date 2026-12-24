#!/usr/bin/env python3
"""Fail-closed static checks for the PlaDesk Windows IDD source/package contract."""

from pathlib import Path
import re
import sys


ROOT = Path(__file__).resolve().parents[1]
PROTOCOL = ROOT / "src/platform/WindowsVirtualDisplayProtocol.h"
CLIENT = ROOT / "src/platform/WindowsVirtualDisplayClient.cpp"
DRIVER = ROOT / "drivers/windows/RemoteIdd/RemoteIddDriver.cpp"
INF = ROOT / "drivers/windows/RemoteIdd/RemoteIddDriver.inf"
PROJECT = ROOT / "drivers/windows/RemoteIdd/RemoteIddDriver.vcxproj"
INSTALL = ROOT / "packaging/windows/install-host-service.ps1"
UNINSTALL = ROOT / "packaging/windows/uninstall-host-service.ps1"
VERIFY = ROOT / "packaging/windows/verify-pladesk-capabilities.ps1"


def require(text: str, pattern: str, label: str, errors: list[str]) -> None:
    if not re.search(pattern, text, re.IGNORECASE | re.MULTILINE):
        errors.append(label)


def main() -> int:
    files = (PROTOCOL, CLIENT, DRIVER, INF, PROJECT, INSTALL, UNINSTALL, VERIFY)
    errors = [f"missing {path.relative_to(ROOT)}" for path in files if not path.is_file()]
    if errors:
        print("\n".join(errors), file=sys.stderr)
        return 1
    protocol, client, driver, inf, project, install, uninstall, verify = (
        path.read_text(encoding="utf-8-sig") for path in files
    )
    require(protocol, r"WindowsVirtualDisplayDeviceType\s*=\s*0x8337", "protocol device type drift", errors)
    require(protocol, r"WindowsVirtualDisplayQueryFunction\s*=\s*0x800", "query IOCTL drift", errors)
    require(protocol, r"WindowsVirtualDisplaySetModeFunction\s*=\s*0x801", "set IOCTL drift", errors)
    require(client, r"9f7de716\s*,\s*0x748a\s*,\s*0x4df7", "client interface GUID drift", errors)
    require(driver, r"9f7de716\s*,\s*0x748a\s*,\s*0x4df7", "driver interface GUID drift", errors)
    require(driver, r"EvtIddCxDeviceIoControl\s*=\s*RemoteIddDeviceIoControl", "missing IddCx IOCTL callback", errors)
    require(driver, r"IddCxMonitorArrival", "driver never announces monitor", errors)
    require(driver, r"IddCxMonitorDeparture", "driver never removes monitor", errors)
    require(driver, r"IddCxSwapChainFinishedProcessingFrame", "driver does not drain swap-chain", errors)
    require(driver, r"m_monitor\s*&&\s*m_activeMode\s*==\s*request\.mode", "same-mode activation is not idempotent", errors)
    require(inf, r"RemoteVirtualDisplay", "INF hardware ID mismatch", errors)
    require(inf, r"UmdfExtensions\s*=\s*IddCx0104", "INF IddCx version mismatch", errors)
    require(inf, r"HKR\s*,\s*,\s*Security\s*,\s*,\s*\"D:P", "INF device security is missing", errors)
    require(project, r"<IDDCX_VERSION_MINOR>4</IDDCX_VERSION_MINOR>", "project IddCx version mismatch", errors)
    require(install, r"Get-AuthenticodeSignature", "installer does not validate catalog signature", errors)
    require(install, r"pnputil\.exe\s+/add-driver", "installer does not stage IDD", errors)
    require(install, r"virtual-display-driver-status\.txt", "installer does not publish IDD readiness", errors)
    require(uninstall, r"pnputil\.exe\s+/delete-driver", "uninstaller does not remove IDD", errors)
    require(verify, r"Host ready on Winlogon desktop", "verifier does not inspect Winlogon bridge", errors)
    require(verify, r"Get-WindowsDriver\s+-Online", "verifier does not inspect Driver Store", errors)
    require(verify, r"Win32_PnPEntity", "verifier does not inspect the software display device", errors)
    require(verify, r"virtualDisplayReady[\s\S]{0,300}catalogProductionSigned", "verifier does not enforce a production catalog", errors)
    require(verify, r"RequireVirtualDisplay", "verifier has no strict virtual-display gate", errors)
    if "IDARG_OUT_MONITORDEPARTURE" in driver:
        errors.append("IddCxMonitorDeparture uses obsolete output arguments")
    if errors:
        for error in errors:
            print(f"ERROR: {error}", file=sys.stderr)
        return 1
    print("PlaDesk Windows IDD source/install contract OK; WDK compile and production signing remain separate gates.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
