#!/usr/bin/env python3
"""脏鱼项目路径锁核心引擎单元测试。"""
from __future__ import annotations

import tempfile
import unittest
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "src"))
import resolve_path_bridge as rpb


class FakeClip:
    def __init__(self, file_path: str, clip_type: str) -> None:
        self._fp = file_path
        self._ct = clip_type

    def GetClipProperty(self, key: str) -> str:
        if key == "File Path":
            return self._fp
        if key == "Type":
            return self._ct
        return ""

    def ReplaceClip(self, new_path: str) -> bool:
        self._fp = new_path
        return True


class FakeFolder:
    def __init__(self, name: str, clips=None, subfolders=None) -> None:
        self._name = name
        self._clips = clips or []
        self._subfolders = subfolders or []

    def GetName(self) -> str:
        return self._name

    def GetClipList(self):
        return self._clips

    def GetSubFolderList(self):
        return self._subfolders


class FakeMediaPool:
    def __init__(self, root: FakeFolder) -> None:
        self._root = root

    def GetRootFolder(self) -> FakeFolder:
        return self._root


class FakeProject:
    def __init__(self, uid: str, name: str, root_folder: FakeFolder, settings: dict[str, str] | None = None) -> None:
        self._uid = uid
        self._name = name
        self._mp = FakeMediaPool(root_folder)
        self.settings = {
            "perfCacheClipsLocation": "/Users/test/Movies/CacheClip",
            "colorGalleryStillsLocation": "/Users/test/Movies/.gallery",
            "projectMediaLocation": "/Users/test/DaVinci Resolve Media",
            "perfRenderCacheMode": "smart",
            **(settings or {}),
        }
        self.render_settings: dict[str, str] = {}

    def GetUniqueId(self) -> str:
        return self._uid

    def GetName(self) -> str:
        return self._name

    def GetMediaPool(self) -> FakeMediaPool:
        return self._mp

    def GetSetting(self, key: str | None = None):
        if key is None:
            return dict(self.settings)
        return self.settings.get(key, "")

    def SetSetting(self, key: str, value: str) -> bool:
        self.settings[key] = value
        return True

    def SetRenderSettings(self, d: dict[str, str]) -> bool:
        self.render_settings.update(d)
        return True


class FakeProjectManager:
    def __init__(self, proj: FakeProject | None) -> None:
        self.proj = proj

    def GetCurrentProject(self):
        return self.proj


class FakeResolve:
    def __init__(self, proj: FakeProject | None, page: str = "edit") -> None:
        self.pm = FakeProjectManager(proj)
        self.page = page

    def GetProjectManager(self):
        return self.pm

    def GetCurrentPage(self) -> str:
        return self.page


class TestPathEngine(unittest.TestCase):
    def test_subdir_enabled_defaults_and_legacy_normalization(self) -> None:
        keys = {"cacheClip", "proxy", "gallery", "output", "subtitles", "footages", "renderInPlace", "stillExport"}
        for cfg in (rpb.normalize_config({}), rpb.normalize_config({"subdirs": {"output": "Exports"}})):
            self.assertEqual(set(cfg["subdirEnabled"]), keys)
            self.assertTrue(all(value is True for value in cfg["subdirEnabled"].values()))
        normalized = rpb.normalize_config({"subdirEnabled": {"proxy": False, "output": "false"}})
        self.assertIs(normalized["subdirEnabled"]["proxy"], False)
        self.assertIs(normalized["subdirEnabled"]["output"], True)

    def test_disabled_subdirs_are_not_created_or_written_and_footages_does_not_infer(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            root = Path(td) / "Project"
            root.mkdir()
            store = rpb.ConfigStore(Path(td) / "cfg")
            store.config["subdirEnabled"].update({
                "proxy": False, "output": False, "footages": False,
                "renderInPlace": False, "stillExport": False,
            })
            store.save_config()
            project = FakeProject("disabled", "Project", FakeFolder("Master", [
                FakeClip(str(root / "02_Footages/a.mov"), "Video + Audio")
            ]))
            engine = rpb.PathLockEngine(store, online_checker=lambda r, v: Path(r).is_dir())
            result = engine.sync_once(FakeResolve(project, page="deliver"))
            self.assertEqual(result.status, "unbound")
            self.assertEqual(result.subdir_enabled["footages"], False)
            self.assertEqual(result.to_dict()["subdirEnabled"], store.config["subdirEnabled"])
            self.assertFalse(store.get_binding("disabled"))

            # Bind explicitly to verify the other disabled paths are omitted while enabled paths remain active.
            engine.bind_project_manually("disabled", "Project", str(root))
            result = engine.sync_once(FakeResolve(project, page="deliver"), force=True)
            for key in ("proxy", "output", "renderInPlace", "stillExport"):
                self.assertFalse(Path(result.subdirs[key]).exists(), key)
            self.assertTrue(Path(result.subdirs["cacheClip"]).is_dir())
            self.assertTrue(Path(result.subdirs["gallery"]).is_dir())
            self.assertEqual(project.settings["perfCacheClipsLocation"], result.subdirs["cacheClip"])
            self.assertNotEqual(project.settings["projectMediaLocation"], result.subdirs["proxy"])
            self.assertEqual(project.settings["colorGalleryStillsLocation"], result.subdirs["gallery"])
            self.assertNotIn("TargetDir", project.render_settings)

    def test_still_export_default_and_legacy_config_fallback(self) -> None:
        self.assertEqual(rpb.normalize_config({})["subdirs"]["stillExport"], "06_AI/IN")
        legacy = {"subdirs": {"output": "Exports"}}
        self.assertEqual(rpb.normalize_config(legacy)["subdirs"]["stillExport"], "06_AI/IN")
        self.assertEqual(Path(rpb.resolve_project_subdirs("/Project", legacy)["stillExport"]), Path("/Project/06_AI/IN"))

    def test_still_export_global_path_normalization_and_creation(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            cfg_dir = Path(td) / "cfg"
            store = rpb.ConfigStore(cfg_dir)
            store.config["subdirs"]["stillExport"] = "\\静帧\\AI Input//Frames/"
            store.config["lockWorkingFolders"] = False
            store.save_config()
            reloaded = rpb.ConfigStore(cfg_dir)
            self.assertEqual(reloaded.config["subdirs"]["stillExport"], "静帧/AI Input/Frames")
            engine = rpb.PathLockEngine(reloaded, online_checker=lambda root, volume: Path(root).is_dir())
            for name in ("Project A", "项目 B"):
                root = Path(td) / name
                root.mkdir()
                project = FakeProject(f"uid-{name}", name, FakeFolder("Master", [
                    FakeClip(str(root / "02_Footages/a.mov"), "Video + Audio")
                ]))
                result = engine.sync_once(FakeResolve(project))
                expected = root / "静帧/AI Input/Frames"
                self.assertEqual(result.status, "online")
                self.assertEqual(result.subdirs["stillExport"], str(expected))
                self.assertTrue(expected.is_dir())

    def test_render_in_place_default_and_legacy_config_fallback(self) -> None:
        self.assertEqual(rpb.normalize_config({})["subdirs"]["renderInPlace"], "07_RInP")
        old_cfg = rpb.normalize_config({"subdirs": {"output": "Exports"}})
        self.assertEqual(old_cfg["subdirs"]["renderInPlace"], "07_RInP")
        self.assertEqual(Path(rpb.resolve_project_subdirs("/Project", {"subdirs": {}})["renderInPlace"]), Path("/Project/07_RInP"))

    def test_render_in_place_custom_global_directory_and_creation(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            cfg_dir = Path(td) / "cfg"
            store = rpb.ConfigStore(cfg_dir)
            store.config["subdirs"]["footages"] = "Footage/Raw"
            store.config["subdirs"]["renderInPlace"] = "渲染/Renders In Place"
            store.save_config()
            reloaded = rpb.ConfigStore(cfg_dir)

            results = []
            for name in ("Project A", "Project B"):
                root = Path(td) / name
                root.mkdir()
                project = FakeProject(f"uid-{name}", name, FakeFolder("Master", [
                    FakeClip(str(root / "Footage/Raw/a.mov"), "Video + Audio")
                ]))
                engine = rpb.PathLockEngine(reloaded, online_checker=lambda project_root, volume: Path(project_root).is_dir())
                result = engine.sync_once(FakeResolve(project))
                results.append(result)
                self.assertEqual(result.subdirs["renderInPlace"], str(root / "渲染/Renders In Place"))
                self.assertTrue((root / "渲染/Renders In Place").is_dir())
            self.assertEqual(list(Path(results[0].subdirs["renderInPlace"]).parts[-2:]), ["渲染", "Renders In Place"])

    def test_render_in_place_normalizes_separators(self) -> None:
        cfg = rpb.normalize_config({"subdirs": {"renderInPlace": "\\交付\\RINP\\"}})
        self.assertEqual(cfg["subdirs"]["renderInPlace"], "交付/RINP")

    def test_custom_primary_anchor_inference_unicode_english_and_nested(self) -> None:
        cases = ["素材", "My Footage", "Footage/Raw"]
        for anchor in cases:
            with self.subTest(anchor=anchor):
                cfg = rpb.normalize_config({"subdirs": {"footages": f"/{anchor}/"}})
                root = "/Volumes/Media/项目 A"
                clip = {"filePath": f"{root}/{anchor}/Cam A/clip.mov", "type": "视频 + 音频"}
                self.assertEqual(rpb.infer_project_root([clip], cfg)[0], root)
                self.assertEqual(cfg["primaryFootageFolders"], [anchor])

    def test_saved_global_template_applies_to_unbound_projects(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            store = rpb.ConfigStore(Path(td) / "cfg")
            store.config["subdirs"]["footages"] = "Footage/Raw"
            store.config["subdirs"]["output"] = "Exports/Final"
            store.config["autoInferEnabled"] = True
            store.save_config()
            # Simulate another project/engine and a fresh Resolve process.
            reloaded = rpb.ConfigStore(Path(td) / "cfg")
            root = Path(td) / "Project B"
            root.mkdir()
            project = FakeProject("uid-global", "Project B", FakeFolder("Master", [
                FakeClip(str(root / "Footage/Raw/a.mov"), "Video + Audio")
            ]))
            engine = rpb.PathLockEngine(reloaded, online_checker=lambda r, v: Path(r).is_dir())
            result = engine.sync_once(FakeResolve(project))
            self.assertEqual(result.status, "online")
            self.assertEqual(result.project_root, str(root))
            self.assertEqual(result.subdirs["output"], str(root / "Exports/Final"))

    def test_legacy_config_without_subdirs_remains_compatible(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            cfg_dir = Path(td) / "cfg"
            cfg_dir.mkdir()
            (cfg_dir / "config.json").write_text('{"primaryFootageFolders":["My Media/Raw"],"autoInferEnabled":false}', encoding="utf-8")
            store = rpb.ConfigStore(cfg_dir)
            self.assertEqual(store.config["subdirs"]["footages"], "My Media/Raw")
            self.assertEqual(store.config["primaryFootageFolders"], ["My Media/Raw"])
            self.assertFalse(store.config["autoInferEnabled"])
            self.assertEqual(rpb.infer_project_root([
                {"filePath": "/Volumes/Disk/P/My Media/Raw/a.mov", "type": "video"}
            ], store.config)[0], "/Volumes/Disk/P")

    def test_infer_ignores_global_audio_photo_and_finds_02_footages(self) -> None:
        clips = [
            {"filePath": "/Volumes/Guyi/【00000000】素材/音效/Whoosh.mp3", "type": "音频"},
            {"filePath": "/Volumes/Guyi/【00000000】素材/音效/哔.mp4", "type": "视频 + 音频"},
            {"filePath": "/Volumes/Guyi/通用Logo/logo.png", "type": "静帧"},
            {"filePath": "/Volumes/HTV1_T7HHD1/【20261222】城绩单_绿道/02_Footages/A001.mp4", "type": "视频 + 音频"},
            {"filePath": "/Volumes/HTV1_T7HHD1/【20261222】城绩单_绿道/02_Footages/CamB/B002.mov", "type": "视频 + 音频"},
        ]
        root, reason = rpb.infer_project_root(clips, rpb.DEFAULT_CONFIG)
        self.assertEqual(root, "/Volumes/HTV1_T7HHD1/【20261222】城绩单_绿道")
        self.assertIn("matched_primary_footage(2)", reason)

    def test_template_skipped_then_save_as_unbound_then_footage_binds(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            td_path = Path(td)
            proj_root = td_path / "20261223_新项目"
            (proj_root / "02_Footages").mkdir(parents=True)

            store = rpb.ConfigStore(td_path / "cfg")
            engine = rpb.PathLockEngine(store, online_checker=lambda r, v: Path(r).is_dir())

            # 1. 打开模板项目 -> 自动跳过
            tpl_proj = FakeProject("uid-tpl", "【通用】剪辑模板", FakeFolder("Master"))
            res_tpl = engine.sync_once(FakeResolve(tpl_proj))
            self.assertEqual(res_tpl.status, "template_skipped")

            # 2. 另存为新项目（媒体池只有通用音效）-> 保持 unbound
            new_folder = FakeFolder("Master", [
                FakeClip("/Volumes/Guyi/音效库/bgm.wav", "音频"),
                FakeClip("/Volumes/Guyi/Logo/brand.png", "静帧"),
            ])
            new_proj = FakeProject("uid-new-1", "20261223_新项目", new_folder)
            res_wait = engine.sync_once(FakeResolve(new_proj))
            self.assertEqual(res_wait.status, "unbound")

            # 3. 拖入 02_Footages 视频 -> 立刻绑定并同步目录
            new_folder._clips.append(FakeClip(str(proj_root / "02_Footages" / "C001.mp4"), "视频 + 音频"))
            res_bound = engine.sync_once(FakeResolve(new_proj, page="deliver"))
            self.assertEqual(res_bound.status, "online")
            self.assertEqual(res_bound.project_root, str(proj_root))
            self.assertEqual(new_proj.settings["perfCacheClipsLocation"], str(proj_root / "10_Cache/CacheClip"))
            self.assertEqual(new_proj.settings["colorGalleryStillsLocation"], str(proj_root / "10_Cache/Gallery"))
            self.assertEqual(new_proj.settings["projectMediaLocation"], str(proj_root / "10_Cache/Proxy"))
            self.assertEqual(new_proj.render_settings["TargetDir"], str(proj_root / "09_Output"))

    def test_offline_protection_and_auto_recovery_on_reconnect(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            td_path = Path(td)
            fake_ext_root = td_path / "FakeExtDisk" / "ProjA"
            fake_ext_root.mkdir(parents=True)

            store = rpb.ConfigStore(td_path / "cfg")
            is_online = {"flag": False}
            engine = rpb.PathLockEngine(store, online_checker=lambda r, v: is_online["flag"])

            engine.bind_project_manually("uid-ext-1", "ProjA", str(fake_ext_root))
            proj = FakeProject("uid-ext-1", "ProjA", FakeFolder("Master"), {"perfRenderCacheMode": "user"})
            resolve = FakeResolve(proj, page="edit")

            # 1. 拔盘状态打开 -> 暂关缓存为 none，记住原模式 user
            r1 = engine.sync_once(resolve)
            self.assertEqual(r1.status, "offline_protected")
            self.assertEqual(proj.settings["perfRenderCacheMode"], "none")
            self.assertIn("未连接", r1.toast)

            # 2. 插盘恢复（此时在 edit 页）-> 自动切回项目目录，恢复渲染缓存为 user，且绝不调用 SetRenderSettings 防跳页
            is_online["flag"] = True
            r2 = engine.sync_once(resolve, force=True)
            self.assertEqual(r2.status, "online")
            self.assertEqual(proj.settings["perfCacheClipsLocation"], str(fake_ext_root / "10_Cache/CacheClip"))
            self.assertEqual(proj.settings["perfRenderCacheMode"], "user")
            self.assertEqual(proj.render_settings, {})
            self.assertIn("已归位", r2.toast)

    def test_offline_project_relinks_to_existing_media_root_and_restores_sync(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            base = Path(td)
            old_root = base / "Disconnected" / "Project"
            new_root = base / "Mounted" / "Project"
            footage = new_root / "02_Footages" / "clip.mov"
            footage.parent.mkdir(parents=True)
            footage.write_bytes(b"media")
            store = rpb.ConfigStore(base / "cfg")
            store.set_binding("uid-relink", {
                "projectName": "Relink Project", "projectRoot": str(old_root),
                "volumeRoot": str(old_root.parent), "offlineProtected": True,
                "savedRenderCacheMode": "user", "customSubdirs": {"output": "Exports"},
            })
            proj = FakeProject("uid-relink", "Relink Project", FakeFolder("Master", [
                FakeClip(str(footage), "Video + Audio"),
            ]), {"perfRenderCacheMode": "none"})
            engine = rpb.PathLockEngine(store)
            result = engine.sync_once(FakeResolve(proj))

            self.assertEqual(result.status, "online")
            self.assertEqual(result.project_root, str(new_root))
            self.assertIn("自动换绑", result.toast)
            self.assertEqual(proj.settings["perfRenderCacheMode"], "user")
            self.assertEqual(proj.settings["perfCacheClipsLocation"], str(new_root / "10_Cache/CacheClip"))
            self.assertEqual(proj.settings["colorGalleryStillsLocation"], str(new_root / "10_Cache/Gallery"))
            self.assertEqual(proj.settings["projectMediaLocation"], str(new_root / "10_Cache/Proxy"))
            self.assertEqual(result.subdirs["output"], str(new_root / "Exports"))
            self.assertFalse(store.get_binding("uid-relink")["offlineProtected"])

    def test_offline_project_keeps_original_binding_when_media_stays_offline(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            base = Path(td)
            old_root = base / "Disconnected" / "Project"
            store = rpb.ConfigStore(base / "cfg")
            store.set_binding("uid-still-offline", {
                "projectName": "Offline Project", "projectRoot": str(old_root),
                "volumeRoot": str(old_root.parent), "offlineProtected": False,
            })
            clip_path = old_root / "02_Footages" / "offline.mov"
            proj = FakeProject("uid-still-offline", "Offline Project", FakeFolder("Master", [
                FakeClip(str(clip_path), "Video + Audio"),
            ]))
            result = rpb.PathLockEngine(store).sync_once(FakeResolve(proj))
            self.assertEqual(result.status, "offline_protected")
            self.assertEqual(result.project_root, str(old_root))
            self.assertEqual(store.get_binding("uid-still-offline")["projectRoot"], str(old_root))
            self.assertTrue(store.get_binding("uid-still-offline")["offlineProtected"])
            self.assertEqual(proj.settings["perfRenderCacheMode"], "none")

    def test_scan_external_media_filters_project_and_global_libraries(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            base = Path(td)
            root = base / "Project"
            inside = root / "02_Footages" / "inside.mov"
            desktop = base / "Desktop" / "loose.mov"
            downloads = base / "Downloads" / "loose.wav"
            global_audio = base / "Shared" / "音效" / "hit.mp4"
            global_image = base / "Shared" / "图片库" / "logo.png"
            for path in (inside, desktop, downloads, global_audio, global_image):
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_bytes(b"media")
            clips = [{"filePath": str(path), "type": "Video + Audio"} for path in
                     (inside, desktop, downloads, global_audio, global_image)]
            self.assertEqual(rpb.scan_external_media(clips, str(root)), [str(desktop.resolve()), str(downloads.resolve())])

    def test_scan_and_clean_orphan_local_caches(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            td_path = Path(td)
            store = rpb.ConfigStore(td_path / "cfg")
            store.set_binding("uuid-ext-999", {
                "projectName": "外置盘项目",
                "projectRoot": "/Volumes/MySSD/外置盘项目",
                "volumeRoot": "/Volumes/MySSD",
            })
            local_cache = td_path / "LocalCacheClip"
            orphan = local_cache / "uuid-ext-999"
            orphan.mkdir(parents=True)
            (orphan / "chunk.dvcc").write_bytes(b"12345678")

            items = rpb.scan_orphan_local_caches(store, local_cache)
            self.assertEqual(len(items), 1)
            self.assertEqual(items[0]["sizeBytes"], 8)

            cleaned = rpb.clean_orphan_local_caches(store, ["uuid-ext-999"], local_cache)
            self.assertEqual(cleaned["removedCount"], 1)
            self.assertFalse(orphan.exists())

    def test_relocate_external_media_moves_and_relinks_with_unique_names(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            td_path = Path(td)
            proj_root = td_path / "Proj"
            footage_dir = proj_root / "02_Footages"
            footage_dir.mkdir(parents=True)
            (footage_dir / "ext.mov").write_bytes(b"existing")

            ext_file = td_path / "Desktop" / "ext.mov"
            ext_file.parent.mkdir(parents=True)
            ext_file.write_bytes(b"new_external_data")

            clip = FakeClip(str(ext_file), "Video + Audio")
            proj = FakeProject("uid-reloc", "Proj", FakeFolder("Master", [clip]))

            res = rpb.relocate_external_media(proj, str(proj_root), str(footage_dir), [str(ext_file)])
            self.assertTrue(res["ok"])
            self.assertEqual(res["movedCount"], 1)
            self.assertEqual(res["relinkedCount"], 1)
            self.assertFalse(ext_file.exists())
            expected = footage_dir / "ext_1.mov"
            self.assertTrue(expected.is_file())
            self.assertEqual(clip.GetClipProperty("File Path"), str(expected))

    def test_windows_drive_and_unc_inference_and_volume_detection(self) -> None:
        self.assertEqual(rpb.extract_volume_root(r"D:\Projects\ProjA\02_Footages\a.mov"), "D:\\")
        self.assertEqual(rpb.extract_volume_root(r"\\NAS01\Media\ProjA\02_Footages\a.mov"), r"\\NAS01\Media")
        self.assertFalse(rpb.is_external_volume("C:\\"))
        self.assertTrue(rpb.is_external_volume("D:\\"))
        self.assertTrue(rpb.is_external_volume(r"\\NAS01\Media"))

        clips = [
            {"filePath": r"C:\Global\音效\whoosh.wav", "type": "音频"},
            {"filePath": r"E:\20261230_商业短片\02_Footages\CamA\A001.mov", "type": "Video + Audio"},
            {"filePath": r"E:\20261230_商业短片\02_Footages\CamB\B001.mp4", "type": "视频 + 音频"},
        ]
        root, reason = rpb.infer_project_root(clips, rpb.DEFAULT_CONFIG)
        self.assertEqual(root, r"E:\20261230_商业短片")
        self.assertIn("matched_primary_footage(2)", reason)

        # 不应把盘符根目录直接当作项目根目录
        bad_clips = [{"filePath": r"D:\02_Footages\A001.mov", "type": "Video + Audio"}]
        bad_root, _ = rpb.infer_project_root(bad_clips, rpb.DEFAULT_CONFIG)
        self.assertIsNone(bad_root)

    def test_deliver_target_applied_once_per_project_and_respects_manual_change(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            base = Path(td)
            proj_a_root = base / "ProjA"
            proj_b_root = base / "ProjB"
            (proj_a_root / "02_Footages").mkdir(parents=True)
            (proj_b_root / "02_Footages").mkdir(parents=True)

            store = rpb.ConfigStore(base / "cfg")
            engine = rpb.PathLockEngine(store, online_checker=lambda r, v: Path(r).is_dir())

            proj_a = FakeProject("uid-a", "ProjA", FakeFolder("Master", [
                FakeClip(str(proj_a_root / "02_Footages/a.mov"), "Video + Audio")
            ]))
            proj_b = FakeProject("uid-b", "ProjB", FakeFolder("Master", [
                FakeClip(str(proj_b_root / "02_Footages/b.mov"), "Video + Audio")
            ]))

            # 1. 项目 A 首次进入交付页：自动指向 ProjA/09_Output 一次
            res1 = engine.sync_once(FakeResolve(proj_a, page="deliver"))
            self.assertEqual(res1.status, "online")
            self.assertEqual(proj_a.render_settings["TargetDir"], str(proj_a_root / "09_Output"))

            # 2. 用户手动将交付位置改到自定义目录
            custom_dir = str(base / "CustomExport")
            proj_a.render_settings["TargetDir"] = custom_dir

            # 3. 停留在交付页再次轮询：绝不再覆盖用户手动目录
            res2 = engine.sync_once(FakeResolve(proj_a, page="deliver"))
            self.assertEqual(proj_a.render_settings["TargetDir"], custom_dir)
            self.assertNotIn(f"TargetDir={proj_a_root / '09_Output'}", res2.changed_settings)

            # 4. 切到剪辑页再切回交付页（同一项目）：依然保留用户手动目录
            engine.sync_once(FakeResolve(proj_a, page="edit"))
            engine.sync_once(FakeResolve(proj_a, page="deliver"))
            self.assertEqual(proj_a.render_settings["TargetDir"], custom_dir)

            # 5. 用户主动点击强制同步（force=True）：重新指回 ProjA/09_Output
            res_force = engine.sync_once(FakeResolve(proj_a, page="deliver"), force=True)
            self.assertEqual(proj_a.render_settings["TargetDir"], str(proj_a_root / "09_Output"))
            self.assertIn(f"TargetDir={proj_a_root / '09_Output'}", res_force.changed_settings)

            # 6. 切换到项目 B：首次进交付页指向 ProjB/09_Output，随后再切回项目 A 也会重新指回一次
            proj_a.render_settings["TargetDir"] = custom_dir
            engine.sync_once(FakeResolve(proj_b, page="deliver"))
            self.assertEqual(proj_b.render_settings["TargetDir"], str(proj_b_root / "09_Output"))

            engine.sync_once(FakeResolve(proj_a, page="deliver"))
            self.assertEqual(proj_a.render_settings["TargetDir"], str(proj_a_root / "09_Output"))


if __name__ == "__main__":
    unittest.main()
