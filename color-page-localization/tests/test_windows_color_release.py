"""Cross-platform tests for Windows ColorPageLocalization sources, packaging, and GitHub Actions artifacts."""
from __future__ import annotations

import hashlib
import json
import re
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


class WindowsColorReleaseTests(unittest.TestCase):
    def test_generated_header_uses_byte_array_and_matches_json_dict(self):
        hpp_text = (BASE / "src/color_dict.generated.hpp").read_text(encoding="utf-8")
        self.assertIn("COLOR_DICT_JSON_BYTES[]", hpp_text)
        self.assertIn("COLOR_DICT_JSON_LEN", hpp_text)
        self.assertNotIn('R"COLOR_JSON(', hpp_text)

        sha_m = re.search(r'COLOR_DICT_SHA256\s*=\s*"([0-9a-f]{64})"', hpp_text)
        self.assertIsNotNone(sha_m)

        arr_m = re.search(r"COLOR_DICT_JSON_BYTES\[\]\s*=\s*\{(.*?)\};", hpp_text, flags=re.S)
        self.assertIsNotNone(arr_m)
        raw_bytes = bytes(int(tok, 16) for tok in re.findall(r"0x[0-9a-fA-F]{2}", arr_m.group(1)))
        self.assertTrue(raw_bytes.endswith(b"\x00"))
        json_bytes = raw_bytes[:-1]
        self.assertEqual(hashlib.sha256(json_bytes).hexdigest(), sha_m.group(1))

        dict_data = json.loads((BASE / "data/color_zh_cn_dict.json").read_text(encoding="utf-8"))
        self.assertEqual(json.loads(json_bytes.decode("utf-8")), dict_data["flat_map"])

    def test_windows_proxy_exports_and_localizer_thread_safety_guards(self):
        def_text = (BASE / "src/win_version_proxy.def").read_text(encoding="utf-8")
        proxy_cpp = (BASE / "src/win_version_proxy.cpp").read_text(encoding="utf-8")
        localizer_cpp = (BASE / "src/color_localizer.cpp").read_text(encoding="utf-8")

        for export_name in win_rel.EXPECTED_PROXY_EXPORTS:
            self.assertIn(export_name, def_text)
        self.assertIn("CompareStringOrdinal(base, -1, L\"Resolve.exe\"", proxy_cpp)
        self.assertIn("ColorPageLocalizerInit", proxy_cpp)
        self.assertIn("LOAD_LIBRARY_SEARCH_SYSTEM32", proxy_cpp)
        self.assertIn("L\"Qt5Widgets.dll\"", proxy_cpp)

        self.assertIn("ColorPageLocalizerInit", localizer_cpp)
        self.assertIn("ColorPageLocalizerMarker", localizer_cpp)
        self.assertIn("ColorPageLocalization-Localizer-v1", localizer_cpp)
        self.assertIn("SetWindowsHookExW", localizer_cpp)
        self.assertIn("WH_GETMESSAGE", localizer_cpp)
        self.assertIn("app->thread() == QThread::currentThread()", localizer_cpp)
        self.assertIn("GetTempPathW", localizer_cpp)
        # Never mutate HDR zone widget text(), which breaks HDR zone splitting/saturation/color.
        self.assertNotIn("retranslateHdrWidget", localizer_cpp)
        self.assertNotIn("QAbstractButton", localizer_cpp)
        self.assertIn("QPainter", localizer_cpp)

        ps1_text = (BASE / "scripts/install_color_cn_win.ps1").read_text(encoding="utf-8")
        self.assertIn("Test-IsOurLocalizerDll", ps1_text)
        self.assertIn("Remove-LegacyArtifacts", ps1_text)
        self.assertIn("System.Text.Encoding]::Unicode", ps1_text)
        self.assertIn("ColorPageCN-install.json", ps1_text)
        self.assertIn("-WorkingDirectory $RootDir", ps1_text)
        self.assertIn("install_color_cn_win.ps1", ps1_text)
        self.assertGreaterEqual(ps1_text.count("Test-IsOurLocalizerDll"), 4)

    def test_package_only_layout_encoding_and_zip_verification(self):
        with tempfile.TemporaryDirectory() as td:
            td_path = Path(td)
            fake_loc = td_path / "ColorPageLocalizer.dll"
            fake_proxy = td_path / "version.dll"
            fake_loc.write_bytes(
                b"MZ_FAKE_LOCALIZER_ColorPageLocalizerInit_ColorPageLocalizerMarker_ColorPageLocalization-Localizer-v1"
            )
            fake_proxy.write_bytes(
                b"MZ_FAKE_PROXY_ColorPageVersionProxyMarker_ColorPageLocalization-VersionProxy-v1"
            )

            orig_release_base = win_rel.BASE
            try:
                win_rel.BASE = td_path
                rel_dir, zip_path, sha_path = win_rel.package_windows_release(
                    fake_loc, fake_proxy, "9.9.9-test"
                )
            finally:
                win_rel.BASE = orig_release_base

            self.assertTrue((rel_dir / "payload/ColorPageLocalizer.dll").is_file())
            self.assertTrue((rel_dir / "payload/version.dll").is_file())

            ps1_bytes = (rel_dir / "scripts/install_color_cn_win.ps1").read_bytes()
            self.assertTrue(ps1_bytes.startswith(b"\xef\xbb\xbf"))
            self.assertFalse(ps1_bytes.startswith(b"\xef\xbb\xbf\xef\xbb\xbf"))
            self.assertIn(b"\r\n", ps1_bytes)
            self.assertNotIn(b"\r\r\n", ps1_bytes)

            for bat_name in ("安装调色页面汉化.bat", "卸载回滚调色汉化.bat", "检测补丁状态.bat"):
                bat_bytes = (rel_dir / bat_name).read_bytes()
                bat_text = bat_bytes.decode("ascii")
                self.assertIn(b"\r\n", bat_bytes)
                self.assertNotIn(b"\r\r\n", bat_bytes)
                self.assertIn("pushd \"%~dp0\"", bat_text)
                self.assertIn(".\\scripts\\install_color_cn_win.ps1", bat_text)
                self.assertIn("pause", bat_text)

            usage_bytes = (rel_dir / "使用说明.txt").read_bytes()
            self.assertTrue(usage_bytes.startswith(b"\xef\xbb\xbf"))
            self.assertFalse(usage_bytes.startswith(b"\xef\xbb\xbf\xef\xbb\xbf"))
            self.assertIn(b"\r\n", usage_bytes)
            self.assertNotIn(b"\r\r\n", usage_bytes)

            manifest = json.loads((rel_dir / "manifest.json").read_text(encoding="utf-8"))
            self.assertEqual(manifest["version"], "9.9.9-test")
            self.assertEqual(manifest["platform"], "windows-x64")

            expected_sha = hashlib.sha256(zip_path.read_bytes()).hexdigest()
            self.assertEqual(sha_path.read_text(encoding="utf-8").split()[0], expected_sha)

            with zipfile.ZipFile(zip_path, "r") as zf:
                names = set(zf.namelist())
            top = "DaVinci-Resolve-ColorPage-Localization-v9.9.9-test-Windows-x64"
            self.assertIn(f"{top}/payload/ColorPageLocalizer.dll", names)
            self.assertIn(f"{top}/payload/version.dll", names)
            self.assertIn(f"{top}/scripts/install_color_cn_win.ps1", names)
            self.assertIn(f"{top}/安装调色页面汉化.bat", names)
            self.assertIn(f"{top}/卸载回滚调色汉化.bat", names)
            self.assertIn(f"{top}/manifest.json", names)

    @unittest.skipUnless(sys.platform == "win32", "Windows-only PowerShell syntax & compiled PE checks")
    def test_windows_powershell_syntax_and_real_pe_build_if_present(self):
        ps1_paths = [BASE / "scripts/install_color_cn_win.ps1"]
        packaged_ps1 = BASE / f"release/DaVinci-Resolve-ColorPage-Localization-v{win_rel.RELEASE_VERSION}/Windows-x64/scripts/install_color_cn_win.ps1"
        if packaged_ps1.is_file():
            ps1_paths.append(packaged_ps1)
        for ps1_path in ps1_paths:
            ps_cmd = (
                "$errors = $null; "
                f"[void][System.Management.Automation.Language.Parser]::ParseFile('{ps1_path}', [ref]$null, [ref]$errors); "
                "if ($errors.Count -gt 0) { $errors | ForEach-Object { Write-Error $_.Message }; exit 1 }"
            )
            subprocess.run(["powershell.exe", "-NoProfile", "-Command", ps_cmd], check=True)

        built_loc = win_rel.BUILD_DIR / "ColorPageLocalizer.dll"
        built_proxy = win_rel.BUILD_DIR / "version.dll"
        if built_loc.is_file() and built_proxy.is_file():
            info = win_rel.verify_pe_exports_and_deps(built_loc, built_proxy)
            self.assertIn("ColorPageVersionProxyMarker", info["proxy_exports"])


if __name__ == "__main__":
    unittest.main()
