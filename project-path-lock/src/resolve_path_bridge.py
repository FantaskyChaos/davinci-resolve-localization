#!/usr/bin/env python3
"""脏鱼项目路径锁（ProjectPathLock）核心引擎与 DaVinci Resolve 官方 API 桥接服务。

职责：
1. 读取与原子保存 ~/Library/Application Support/ResolveProjectPathLock/config.json 与 bindings.json；
2. 基于用户全局目录模板中的主素材锚点反推项目根目录（显式排除全局音效/BGM 与 Logo/图片库，支持模板项目跳过）；
3. 外置硬盘离线保护状态机（未插盘暂关 Render Cache 防本机拉垃圾，插盘无缝归位并恢复原缓存开关）；
4. 同步 Working Folders 与交付页导出目录；
5. 扫描与清理本机残留孤儿缓存；
6. 作为常驻 stdin/stdout JSON 行服务供 C++ 原生 Qt 插件调用，不占用任何网络端口。
"""
from __future__ import annotations

import json
import os
import posixpath
import re
import shutil
import sys
import time
from collections import Counter
from dataclasses import dataclass, field
from pathlib import Path, PurePosixPath, PureWindowsPath
from typing import Any

# 允许直接作为独立脚本或模块导入
if sys.platform == "win32":
    _PROGRAM_DATA = os.environ.get("PROGRAMDATA", r"C:\ProgramData")
    _PROGRAM_FILES = os.environ.get("PROGRAMFILES", r"C:\Program Files")
    SCRIPT_API_DEFAULT = os.path.join(
        _PROGRAM_DATA, "Blackmagic Design", "DaVinci Resolve", "Support", "Developer", "Scripting"
    )
    SCRIPT_LIB_DEFAULT = os.path.join(
        _PROGRAM_FILES, "Blackmagic Design", "DaVinci Resolve", "fusionscript.dll"
    )
else:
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
    "fallbackProjectFolders": [],
    "subdirs": {
        "cacheClip": "10_Cache/CacheClip",
        "proxy": "10_Cache/Proxy",
        "gallery": "10_Cache/Gallery",
        "output": "09_Output",
        "subtitles": "08_Subtitles",
        "footages": "02_Footages",
        "renderInPlace": "07_RInP",
        "stillExport": "06_AI/IN",
    },
    "subdirEnabled": {
        "cacheClip": True, "proxy": True, "gallery": True, "output": True,
        "subtitles": True, "footages": True, "renderInPlace": True, "stillExport": True,
    },
}


def default_config_dir() -> Path:
    if sys.platform == "win32":
        appdata = os.environ.get("APPDATA", "").strip()
        base = Path(appdata) if appdata else (Path.home() / "AppData" / "Roaming")
        return base / "ResolveProjectPathLock"
    return Path.home() / "Library" / "Application Support" / "ResolveProjectPathLock"


def default_local_cache_root() -> Path:
    if sys.platform == "win32":
        return Path.home() / "Videos" / "CacheClip"
    return Path.home() / "Movies" / "CacheClip"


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


def normalize_relative_dir(value: Any, fallback: str) -> str:
    """规范化模板内的相对目录，保留多级目录并防止首尾斜杠差异。"""
    raw = str(value if value is not None else "").strip().replace("\\", "/").strip("/")
    normalized = os.path.normpath(raw) if raw else ""
    if not normalized or normalized in (".", "..") or normalized.startswith("../") or os.path.isabs(normalized):
        return fallback
    return normalized.replace(os.sep, "/")


def normalize_config(user_cfg: dict[str, Any]) -> dict[str, Any]:
    cfg = deep_merge_defaults(user_cfg, DEFAULT_CONFIG)
    subdirs = cfg.get("subdirs") if isinstance(cfg.get("subdirs"), dict) else {}
    for key, default in DEFAULT_CONFIG["subdirs"].items():
        subdirs[key] = normalize_relative_dir(subdirs.get(key), default)
    cfg["subdirs"] = subdirs
    raw_enabled = cfg.get("subdirEnabled") if isinstance(cfg.get("subdirEnabled"), dict) else {}
    cfg["subdirEnabled"] = {
        key: (raw_enabled.get(key) if isinstance(raw_enabled.get(key), bool) else True)
        for key in DEFAULT_CONFIG["subdirEnabled"]
    }
    legacy_primary = user_cfg.get("primaryFootageFolders") or []
    user_subdirs = user_cfg.get("subdirs") if isinstance(user_cfg.get("subdirs"), dict) else {}
    if "footages" not in user_subdirs and legacy_primary:
        cfg["subdirs"]["footages"] = normalize_relative_dir(legacy_primary[0], DEFAULT_CONFIG["subdirs"]["footages"])
    cfg["primaryFootageFolders"] = [cfg["subdirs"]["footages"]]
    return cfg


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
                    self.config = normalize_config(raw)
            except Exception:
                self.config = normalize_config({})
        else:
            self.config = normalize_config({})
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
        self.config = normalize_config(self.config)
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


_WIN_DRIVE_RE = re.compile(r"^[A-Za-z]:[\\/]")
_WIN_UNC_RE = re.compile(r"^(\\\\[^\\]+\\[^\\]+)")


def _is_windows_style_path(path_str: str) -> bool:
    return bool(_WIN_DRIVE_RE.match(path_str) or path_str.startswith("\\\\"))


def _is_abs_media_path(path_str: str) -> bool:
    if not path_str:
        return False
    return path_str.startswith("/") or _is_windows_style_path(path_str)


def extract_volume_root(path_str: str) -> str:
    """识别路径所在卷：macOS 外置盘返回 /Volumes/<盘名>，Windows 返回盘符根目录或 UNC 共享根。"""
    raw = (path_str or "").strip()
    if _WIN_DRIVE_RE.match(raw):
        return f"{raw[0].upper()}:\\"
    m_unc = _WIN_UNC_RE.match(raw)
    if m_unc:
        return m_unc.group(1)
    norm = os.path.normpath(raw)
    parts = Path(norm).parts
    if len(parts) >= 3 and parts[0] == "/" and parts[1] == "Volumes":
        return str(Path("/") / "Volumes" / parts[2])
    return "/"


def is_external_volume(volume_root: str) -> bool:
    if not volume_root:
        return False
    if volume_root.startswith("/Volumes/") and volume_root != "/Volumes":
        return True
    if volume_root.startswith("\\\\"):
        return True
    if _WIN_DRIVE_RE.match(volume_root):
        sys_drive = (os.environ.get("SYSTEMDRIVE", "C:") or "C:").rstrip("\\/").upper()
        return volume_root[:2].upper() != sys_drive
    return False


def is_project_root_online(project_root: str, volume_root: str | None = None) -> bool:
    """判断项目根目录及其所在外置硬盘是否在线。"""
    vol = volume_root or extract_volume_root(project_root)
    if is_external_volume(vol):
        if sys.platform != "win32":
            if not os.path.ismount(vol) and not os.path.isdir(vol):
                return False
        elif not os.path.isdir(vol):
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


def _find_anchor_root(file_path: str, anchor_paths_lower: set[tuple[str, ...]]) -> str | None:
    """在路径组件中自下而上查找锚点目录，返回其上一级作为项目根目录。"""
    is_win = _is_windows_style_path(file_path)
    p = PureWindowsPath(file_path) if is_win else PurePosixPath(posixpath.normpath(file_path))
    parts = p.parts
    # 从文件父目录开始向上找（排除文件名本身，排除根 /、/Volumes/<vol>、或 Windows 盘符根 D:\）
    for idx in range(len(parts) - 2, 0, -1):
        for anchor in anchor_paths_lower:
            start = idx - len(anchor) + 1
            if start < 1 or tuple(part.casefold() for part in parts[start:idx + 1]) != anchor:
                continue
            candidate = PureWindowsPath(*parts[:start]) if is_win else PurePosixPath(*parts[:start])
            cand_str = str(candidate)
            if is_win:
                # 防止把盘符根 (D:\) 或 UNC 根 (\\server\share\) 当作项目根
                if len(candidate.parts) <= 1:
                    continue
            else:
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
    2. 第一优先级：路径命中全局模板配置的主素材锚点目录，按命中票数多数胜出；
    3. 只依据配置的主素材锚点判断项目根目录；
    4. 绝不拿全局音效库或不明路径乱猜，若未命中则返回 None 等待素材命中锚点或手动绑定。
    """
    enabled = config.get("subdirEnabled") or {}
    if enabled.get("footages", True) is False:
        return None, "footages_disabled"
    configured_anchor = (config.get("subdirs") or {}).get("footages")
    primary_values = [configured_anchor] if configured_anchor else (config.get("primaryFootageFolders") or [])
    primary_names = {
        tuple(part.casefold() for part in normalize_relative_dir(s, "").split("/") if part)
        for s in primary_values if str(s).strip()
    }
    primary_votes: Counter[str] = Counter()

    for clip in clips:
        fp = (clip.get("filePath") or "").strip()
        ct = (clip.get("type") or "").strip()
        if not _is_abs_media_path(fp):
            continue
        if _is_excluded_media_type(fp, ct):
            continue

        root = _find_anchor_root(fp, primary_names)
        if root:
            primary_votes[root] += 1
            continue

    if primary_votes:
        best_root, count = primary_votes.most_common(1)[0]
        return best_root, f"matched_primary_footage({count})"

    return None, "waiting_for_primary_footage_anchor"


def _is_global_library_path(file_path: str) -> bool:
    """排除常见的全局音效、图片与模板素材库路径。"""
    parts = {part.casefold() for part in Path(file_path).parts}
    markers = {
        "音效", "音效库", "全局音效", "声音", "声音库", "音频", "音乐", "bgm", "sfx",
        "sound effects", "sound-effects", "sounds", "audio", "music", "effects",
        "logo", "logos", "图片库", "图片素材库", "全局图片", "图像库", "素材库",
        "模板", "template", "templates",
    }
    return bool(parts & markers)


def scan_external_media(
    clips: list[dict[str, str]], project_root: str, max_items: int = 200,
) -> list[str]:
    """返回在线、位于项目根目录之外且不属于全局库的媒体路径。"""
    root = os.path.realpath(project_root)
    found: list[str] = []
    seen: set[str] = set()
    for clip in clips:
        raw = (clip.get("filePath") or "").strip()
        if not raw or not os.path.isabs(raw) or not os.path.exists(raw):
            continue
        path = os.path.realpath(raw)
        try:
            if os.path.commonpath((root, path)) == root:
                continue
        except ValueError:
            pass
        if _is_global_library_path(path) or path in seen:
            continue
        seen.add(path)
        found.append(path)
        if len(found) >= max_items:
            break
    return found


def _unique_dest_path(target_dir: Path, filename: str) -> Path:
    candidate = target_dir / filename
    if not candidate.exists():
        return candidate
    stem = candidate.stem
    suffix = candidate.suffix
    idx = 1
    while True:
        alt = target_dir / f"{stem}_{idx}{suffix}"
        if not alt.exists():
            return alt
        idx += 1


def _safe_move_file(src: Path, dest: Path) -> None:
    """安全移动文件：跨卷时先拷贝并校验大小再删除原件。"""
    try:
        src_dev = src.stat().st_dev
        dst_dev = dest.parent.stat().st_dev
        if src_dev == dst_dev:
            shutil.move(str(src), str(dest))
            return
    except OSError:
        pass
    src_size = src.stat().st_size
    shutil.copy2(str(src), str(dest))
    if not dest.exists() or dest.stat().st_size != src_size:
        raise OSError(f"copy verification failed for {dest}")
    try:
        src.unlink()
    except OSError:
        pass


def relocate_external_media(
    project: Any,
    project_root: str,
    target_dir: str,
    files: list[str] | None = None,
) -> dict[str, Any]:
    """将项目外散落素材移动至目标目录，并在达芬奇媒体池中自动重链接。"""
    dest_dir = Path(os.path.normpath(target_dir))
    dest_dir.mkdir(parents=True, exist_ok=True)

    mp = project.GetMediaPool() if project else None
    root_folder = mp.GetRootFolder() if mp else None
    if not root_folder:
        return {"ok": False, "error": "media_pool_unavailable"}

    clip_entries: list[tuple[Any, str]] = []
    stack = [root_folder]
    while stack and len(clip_entries) < 800:
        folder = stack.pop()
        try:
            for c in folder.GetClipList() or []:
                fp = str(c.GetClipProperty("File Path") or "").strip()
                if fp:
                    clip_entries.append((c, fp))
            for sf in folder.GetSubFolderList() or []:
                stack.append(sf)
        except Exception:
            continue

    if files is not None:
        target_set = {os.path.realpath(f) for f in files if f and os.path.exists(f)}
    else:
        raw_clips = [{"filePath": fp, "type": ""} for _, fp in clip_entries]
        target_set = {os.path.realpath(f) for f in scan_external_media(raw_clips, project_root)}

    moved_map: dict[str, str] = {}
    failed: list[str] = []
    for src_real in sorted(target_set):
        src_path = Path(src_real)
        if not src_path.is_file():
            continue
        dest_path = _unique_dest_path(dest_dir, src_path.name)
        try:
            _safe_move_file(src_path, dest_path)
            moved_map[src_real] = str(dest_path)
        except Exception:
            failed.append(str(src_path))

    relinked_count = 0
    for clip_obj, fp in clip_entries:
        try:
            real_fp = os.path.realpath(fp)
        except OSError:
            continue
        new_fp = moved_map.get(real_fp)
        if new_fp and hasattr(clip_obj, "ReplaceClip"):
            try:
                if clip_obj.ReplaceClip(new_fp):
                    relinked_count += 1
            except Exception:
                pass

    return {
        "ok": True,
        "targetDir": str(dest_dir),
        "movedCount": len(moved_map),
        "relinkedCount": relinked_count,
        "failed": failed,
    }


def resolve_project_subdirs(project_root: str, config: dict[str, Any], binding: dict[str, Any] | None = None) -> dict[str, str]:
    base_subdirs = dict(DEFAULT_CONFIG["subdirs"])
    configured = config.get("subdirs") if isinstance(config.get("subdirs"), dict) else {}
    base_subdirs.update(configured)
    if binding and isinstance(binding.get("customSubdirs"), dict):
        base_subdirs.update(binding["customSubdirs"])
    for key, default in DEFAULT_CONFIG["subdirs"].items():
        base_subdirs[key] = normalize_relative_dir(base_subdirs.get(key), default)
    root_path = Path(project_root)
    return {
        "cacheClip": str(root_path / base_subdirs.get("cacheClip", "10_Cache/CacheClip")),
        "proxy": str(root_path / base_subdirs.get("proxy", "10_Cache/Proxy")),
        "gallery": str(root_path / base_subdirs.get("gallery", "10_Cache/Gallery")),
        "output": str(root_path / base_subdirs.get("output", "09_Output")),
        "subtitles": str(root_path / base_subdirs.get("subtitles", "08_Subtitles")),
        "footages": str(root_path / base_subdirs.get("footages", "02_Footages")),
        "renderInPlace": str(root_path / base_subdirs["renderInPlace"]),
        "stillExport": str(root_path / base_subdirs["stillExport"]),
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
    """扫描本机默认缓存目录中属于“已绑定外置硬盘项目”的残留缓存目录。"""
    cache_root = local_cache_root or default_local_cache_root()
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
    cache_root = local_cache_root or default_local_cache_root()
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
    subdir_enabled: dict[str, bool] = field(default_factory=lambda: dict(DEFAULT_CONFIG["subdirEnabled"]))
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
            "subdirEnabled": self.subdir_enabled,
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
        self._active_project_id: str = ""

    def clear_deliver_applied(self, project_id: str | None = None) -> None:
        if project_id:
            self._last_deliver_target_applied.pop(project_id, None)
        else:
            self._last_deliver_target_applied.clear()

    def mark_deliver_applied(self, project_id: str, target_dir: str) -> None:
        if project_id and target_dir:
            self._last_deliver_target_applied[project_id] = os.path.normpath(target_dir)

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
        enabled_dirs = cfg.get("subdirEnabled", DEFAULT_CONFIG["subdirEnabled"])
        if not cfg.get("enabled", True):
            return SyncOutcome(status="disabled", subdir_enabled=dict(enabled_dirs))

        if resolve is None:
            return SyncOutcome(ok=False, status="no_project", error="resolve_not_connected", subdir_enabled=dict(enabled_dirs))

        try:
            pm = resolve.GetProjectManager()
            proj = pm.GetCurrentProject() if pm else None
        except Exception as exc:
            return SyncOutcome(ok=False, status="no_project", error=str(exc), subdir_enabled=dict(enabled_dirs))

        if not proj:
            return SyncOutcome(status="no_project", subdir_enabled=dict(enabled_dirs))

        try:
            proj_name = str(proj.GetName() or "")
            proj_id = str(proj.GetUniqueId() if hasattr(proj, "GetUniqueId") else proj_name)
            current_page = str(resolve.GetCurrentPage() or "")
        except Exception as exc:
            return SyncOutcome(ok=False, status="no_project", error=str(exc), subdir_enabled=dict(enabled_dirs))

        out = SyncOutcome(
            project_id=proj_id,
            project_name=proj_name,
            current_page=current_page,
            subdir_enabled=dict(enabled_dirs),
        )

        # 切换项目时重置上一项目的“交付页已自动指回一次”记录
        if proj_id != self._active_project_id:
            if self._active_project_id:
                self._last_deliver_target_applied.pop(self._active_project_id, None)
            self._active_project_id = proj_id

        # 1. 模板项目跳过
        if is_template_project(proj_name, proj_id, cfg):
            out.status = "template_skipped"
            return out

        # 2. 查找已有绑定，或动态反推
        binding = self.store.get_binding(proj_id)
        newly_bound = False
        automatically_relinked = False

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

        # 已绑定根目录离线时，仅用磁盘上真实存在的媒体路径尝试换绑。
        # infer_project_root 仍要求命中配置的主素材锚点，因此普通散落文件不会改写绑定。
        if not os.path.isdir(project_root) and cfg.get("autoInferEnabled", True) and enabled_dirs.get("footages", True):
            online_clips = [
                clip for clip in collect_media_pool_clips(proj)
                if (clip.get("filePath") or "").strip()
                and os.path.isfile(str(clip.get("filePath") or "").strip())
            ]
            inferred_root, reason = infer_project_root(online_clips, cfg)
            if inferred_root and os.path.isdir(inferred_root) and os.path.normpath(inferred_root) != os.path.normpath(project_root):
                binding["projectRoot"] = inferred_root
                binding["volumeRoot"] = extract_volume_root(inferred_root)
                binding["source"] = f"auto_relink:{reason}"
                binding["updatedAt"] = int(time.time())
                self.store.set_binding(proj_id, binding)
                project_root = inferred_root
                volume_root = str(binding["volumeRoot"])
                automatically_relinked = True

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
        for key in ("renderInPlace", "stillExport"):
            if not enabled_dirs.get(key, True):
                continue
            try:
                os.makedirs(out.subdirs[key], exist_ok=True)
            except OSError:
                pass
        was_offline_protected = bool(binding.get("offlineProtected", False))

        if cfg.get("lockWorkingFolders", True):
            for key in ("cacheClip", "proxy", "gallery", "output", "renderInPlace"):
                if not enabled_dirs.get(key, True):
                    continue
                target_dir = out.subdirs[key]
                try:
                    os.makedirs(target_dir, exist_ok=True)
                except OSError:
                    pass

            desired_settings = []
            if enabled_dirs.get("cacheClip", True):
                desired_settings.append(("perfCacheClipsLocation", out.subdirs["cacheClip"]))
            if enabled_dirs.get("gallery", True):
                desired_settings.append(("colorGalleryStillsLocation", out.subdirs["gallery"]))
            if enabled_dirs.get("proxy", True) and cfg.get("syncProxyLocation", True):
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
            if automatically_relinked:
                out.toast = f"检测到素材已迁移，项目已自动换绑到「{project_root}」，目录同步并恢复渲染缓存"
            else:
                out.toast = f"硬盘「{vol_label}」已归位：缓存已自动切回项目目录并恢复渲染缓存"
        elif automatically_relinked:
            out.toast = f"检测到素材已迁移，项目已自动换绑到「{project_root}」，目录已同步"
        elif newly_bound:
            out.toast = f"已自动绑定项目目录：{Path(project_root).name}"

        # 6. 交付页导出目录单次指向：
        #    每个项目首次进入 deliver 页时自动将 TargetDir 设为项目导出目录一次，
        #    之后同一项目内无论停留在交付页还是切页再回来均不再覆写，尊重用户的手动更改；
        #    仅当 force=True（用户主动点“立即同步”/手动重绑）或目标导出路径变更时重新应用。
        # 注意：达芬奇官方 API 在非 deliver 页面调用 SetRenderSettings 会强制把界面切到交付页，
        # 因此无论 force 是否为 True，非 deliver 页面严禁调用 SetRenderSettings！
        if enabled_dirs.get("output", True) and cfg.get("lockDeliverOutput", True) and not deliver_manual_override:
            if current_page.lower() == "deliver":
                target_output = out.subdirs["output"]
                norm_target = os.path.normpath(target_output)
                already_applied = self._last_deliver_target_applied.get(proj_id) == norm_target
                if force or not already_applied:
                    try:
                        os.makedirs(target_output, exist_ok=True)
                        if proj.SetRenderSettings({"TargetDir": target_output}):
                            self._last_deliver_target_applied[proj_id] = norm_target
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
    if sys.platform == "win32":
        install_dir = os.environ.get("RESOLVE_INSTALL_DIR", "").strip()
        if install_dir:
            candidate_lib = os.path.join(install_dir, "fusionscript.dll")
            if os.path.isfile(candidate_lib):
                os.environ.setdefault("RESOLVE_SCRIPT_LIB", candidate_lib)
    os.environ.setdefault("RESOLVE_SCRIPT_LIB", SCRIPT_LIB_DEFAULT)
    try:
        import DaVinciResolveScript as dvr  # type: ignore
        return dvr.scriptapp("Resolve")
    except Exception:
        return None


def serve_stdio() -> int:
    for stream in (sys.stdin, sys.stdout):
        reconf = getattr(stream, "reconfigure", None)
        if callable(reconf):
            try:
                reconf(encoding="utf-8", errors="replace")
            except Exception:
                pass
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
                    engine.clear_deliver_applied(pid)
                payload = {"ok": True, "projectId": pid}
            elif cmd == "apply_deliver_target":
                store.reload()
                target_dir = str(req.get("targetDir") or "").strip()
                ok = False
                err = ""
                if resolve_obj is None:
                    err = "resolve_not_connected"
                else:
                    pm = resolve_obj.GetProjectManager()
                    proj = pm.GetCurrentProject() if pm else None
                    current_page = str(resolve_obj.GetCurrentPage() or "")
                    if not proj:
                        err = "no_project"
                    elif current_page.lower() != "deliver":
                        err = "not_on_deliver_page"
                    else:
                        pname = str(proj.GetName() or "")
                        pid = str(proj.GetUniqueId() if hasattr(proj, "GetUniqueId") else pname)
                        if not target_dir:
                            binding = store.get_binding(pid)
                            if binding and binding.get("projectRoot"):
                                target_dir = resolve_project_subdirs(
                                    str(binding["projectRoot"]), store.config, binding
                                )["output"]
                        if not target_dir:
                            err = "project_not_bound"
                        else:
                            os.makedirs(target_dir, exist_ok=True)
                            ok = bool(proj.SetRenderSettings({"TargetDir": target_dir}))
                            if ok:
                                engine.mark_deliver_applied(pid, target_dir)
                            else:
                                err = "set_render_settings_failed"
                payload = {"ok": ok, "targetDir": target_dir, "error": err}
            elif cmd == "scan_orphans":
                store.reload()
                payload = {"ok": True, "items": scan_orphan_local_caches(store)}
            elif cmd == "scan_external_media":
                store.reload()
                pid = str(req.get("projectId") or "")
                binding = store.get_binding(pid) if pid else None
                if resolve_obj is None or binding is None:
                    payload = {"ok": False, "error": "project_not_bound"}
                else:
                    proj = resolve_obj.GetProjectManager().GetCurrentProject()
                    root = str(binding.get("projectRoot") or "")
                    if not proj or not root:
                        payload = {"ok": False, "error": "project_not_bound"}
                    else:
                        all_items = scan_external_media(collect_media_pool_clips(proj), root, max_items=201)
                        items = all_items[:200]
                        payload = {"ok": True, "projectRoot": root, "count": len(items), "items": items,
                                   "truncated": len(all_items) > len(items)}
            elif cmd == "relocate_external_media":
                store.reload()
                pid = str(req.get("projectId") or "")
                binding = store.get_binding(pid) if pid else None
                if resolve_obj is None or binding is None:
                    payload = {"ok": False, "error": "project_not_bound"}
                else:
                    proj = resolve_obj.GetProjectManager().GetCurrentProject()
                    root = str(binding.get("projectRoot") or "")
                    if not proj or not root:
                        payload = {"ok": False, "error": "project_not_bound"}
                    else:
                        subdirs = resolve_project_subdirs(root, store.config, binding)
                        target_dir = str(req.get("targetDir") or "").strip() or subdirs["footages"]
                        req_files = req.get("files") if isinstance(req.get("files"), list) else None
                        payload = relocate_external_media(proj, root, target_dir, req_files)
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
