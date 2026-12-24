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


if __name__ == "__main__":
    unittest.main()
