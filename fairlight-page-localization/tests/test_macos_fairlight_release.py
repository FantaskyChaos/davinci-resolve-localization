"""Tests for FairlightCompleteLocalizer macOS 11+ Universal native .pkg installers, /usr/bin/python3 (3.9), and DMG."""
from __future__ import annotations

import hashlib
import json
import os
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
INSTALL_SCRIPT = RELEASE_MACOS / "scripts/install_fairlight_cn.py"
PAYLOAD_DYLIB = RELEASE_MACOS / "payload/FairlightCompleteLocalizer.dylib"
INSTALL_PKG = RELEASE_MACOS / rel.INSTALL_PKG_NAME
ROLLBACK_PKG = RELEASE_MACOS / rel.ROLLBACK_PKG_NAME
STAGE_DIR = BASE / "build/dmg_stage"

CLEAN_LIB_2121 = Path(
    "/Applications/DaVinci Resolve/DaVinci Resolve.app/Contents/Libraries/libBMDAudioPlugins.dylib"
)
CLEAN_LIB_2120 = Path(
    "/Applications/DaVinci Resolve/DaVinci Resolve.pre-FairlightCN-20261127-194651-17ea979f.app/Contents/Libraries/libBMDAudioPlugins.dylib"
)
RESOLVE_EXE = Path("/Applications/DaVinci Resolve/DaVinci Resolve.app/Contents/MacOS/Resolve")


def sha256_file(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def _pick_clean_lib() -> Path | None:
    from macho_load import slices

    for cand in (CLEAN_LIB_2121, CLEAN_LIB_2120):
        if cand.is_file():
            try:
                sl = slices(cand.read_bytes())
                if not any("@rpath/FairlightCompleteLocalizer.dylib" in info["paths"] for info in sl.values()):
                    return cand
            except Exception:
                continue
    return None


def _make_fake_resolve(app_dir: Path, clean_sample: Path, version: str = "21.2.1", build: str = "21.2.10007") -> Path:
    (app_dir / "Contents/MacOS").mkdir(parents=True, exist_ok=True)
    (app_dir / "Contents/Libraries").mkdir(parents=True, exist_ok=True)
    (app_dir / "Contents/Resources/Fusion/Templates").mkdir(parents=True, exist_ok=True)
    with (app_dir / "Contents/Info.plist").open("wb") as f:
        plistlib.dump(
            {
                "CFBundleIdentifier": "com.blackmagic-design.DaVinciResolve",
                "CFBundleShortVersionString": version,
                "CFBundleVersion": build,
            },
            f,
        )
    exe = app_dir / "Contents/MacOS/Resolve"
    shutil.copyfile(RESOLVE_EXE if RESOLVE_EXE.is_file() else "/usr/bin/true", exe)
    exe.chmod(0o755)
    orig_lib = app_dir / "Contents/Libraries/libBMDAudioPlugins.dylib"
    shutil.copyfile(clean_sample, orig_lib)
    return orig_lib


class MacOSFairlightReleaseTests(unittest.TestCase):
    def test_manifest_universal_dylib_and_pkg_metadata(self):
        self.assertIn(f"v{RELEASE_VERSION}", DMG_PATH.name)
        self.assertTrue(PAYLOAD_DYLIB.is_file())
        self.assertTrue(INSTALL_PKG.is_file())
        self.assertTrue(ROLLBACK_PKG.is_file())
        subprocess.run(["codesign", "--verify", "--strict", str(PAYLOAD_DYLIB)], check=True)

        manifest = json.loads((RELEASE_MACOS / "manifest.json").read_text(encoding="utf-8"))
        self.assertEqual(manifest["version"], RELEASE_VERSION)
        self.assertEqual(manifest["installer_kind"], "native_pkg_and_terminal")
        self.assertEqual(manifest["dmg_name"], DMG_PATH.name)
        self.assertEqual(manifest["dmg_sha256"], sha256_file(DMG_PATH))
        self.assertEqual(manifest["payload_sha256"], sha256_file(PAYLOAD_DYLIB))
        self.assertEqual(manifest["install_pkg_sha256"], sha256_file(INSTALL_PKG))
        self.assertEqual(manifest["rollback_pkg_sha256"], sha256_file(ROLLBACK_PKG))

        raw_strings = subprocess.check_output(["strings", str(PAYLOAD_DYLIB)], text=True)
        for forbidden in ("fairlight-ui-dump", "fsc_plugin_ui_probe"):
            self.assertNotIn(forbidden, raw_strings)

        lipo_out = subprocess.check_output(["lipo", "-info", str(PAYLOAD_DYLIB)], text=True)
        self.assertIn("x86_64", lipo_out)
        self.assertIn("arm64", lipo_out)
        for arch in ("x86_64", "arm64"):
            otool_out = subprocess.check_output(["otool", "-arch", arch, "-l", str(PAYLOAD_DYLIB)], text=True)
            m = re.search(r"cmd LC_BUILD_VERSION\s+cmdsize \d+\s+platform \d+\s+minos ([0-9.]+)", otool_out)
            self.assertIsNotNone(m, f"Missing LC_BUILD_VERSION on {PAYLOAD_DYLIB} ({arch})")
            self.assertEqual(m.group(1), "11.0")
            self.assertIn("@rpath/FairlightCompleteLocalizer.dylib", otool_out)
            self.assertNotIn("/tmp/Payload", otool_out)

        with tempfile.TemporaryDirectory() as td:
            for kind, pkg_path in (("install", INSTALL_PKG), ("rollback", ROLLBACK_PKG)):
                expanded = Path(td) / kind
                subprocess.run(["pkgutil", "--expand-full", str(pkg_path), str(expanded)], check=True)
                dist_text = (expanded / "Distribution").read_text(encoding="utf-8")
                self.assertIn('hostArchitectures="x86_64,arm64"', dist_text)
                self.assertIn('enable_localSystem="true"', dist_text)
                self.assertIn("pm_install_check()", dist_text)
                self.assertTrue((expanded / "Resources/welcome.html").is_file())
                self.assertTrue((expanded / "Resources/conclusion.html").is_file())
                comp_dirs = list(expanded.glob("FairlightComponent-*.pkg"))
                self.assertEqual(len(comp_dirs), 1)
                post = comp_dirs[0] / "Scripts/postinstall"
                self.assertTrue(post.is_file())
                self.assertEqual(stat.S_IMODE(post.stat().st_mode) & 0o111, 0o111)
                subprocess.run(["bash", "-n", str(post)], check=True)

    def test_pkg_postinstall_end_to_end_isolated_lifecycle(self):
        clean_sample = _pick_clean_lib()
        if clean_sample is None:
            self.skipTest("Clean libBMDAudioPlugins.dylib sample not available")

        sys.path.insert(0, str(RELEASE_MACOS / "scripts"))
        from macho_load import slices

        with tempfile.TemporaryDirectory() as td:
            td_path = Path(td)
            inst_exp = td_path / "pkg_install"
            rb_exp = td_path / "pkg_rollback"
            subprocess.run(["pkgutil", "--expand-full", str(INSTALL_PKG), str(inst_exp)], check=True)
            subprocess.run(["pkgutil", "--expand-full", str(ROLLBACK_PKG), str(rb_exp)], check=True)

            inst_post = next(inst_exp.glob("FairlightComponent-*.pkg/Scripts/postinstall"))
            rb_post = next(rb_exp.glob("FairlightComponent-*.pkg/Scripts/postinstall"))

            fake_app = td_path / "DaVinci Resolve.app"
            orig_lib = _make_fake_resolve(fake_app, clean_sample)
            orig_sha = sha256_file(orig_lib)
            backup_root = td_path / "backups"

            env = os.environ.copy()
            env["FAIRLIGHT_PKG_TEST_APP"] = str(fake_app)
            env["FAIRLIGHT_PKG_TEST_BACKUP_ROOT"] = str(backup_root)
            env["FAIRLIGHT_PKG_ALLOW_NON_ROOT"] = "1"

            # 1. Fresh install via pkg postinstall
            r1 = subprocess.run(["bash", str(inst_post)], env=env, check=True, capture_output=True, text=True)
            self.assertIn('"state": "installed"', r1.stderr)
            companion = fake_app / "Contents/Libraries/FairlightCompleteLocalizer.dylib"
            self.assertTrue(companion.is_file())
            subprocess.run(["codesign", "--verify", "--strict", str(orig_lib)], check=True)
            subprocess.run(["codesign", "--verify", "--strict", str(companion)], check=True)
            sl = slices(orig_lib.read_bytes())
            self.assertEqual(sorted(v["arch"] for v in sl.values()), ["arm64", "x86_64"])
            for info in sl.values():
                self.assertIn("@rpath/FairlightCompleteLocalizer.dylib", info["paths"])

            # 2. Repeat install via pkg postinstall -> idempotent update
            r2 = subprocess.run(["bash", str(inst_post)], env=env, check=True, capture_output=True, text=True)
            self.assertIn('"state": "updated"', r2.stderr)

            # 3. Rollback via pkg postinstall -> exact byte restore
            r3 = subprocess.run(["bash", str(rb_post)], env=env, check=True, capture_output=True, text=True)
            self.assertIn('"state": "rolled_back"', r3.stderr)
            self.assertEqual(sha256_file(orig_lib), orig_sha)
            self.assertFalse(companion.exists())

    def test_shell_commands_and_no_legacy_app(self):
        self.assertFalse(list(STAGE_DIR.glob("*.app")))
        self.assertFalse(list(RELEASE_MACOS.glob("*.app")))
        cmd_files = list(RELEASE_MACOS.glob("*.command")) + list((STAGE_DIR / "终端备用安装").glob("*.command"))
        self.assertEqual(len(cmd_files), 4)
        for cmd_file in cmd_files:
            subprocess.run(["bash", "-n", str(cmd_file)], check=True)
            self.assertEqual(stat.S_IMODE(cmd_file.stat().st_mode) & 0o111, 0o111)
            text = cmd_file.read_text(encoding="utf-8")
            self.assertIn(f"v{RELEASE_VERSION}", text)
            self.assertIn("ResolvePython", text)

    def test_legacy_full_app_backup_rollback_with_system_python39(self):
        clean_sample = _pick_clean_lib()
        if clean_sample is None:
            self.skipTest("Clean libBMDAudioPlugins.dylib sample not available")

        sys.path.insert(0, str(RELEASE_MACOS / "scripts"))
        from macho_load import add_load_all_arches

        with tempfile.TemporaryDirectory() as td:
            td_path = Path(td)
            apps_dir = td_path / "ResolveDir"
            fake_app = apps_dir / "DaVinci Resolve.app"
            legacy_bak = apps_dir / "DaVinci Resolve.pre-FairlightCN-20261127-194651-17ea979f.app"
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

            clean_bytes = clean_sample.read_bytes()
            clean_sha = hashlib.sha256(clean_bytes).hexdigest()
            (legacy_bak / "Contents/Libraries/libBMDAudioPlugins.dylib").write_bytes(clean_bytes)

            patched_lib = fake_app / "Contents/Libraries/libBMDAudioPlugins.dylib"
            patched_lib.write_bytes(add_load_all_arches(clean_bytes, "@rpath/FairlightCompleteLocalizer.dylib"))
            subprocess.run(
                ["codesign", "--force", "--sign", "-", "--timestamp=none", str(patched_lib)],
                check=True,
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE,
            )
            companion = fake_app / "Contents/Libraries/FairlightCompleteLocalizer.dylib"
            shutil.copyfile(PAYLOAD_DYLIB, companion)

            report_json = apps_dir / "FairlightCN-install-20261127-194651-17ea979f.json"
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
            self.assertEqual(res_rb["restored_lib_sha256"], clean_sha)
            self.assertEqual(sha256_file(patched_lib), clean_sha)
            self.assertFalse(companion.exists())

    def test_readonly_dmg_mount_contains_pkgs_and_terminal_fallback(self):
        clean_sample = _pick_clean_lib()
        if clean_sample is None:
            self.skipTest("Clean libBMDAudioPlugins.dylib sample not available")

        with tempfile.TemporaryDirectory() as td:
            mount_point = Path(td) / "mnt"
            mount_point.mkdir()
            test_dmg = Path(td) / DMG_PATH.name
            shutil.copyfile(DMG_PATH, test_dmg)
            attached = False
            try:
                subprocess.run(
                    ["hdiutil", "attach", str(test_dmg), "-mountpoint", str(mount_point), "-nobrowse", "-readonly"],
                    check=True,
                    capture_output=True,
                )
                attached = True
                self.assertFalse(list(mount_point.glob("*.app")))
                self.assertTrue((mount_point / rel.INSTALL_PKG_NAME).is_file())
                self.assertTrue((mount_point / rel.ROLLBACK_PKG_NAME).is_file())
                self.assertTrue((mount_point / "使用说明.txt").is_file())
                term_script = mount_point / "终端备用安装/scripts/install_fairlight_cn.py"
                self.assertTrue(term_script.is_file())

                fake_app = Path(td) / "DaVinci Resolve.app"
                _make_fake_resolve(fake_app, clean_sample)
                backup_root = Path(td) / "backups"

                res_insp = json.loads(
                    subprocess.check_output(
                        [SYSTEM_PY, "-B", str(term_script), "inspect", "--app", str(fake_app)],
                        text=True,
                    )
                )
                self.assertTrue(res_insp["ready"], res_insp)

                res_inst = json.loads(
                    subprocess.check_output(
                        [
                            SYSTEM_PY, "-B", str(term_script),
                            "install", "--app", str(fake_app),
                            "--backup-root", str(backup_root),
                            "--allow-non-root-for-test", "--apply",
                        ],
                        text=True,
                    )
                )
                self.assertEqual(res_inst["state"], "installed")

                res_rb = json.loads(
                    subprocess.check_output(
                        [
                            SYSTEM_PY, "-B", str(term_script),
                            "rollback", "--app", str(fake_app),
                            "--backup-root", str(backup_root),
                            "--allow-non-root-for-test", "--apply",
                        ],
                        text=True,
                    )
                )
                self.assertEqual(res_rb["state"], "rolled_back")
            finally:
                if attached:
                    for _ in range(3):
                        r = subprocess.run(["hdiutil", "detach", str(mount_point)], capture_output=True)
                        if r.returncode == 0:
                            break
                        time.sleep(0.3)
                    else:
                        subprocess.run(["hdiutil", "detach", "-force", str(mount_point)], capture_output=True)


if __name__ == "__main__":
    unittest.main()
