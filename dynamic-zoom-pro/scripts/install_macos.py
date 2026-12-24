#!/usr/bin/env python3
"""增量挂载 / 卸载 DynamicZoomPro.dylib，并自动摘除临时探针 DynamicZoomProbe.dylib。
严格遵守 PLUGIN_ISOLATION_GUIDE.md：保留字体选择器、固定字幕轨高度和所有汉化插件。
"""
from __future__ import annotations

import argparse
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

BASE = Path(__file__).resolve().parents[1]
PLUGIN_DYLIB = BASE / "build" / "DynamicZoomPro.dylib"
ENGINE_PY = BASE / "src" / "dz_apply.py"
CONFIG_DIR = Path.home() / "Library" / "Application Support" / "ResolveDynamicZoomPro"

HOST_DIR = Path("/Applications/DaVinci Resolve/DaVinci Resolve.app/Contents/Libraries")
HOST_LIB = HOST_DIR / "libBMDDavUI.dylib"
TARGET_DYLIB = HOST_DIR / "DynamicZoomPro.dylib"
LOAD_PATH = "@rpath/DynamicZoomPro.dylib"

OLD_PROBE_DYLIB = HOST_DIR / "DynamicZoomProbe.dylib"
OLD_PROBE_LOAD = "@rpath/DynamicZoomProbe.dylib"

sys.path.insert(0, str(BASE.parent / "font-search-picker" / "scripts"))
import macho_load  # type: ignore


def resolve_running() -> bool:
    p = subprocess.run(["pgrep", "-x", "Resolve"], capture_output=True, text=True)
    return p.returncode == 0


def rewrite_host(data: bytes) -> None:
    with tempfile.NamedTemporaryFile(dir=str(HOST_DIR), prefix=".libBMDDavUI.dzpro.", delete=False) as tf:
        tmp_path = Path(tf.name)
        tf.write(data)
    tmp_path.chmod(HOST_LIB.stat().st_mode & 0o777)
    subprocess.run(["codesign", "--force", "--sign", "-", "--timestamp=none", str(tmp_path)], check=True)
    subprocess.run(["codesign", "--verify", "--strict", str(tmp_path)], check=True)
    tmp_path.replace(HOST_LIB)


def cmd_status() -> int:
    data = HOST_LIB.read_bytes()
    info = macho_load.slices(data)
    print(f"Resolve 运行中: {resolve_running()}")
    print(f"正式插件已挂载: {all(LOAD_PATH in item['paths'] for item in info.values())}")
    print(f"临时探针已挂载: {any(OLD_PROBE_LOAD in item['paths'] for item in info.values())}")
    return 0


def cmd_install(apply: bool) -> int:
    if resolve_running():
        print("错误：请先保存工程并退出 DaVinci Resolve 再操作。")
        return 1
    if not PLUGIN_DYLIB.exists():
        print(f"错误：找不到插件文件 {PLUGIN_DYLIB}")
        return 1
    data = HOST_LIB.read_bytes()
    info = macho_load.slices(data)
    has_probe = any(OLD_PROBE_LOAD in item["paths"] for item in info.values())
    has_plugin = all(LOAD_PATH in item["paths"] for item in info.values())
    updated = data
    if has_probe:
        updated = macho_load.remove_load_all_arches(updated, OLD_PROBE_LOAD)
    if not has_plugin:
        updated = macho_load.add_load_all_arches(updated, LOAD_PATH)

    print(f"检查通过：already_mounted={has_plugin}, will_remove_probe={has_probe or OLD_PROBE_DYLIB.exists()}")
    if not apply:
        print("这是预览检查（dry-run），未修改任何文件。加 --apply 执行安装。")
        return 0

    CONFIG_DIR.mkdir(parents=True, exist_ok=True)
    shutil.copy2(ENGINE_PY, CONFIG_DIR / "dz_apply.py")
    (CONFIG_DIR / "dz_apply.py").chmod(0o755)

    shutil.copy2(PLUGIN_DYLIB, TARGET_DYLIB)
    TARGET_DYLIB.chmod(0o755)
    subprocess.run(["codesign", "--force", "--sign", "-", "--timestamp=none", str(TARGET_DYLIB)], check=True)
    if updated != data:
        rewrite_host(updated)
    if OLD_PROBE_DYLIB.exists():
        OLD_PROBE_DYLIB.unlink()
    print("完成：已安装 DynamicZoomPro v0.1.0 并清理临时探针（所有其他插件完整保留）。")
    return 0


def cmd_uninstall(apply: bool) -> int:
    if resolve_running():
        print("错误：请先保存工程并退出 DaVinci Resolve 再操作。")
        return 1
    data = HOST_LIB.read_bytes()
    info = macho_load.slices(data)
    has_plugin = any(LOAD_PATH in item["paths"] for item in info.values())
    has_probe = any(OLD_PROBE_LOAD in item["paths"] for item in info.values())
    print(f"检查通过：mounted={has_plugin}, file_exists={TARGET_DYLIB.exists()}")
    if not apply:
        print("这是预览检查（dry-run），未修改任何文件。加 --apply 执行卸载。")
        return 0

    updated = data
    if has_plugin:
        updated = macho_load.remove_load_all_arches(updated, LOAD_PATH)
    if has_probe:
        updated = macho_load.remove_load_all_arches(updated, OLD_PROBE_LOAD)
    if updated != data:
        rewrite_host(updated)
    if TARGET_DYLIB.exists():
        TARGET_DYLIB.unlink()
    if OLD_PROBE_DYLIB.exists():
        OLD_PROBE_DYLIB.unlink()
    print("完成：已卸载 DynamicZoomPro（所有其他插件完整保留）。")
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
