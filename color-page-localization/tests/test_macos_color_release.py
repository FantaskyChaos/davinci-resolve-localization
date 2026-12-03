"""Tests for ColorPageLocalizer macOS 11+ Universal compatibility, /usr/bin/python3 (3.9) runtime, and DMG."""
from __future__ import annotations

import hashlib
import json
import plistlib
import re
import shutil
import stat
import subprocess
import sys
import tempfile
import time
import unittest
from pathlib import Path

BASE = Path(__file__).resolve().parents[1]
SCRIPTS = BASE / "scripts"
sys.path.insert(0, str(SCRIPTS))
import build_macos_release as rel

SYSTEM_PY = "/usr/bin/python3"
RELEASE_VERSION = rel.RELEASE_VERSION
RELEASE_MACOS = rel.DEFAULT_RELEASE_MACOS
DMG_PATH = rel.DEFAULT_DMG_PATH
INSTALL_SCRIPT = RELEASE_MACOS / "scripts/install_color_cn.py"
PAYLOAD_DYLIB = RELEASE_MACOS / "payload/ColorPageLocalizer.dylib"
STAGE_APP = BASE / "build/dmg_stage/DaVinci Resolve 调色汉化安装器.app"

CLEAN_LIB_SAMPLE = Path(
    "/Applications/DaVinci Resolve/DaVinci Resolve.pre-ColorPageCN-20261201-005413-13e4dc47.app/Contents/Libraries/libBMDDavUI.dylib"
)
RESOLVE_EXE = Path("/Applications/DaVinci Resolve/DaVinci Resolve.app/Contents/MacOS/Resolve")


def sha256_file(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


class MacOSColorReleaseTests(unittest.TestCase):
    def test_versioned_manifest_universal_dylib_and_launcher_minos(self):
        self.assertIn(f"v{RELEASE_VERSION}", DMG_PATH.name)
        self.assertTrue(PAYLOAD_DYLIB.is_file())
        subprocess.run(["codesign", "--verify", "--strict", str(PAYLOAD_DYLIB)], check=True)

        manifest = json.loads((RELEASE_MACOS / "manifest.json").read_text(encoding="utf-8"))
        self.assertEqual(manifest["version"], RELEASE_VERSION)
        self.assertEqual(manifest["dmg_name"], DMG_PATH.name)
        self.assertEqual(manifest["dmg_sha256"], sha256_file(DMG_PATH))
        self.assertEqual(manifest["payload_sha256"], sha256_file(PAYLOAD_DYLIB))

        for target, expect_id in (
            (PAYLOAD_DYLIB, "@rpath/ColorPageLocalizer.dylib"),
            (STAGE_APP / "Contents/MacOS/ColorPageInstaller", None),
        ):
            lipo_out = subprocess.check_output(["lipo", "-info", str(target)], text=True)
            self.assertIn("x86_64", lipo_out)
            self.assertIn("arm64", lipo_out)
            for arch in ("x86_64", "arm64"):
                otool_out = subprocess.check_output(["otool", "-arch", arch, "-l", str(target)], text=True)
                m = re.search(r"cmd LC_BUILD_VERSION\s+cmdsize \d+\s+platform \d+\s+minos ([0-9.]+)", otool_out)
                self.assertIsNotNone(m, f"Missing LC_BUILD_VERSION on {target} ({arch})")
                self.assertEqual(m.group(1), "11.0")
                if expect_id:
                    self.assertIn(expect_id, otool_out)
                    self.assertNotIn("/tmp/", otool_out)

        with (STAGE_APP / "Contents/Info.plist").open("rb") as f:
            plist = plistlib.load(f)
        self.assertEqual(plist["CFBundleExecutable"], "ColorPageInstaller")
        self.assertEqual(plist["LSMinimumSystemVersion"], "11.0")
        self.assertEqual(plist["CFBundleShortVersionString"], RELEASE_VERSION)
        self.assertEqual(plist["CFBundleVersion"], RELEASE_VERSION)

    def test_shell_and_applescript_syntax(self):
        for cmd_file in list(RELEASE_MACOS.glob("*.command")) + list((BASE / "build/dmg_stage/终端备用安装").glob("*.command")):
            subprocess.run(["bash", "-n", str(cmd_file)], check=True)
            self.assertEqual(stat.S_IMODE(cmd_file.stat().st_mode) & 0o111, 0o111)
            self.assertIn(f"v{RELEASE_VERSION}", cmd_file.read_text(encoding="utf-8"))
        with tempfile.TemporaryDirectory() as td:
            subprocess.run(
                ["osacompile", "-o", str(Path(td) / "check.scpt"), str(BASE / "src/installer_gui.applescript")],
                check=True,
            )

    def test_single_dylib_fresh_install_upgrade_and_rollback_with_system_python39(self):
        if not CLEAN_LIB_SAMPLE.is_file():
            self.skipTest(f"Clean libBMDDavUI.dylib sample not available at {CLEAN_LIB_SAMPLE}")

        sys.path.insert(0, str(RELEASE_MACOS / "scripts"))
        from macho_load import slices

        with tempfile.TemporaryDirectory() as td:
            td_path = Path(td)
            fake_app = td_path / "DaVinci Resolve.app"
            (fake_app / "Contents/MacOS").mkdir(parents=True)
            (fake_app / "Contents/Libraries").mkdir(parents=True)
            (fake_app / "Contents/Resources/Fusion/Templates").mkdir(parents=True)
            backup_root = td_path / "backups"

            with (fake_app / "Contents/Info.plist").open("wb") as f:
                plistlib.dump(
                    {
                        "CFBundleIdentifier": "com.blackmagic-design.DaVinciResolve",
                        "CFBundleShortVersionString": "21.2.0",
                        "CFBundleVersion": "21.2.00005",
                    },
                    f,
                )

            if RESOLVE_EXE.is_file():
                shutil.copyfile(RESOLVE_EXE, fake_app / "Contents/MacOS/Resolve")
            else:
                shutil.copyfile("/usr/bin/true", fake_app / "Contents/MacOS/Resolve")
            (fake_app / "Contents/MacOS/Resolve").chmod(0o755)

            orig_lib = fake_app / "Contents/Libraries/libBMDDavUI.dylib"
            shutil.copyfile(CLEAN_LIB_SAMPLE, orig_lib)
            orig_sha = sha256_file(orig_lib)

            # Use Apple built-in /usr/bin/python3 (3.9.x) to match real macOS user environment!
            insp = json.loads(
                subprocess.check_output(
                    [SYSTEM_PY, "-B", str(INSTALL_SCRIPT), "inspect", "--app", str(fake_app)],
                    text=True,
                )
            )
            self.assertEqual(insp["davui_arches"], ["x86_64", "arm64"])
            self.assertFalse(insp["already_loaded"])
            self.assertTrue(insp["ready"], insp)

            res_install = json.loads(
                subprocess.check_output(
                    [
                        SYSTEM_PY, "-B", str(INSTALL_SCRIPT),
                        "install", "--app", str(fake_app),
                        "--backup-root", str(backup_root),
                        "--allow-non-root-for-test", "--apply",
                    ],
                    text=True,
                )
            )
            self.assertEqual(res_install["state"], "installed")
            self.assertTrue(res_install["signature_verified"])
            companion = fake_app / "Contents/Libraries/ColorPageLocalizer.dylib"
            self.assertTrue(companion.is_file())
            subprocess.run(["codesign", "--verify", "--strict", str(orig_lib)], check=True)
            subprocess.run(["codesign", "--verify", "--strict", str(companion)], check=True)

            sl = slices(orig_lib.read_bytes())
            self.assertEqual(sorted(v["arch"] for v in sl.values()), ["arm64", "x86_64"])
            for info in sl.values():
                self.assertIn("@rpath/ColorPageLocalizer.dylib", info["paths"])

            res_upgrade = json.loads(
                subprocess.check_output(
                    [
                        SYSTEM_PY, "-B", str(INSTALL_SCRIPT),
                        "install", "--app", str(fake_app),
                        "--backup-root", str(backup_root),
                        "--allow-non-root-for-test", "--apply",
                    ],
                    text=True,
                )
            )
            self.assertEqual(res_upgrade["state"], "updated")
            self.assertTrue(res_upgrade["signature_verified"])

            res_rb = json.loads(
                subprocess.check_output(
                    [
                        SYSTEM_PY, "-B", str(INSTALL_SCRIPT),
                        "rollback", "--app", str(fake_app),
                        "--backup-root", str(backup_root),
                        "--allow-non-root-for-test", "--apply",
                    ],
                    text=True,
                )
            )
            self.assertEqual(res_rb["state"], "rolled_back")
            self.assertEqual(sha256_file(orig_lib), orig_sha)
            self.assertFalse(companion.exists())

            res_re = json.loads(
                subprocess.check_output(
                    [
                        SYSTEM_PY, "-B", str(INSTALL_SCRIPT),
                        "install", "--app", str(fake_app),
                        "--backup-root", str(backup_root),
                        "--allow-non-root-for-test", "--apply",
                    ],
                    text=True,
                )
            )
            self.assertEqual(res_re["state"], "installed")

    def test_legacy_full_app_backup_rollback_with_system_python39(self):
        if not CLEAN_LIB_SAMPLE.is_file():
            self.skipTest(f"Clean libBMDDavUI.dylib sample not available at {CLEAN_LIB_SAMPLE}")

        sys.path.insert(0, str(RELEASE_MACOS / "scripts"))
        from macho_load import add_load_all_arches

        with tempfile.TemporaryDirectory() as td:
            td_path = Path(td)
            apps_dir = td_path / "ResolveDir"
            fake_app = apps_dir / "DaVinci Resolve.app"
            legacy_bak = apps_dir / "DaVinci Resolve.pre-ColorPageCN-20261201-005413-13e4dc47.app"
            for root in (fake_app, legacy_bak):
                (root / "Contents/MacOS").mkdir(parents=True)
                (root / "Contents/Libraries").mkdir(parents=True)
                with (root / "Contents/Info.plist").open("wb") as f:
                    plistlib.dump(
                        {
                            "CFBundleIdentifier": "com.blackmagic-design.DaVinciResolve",
                            "CFBundleShortVersionString": "21.2.0",
                            "CFBundleVersion": "21.2.00005",
                        },
                        f,
                    )

            clean_bytes = CLEAN_LIB_SAMPLE.read_bytes()
            clean_sha = hashlib.sha256(clean_bytes).hexdigest()
            (legacy_bak / "Contents/Libraries/libBMDDavUI.dylib").write_bytes(clean_bytes)

            # Simulate installed legacy state in fake_app + ColorPageCN-install-*.json
            patched_lib = fake_app / "Contents/Libraries/libBMDDavUI.dylib"
            patched_lib.write_bytes(add_load_all_arches(clean_bytes, "@rpath/ColorPageLocalizer.dylib"))
            subprocess.run(["codesign", "--force", "--sign", "-", "--timestamp=none", str(patched_lib)], check=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
            companion = fake_app / "Contents/Libraries/ColorPageLocalizer.dylib"
            shutil.copyfile(PAYLOAD_DYLIB, companion)

            report_json = apps_dir / "ColorPageCN-install-20261201-005413-13e4dc47.json"
            report_json.write_text(
                json.dumps(
                    {
                        "state": "installed",
                        "app": str(fake_app),
                        "backup": str(legacy_bak),
                        "version": "21.2.0",
                    },
                    indent=2,
                ),
                encoding="utf-8",
            )

            empty_backup_root = td_path / "empty_backups"
            res_rb = json.loads(
                subprocess.check_output(
                    [
                        SYSTEM_PY, "-B", str(INSTALL_SCRIPT),
                        "rollback", "--app", str(fake_app),
                        "--backup-root", str(empty_backup_root),
                        "--allow-non-root-for-test", "--apply",
                    ],
                    text=True,
                )
            )
            self.assertEqual(res_rb["state"], "rolled_back")
            self.assertEqual(sha256_file(patched_lib), clean_sha)
            self.assertFalse(companion.exists())
            self.assertEqual(json.loads(report_json.read_text(encoding="utf-8"))["state"], "rolled_back")

    def test_dmg_mounts_cleanly_and_contains_expected_files(self):
        self.assertTrue(DMG_PATH.is_file())
        with tempfile.TemporaryDirectory() as td:
            mnt = Path(td) / "mnt"
            mnt.mkdir()
            subprocess.run(
                ["hdiutil", "attach", "-nobrowse", "-readonly", "-mountpoint", str(mnt), str(DMG_PATH)],
                check=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
            )
            try:
                app = mnt / "DaVinci Resolve 调色汉化安装器.app"
                self.assertTrue(app.is_dir())
                usage = mnt / "使用说明.txt"
                self.assertTrue(usage.is_file())
                self.assertIn(f"v{RELEASE_VERSION}", usage.read_text(encoding="utf-8"))
                self.assertTrue((mnt / "终端备用安装/安装调色页面汉化.command").is_file())
                self.assertEqual(list(mnt.rglob(".DS_Store")), [])
                self.assertEqual(list(mnt.rglob("__pycache__")), [])
                subprocess.run(["codesign", "--verify", "--deep", "--strict", str(app)], check=True)
                lipo_app = subprocess.check_output(["lipo", "-info", str(app / "Contents/MacOS/ColorPageInstaller")], text=True)
                self.assertIn("x86_64", lipo_app)
                self.assertIn("arm64", lipo_app)

                res_dir = app / "Contents/Resources"
                py_resolved = subprocess.check_output(
                    [str(app / "Contents/MacOS/ColorPageInstaller"), "--selftest-paths"],
                    text=True,
                ).strip()
                self.assertEqual(Path(py_resolved).resolve(), (res_dir / "scripts/install_color_cn.py").resolve())
                self.assertTrue(Path(py_resolved).is_file())
                insp_dmg = json.loads(
                    subprocess.check_output([SYSTEM_PY, "-B", py_resolved, "inspect"], text=True)
                )
                self.assertIn("version", insp_dmg)
            finally:
                for _ in range(3):
                    rc = subprocess.run(["hdiutil", "detach", str(mnt)], capture_output=True).returncode
                    if rc == 0:
                        break
                    time.sleep(0.5)


if __name__ == "__main__":
    unittest.main()
