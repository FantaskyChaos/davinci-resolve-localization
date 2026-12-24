#!/usr/bin/env python3
"""增量挂载 / 摘除只读探针 SubtitleTrackProbe.dylib（严格遵守 PLUGIN_ISOLATION_GUIDE.md）。"""
from __future__ import annotations

import argparse
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

BASE = Path(__file__).resolve().parents[1]
PROBE_DYLIB = BASE / "build" / "SubtitleTrackProbe.dylib"
HOST_DIR = Path("/Applications/DaVinci Resolve/DaVinci Resolve.app/Contents/Libraries")
HOST_LIB = HOST_DIR / "libBMDDavUI.dylib"
TARGET_DYLIB = HOST_DIR / "SubtitleTrackProbe.dylib"
LOAD_PATH = "@rpath/SubtitleTrackProbe.dylib"

sys.path.insert(0, str(BASE.parent / "font-search-picker" / "scripts"))
import macho_load  # type: ignore


def resolve_running() -> bool:
    p = subprocess.run(["pgrep", "-x", "Resolve"], capture_output=True, text=True)
    return p.returncode == 0


def check_padding(data: bytes) -> dict[str, tuple[int, int]]:
    raw = LOAD_PATH.encode("utf-8") + b"\0"
    need = (24 + len(raw) + 7) & ~7
    info = macho_load.slices(data)
    out = {}
    for item in info.values():
        free = item["first_section"] - item["end"]
        out[item["arch"]] = (need, free)
    return out


def cmd_status() -> int:
    data = HOST_LIB.read_bytes()
    info = macho_load.slices(data)
    mounted = all(LOAD_PATH in item["paths"] for item in info.values())
    exists = TARGET_DYLIB.exists()
    print(f"Resolve 运行中: {resolve_running()}")
    print(f"探针文件存在: {exists} ({TARGET_DYLIB})")
    print(f"探针已挂载:   {mounted}")
    for arch, (need, free) in check_padding(data).items():
        print(f"  [{arch}] 需要 {need}B，可用 {free}B")
    print("当前已挂载的第三方插件:")
    for item in list(info.values())[:1]:
        for p in item["paths"]:
            if "libQt" not in p and "libBMDDavUI" not in p:
                print(f"  - {p}")
    return 0


def cmd_install(apply: bool) -> int:
    if resolve_running():
        print("错误：请先保存工程并退出 DaVinci Resolve 再操作。")
        return 1
    if not PROBE_DYLIB.exists():
        print(f"错误：找不到探针文件 {PROBE_DYLIB}")
        return 1
    data = HOST_LIB.read_bytes()
    info = macho_load.slices(data)
    already = all(LOAD_PATH in item["paths"] for item in info.values())
    updated = data if already else macho_load.add_load_all_arches(data, LOAD_PATH)
    print(f"检查通过：already_mounted={already}")
    for arch, (need, free) in check_padding(data).items():
        print(f"  [{arch}] 需要 {need}B，可用 {free}B")
    if not apply:
        print("这是预览检查（dry-run），未修改任何文件。加 --apply 执行挂载。")
        return 0

    shutil.copy2(PROBE_DYLIB, TARGET_DYLIB)
    TARGET_DYLIB.chmod(0o755)
    subprocess.run(["codesign", "--force", "--sign", "-", "--timestamp=none", str(TARGET_DYLIB)], check=True)

    if not already:
        with tempfile.NamedTemporaryFile(dir=str(HOST_DIR), prefix=".libBMDDavUI.probe.", delete=False) as tf:
            tmp_path = Path(tf.name)
            tf.write(updated)
        tmp_path.chmod(HOST_LIB.stat().st_mode & 0o777)
        subprocess.run(["codesign", "--force", "--sign", "-", "--timestamp=none", str(tmp_path)], check=True)
        subprocess.run(["codesign", "--verify", "--strict", str(tmp_path)], check=True)
        tmp_path.replace(HOST_LIB)

    print("完成：已增量挂载 SubtitleTrackProbe.dylib（保留了所有其他插件）。")
    return 0


def cmd_uninstall(apply: bool) -> int:
    if resolve_running():
        print("错误：请先保存工程并退出 DaVinci Resolve 再操作。")
        return 1
    data = HOST_LIB.read_bytes()
    info = macho_load.slices(data)
    mounted = any(LOAD_PATH in item["paths"] for item in info.values())
    print(f"检查通过：mounted={mounted}, file_exists={TARGET_DYLIB.exists()}")
    if not apply:
        print("这是预览检查（dry-run），未修改任何文件。加 --apply 执行摘除。")
        return 0

    if mounted:
        updated = macho_load.remove_load_all_arches(data, LOAD_PATH)
        with tempfile.NamedTemporaryFile(dir=str(HOST_DIR), prefix=".libBMDDavUI.unprobe.", delete=False) as tf:
            tmp_path = Path(tf.name)
            tf.write(updated)
        tmp_path.chmod(HOST_LIB.stat().st_mode & 0o777)
        subprocess.run(["codesign", "--force", "--sign", "-", "--timestamp=none", str(tmp_path)], check=True)
        subprocess.run(["codesign", "--verify", "--strict", str(tmp_path)], check=True)
        tmp_path.replace(HOST_LIB)

    if TARGET_DYLIB.exists():
        TARGET_DYLIB.unlink()
    print("完成：已摘除 SubtitleTrackProbe.dylib（所有其他插件完整保留）。")
    return 0


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("action", choices=["status", "install", "uninstall"])
    ap.add_argument("--apply", action="store_true")
    args = ap.parse_args()
    if args.action == "status":
        return cmd_status()
    if args.action == "install":
        return cmd_install(args.apply)
    return cmd_uninstall(args.apply)


if __name__ == "__main__":
    raise SystemExit(main())
