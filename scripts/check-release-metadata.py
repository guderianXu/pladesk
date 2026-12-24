#!/usr/bin/env python3
"""Validate PlaDesk's single-source release version contract."""

from __future__ import annotations

import argparse
import json
import pathlib
import re
import sys


ROOT = pathlib.Path(__file__).resolve().parent.parent


def project_version() -> tuple[str, int]:
    cmake = (ROOT / "CMakeLists.txt").read_text(encoding="utf-8")
    match = re.search(r"project\(PlaDesk VERSION (\d+)\.(\d+)\.(\d+)", cmake)
    if not match:
        raise ValueError("CMake project version is missing")
    major, minor, patch = (int(value) for value in match.groups())
    return f"{major}.{minor}.{patch}", major * 10000 + minor * 100 + patch


def validate_template(version: str) -> None:
    template = (ROOT / "packaging/pladesk-release.json.in").read_text(encoding="utf-8")
    required = (
        '"version": "@PROJECT_VERSION@"',
        '"versionCode": @REMOTE_VERSION_CODE@',
        '"windows": "PlaDesk-Setup-@PROJECT_VERSION@.exe"',
        '"ubuntu": "pladesk-rdp_@PROJECT_VERSION@_amd64.deb"',
        '"android": "PlaDesk-Android-@PROJECT_VERSION@-arm64-debug.apk"',
        '"keepPrevious": 1',
    )
    missing = [value for value in required if value not in template]
    if missing:
        raise ValueError(f"release template is missing contracts: {missing}")
    readme = (ROOT / "README.md").read_text(encoding="utf-8")
    stale = sorted(set(re.findall(r"PlaDesk-Setup-(\d+\.\d+\.\d+)\.exe", readme)) - {version})
    if stale:
        print(f"warning: README contains historical installer examples: {', '.join(stale)}")


def validate_package_manifest(version: str) -> None:
    manifest = json.loads((ROOT / "vcpkg.json").read_text(encoding="utf-8"))
    declared = manifest.get("version-semver")
    if declared != version:
        raise ValueError(
            f"vcpkg manifest version {declared!r} does not match CMake project version {version!r}"
        )


def validate_generated(path: pathlib.Path, version: str, version_code: int) -> None:
    data = json.loads(path.read_text(encoding="utf-8"))
    if data.get("schema") != 1 or data.get("product") != "PlaDesk":
        raise ValueError("invalid release metadata identity")
    if data.get("version") != version or data.get("versionCode") != version_code:
        raise ValueError("generated version does not match CMake project version")
    if data.get("channel") not in {"stable", "beta", "nightly"}:
        raise ValueError("invalid release channel")
    artifacts = data.get("artifacts", {})
    expected_artifacts = {
        "windows": f"PlaDesk-Setup-{version}.exe",
        "ubuntu": f"pladesk-rdp_{version}_amd64.deb",
        "android": f"PlaDesk-Android-{version}-arm64-debug.apk",
    }
    if artifacts != expected_artifacts:
        raise ValueError(
            f"artifact names do not match the packaged release: {artifacts!r}"
        )
    retention = data.get("retention", {})
    if retention.get("keepCurrent") is not True or retention.get("keepPrevious") != 1:
        raise ValueError("release rollback retention contract changed")


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("metadata", nargs="?", type=pathlib.Path)
    parser.add_argument("--source-only", action="store_true")
    args = parser.parse_args()
    try:
        version, version_code = project_version()
        validate_template(version)
        validate_package_manifest(version)
        if not args.source_only:
            if args.metadata is None:
                raise ValueError("generated metadata path is required")
            validate_generated(args.metadata, version, version_code)
    except (OSError, ValueError, json.JSONDecodeError) as error:
        print(f"release metadata check failed: {error}", file=sys.stderr)
        return 1
    print(f"Release metadata contract passed for PlaDesk {version} ({version_code}).")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
