#!/usr/bin/env python3
"""Offline contract and audio-level tests for the unified SoundLink preview package."""

from __future__ import annotations

import json
import math
import re
import struct
import sys
import unittest
import wave
import zipfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import build_soundlink_preview as builder


class SoundLinkPreviewTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        builder.build()

    def test_drfx_contains_three_isolated_templates_and_shared_engine(self) -> None:
        with zipfile.ZipFile(builder.DIST_DRFX) as archive:
            names = set(archive.namelist())
        settings = sorted(n for n in names if n.endswith(".setting"))
        self.assertEqual(
            settings,
            [
                "Edit/Titles/音效联动测试/数字故障·标题条（音效联动）.setting",
                "Edit/Transitions/音效联动测试/撞击缩放（音效联动）.setting",
                "Edit/Transitions/音效联动测试/胶片条（音效联动）.setting",
            ],
        )
        self.assertIn(
            "Edit/Transitions/Resources/FSC_SoundLink/Scripts/FSC_SoundLinkEngine.lua",
            names,
        )
        self.assertIn(
            "Edit/Titles/Resources/FSC_SoundLink/Scripts/FSC_SoundLinkEngine.lua",
            names,
        )
        for rel in (
            "FilmStrip/ProjectorReel_Start.wav",
            "FilmStrip/ProjectorReel_End.wav",
            "CrashZoom/CrashZoom_Light.wav",
            "CrashZoom/CrashZoom_Medium.wav",
            "CrashZoom/CrashZoom_Heavy.wav",
            "DigitalGlitch/DigitalGlitch_In.wav",
            "DigitalGlitch/DigitalGlitch_Out.wav",
        ):
            self.assertIn(f"Edit/Transitions/Resources/FSC_SoundLink/Audio/{rel}", names)

    def test_audio_assets_48k_stereo_and_normalized_for_minus15_dbfs_peak(self) -> None:
        for wav_path in sorted(builder.AUDIO_DIR.rglob("*.wav")):
            with wave.open(str(wav_path), "rb") as w:
                self.assertEqual((w.getnchannels(), w.getsampwidth(), w.getframerate()), (2, 2, 48_000))
                raw = w.readframes(w.getnframes())
            samples = struct.unpack(f"<{len(raw) // 2}h", raw)
            peak = max(abs(s) for s in samples) / 32767.0
            source_peak_db = 20.0 * math.log10(peak)
            timeline_peak_db = source_peak_db + builder.TARGET_TIMELINE_VOLUME_DB
            self.assertAlmostEqual(source_peak_db, -3.0, delta=0.1, msg=wav_path.name)
            self.assertAlmostEqual(timeline_peak_db, -15.0, delta=0.1, msg=wav_path.name)

    def test_settings_have_chinese_page_default_empty_track_and_balanced_braces(self) -> None:
        with zipfile.ZipFile(builder.DIST_DRFX) as archive:
            setting_names = [n for n in archive.namelist() if n.endswith(".setting")]
            for name in setting_names:
                text = archive.read(name).decode("utf-8")
                self.assertEqual(text.count("{"), text.count("}"), name)
                self.assertIn('ICS_ControlPage = "音效联动"', text, name)
                self.assertNotIn('ICS_ControlPage = "SoundLink"', text, name)
                self.assertIn('SoundLinkTrackMode = Input { Value = 0, }', text, name)
                self.assertIn('{ CCS_AddString = "添加到空轨道" }', text, name)
                self.assertIn('{ CCS_AddString = "指定轨道" }', text, name)
                self.assertIn("SoundLinkRecords = Input { Value = \"\", }", text, name)
                self.assertIn(f"volumeDb={builder.TARGET_TIMELINE_VOLUME_DB}", text, name)
                self.assertEqual(text.count("FantaSkyChaos = {"), 1, name)
                buttons = re.findall(r'BTNCS_Execute\s*=\s*("(?:\\.|[^"\\])*")', text)
                # 1 author link + 3 SoundLink action buttons (add/resync/delete)
                self.assertEqual(len(buttons), 4, name)
                for b in buttons:
                    decoded = json.loads(b)
                    self.assertNotIn("/Users/", decoded, name)
                    self.assertNotIn("/Volumes/", decoded, name)

    def test_lua_engine_uses_no_marker_path_and_all_three_modes(self) -> None:
        lua = builder.ENGINE_PATH.read_text(encoding="utf-8")
        self.assertNotIn("GetMarkers", lua)
        self.assertNotIn("AddMarker", lua)
        self.assertNotIn("SaveProject", lua)
        for token in (
            "dual_bookend",
            "single_anchor",
            "title_inout",
            "track_has_overlap",
            "wav_frames",
            "SoundLinkRecords",
            "V3EnableIn",
            "V3OutFrames",
            "AudioVolume",
        ):
            self.assertIn(token, lua)


if __name__ == "__main__":
    unittest.main()
