#!/usr/bin/env python3
"""脏鱼项目路径锁（ProjectPathLock）macOS 增量安装 / 卸载脚本。

严格遵守 resolve-plugin-dev 规范：
- 仅保留 2 项必要检查：① 目标是否为 DaVinci Resolve；② Resolve 进程是否正在运行；
- 安装：无条件覆盖更新自身文件并增量挂载 @rpath/ProjectPathLock.dylib，绝不覆写其他第三方插件；
- 卸载：只摘除 @rpath/ProjectPathLock.dylib 并删除自身文件，完整保留其他第三方插件。
"""
from __future__ import annotations

import argparse
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

BASE = Path(__file__).resolve().parents[1]
DEFAULT_APP = Path("/Applications/DaVinci Resolve/DaVinci Resolve.app")
LOAD_PATH = "@rpath/ProjectPathLock.dylib"
DYLIB_NAME = "ProjectPathLock.dylib"
BRIDGE_NAME = "resolve_path_bridge.py"


def _import_macho_load():
    for cand in (
        BASE / "scripts",
        BASE.parent / "font-search-picker" / "scripts",
        Path(__file__).resolve().parent,
    ):
        if (cand / "macho_load.py").exists():
            if str(cand) not in sys.path:
                sys.path.insert(0, str(cand))
            import macho_load  # type: ignore
            return macho_load
    raise RuntimeError("找不到 macho_load.py")


def resolve_running() -> bool:
    p = subprocess.run(["pgrep", "-x", "Resolve"], capture_output=True, text=True)
    return p.returncode == 0


def find_payload(name: str) -> Path:
    candidates = [
        BASE / "build" / name,
        BASE / "src" / name,
        BASE / "payload" / name,
        Path(__file__).resolve().parent / name,
        Path(__file__).resolve().parent.parent / "payload" / name,
    ]
    for c in candidates:
        if c.exists():
            return c
    raise FileNotFoundError(f"找不到插件文件：{name}")


def user_config_dir() -> Path:
    sudo_user = os.environ.get("SUDO_USER")
    if sudo_user and sudo_user != "root":
        home = Path(f"/Users/{sudo_user}")
    else:
        home = Path.home()
    return home / "Library" / "Application Support" / "ResolveProjectPathLock"


def check_padding(macho_load, data: bytes) -> dict[str, tuple[int, int]]:
    raw = LOAD_PATH.encode("utf-8") + b"\0"
    need = (24 + len(raw) + 7) & ~7
    info = macho_load.slices(data)
    out = {}
    for item in info.values():
        free = item["first_section"] - item["end"]
        out[item["arch"]] = (need, free)
    return out


def validate_app_dir(app_path: Path) -> Path:
    host_lib = app_path / "Contents" / "Libraries" / "libBMDDavUI.dylib"
    if not host_lib.exists():
        raise RuntimeError(f"目标路径不是有效的 DaVinci Resolve.app（缺少 {host_lib}）")
    return host_lib


def cmd_status(app_path: Path) -> int:
    macho_load = _import_macho_load()
    host_lib = validate_app_dir(app_path)
    host_dir = host_lib.parent
    target_dylib = host_dir / DYLIB_NAME
    data = host_lib.read_bytes()
    info = macho_load.slices(data)
    mounted = all(LOAD_PATH in item["paths"] for item in info.values())

    print(f"DaVinci Resolve 路径: {app_path}")
    print(f"Resolve 运行中:      {resolve_running()}")
    print(f"插件文件存在:        {target_dylib.exists()} ({target_dylib})")
    print(f"插件已挂载:          {mounted}")
    for arch, (need, free) in check_padding(macho_load, data).items():
        print(f"  [{arch}] 需要 {need}B，可用 {free}B")
    print("当前宿主库已挂载的第三方插件:")
    for item in list(info.values())[:1]:
        for p in item["paths"]:
            if "libQt" not in p and "libBMDDavUI" not in p:
                print(f"  - {p}")
    return 0


def cmd_install(app_path: Path, apply: bool) -> int:
    macho_load = _import_macho_load()
    host_lib = validate_app_dir(app_path)
    if resolve_running():
        print("错误：检测到 DaVinci Resolve 正在运行，请先保存工程并完全退出后再安装。")
        return 1

    src_dylib = find_payload(DYLIB_NAME)
    src_bridge = find_payload(BRIDGE_NAME)
    host_dir = host_lib.parent
    target_dylib = host_dir / DYLIB_NAME
    target_bridge_lib = host_dir / BRIDGE_NAME

    data = host_lib.read_bytes()
    info = macho_load.slices(data)
    already = all(LOAD_PATH in item["paths"] for item in info.values())
    updated = data if already else macho_load.add_load_all_arches(data, LOAD_PATH)

    print(f"检查通过：already_mounted={already}")
    for arch, (need, free) in check_padding(macho_load, data).items():
        print(f"  [{arch}] 需要 {need}B，可用 {free}B")
    if not apply:
        print("预检通过（dry-run），未修改任何文件。加 --apply 执行安装。")
        return 0

    # 1. 安装 dylib 与同级 bridge 脚本（覆盖更新）
    shutil.copy2(src_dylib, target_dylib)
    target_dylib.chmod(0o755)
    subprocess.run(["codesign", "--force", "--sign", "-", "--timestamp=none", str(target_dylib)], check=True)

    shutil.copy2(src_bridge, target_bridge_lib)
    target_bridge_lib.chmod(0o755)

    # 2. 同步一份 bridge 脚本到用户配置目录（双保险）
    cfg_dir = user_config_dir()
    cfg_dir.mkdir(parents=True, exist_ok=True)
    user_bridge = cfg_dir / BRIDGE_NAME
    shutil.copy2(src_bridge, user_bridge)
    user_bridge.chmod(0o755)
    sudo_uid = os.environ.get("SUDO_UID")
    sudo_gid = os.environ.get("SUDO_GID")
    if sudo_uid and sudo_gid:
        try:
            os.chown(cfg_dir, int(sudo_uid), int(sudo_gid))
            os.chown(user_bridge, int(sudo_uid), int(sudo_gid))
        except OSError:
            pass

    # 3. 增量挂载 @rpath/ProjectPathLock.dylib（绝不覆盖其他第三方插件）
    if not already:
        with tempfile.NamedTemporaryFile(dir=str(host_dir), prefix=".libBMDDavUI.ppl.", delete=False) as tf:
            tmp_path = Path(tf.name)
            tf.write(updated)
        tmp_path.chmod(host_lib.stat().st_mode & 0o777)
        subprocess.run(["codesign", "--force", "--sign", "-", "--timestamp=none", str(tmp_path)], check=True)
        subprocess.run(["codesign", "--verify", "--strict", str(tmp_path)], check=True)
        tmp_path.replace(host_lib)

    print("安装完成：已增量挂载脏鱼项目路径锁（所有其他插件完整保留）。")
    return 0


def cmd_uninstall(app_path: Path, apply: bool) -> int:
    macho_load = _import_macho_load()
    host_lib = validate_app_dir(app_path)
    if resolve_running():
        print("错误：检测到 DaVinci Resolve 正在运行，请先保存工程并完全退出后再卸载。")
        return 1

    host_dir = host_lib.parent
    target_dylib = host_dir / DYLIB_NAME
    target_bridge_lib = host_dir / BRIDGE_NAME

    data = host_lib.read_bytes()
    info = macho_load.slices(data)
    mounted = any(LOAD_PATH in item["paths"] for item in info.values())

    print(f"检查通过：mounted={mounted}, file_exists={target_dylib.exists()}")
    if not apply:
        print("预检通过（dry-run），未修改任何文件。加 --apply 执行卸载。")
        return 0

    if mounted:
        updated = macho_load.remove_load_all_arches(data, LOAD_PATH)
        with tempfile.NamedTemporaryFile(dir=str(host_dir), prefix=".libBMDDavUI.unppl.", delete=False) as tf:
            tmp_path = Path(tf.name)
            tf.write(updated)
        tmp_path.chmod(host_lib.stat().st_mode & 0o777)
        subprocess.run(["codesign", "--force", "--sign", "-", "--timestamp=none", str(tmp_path)], check=True)
        subprocess.run(["codesign", "--verify", "--strict", str(tmp_path)], check=True)
        tmp_path.replace(host_lib)

    for p in (target_dylib, target_bridge_lib):
        if p.exists():
            p.unlink()

    print("卸载完成：已彻底移除脏鱼项目路径锁（其他第三方插件完整保留）。")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description="脏鱼项目路径锁 macOS 增量安装/卸载工具")
    parser.add_argument("action", choices=["status", "install", "uninstall"])
    parser.add_argument("--app", default=str(DEFAULT_APP), help="DaVinci Resolve.app 路径")
    parser.add_argument("--apply", action="store_true", help="执行实际写入")
    args = parser.parse_args()
    app_path = Path(args.app)
    try:
        if args.action == "status":
            return cmd_status(app_path)
        if args.action == "install":
            return cmd_install(app_path, args.apply)
        return cmd_uninstall(app_path, args.apply)
    except PermissionError as exc:
        print(f"Operation not permitted: {exc}")
        return 13
    except Exception as exc:
        print(f"错误：{exc}")
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
