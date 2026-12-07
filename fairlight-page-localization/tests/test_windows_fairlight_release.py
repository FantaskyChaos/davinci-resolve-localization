"""Automated tests for Windows FairlightCompleteLocalization sources, packaging, coexistence, and PE verification."""
from __future__ import annotations

import hashlib
import json
import os
import shutil
import subprocess
import sys
import tempfile
import unittest
import zipfile
from pathlib import Path

BASE = Path(__file__).resolve().parents[1]
SCRIPTS = BASE / "scripts"
sys.path.insert(0, str(SCRIPTS))
import build_windows_release as win_rel  # noqa: E402


class WindowsFairlightReleaseTests(unittest.TestCase):
    def test_shared_proxy_and_fairlight_source_guards(self):
        def_text = (BASE / "src/win_version_proxy.def").read_text(encoding="utf-8")
        proxy_cpp = (BASE / "src/win_version_proxy.cpp").read_text(encoding="utf-8")
        startup_cpp = (BASE / "src/startup.cpp").read_text(encoding="utf-8")
        plugin_cpp = (BASE / "src/plugin_ui_localizer.cpp").read_text(encoding="utf-8")

        for export_name in win_rel.EXPECTED_PROXY_EXPORTS:
            self.assertIn(export_name, def_text)

        self.assertIn('CompareStringOrdinal(base, -1, L"Resolve.exe"', proxy_cpp)
        self.assertIn("LOAD_LIBRARY_SEARCH_SYSTEM32", proxy_cpp)
        self.assertIn('L"Qt5Widgets.dll"', proxy_cpp)
        self.assertIn("ColorPageLocalizer.dll", proxy_cpp)
        self.assertIn("ColorPageLocalizerInit", proxy_cpp)
        self.assertIn("FairlightCompleteLocalizer.dll", proxy_cpp)
        self.assertIn("FairlightCompleteLocalizerInit", proxy_cpp)
        self.assertIn("ColorPageLocalization-VersionProxy-v1", proxy_cpp)

        # Platform isolation preserves macOS compilation while exporting Windows entrypoints
        self.assertIn("#ifdef _WIN32", startup_cpp)
        self.assertIn("FairlightCompleteLocalizerInit", startup_cpp)
        self.assertIn("FairlightCompleteLocalizerMarker", startup_cpp)
        self.assertIn("dispatch_after", startup_cpp)

        self.assertIn("21.2.0-win64", plugin_cpp)
        self.assertIn("?update@UiGraphicsViewItemBase@BmdDavUI@@UEAAXXZ", plugin_cpp)
        self.assertIn("21.2.0", plugin_cpp)
        self.assertIn("21.2.1", plugin_cpp)

    def test_package_layout_encoding_and_zip_verification(self):
        with tempfile.TemporaryDirectory() as td:
            td_path = Path(td)
            fake_loc = td_path / "FairlightCompleteLocalizer.dll"
            fake_proxy = td_path / "version.dll"
            fake_loc.write_bytes(
                b"MZ_FAKE_FL_FairlightCompleteLocalizerInit_FairlightCompleteLocalizerMarker_FairlightCompleteLocalization-Localizer-v2"
            )
            fake_proxy.write_bytes(
                b"MZ_FAKE_PROXY_ColorPageVersionProxyMarker_ColorPageLocalization-VersionProxy-v1_ColorPageLocalizerInit_FairlightCompleteLocalizerInit"
            )

            orig_base = win_rel.BASE
            try:
                win_rel.BASE = td_path
                rel_dir, zip_path, sha_path = win_rel.package_windows_release(
                    fake_loc, fake_proxy, "2.0.0-test"
                )
            finally:
                win_rel.BASE = orig_base

            self.assertTrue((rel_dir / "payload/FairlightCompleteLocalizer.dll").is_file())
            self.assertTrue((rel_dir / "payload/version.dll").is_file())

            ps1_bytes = (rel_dir / "scripts/install_fairlight_cn_win.ps1").read_bytes()
            self.assertTrue(ps1_bytes.startswith(b"\xef\xbb\xbf"))
            self.assertIn(b"\r\n", ps1_bytes)
            self.assertNotIn(b"\r\r\n", ps1_bytes)

            for bat_name in ("安装音效页面汉化.bat", "卸载还原音效汉化.bat", "检测音效补丁状态.bat"):
                bat_bytes = (rel_dir / bat_name).read_bytes()
                bat_text = bat_bytes.decode("ascii")
                self.assertIn(b"\r\n", bat_bytes)
                self.assertNotIn(b"\r\r\n", bat_bytes)
                self.assertIn("pushd \"%~dp0\"", bat_text)
                self.assertIn(".\\scripts\\install_fairlight_cn_win.ps1", bat_text)

            readme_bytes = (rel_dir / "README.txt").read_bytes()
            self.assertTrue(readme_bytes.startswith(b"\xef\xbb\xbf"))
            self.assertIn(b"\r\n", readme_bytes)
            self.assertNotIn(b"\r\r\n", readme_bytes)

            manifest = json.loads((rel_dir / "manifest.json").read_text(encoding="utf-8"))
            self.assertEqual(manifest["version"], "2.0.0-test")
            self.assertEqual(manifest["platform"], "windows-x64")

            expected_sha = hashlib.sha256(zip_path.read_bytes()).hexdigest()
            self.assertEqual(sha_path.read_text(encoding="utf-8").strip(), f"{expected_sha}  {zip_path.name}")

            with zipfile.ZipFile(zip_path, "r") as zf:
                names = set(zf.namelist())
                top = "DaVinci-Resolve-Fairlight-Localization-v2.0.0-test-Windows-x64"
                self.assertIn(f"{top}/payload/FairlightCompleteLocalizer.dll", names)
                self.assertIn(f"{top}/payload/version.dll", names)
                self.assertIn(f"{top}/scripts/install_fairlight_cn_win.ps1", names)
                self.assertIn(f"{top}/README.txt", names)

    @unittest.skipUnless(os.name == "nt", "PowerShell installer integration tests run on Windows")
    def test_installer_standalone_and_color_coexistence(self):
        with tempfile.TemporaryDirectory() as td:
            td_path = Path(td)
            bundle = td_path / "bundle"
            (bundle / "payload").mkdir(parents=True)
            (bundle / "scripts").mkdir(parents=True)

            shutil.copy2(BASE / "scripts/install_fairlight_cn_win.ps1", bundle / "scripts/install_fairlight_cn_win.ps1")
            (bundle / "payload/FairlightCompleteLocalizer.dll").write_bytes(
                b"MZ_FL_FairlightCompleteLocalizerInit_FairlightCompleteLocalizerMarker_FairlightCompleteLocalization-Localizer-v2"
            )
            (bundle / "payload/version.dll").write_bytes(
                b"MZ_SHARED_ColorPageVersionProxyMarker_ColorPageLocalization-VersionProxy-v1_ColorPageLocalizerInit_FairlightCompleteLocalizerInit"
            )

            mock_resolve = td_path / "MockResolve"
            mock_resolve.mkdir()
            (mock_resolve / "Resolve.exe").write_bytes(b"MZ")
            (mock_resolve / "Qt5Core.dll").write_bytes(b"MZ")

            ps1 = str(bundle / "scripts/install_fairlight_cn_win.ps1")

            def run_ps1(action: str) -> subprocess.CompletedProcess[str]:
                return subprocess.run(
                    [
                        "powershell.exe",
                        "-NoLogo",
                        "-NoProfile",
                        "-ExecutionPolicy",
                        "Bypass",
                        "-File",
                        ps1,
                        "-Action",
                        action,
                        "-ResolveDir",
                        str(mock_resolve),
                        "-NoPause",
                    ],
                    capture_output=True,
                    text=True,
                    check=True,
                )

            # 1) Standalone install -> inspect -> uninstall removes BOTH DLLs
            run_ps1("install")
            self.assertTrue((mock_resolve / "FairlightCompleteLocalizer.dll").is_file())
            self.assertTrue((mock_resolve / "version.dll").is_file())

            run_ps1("inspect")

            run_ps1("uninstall")
            self.assertFalse((mock_resolve / "FairlightCompleteLocalizer.dll").exists())
            self.assertFalse((mock_resolve / "version.dll").exists())

            # 2) Coexistence with ColorPageLocalizer.dll:
            #    legacy ColorPage version.dll is upgraded to shared proxy on Fairlight install,
            #    and uninstalling Fairlight MUST keep version.dll and ColorPageLocalizer.dll!
            color_bytes = b"MZ_COLOR_ColorPageLocalizerInit_ColorPageLocalizerMarker"
            (mock_resolve / "ColorPageLocalizer.dll").write_bytes(color_bytes)
            (mock_resolve / "version.dll").write_bytes(b"MZ_LEGACY_ColorPageLocalizerInit")

            run_ps1("install")
            self.assertTrue((mock_resolve / "FairlightCompleteLocalizer.dll").is_file())
            self.assertIn(b"FairlightCompleteLocalizerInit", (mock_resolve / "version.dll").read_bytes())
            self.assertEqual((mock_resolve / "ColorPageLocalizer.dll").read_bytes(), color_bytes)

            run_ps1("uninstall")
            self.assertFalse((mock_resolve / "FairlightCompleteLocalizer.dll").exists())
            self.assertTrue((mock_resolve / "ColorPageLocalizer.dll").is_file())
            self.assertEqual((mock_resolve / "ColorPageLocalizer.dll").read_bytes(), color_bytes)
            self.assertTrue((mock_resolve / "version.dll").is_file(), "version.dll MUST be preserved while ColorPageLocalizer.dll exists")

    @unittest.skipUnless(os.name == "nt", "PE verification runs on Windows")
    def test_compiled_dlls_pe_exports_and_deps(self):
        loc = BASE / "build/win64/FairlightCompleteLocalizer.dll"
        proxy = BASE / "build/win64/version.dll"
        if not (loc.is_file() and proxy.is_file() and shutil.which("dumpbin.exe")):
            self.skipTest("Compiled DLLs or dumpbin.exe not in PATH")
        info = win_rel.verify_pe_exports_and_deps(loc, proxy)
        self.assertIn("FairlightCompleteLocalizerInit", info["localizer_exports"])
        self.assertIn("FairlightCompleteLocalizerMarker", info["localizer_exports"])
        self.assertIn("ColorPageVersionProxyMarker", info["proxy_exports"])


if __name__ == "__main__":
    unittest.main()
