#!/usr/bin/env python3
"""Check a portable Windows package's static PE import closure, not runtime behavior.

The package directory is the application's EXE directory. Imports may resolve
there or beside the importing image, case-insensitively. No host library paths
are searched. The explicit system allowlist assumes Windows 10/11; it does not
prove that optional Windows components are installed on a particular machine.
Dynamic LoadLibrary calls, symbol compatibility, and architecture compatibility
are outside this check. Delay-load directories are rejected, not silently skipped.
"""

import argparse
import os
from pathlib import Path
import re
import subprocess
import sys


# Windows OS components only. In particular, MinGW and MSVC redistributable
# runtimes (libgcc, libstdc++, vcruntime, msvcp, etc.) must be packaged.
SYSTEM_DLLS = frozenset("""
    advapi32.dll authz.dll avicap32.dll avrt.dll bcrypt.dll bcryptprimitives.dll cabinet.dll
    cfgmgr32.dll comctl32.dll comdlg32.dll credui.dll crypt32.dll cryptbase.dll
    cryptnet.dll cryptui.dll d2d1.dll d3d11.dll d3d12.dll d3d9.dll dcomp.dll
    dbghelp.dll dnsapi.dll dsound.dll dwmapi.dll dwrite.dll dxcore.dll dxgi.dll
    gdi32.dll gdiplus.dll hid.dll imagehlp.dll imm32.dll iphlpapi.dll kernel32.dll
    kernelbase.dll mf.dll mfplat.dll mfreadwrite.dll mmdevapi.dll mpr.dll
    msacm32.dll mscms.dll msvcrt.dll mswsock.dll ncrypt.dll netapi32.dll
    normaliz.dll ntdll.dll ole32.dll oleacc.dll oleaut32.dll opengl32.dll
    powrprof.dll propsys.dll psapi.dll rasapi32.dll rpcrt4.dll runtimeobject.dll
    secur32.dll sensapi.dll setupapi.dll shcore.dll shell32.dll shlwapi.dll
    sspicli.dll ucrtbase.dll user32.dll userenv.dll usp10.dll uxtheme.dll
    version.dll wevtapi.dll windowscodecs.dll winhttp.dll wininet.dll winmm.dll swdevice.dll
    winscard.dll winspool.drv wintrust.dll winusb.dll wlanapi.dll wldap32.dll
    ws2_32.dll wtsapi32.dll xinput1_4.dll xinput9_1_0.dll
""".split())

# Exact Windows API-set contract names, not an unrestricted api-ms/ext-ms prefix.
# API sets are OS-provided contracts: https://learn.microsoft.com/windows/win32/apiindex/windows-apisets
API_SETS = frozenset("""
    api-ms-win-core-path-l1-1-0.dll
    api-ms-win-core-synch-l1-2-0.dll
    api-ms-win-core-winrt-error-l1-1-0.dll
    api-ms-win-core-winrt-error-l1-1-1.dll
    api-ms-win-core-winrt-l1-1-0.dll
    api-ms-win-core-winrt-string-l1-1-0.dll
    api-ms-win-shcore-scaling-l1-1-1.dll
""".split()) | frozenset(
    f"api-ms-win-crt-{part}-l1-1-0.dll"
    for part in (
        "conio", "convert", "environment", "filesystem", "heap", "locale",
        "math", "multibyte", "private", "process", "runtime", "stdio",
        "string", "time", "utility",
    )
)


def pe_imports(path):
    """Read direct imports using GNU objdump; fail closed on unsupported input."""
    result = subprocess.run(
        ["x86_64-w64-mingw32-objdump", "-p", str(path)],
        capture_output=True, text=True, errors="replace", timeout=30,
        env={**os.environ, "LC_ALL": "C"},
    )
    if result.returncode:
        detail = result.stderr.strip() or "objdump returned no diagnostic"
        raise ValueError(f"cannot inspect PE image: {detail}")
    if not re.search(r"\bfile format pei-\S+", result.stdout):
        raise ValueError("not a PE executable image")
    if result.stderr.strip():
        raise ValueError(f"objdump diagnostic: {result.stderr.strip()}")
    delay = re.search(
        r"^Entry d\s+([0-9a-f]+)\s+([0-9a-f]+)\s+Delay Import Directory",
        result.stdout, re.MULTILINE | re.IGNORECASE,
    )
    if delay and any(int(value, 16) for value in delay.groups()):
        raise ValueError("delay-load import directory requires separate validation")
    imports = re.findall(r"^\s*DLL Name:\s*(\S+)\s*$", result.stdout, re.MULTILINE)
    table = re.search(
        r"^Entry 1\s+([0-9a-f]+)\s+([0-9a-f]+)\s+Import Directory",
        result.stdout, re.MULTILINE | re.IGNORECASE,
    )
    if table and any(int(value, 16) for value in table.groups()) and not imports:
        raise ValueError("nonempty import directory was not decoded")
    return set(imports)


def check_package(root, inspect=pe_imports):
    """Return (number of checked images, list of errors)."""
    errors = []
    images = []
    files_by_directory = {}
    # Do not follow directory symlinks into unrelated installed libraries.
    for directory, subdirs, filenames in os.walk(
        root, followlinks=False,
        onerror=lambda error: errors.append(f"cannot enumerate package: {error}"),
    ):
        directory = Path(directory)
        for name in list(subdirs):
            if (directory / name).is_symlink():
                errors.append(f"{(directory / name).relative_to(root)}: symlink directory is not portable")
                subdirs.remove(name)
        entries = files_by_directory.setdefault(directory, {})
        for name in sorted(filenames):
            path = directory / name
            key = name.casefold()
            if key in entries:
                errors.append(f"{path.relative_to(root)}: case-insensitive filename collision")
            entries[key] = path
            if path.suffix.casefold() in {".exe", ".dll"}:
                images.append(path)
            if path.is_symlink():
                errors.append(f"{path.relative_to(root)}: symlink file is not portable")

    if not images:
        errors.append("no .exe or .dll images found")
    for path in sorted(images):
        label = path.relative_to(root)
        if path.is_symlink():
            continue
        try:
            imports = inspect(path)
        except (OSError, ValueError, subprocess.SubprocessError) as error:
            errors.append(f"{label}: {error}")
            continue
        for dependency in sorted(imports, key=str.casefold):
            key = dependency.casefold()
            if "/" in key or "\\" in key or ":" in key:
                errors.append(f"{label}: unsupported import path {dependency}")
                continue
            candidate = (
                files_by_directory.get(path.parent, {}).get(key)
                or files_by_directory.get(root, {}).get(key)
            )
            if candidate is not None:
                if candidate.suffix.casefold() not in {".exe", ".dll"}:
                    errors.append(f"{label}: packaged import {dependency} is not a checked PE image")
            elif key not in SYSTEM_DLLS and key not in API_SETS:
                errors.append(f"{label}: missing non-system import {dependency}")
    return len(images), errors


def main(argv=None):
    parser = argparse.ArgumentParser(
        description="Check static PE imports in a Windows package; no Windows execution.",
        epilog="Requires x86_64-w64-mingw32-objdump. See this script's documented system allowlist. "
               "Delay-load imports fail closed; LoadLibrary calls are not checked.",
    )
    parser.add_argument("package_dir", type=Path, help="package root (application EXE directory)")
    args = parser.parse_args(argv)
    root = args.package_dir.resolve()
    if not root.is_dir():
        parser.error(f"not a package directory: {root}")
    count, errors = check_package(root)
    if errors:
        for error in errors:
            print(f"ERROR: {error}", file=sys.stderr)
        print(f"Static PE import check FAILED: {len(errors)} error(s), {count} image(s).", file=sys.stderr)
        return 1
    print(f"Static PE import closure OK: {count} image(s); Windows runtime behavior not tested.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
