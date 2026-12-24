#!/usr/bin/env python3
"""Reject newly introduced English-only literal UI text in the Chinese shell.

Protocol/product names are intentionally allowed. Runtime diagnostics are audited
separately because many are developer-facing and need structured error codes before
they can be translated safely.
"""

from __future__ import annotations

import pathlib
import re
import sys


ROOT = pathlib.Path(__file__).resolve().parents[1]
PROPERTY = re.compile(
    r"(?:text|placeholderText|title|ToolTip\.text|Accessible\.name|Accessible\.description)"
    r"\s*:\s*\"([^\"]+)\""
)
CJK = re.compile(r"[\u3400-\u4dbf\u4e00-\u9fff]")
ASCII_WORD = re.compile(r"[A-Za-z]{2,}")
ALLOWED_TECHNICAL = {
    "PlaDesk",
    "RDP",
    "Agent",
    "Ctrl+Alt+Del",
    "H.264",
    "HEVC",
}


def main() -> int:
    failures: list[str] = []
    for path in sorted((ROOT / "qml").rglob("*.qml")):
        for line_number, line in enumerate(path.read_text(encoding="utf-8").splitlines(), 1):
            for match in PROPERTY.finditer(line):
                value = match.group(1).strip()
                if (
                    ASCII_WORD.search(value)
                    and not CJK.search(value)
                    and value not in ALLOWED_TECHNICAL
                    and not value.startswith("#")
                ):
                    failures.append(
                        f"{path.relative_to(ROOT)}:{line_number}: English-only UI literal: {value!r}"
                    )
                if CJK.search(value):
                    failures.append(
                        f"{path.relative_to(ROOT)}:{line_number}: translatable UI literal must use qsTr(): {value!r}"
                    )

    accessibility_contracts = {
        ROOT / "qml/components/AppButton.qml": "Accessible.name: text",
        ROOT / "qml/components/AppCheckBox.qml": "Accessible.name: text",
        ROOT / "qml/components/LabeledField.qml": "Accessible.name: labelText.text",
    }
    for path, contract in accessibility_contracts.items():
        if contract not in path.read_text(encoding="utf-8"):
            failures.append(f"{path.relative_to(ROOT)}: missing accessibility contract {contract!r}")

    if failures:
        print("\n".join(failures), file=sys.stderr)
        return 1
    print("QML localization and base accessibility contracts passed.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
