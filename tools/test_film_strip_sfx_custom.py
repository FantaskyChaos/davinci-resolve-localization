from __future__ import annotations

import unittest
import wave
import zipfile
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
import build_film_strip_sfx_custom as builder
import build_film_strip_sfx_standalone as standalone


class FilmStripSFXCustomBuildTest(unittest.TestCase):
    def test_audio_assets_are_stereo_wav(self) -> None:
        for path in (builder.START_AUDIO, builder.END_AUDIO):
            self.assertTrue(path.is_file(), path)
            with wave.open(str(path), "rb") as audio:
                self.assertEqual(audio.getnchannels(), 2)
                self.assertEqual(audio.getsampwidth(), 2)
                self.assertEqual(audio.getframerate(), 44_100)
                self.assertGreater(audio.getnframes(), 30_000)

    def test_setting_controls_live_inside_film_strip_group(self) -> None:
        setting = builder.VERSION_DIR.joinpath("胶片条丨Film Strip.setting").read_text(encoding="utf-8")
        start = setting.index("FilmStrip = GroupOperator {")
        end = setting.index("\n\t\t},\n\t\tAnimCurves3 = LUTLookup {", start)
        group = setting[start:end]
        self.assertIn('Comments = Input { Value = "©Copyright by 脏鱼_FantaSkyChaos', group)
        self.assertIn('AddFilmSFX = {', group)
        self.assertIn('FilmSFXTrack = {', group)
        self.assertIn('FilmSFXAutoTrack = {', group)
        self.assertIn('LINKS_Name = "添加到空轨道"', group)
        self.assertIn('INP_Default = 7', group)
        self.assertIn('INP_MinScale = 1', group)
        self.assertIn('INP_MaxScale = 8', group)
        self.assertIn('INP_MinAllowed = 1', group)
        self.assertIn('INP_MaxAllowed = 999', group)
        self.assertIn('ResyncFilmSFX = {', group)
        self.assertIn('DeleteFilmSFX = {', group)
        self.assertIn('FilmSFXStatus = {', group)
        self.assertEqual(setting.count('track=tool:GetInput(\\"FilmSFXTrack\\")'), 3)
        self.assertEqual(setting.count("FantaSkyChaos = {"), 1)
        self.assertEqual(setting.count("FilmSFXStatus"), 2)
        self.assertEqual(setting.count("{") , setting.count("}"))

    def test_lua_alignment_and_priority_contract(self) -> None:
        lua = builder.ENGINE_SOURCE.read_text(encoding="utf-8")
        self.assertIn("local END_OFFSET_FRAMES = 24", lua)
        self.assertIn("local endLastFrame = endFrame - 1 + END_OFFSET_FRAMES", lua)
        self.assertIn("local endRecordFrame = endLastFrame - endLength + 1", lua)
        self.assertIn('local requestedTrack = tonumber(ctx.track) or 1', lua)
        self.assertIn('local function choose_empty_track', lua)
        self.assertIn('local autoTrack = tonumber(ctx.autoTrack or 0) ~= 0', lua)
        self.assertIn('local function ensure_track_index(timeline, requested, name)', lua)
        self.assertIn('resources = options.resources, track = options.track, autoTrack = options.autoTrack', lua)
        self.assertIn('endTrack = startTrack', lua)
        self.assertIn('local startInsertLength = math.min(startLength', lua)
        self.assertIn('Marker 写入失败但音效已保留', lua)
        self.assertIn('local function find_link_items(timeline, owner)', lua)
        self.assertIn('local function wav_frames(path, fps)', lua)
        self.assertIn('local DEFAULT_AUDIO_VOLUME_DB = -13', lua)
        self.assertIn('AudioVolume = DEFAULT_AUDIO_VOLUME_DB', lua)

    def test_review_package_and_manual_folder_use_current_sources(self) -> None:
        with zipfile.ZipFile(standalone.DIST_PACKAGE) as archive:
            self.assertEqual(archive.read(standalone.ENGINE_MEMBER), builder.ENGINE_SOURCE.read_bytes())
            self.assertEqual(archive.read(standalone.START_MEMBER), builder.START_AUDIO.read_bytes())
            self.assertEqual(archive.read(standalone.END_MEMBER), builder.END_AUDIO.read_bytes())
            settings = [name for name in archive.namelist() if name.endswith('.setting')]
            self.assertEqual(settings, [standalone.SETTING_MEMBER])
            self.assertEqual(archive.read(standalone.SETTING_MEMBER), standalone.SETTING_OUT.read_bytes())
        self.assertEqual((standalone.OUT_DIR / 'Resources/Scripts/FSC_FilmStrip_SoundLink.lua').read_bytes(),
                         builder.ENGINE_SOURCE.read_bytes())


if __name__ == "__main__":
    unittest.main()
