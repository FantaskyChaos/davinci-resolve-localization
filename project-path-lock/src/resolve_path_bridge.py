#!/usr/bin/env python3
"""脏鱼项目路径锁（ProjectPathLock）核心引擎与 DaVinci Resolve 官方 API 桥接服务。

职责：
1. 读取与原子保存 ~/Library/Application Support/ResolveProjectPathLock/config.json 与 bindings.json；
2. 聚焦 02_Footages 的项目根目录自动反推（显式排除全局音效/BGM 与 Logo/图片库，支持模板项目跳过）；
3. 外置硬盘离线保护状态机（未插盘暂关 Render Cache 防本机拉垃圾，插盘无缝归位并恢复原缓存开关）；
4. 同步 Working Folders（10_Cache/CacheClip、Proxy、Gallery）与交付页 TargetDir（09_Output）；
5. 扫描与清理本机残留孤儿缓存；
6. 作为常驻 stdin/stdout JSON 行服务供 C++ 原生 Qt 插件调用，不占用任何网络端口。
"""
from __future__ import annotations

import json
import os
import re
import shutil
import sys
import time
from collections import Counter
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any

# 允许直接作为独立脚本或模块导入
SCRIPT_API_DEFAULT = "/Library/Application Support/Blackmagic Design/DaVinci Resolve/Developer/Scripting"
SCRIPT_LIB_DEFAULT = "/Applications/DaVinci Resolve/DaVinci Resolve.app/Contents/Libraries/Fusion/fusionscript.so"

AUDIO_EXTS = {
    ".mp3", ".wav", ".aac", ".flac", ".m4a", ".aif", ".aiff", ".ogg", ".wma", ".opus", ".caf",
}
IMAGE_EXTS = {
    ".png", ".jpg", ".jpeg", ".tif", ".tiff", ".psd", ".svg", ".webp", ".bmp", ".gif", ".heic", ".tga", ".exr", ".dpx",
}
VIDEO_EXTS = {
    ".mp4", ".mov", ".mkv", ".mxf", ".r3d", ".braw", ".avi", ".mts", ".m2ts", ".m4v", ".crm", ".ari", ".webm", ".prores", ".ts",
}

DEFAULT_CONFIG: dict[str, Any] = {
    "enabled": True,
    "autoInferEnabled": True,
    "offlineProtectEnabled": True,
    "lockWorkingFolders": True,
    "lockDeliverOutput": True,
    "redirectFileDialogs": True,
    "syncProxyLocation": True,
    "templateKeywords": ["模板", "Template", "template"],
    "ignoredProjectIds": [],
    "primaryFootageFolders": ["02_Footages", "02_Footage", "Footages", "Footage"],
    "fallbackProjectFolders": ["05_VFX", "06_AI", "07_RInP", "08_Subtitles", "09_Output", "10_Cache"],
    "subdirs": {
        "cacheClip": "10_Cache/CacheClip",
        "proxy": "10_Cache/Proxy",
        "gallery": "10_Cache/Gallery",
        "output": "09_Output",
        "subtitles": "08_Subtitles",
        "footages": "02_Footages",
    },
}


def default_config_dir() -> Path:
    return Path.home() / "Library" / "Application Support" / "ResolveProjectPathLock"


def atomic_write_json(path: Path, data: dict[str, Any]) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    tmp = path.with_suffix(path.suffix + f".tmp.{os.getpid()}")
    tmp.write_text(json.dumps(data, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    os.replace(tmp, path)


def deep_merge_defaults(user_cfg: dict[str, Any], defaults: dict[str, Any]) -> dict[str, Any]:
    merged: dict[str, Any] = {}
    for k, dv in defaults.items():
        if k in user_cfg:
            uv = user_cfg[k]
            if isinstance(dv, dict) and isinstance(uv, dict):
                merged[k] = deep_merge_defaults(uv, dv)
            else:
                merged[k] = uv
        else:
            merged[k] = json.loads(json.dumps(dv))
    for k, uv in user_cfg.items():
        if k not in merged:
            merged[k] = uv
    return merged


class ConfigStore:
    def __init__(self, base_dir: Path | None = None) -> None:
        self.base_dir = base_dir or default_config_dir()
        self.base_dir.mkdir(parents=True, exist_ok=True)
        self.config_path = self.base_dir / "config.json"
        self.bindings_path = self.base_dir / "bindings.json"
        self.config: dict[str, Any] = deep_merge_defaults({}, DEFAULT_CONFIG)
        self.bindings: dict[str, dict[str, Any]] = {}
        self.reload()

    def reload(self) -> None:
        if self.config_path.exists():
            try:
                raw = json.loads(self.config_path.read_text(encoding="utf-8"))
                if isinstance(raw, dict):
                    self.config = deep_merge_defaults(raw, DEFAULT_CONFIG)
            except Exception:
                self.config = deep_merge_defaults({}, DEFAULT_CONFIG)
        else:
            self.save_config()

        if self.bindings_path.exists():
            try:
                raw = json.loads(self.bindings_path.read_text(encoding="utf-8"))
                if isinstance(raw, dict):
                    projects = raw.get("projects", raw)
                    if isinstance(projects, dict):
                        self.bindings = projects
            except Exception:
                self.bindings = {}

    def save_config(self) -> None:
        atomic_write_json(self.config_path, self.config)

    def save_bindings(self) -> None:
        atomic_write_json(self.bindings_path, {"version": 1, "projects": self.bindings})

    def get_binding(self, project_id: str) -> dict[str, Any] | None:
        return self.bindings.get(project_id)

    def set_binding(self, project_id: str, entry: dict[str, Any]) -> None:
        self.bindings[project_id] = entry
        self.save_bindings()

    def remove_binding(self, project_id: str) -> None:
        if project_id in self.bindings:
            del self.bindings[project_id]
            self.save_bindings()


def extract_volume_root(path_str: str) -> str:
    """识别路径所在卷：外置盘返回 /Volumes/<盘名>，本机返回 /。"""
    norm = os.path.normpath(path_str)
    parts = Path(norm).parts
    if len(parts) >= 3 and parts[0] == "/" and parts[1] == "Volumes":
        return str(Path("/") / "Volumes" / parts[2])
    return "/"


def is_external_volume(volume_root: str) -> bool:
    return volume_root.startswith("/Volumes/") and volume_root != "/Volumes"


def is_project_root_online(project_root: str, volume_root: str | None = None) -> bool:
    """判断项目根目录及其所在外置硬盘是否在线。"""
    vol = volume_root or extract_volume_root(project_root)
    if is_external_volume(vol):
        if not os.path.ismount(vol) and not os.path.isdir(vol):
            return False
    return os.path.isdir(project_root)


def is_template_project(project_name: str, project_id: str, config: dict[str, Any]) -> bool:
    ignored_ids = config.get("ignoredProjectIds") or []
    if project_id and project_id in ignored_ids:
        return True
    keywords = config.get("templateKeywords") or []
    lower_name = (project_name or "").lower()
    for kw in keywords:
        if kw and str(kw).lower() in lower_name:
            return True
    return False


def _is_excluded_media_type(file_path: str, clip_type: str) -> bool:
    ext = os.path.splitext(file_path)[1].lower()
    if ext in AUDIO_EXTS or ext in IMAGE_EXTS:
        return True
    ct = (clip_type or "").lower()
    # 仅纯音频或静帧排除；“视频 + 音频” / “Video + Audio” 属于视频，必须保留
    is_video = ("视频" in ct) or ("video" in ct) or (ext in VIDEO_EXTS)
    if is_video:
        return False
    if ("音频" in ct) or ("audio" in ct) or ("静帧" in ct) or ("still" in ct) or ("image" in ct):
        return True
    return False


def _find_anchor_root(file_path: str, anchor_names_lower: set[str]) -> str | None:
    """在路径组件中自下而上查找锚点目录，返回其上一级作为项目根目录。"""
    p = Path(os.path.normpath(file_path))
    parts = p.parts
    # 从文件父目录开始向上找（排除文件名本身，排除根 / 和 /Volumes/<vol>）
    for idx in range(len(parts) - 2, 0, -1):
        name_l = parts[idx].lower()
        if name_l in anchor_names_lower:
            candidate = Path(*parts[:idx])
            cand_str = str(candidate)
            # 防止误把 / 或 /Volumes 或 /Volumes/<盘名> 当作项目根
            if cand_str in ("/", "/Volumes") or (len(candidate.parts) == 3 and candidate.parts[1] == "Volumes"):
                continue
            return cand_str
    return None


def infer_project_root(
    clips: list[dict[str, str]],
    config: dict[str, Any],
) -> tuple[str | None, str]:
    """根据媒体池素材列表自动反推项目根目录。

    返回: (project_root_or_none, reason)
    规则：
    1. 显式排除纯音频（全局 BGM/音效库）与图片/Logo（全局素材库）；
    2. 第一优先级：路径命中 primaryFootageFolders（默认 02_Footages 等），按命中票数多数胜出；
    3. 第二优先级：路径命中 fallbackProjectFolders（05_VFX/06_AI/07_RInP/08_Subtitles/09_Output/10_Cache），多数胜出；
    4. 绝不拿全局音效库或不明路径乱猜，若均未命中则返回 None 等待拖入 02_Footages 或手动绑定。
    """
    primary_names = {s.strip().lower() for s in (config.get("primaryFootageFolders") or []) if s.strip()}
    fallback_names = {s.strip().lower() for s in (config.get("fallbackProjectFolders") or []) if s.strip()}

    primary_votes: Counter[str] = Counter()
    fallback_votes: Counter[str] = Counter()

    for clip in clips:
        fp = (clip.get("filePath") or "").strip()
        ct = (clip.get("type") or "").strip()
        if not fp or not fp.startswith("/"):
            continue
        if _is_excluded_media_type(fp, ct):
            continue

        root = _find_anchor_root(fp, primary_names)
        if root:
            primary_votes[root] += 1
            continue

        fb_root = _find_anchor_root(fp, fallback_names)
        if fb_root:
            fallback_votes[fb_root] += 1

    if primary_votes:
        best_root, count = primary_votes.most_common(1)[0]
        return best_root, f"matched_primary_footage({count})"

    if fallback_votes:
        best_root, count = fallback_votes.most_common(1)[0]
        return best_root, f"matched_fallback_folder({count})"

    return None, "waiting_for_02_footages"


def resolve_project_subdirs(project_root: str, config: dict[str, Any], binding: dict[str, Any] | None = None) -> dict[str, str]:
    base_subdirs = dict(config.get("subdirs") or DEFAULT_CONFIG["subdirs"])
    if binding and isinstance(binding.get("customSubdirs"), dict):
        base_subdirs.update(binding["customSubdirs"])
    root_path = Path(project_root)
    return {
        "cacheClip": str(root_path / base_subdirs.get("cacheClip", "10_Cache/CacheClip")),
        "proxy": str(root_path / base_subdirs.get("proxy", "10_Cache/Proxy")),
        "gallery": str(root_path / base_subdirs.get("gallery", "10_Cache/Gallery")),
        "output": str(root_path / base_subdirs.get("output", "09_Output")),
        "subtitles": str(root_path / base_subdirs.get("subtitles", "08_Subtitles")),
        "footages": str(root_path / base_subdirs.get("footages", "02_Footages")),
    }


def collect_media_pool_clips(project: Any, max_clips: int = 800) -> list[dict[str, str]]:
    """只读收集媒体池素材路径（带上限保护，避免超大工程卡顿）。"""
    mp = project.GetMediaPool()
    if not mp:
        return []
    root = mp.GetRootFolder()
    if not root:
        return []

    clips: list[dict[str, str]] = []
    stack = [root]
    while stack and len(clips) < max_clips:
        folder = stack.pop()
        try:
            for c in folder.GetClipList() or []:
                fp = c.GetClipProperty("File Path") or ""
                if fp:
                    clips.append({
                        "filePath": str(fp),
                        "type": str(c.GetClipProperty("Type") or ""),
                    })
                    if len(clips) >= max_clips:
                        break
            for sf in folder.GetSubFolderList() or []:
                stack.append(sf)
        except Exception:
            continue
    return clips


def _dir_size_bytes(path: Path) -> int:
    total = 0
    for root, _, files in os.walk(path):
        for fn in files:
            try:
                total += (Path(root) / fn).stat().st_size
            except OSError:
                pass
    return total


def scan_orphan_local_caches(store: ConfigStore, local_cache_root: Path | None = None) -> list[dict[str, Any]]:
    """扫描本机 ~/Movies/CacheClip 中属于“已绑定外置硬盘项目”的残留缓存目录。"""
    cache_root = local_cache_root or (Path.home() / "Movies" / "CacheClip")
    if not cache_root.is_dir():
        return []
    results: list[dict[str, Any]] = []
    for pid, entry in store.bindings.items():
        vol = entry.get("volumeRoot") or extract_volume_root(entry.get("projectRoot", ""))
        if not is_external_volume(vol):
            continue
        candidate = cache_root / pid
        if candidate.is_dir():
            size = _dir_size_bytes(candidate)
            results.append({
                "projectId": pid,
                "projectName": entry.get("projectName", pid),
                "localCachePath": str(candidate),
                "sizeBytes": size,
            })
    results.sort(key=lambda x: x["sizeBytes"], reverse=True)
    return results


def clean_orphan_local_caches(
    store: ConfigStore,
    project_ids: list[str] | None = None,
    local_cache_root: Path | None = None,
) -> dict[str, Any]:
    cache_root = local_cache_root or (Path.home() / "Movies" / "CacheClip")
    items = scan_orphan_local_caches(store, cache_root)
    allowed = set(project_ids) if project_ids is not None else None
    removed = []
    freed_bytes = 0
    for item in items:
        pid = item["projectId"]
        if allowed is not None and pid not in allowed:
            continue
        target = Path(item["localCachePath"])
        # 安全校验：必须是 local_cache_root 的直接子目录
        if target.parent.resolve() != cache_root.resolve():
            continue
        try:
            shutil.rmtree(target)
            removed.append(pid)
            freed_bytes += int(item["sizeBytes"])
        except OSError:
            pass
    return {"removedCount": len(removed), "removedIds": removed, "freedBytes": freed_bytes}


@dataclass
class SyncOutcome:
    ok: bool = True
    status: str = "idle"  # disabled | no_project | template_skipped | unbound | online | offline_protected
    project_id: str = ""
    project_name: str = ""
    current_page: str = ""
    project_root: str = ""
    volume_root: str = ""
    subdirs: dict[str, str] = field(default_factory=dict)
    changed_settings: list[str] = field(default_factory=list)
    toast: str = ""
    error: str = ""

    def to_dict(self) -> dict[str, Any]:
        return {
            "ok": self.ok,
            "status": self.status,
            "projectId": self.project_id,
            "projectName": self.project_name,
            "currentPage": self.current_page,
            "projectRoot": self.project_root,
            "volumeRoot": self.volume_root,
            "subdirs": self.subdirs,
            "changedSettings": self.changed_settings,
            "toast": self.toast,
            "error": self.error,
        }


class PathLockEngine:
    """核心同步状态机，支持注入 mock Resolve 对象进行完整单元测试。"""

    def __init__(self, store: ConfigStore, online_checker=None) -> None:
        self.store = store
        self.online_checker = online_checker or is_project_root_online
        self._last_deliver_target_applied: dict[str, str] = {}

    def bind_project_manually(self, project_id: str, project_name: str, project_root: str) -> dict[str, Any]:
        norm_root = os.path.normpath(project_root)
        vol = extract_volume_root(norm_root)
        existing = self.store.get_binding(project_id) or {}
        entry = {
            **existing,
            "projectName": project_name,
            "projectRoot": norm_root,
            "volumeRoot": vol,
            "source": "manual",
            "updatedAt": int(time.time()),
        }
        self.store.set_binding(project_id, entry)
        return entry

    def sync_once(
        self,
        resolve: Any,
        force: bool = False,
        deliver_manual_override: bool = False,
    ) -> SyncOutcome:
        cfg = self.store.config
        if not cfg.get("enabled", True):
            return SyncOutcome(status="disabled")

        if resolve is None:
            return SyncOutcome(ok=False, status="no_project", error="resolve_not_connected")

        try:
            pm = resolve.GetProjectManager()
            proj = pm.GetCurrentProject() if pm else None
        except Exception as exc:
            return SyncOutcome(ok=False, status="no_project", error=str(exc))

        if not proj:
            return SyncOutcome(status="no_project")

        try:
            proj_name = str(proj.GetName() or "")
            proj_id = str(proj.GetUniqueId() if hasattr(proj, "GetUniqueId") else proj_name)
            current_page = str(resolve.GetCurrentPage() or "")
        except Exception as exc:
            return SyncOutcome(ok=False, status="no_project", error=str(exc))

        out = SyncOutcome(
            project_id=proj_id,
            project_name=proj_name,
            current_page=current_page,
        )

        # 1. 模板项目跳过
        if is_template_project(proj_name, proj_id, cfg):
            out.status = "template_skipped"
            return out

        # 2. 查找已有绑定，或动态反推
        binding = self.store.get_binding(proj_id)
        newly_bound = False

        if binding is None:
            if not cfg.get("autoInferEnabled", True):
                out.status = "unbound"
                return out
            clips = collect_media_pool_clips(proj)
            inferred_root, reason = infer_project_root(clips, cfg)
            if not inferred_root:
                out.status = "unbound"
                return out
            vol = extract_volume_root(inferred_root)
            binding = {
                "projectName": proj_name,
                "projectRoot": inferred_root,
                "volumeRoot": vol,
                "source": reason,
                "offlineProtected": False,
                "savedRenderCacheMode": "",
                "updatedAt": int(time.time()),
            }
            self.store.set_binding(proj_id, binding)
            newly_bound = True
        else:
            if binding.get("projectName") != proj_name:
                binding["projectName"] = proj_name
                self.store.set_binding(proj_id, binding)

        project_root = str(binding.get("projectRoot") or "")
        volume_root = str(binding.get("volumeRoot") or extract_volume_root(project_root))
        out.project_root = project_root
        out.volume_root = volume_root
        out.subdirs = resolve_project_subdirs(project_root, cfg, binding)

        # 3. 检查在线 / 离线状态
        online = bool(self.online_checker(project_root, volume_root))

        if not online:
            out.status = "offline_protected"
            if cfg.get("offlineProtectEnabled", True):
                cur_cache_mode = str(proj.GetSetting("perfRenderCacheMode") or "").lower()
                was_protected = bool(binding.get("offlineProtected", False))
                if not was_protected:
                    if cur_cache_mode and cur_cache_mode != "none":
                        binding["savedRenderCacheMode"] = cur_cache_mode
                    binding["offlineProtected"] = True
                    self.store.set_binding(proj_id, binding)
                    if cur_cache_mode != "none":
                        if proj.SetSetting("perfRenderCacheMode", "none"):
                            out.changed_settings.append("perfRenderCacheMode=none")
                    vol_label = Path(volume_root).name if is_external_volume(volume_root) else project_root
                    out.toast = f"外置硬盘「{vol_label}」未连接：已暂关渲染缓存防本机拉垃圾，插盘后将自动归位"
                elif cur_cache_mode != "none":
                    # 离线保护期间防止回退后偷偷重新打开缓存（但若是用户刻意手动切换，仅首次保护时关闭）
                    pass
            return out

        # 4. 在线状态：确保目录存在并同步 Working Folders
        out.status = "online"
        was_offline_protected = bool(binding.get("offlineProtected", False))

        if cfg.get("lockWorkingFolders", True):
            for key in ("cacheClip", "proxy", "gallery", "output"):
                target_dir = out.subdirs[key]
                try:
                    os.makedirs(target_dir, exist_ok=True)
                except OSError:
                    pass

            desired_settings = [
                ("perfCacheClipsLocation", out.subdirs["cacheClip"]),
                ("colorGalleryStillsLocation", out.subdirs["gallery"]),
            ]
            if cfg.get("syncProxyLocation", True):
                desired_settings.append(("projectMediaLocation", out.subdirs["proxy"]))

            for skey, sval in desired_settings:
                cur_val = str(proj.GetSetting(skey) or "")
                if os.path.normpath(cur_val) != os.path.normpath(sval):
                    try:
                        if proj.SetSetting(skey, sval):
                            out.changed_settings.append(f"{skey}={sval}")
                    except Exception:
                        pass

        # 5. 若此前处于离线保护状态，插盘归位后自动恢复渲染缓存开关
        if was_offline_protected:
            saved_mode = str(binding.get("savedRenderCacheMode") or "")
            binding["offlineProtected"] = False
            binding["savedRenderCacheMode"] = ""
            self.store.set_binding(proj_id, binding)
            if saved_mode and saved_mode != "none":
                try:
                    if proj.SetSetting("perfRenderCacheMode", saved_mode):
                        out.changed_settings.append(f"perfRenderCacheMode={saved_mode}")
                except Exception:
                    pass
            vol_label = Path(volume_root).name if is_external_volume(volume_root) else Path(project_root).name
            out.toast = f"硬盘「{vol_label}」已归位：缓存已自动切回项目目录并恢复渲染缓存"
        elif newly_bound:
            out.toast = f"已自动绑定项目目录：{Path(project_root).name}"

        # 6. 交付页导出目录锁定（严格仅在用户已处于 deliver 页面且非手动 Browse 放行时执行！）
        # 注意：达芬奇官方 API 在非 deliver 页面调用 SetRenderSettings 会强制把界面切到交付页，
        # 因此无论 force 是否为 True，非 deliver 页面严禁调用 SetRenderSettings！
        if cfg.get("lockDeliverOutput", True) and not deliver_manual_override:
            if current_page.lower() == "deliver":
                target_output = out.subdirs["output"]
                try:
                    os.makedirs(target_output, exist_ok=True)
                    if proj.SetRenderSettings({"TargetDir": target_output}):
                        if self._last_deliver_target_applied.get(proj_id) != target_output or force:
                            self._last_deliver_target_applied[proj_id] = target_output
                            out.changed_settings.append(f"TargetDir={target_output}")
                except Exception:
                    pass

        return out


def connect_resolve() -> Any:
    api_root = os.environ.get("RESOLVE_SCRIPT_API", SCRIPT_API_DEFAULT)
    modules_dir = str(Path(api_root) / "Modules")
    if modules_dir not in sys.path:
        sys.path.insert(0, modules_dir)
    os.environ.setdefault("RESOLVE_SCRIPT_API", api_root)
    os.environ.setdefault("RESOLVE_SCRIPT_LIB", SCRIPT_LIB_DEFAULT)
    try:
        import DaVinciResolveScript as dvr  # type: ignore
        return dvr.scriptapp("Resolve")
    except Exception:
        return None


def serve_stdio() -> int:
    store = ConfigStore()
    engine = PathLockEngine(store)
    resolve_obj = None

    for raw_line in sys.stdin:
        line = raw_line.strip()
        if not line:
            continue
        try:
            req = json.loads(line)
        except Exception as exc:
            sys.stdout.write(json.dumps({"ok": False, "error": f"bad_json: {exc}"}, ensure_ascii=False) + "\n")
            sys.stdout.flush()
            continue

        cmd = req.get("cmd", "")
        if cmd == "quit":
            sys.stdout.write(json.dumps({"ok": True, "cmd": "quit"}, ensure_ascii=False) + "\n")
            sys.stdout.flush()
            return 0

        if resolve_obj is None:
            resolve_obj = connect_resolve()

        try:
            if cmd == "sync":
                store.reload()
                res = engine.sync_once(
                    resolve_obj,
                    force=bool(req.get("force", False)),
                    deliver_manual_override=bool(req.get("deliverManualOverride", False)),
                )
                # 连接失效时尝试重连一次
                if not res.ok and res.error:
                    resolve_obj = connect_resolve()
                    if resolve_obj is not None:
                        res = engine.sync_once(
                            resolve_obj,
                            force=bool(req.get("force", False)),
                            deliver_manual_override=bool(req.get("deliverManualOverride", False)),
                        )
                payload = res.to_dict()
            elif cmd == "bind_manual":
                store.reload()
                pid = str(req.get("projectId") or "")
                pname = str(req.get("projectName") or "")
                proot = str(req.get("projectRoot") or "")
                if not pid and resolve_obj is not None:
                    proj = resolve_obj.GetProjectManager().GetCurrentProject()
                    if proj:
                        pname = str(proj.GetName() or "")
                        pid = str(proj.GetUniqueId() if hasattr(proj, "GetUniqueId") else pname)
                if not pid or not proot:
                    payload = {"ok": False, "error": "missing_project_or_root"}
                else:
                    engine.bind_project_manually(pid, pname, proot)
                    res = engine.sync_once(resolve_obj, force=True)
                    payload = res.to_dict()
            elif cmd == "unbind_current":
                store.reload()
                pid = str(req.get("projectId") or "")
                if pid:
                    store.remove_binding(pid)
                payload = {"ok": True, "projectId": pid}
            elif cmd == "apply_deliver_target":
                store.reload()
                target_dir = str(req.get("targetDir") or "")
                ok = False
                if resolve_obj is not None and target_dir:
                    proj = resolve_obj.GetProjectManager().GetCurrentProject()
                    if proj:
                        os.makedirs(target_dir, exist_ok=True)
                        ok = bool(proj.SetRenderSettings({"TargetDir": target_dir}))
                payload = {"ok": ok, "targetDir": target_dir}
            elif cmd == "scan_orphans":
                store.reload()
                payload = {"ok": True, "items": scan_orphan_local_caches(store)}
            elif cmd == "clean_orphans":
                store.reload()
                ids = req.get("projectIds")
                payload = {"ok": True, **clean_orphan_local_caches(store, ids)}
            else:
                payload = {"ok": False, "error": f"unknown_cmd:{cmd}"}
        except Exception as exc:
            resolve_obj = None
            payload = {"ok": False, "error": str(exc)}

        sys.stdout.write(json.dumps(payload, ensure_ascii=False) + "\n")
        sys.stdout.flush()

    return 0


if __name__ == "__main__":
    raise SystemExit(serve_stdio())
