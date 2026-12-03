#!/usr/bin/env python3

from __future__ import annotations

import json
import tempfile
import unittest
import wave
import zipfile
from pathlib import Path

import build_inspector_sfx_link_test as builder


class InspectorSFXLinkTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        builder.build()

    def test_setting_contract(self) -> None:
        text = builder.SETTING_PATH.read_text(encoding="utf-8")
        self.assertEqual(text.count('INPID_InputControl = "ButtonControl"'), 2)
        self.assertIn("添加测试音效到播放头", text)
        self.assertIn('bmd.scriptapp(\\\"Resolve\\\")', text)
        self.assertIn("AppendToTimeline", text)
        self.assertIn("SFX_TEST", text)
        self.assertIn("©Copyright by 脏鱼_FantaSkyChaos", text)
        self.assertIn("模板版本：V001 / SemVer 0.1.0", text)
        self.assertNotIn("FSC_检查器音效联动测试V001", text)
        self.assertEqual(text.count("{"), text.count("}"))

    def test_audio_asset(self) -> None:
        with wave.open(str(builder.WAV_PATH), "rb") as audio:
            self.assertEqual(audio.getframerate(), 48_000)
            self.assertEqual(audio.getnchannels(), 2)
            self.assertEqual(audio.getsampwidth(), 2)
            self.assertGreater(audio.getnframes(), 30_000)

    def test_version_metadata(self) -> None:
        data = json.loads((builder.VERSION_DIR / "version.json").read_text(encoding="utf-8"))
        self.assertEqual(data["iteration"], "V001")
        self.assertEqual(data["version"], "0.1.0")
        self.assertEqual(data["status"], "experimental")

    def test_package_has_one_visible_setting(self) -> None:
        with zipfile.ZipFile(builder.PACKAGE_PATH) as archive:
            names = archive.namelist()
            settings = [name for name in names if name.endswith(".setting")]
            self.assertEqual(len(settings), 1)
            self.assertIn(
                f"Edit/Titles/{builder.PACKAGE_FOLDER}/Resources/Audio/{builder.WAV_PATH.name}",
                names,
            )
            with tempfile.TemporaryDirectory() as temp_dir:
                archive.extractall(temp_dir)
                self.assertTrue(Path(temp_dir, names[0]).is_file())


if __name__ == "__main__":
    unittest.main()
