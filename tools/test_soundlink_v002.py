#!/usr/bin/env python3
from __future__ import annotations

import json
import unittest
import wave
import zipfile

import build_soundlink_v002 as builder


class SoundLinkV002Test(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        builder.build()

    def test_setting_and_engine_contract(self) -> None:
        setting = builder.SETTING_PATH.read_text(encoding="utf-8")
        engine = builder.ENGINE_PATH.read_text(encoding="utf-8")
        self.assertEqual(setting.count('INPID_InputControl = "ButtonControl"'), 4)
        for label in ("添加配套音效", "重新同步", "删除配套音效", "对齐锚点", "声音变体", "目标音轨名称"):
            self.assertIn(label, setting)
        for behavior in ("GetSelectedClips", "GetFusionCompByIndex", "GetUniqueId", "AppendToTimeline", "DeleteClips", "SetCurrentTimecode", "fsc.soundlink.v002"):
            self.assertIn(behavior, engine)
        self.assertIn("tostring(candidate) == activeKey", engine)
        self.assertEqual(setting.count("{"), setting.count("}"))

    def test_audio_variants(self) -> None:
        self.assertEqual(len(builder.VARIANTS), 3)
        for name, *_ in builder.VARIANTS:
            with wave.open(str(builder.AUDIO_DIR / name), "rb") as audio:
                self.assertEqual((audio.getframerate(), audio.getnchannels(), audio.getsampwidth()), (48_000, 2, 2))

    def test_single_entry_package(self) -> None:
        with zipfile.ZipFile(builder.PACKAGE_PATH) as archive:
            names = archive.namelist()
            self.assertEqual(len([name for name in names if name.endswith(".setting")]), 1)
            self.assertEqual(len([name for name in names if name.endswith(".wav")]), 3)
            self.assertEqual(len([name for name in names if name.endswith(".lua")]), 1)

    def test_version(self) -> None:
        data = json.loads((builder.VERSION_DIR / "version.json").read_text(encoding="utf-8"))
        self.assertEqual((data["iteration"], data["version"], data["status"]), ("V002", "0.2.0", "experimental"))


if __name__ == "__main__":
    unittest.main()
