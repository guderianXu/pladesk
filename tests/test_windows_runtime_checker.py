#!/usr/bin/env python3
"""Portable regression tests; no MinGW tools or Windows execution are required.

Run: python3 -B -m unittest discover -s tests -p 'test_windows_runtime_checker.py' -v
"""

from contextlib import redirect_stderr, redirect_stdout
import importlib.util
import io
import os
from pathlib import Path
import subprocess
import tempfile
import unittest
from unittest.mock import Mock, patch


SCRIPT = Path(__file__).resolve().parents[1] / "scripts" / "check-windows-runtime.py"
SPEC = importlib.util.spec_from_file_location("windows_runtime_checker", SCRIPT)
checker = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(checker)

PE_HEADER = "sample.exe:     file format pei-x86-64\n"
IMPORT_TABLE = "Entry 1 0000000000003eac 00000064 Import Directory [parts of .idata]\n"
EMPTY_IMPORT_TABLE = "Entry 1 0000000000000000 00000000 Import Directory\n"
EMPTY_DELAY_TABLE = "Entry d 0000000000000000 00000000 Delay Import Directory\n"


def objdump_result(stdout=PE_HEADER + EMPTY_IMPORT_TABLE + EMPTY_DELAY_TABLE,
                   stderr="", returncode=0):
    return subprocess.CompletedProcess([], returncode, stdout, stderr)


class PEImportsTests(unittest.TestCase):
    def inspect_output(self, stdout, stderr="", returncode=0):
        with patch.object(checker.subprocess, "run", return_value=objdump_result(
            stdout, stderr, returncode
        )):
            return checker.pe_imports(Path("/package/pladesk.exe"))

    def test_parses_realistic_objdump_imports_and_deduplicates(self):
        output = PE_HEADER + IMPORT_TABLE + EMPTY_DELAY_TABLE + """
The Import Tables (interpreted .rdata section contents)
 00003eac 00004018 00000000 00000000 00004160 00003108

        DLL Name: KERNEL32.dll
        vma: Hint/Ord Member-Name Bound-To
        40b6 62 GetLastError
        DLL Name: Qt6Core.dll
        DLL Name: KERNEL32.dll
"""
        path = Path("/package/pladesk.exe")
        with patch.object(checker.subprocess, "run", return_value=objdump_result(output)) as run:
            self.assertEqual(checker.pe_imports(path),
                             {"KERNEL32.dll", "Qt6Core.dll"})
        args, kwargs = run.call_args
        self.assertEqual(args[0], ["x86_64-w64-mingw32-objdump", "-p", str(path)])
        self.assertEqual(kwargs["env"]["LC_ALL"], "C")
        self.assertGreater(kwargs["timeout"], 0)
        self.assertFalse(kwargs.get("shell", False))

    def test_zero_import_and_delay_directories_are_allowed(self):
        self.assertEqual(self.inspect_output(PE_HEADER + EMPTY_IMPORT_TABLE + EMPTY_DELAY_TABLE), set())

    def test_non_pe_images_are_rejected(self):
        for output in ("sample.dll: file format elf64-x86-64\n",
                       "sample.dll: file format pe-x86-64\n", "unrecognized output"):
            with self.subTest(output=output), self.assertRaisesRegex(ValueError, "not a PE"):
                self.inspect_output(output)

    def test_failed_objdump_is_rejected_with_diagnostic(self):
        for diagnostic in ("file format not recognized", ""):
            with self.subTest(diagnostic=diagnostic), self.assertRaisesRegex(
                ValueError, diagnostic or "objdump returned no diagnostic"
            ):
                self.inspect_output(PE_HEADER, diagnostic, returncode=1)

    def test_objdump_warning_is_not_ignored(self):
        with self.assertRaisesRegex(ValueError, "objdump diagnostic: corrupt section"):
            self.inspect_output(PE_HEADER, "corrupt section")

    def test_nonempty_undecoded_import_directory_fails_closed(self):
        for address, size in (("00001000", "00000000"), ("00000000", "00000064")):
            with self.subTest(address=address, size=size), self.assertRaisesRegex(
                ValueError, "nonempty import directory was not decoded"
            ):
                self.inspect_output(PE_HEADER + f"Entry 1 {address} {size} Import Directory\n")

    def test_nonempty_delay_directory_fails_even_when_direct_imports_parse(self):
        for address, size in (("00001000", "00000000"), ("00000000", "00000064")):
            with self.subTest(address=address, size=size), self.assertRaisesRegex(
                ValueError, "delay-load import directory requires separate validation"
            ):
                self.inspect_output(PE_HEADER + IMPORT_TABLE + " DLL Name: KERNEL32.dll\n"
                                    + f"Entry D {address} {size} Delay Import Directory\n")


class PackageClosureTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory(prefix="remote-windows-checker-tests-")
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name) / "package"
        self.root.mkdir()

    def add_file(self, relative_name):
        path = self.root / relative_name
        path.parent.mkdir(parents=True, exist_ok=True)
        # File contents are deliberately not executable; inspection is mocked.
        path.write_bytes(b"test fixture: objdump is mocked\n")
        return path

    def inspect_map(self, imports):
        return Mock(side_effect=lambda path: set(imports.get(path.relative_to(self.root).as_posix(), ())))

    def test_package_root_and_importer_directory_resolve_case_insensitively(self):
        for name in ("pladesk.EXE", "Qt6Core.DLL", "plugins/platforms/qwindows.dll",
                     "plugins/platforms/helper.DLL"):
            self.add_file(name)
        inspect = self.inspect_map({
            "pladesk.EXE": {"qt6core.dll", "KERNEL32.dll"},
            "plugins/platforms/qwindows.dll": {"QT6CORE.DLL", "HELPER.dll"},
        })
        count, errors = checker.check_package(self.root, inspect=inspect)
        self.assertEqual((count, errors), (4, []))
        self.assertEqual(inspect.call_count, 4)

    def test_missing_non_system_import_is_reported(self):
        self.add_file("pladesk.exe")
        count, errors = checker.check_package(self.root, inspect=self.inspect_map({
            "pladesk.exe": {"Qt6Core.dll", "libstdc++-6.dll", "vcruntime140.dll"},
        }))
        self.assertEqual(count, 1)
        self.assertEqual(set(errors), {
            f"pladesk.exe: missing non-system import {name}"
            for name in ("Qt6Core.dll", "libstdc++-6.dll", "vcruntime140.dll")
        })

    def test_other_package_directories_do_not_satisfy_imports(self):
        for name in ("pladesk.exe", "plugins/platforms/qwindows.dll",
                     "plugins/platforms/helper.dll", "plugins/parent.dll",
                     "plugins/imageformats/cousin.dll"):
            self.add_file(name)
        _, errors = checker.check_package(self.root, inspect=self.inspect_map({
            "pladesk.exe": {"helper.dll"},
            "plugins/platforms/qwindows.dll": {"parent.dll", "cousin.dll"},
        }))
        self.assertEqual(len(errors), 3, errors)
        for name in ("helper.dll", "parent.dll", "cousin.dll"):
            self.assertTrue(any(f"missing non-system import {name}" in error for error in errors))

    def test_host_path_does_not_satisfy_imports(self):
        self.add_file("pladesk.exe")
        host = Path(self.temporary.name) / "host-libraries"
        host.mkdir()
        (host / "external.dll").write_bytes(b"unrelated host DLL")
        with patch.dict(os.environ, {"PATH": str(host)}):
            _, errors = checker.check_package(self.root, inspect=self.inspect_map({
                "pladesk.exe": {"external.dll"},
            }))
        self.assertEqual(errors, ["pladesk.exe: missing non-system import external.dll"])

    def test_system_and_exact_api_set_allowlist_does_not_accept_arbitrary_prefixes(self):
        self.add_file("pladesk.exe")
        _, errors = checker.check_package(self.root, inspect=self.inspect_map({
            "pladesk.exe": {"KERNEL32.DLL", "API-MS-WIN-CRT-RUNTIME-L1-1-0.DLL",
                           "api-ms-win-fake-l1-1-0.dll", "ext-ms-win-fake-l1-1-0.dll"},
        }))
        self.assertEqual(set(errors), {
            "pladesk.exe: missing non-system import api-ms-win-fake-l1-1-0.dll",
            "pladesk.exe: missing non-system import ext-ms-win-fake-l1-1-0.dll",
        })

    def test_case_insensitive_filename_collision_is_rejected(self):
        self.add_file("Qt6Core.dll")
        self.add_file("qt6core.DLL")
        if len(list(self.root.iterdir())) != 2:
            self.skipTest("filesystem cannot represent case-only filename collisions")
        count, errors = checker.check_package(self.root, inspect=self.inspect_map({}))
        self.assertEqual(count, 2)
        self.assertTrue(any("case-insensitive filename collision" in error for error in errors))

    def test_unreferenced_non_pe_dll_is_still_rejected(self):
        self.add_file("pladesk.exe")
        self.add_file("plugins/not-pe.DLL")

        def output_for_file(command, **kwargs):
            if Path(command[-1]).name == "not-pe.DLL":
                return objdump_result("file format elf64-x86-64\n")
            return objdump_result()

        with patch.object(checker.subprocess, "run", side_effect=output_for_file):
            count, errors = checker.check_package(self.root)
        self.assertEqual(count, 2)
        self.assertEqual(errors, [f"{Path('plugins/not-pe.DLL')}: not a PE executable image"])

    def test_inspection_errors_are_reported_instead_of_crashing(self):
        self.add_file("pladesk.exe")
        for error in (FileNotFoundError("objdump not found"),
                      subprocess.TimeoutExpired("objdump", 30),
                      ValueError("cannot inspect PE image")):
            with self.subTest(error=error):
                count, errors = checker.check_package(self.root, inspect=Mock(side_effect=error))
                self.assertEqual(count, 1)
                self.assertEqual(len(errors), 1)
                self.assertIn("pladesk.exe:", errors[0])
                self.assertIn(str(error), errors[0])

    def test_import_paths_are_not_resolved_outside_package(self):
        self.add_file("pladesk.exe")
        _, errors = checker.check_package(self.root, inspect=self.inspect_map({
            "pladesk.exe": {"../outside.dll", r"..\outside.dll", "C:outside.dll"},
        }))
        self.assertEqual(len(errors), 3)
        self.assertTrue(all("unsupported import path" in error for error in errors))

    def test_empty_package_fails(self):
        self.assertEqual(checker.check_package(self.root), (0, ["no .exe or .dll images found"]))

    def test_main_reports_success_and_failure_exit_codes(self):
        self.add_file("pladesk.exe")
        cases = ((objdump_result(), 0, "closure OK"),
                 (objdump_result(PE_HEADER + IMPORT_TABLE + " DLL Name: missing.dll\n"),
                  1, "missing non-system import missing.dll"),
                 (objdump_result(PE_HEADER + "Entry d 1000 0040 Delay Import Directory\n"),
                  1, "delay-load import directory"),
                 (objdump_result("", "unrecognized input", 1), 1, "unrecognized input"))
        for result, status, message in cases:
            with self.subTest(status=status, message=message):
                stdout, stderr = io.StringIO(), io.StringIO()
                with patch.object(checker.subprocess, "run", return_value=result), \
                        redirect_stdout(stdout), redirect_stderr(stderr):
                    self.assertEqual(checker.main([str(self.root)]), status)
                self.assertIn(message, (stdout if status == 0 else stderr).getvalue())


if __name__ == "__main__":
    unittest.main()
