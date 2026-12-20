#!/usr/bin/env python3
"""macOS installer, uninstaller, and status checker for DaVinci Resolve Font Search Picker."""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

import macho_load

DYLIB_NAME = "FontSearchPicker.dylib"
LOAD_PATH = f"@rpath/{DYLIB_NAME}"
DEFAULT_APP = Path("/Applications/DaVinci Resolve/DaVinci Resolve.app")
TARGET_REL = Path("Contents/Libraries/libBMDDavUI.dylib")
BACKUP_DIR = ".FontSearchPicker-backup"
CODESIGN = "/usr/bin/codesign"


def get_real_user_home() -> Path:
    sudo_user = os.environ.get("SUDO_USER")
    if sudo_user and sudo_user != "root":
        try:
            import pwd
            return Path(pwd.getpwnam(sudo_user).pw_dir)
        except Exception:
            pass
    return Path.home()


def get_config_dir() -> Path:
    return get_real_user_home() / "Library/Application Support/ResolveFontSearchPicker"


def get_config_file() -> Path:
    return get_config_dir() / "config.json"


def run_cmd(cmd: list[str]) -> subprocess.CompletedProcess:
    return subprocess.run(cmd, check=True, capture_output=True, text=True)


def find_payload(base_dir: Path) -> Path:
    candidates = [
        base_dir.parent / "payload" / DYLIB_NAME,
        base_dir.parent / "build" / DYLIB_NAME,
        base_dir / DYLIB_NAME,
    ]
    dylib = next((p for p in candidates if p.is_file()), None)
    if not dylib:
        raise FileNotFoundError(f"找不到 {DYLIB_NAME}，已搜索: {', '.join(str(c) for c in candidates)}")
    return dylib


def sha256(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def require_resolve_closed(app_path: Path) -> None:
    executable = app_path.resolve() / "Contents/MacOS/Resolve"
    commands = run_cmd(["/bin/ps", "-ax", "-o", "comm="]).stdout.splitlines()
    if any(line.strip() == str(executable) for line in commands):
        raise RuntimeError("请保存工程并退出此 DaVinci Resolve，再重新运行安装或卸载。")


def verify_binary(path: Path) -> None:
    run_cmd([CODESIGN, "--verify", "--strict", str(path)])


def copy_owner(source: Path, destination: Path) -> None:
    if os.geteuid() == 0:
        st = source.stat()
        os.chown(destination, st.st_uid, st.st_gid)


def stage_target(path: Path, target: Path, new_bytes: bytes) -> None:
    shutil.copy2(target, path)
    path.write_bytes(new_bytes)
    copy_owner(target, path)
    run_cmd([CODESIGN, "--force", "--sign", "-", "--timestamp=none", str(path)])
    verify_binary(path)


def validate_path(path: Path, directory: bool = False) -> None:
    matches = path.is_dir() if directory else path.is_file()
    if path.is_symlink() or (path.exists() and not matches):
        raise RuntimeError(f"文件类型异常，已停止：{path}")


class BundleTransaction:
    def __init__(self, libs_dir: Path):
        self.stage = Path(tempfile.mkdtemp(prefix=".fontpicker-stage-", dir=libs_dir))
        self.undo = []

    def __enter__(self):
        return self

    def replace_file(self, source: Path, destination: Path) -> None:
        validate_path(destination)
        if destination.exists():
            snapshot = self.stage / f"original-{len(self.undo)}"
            os.link(destination, snapshot)
            os.replace(source, destination)
            self.undo.append((snapshot, destination))
        else:
            os.replace(source, destination)
            self.undo.append((destination, None))

    def add_directory(self, source: Path, destination: Path) -> None:
        if destination.exists() or destination.is_symlink():
            raise RuntimeError(f"备份路径已存在：{destination}")
        os.replace(source, destination)
        self.undo.append((destination, source))

    def remove(self, path: Path) -> None:
        if path.exists():
            stored = self.stage / f"removed-{len(self.undo)}"
            os.replace(path, stored)
            self.undo.append((stored, path))

    def __exit__(self, exc_type, exc, traceback):
        if exc_type is not None:
            for source, destination in reversed(self.undo):
                try:
                    if destination is None:
                        source.unlink()
                    else:
                        os.replace(source, destination)
                except OSError as rollback_error:
                    raise RuntimeError(
                        f"操作失败：{exc}。自动回滚遇到错误：{rollback_error}。"
                        f"恢复文件保留在 {self.stage}，请勿启动 Resolve。"
                    ) from exc
        try:
            shutil.rmtree(self.stage)
        except OSError as cleanup_error:
            print(f"提示：临时文件尚未清理：{self.stage}（{cleanup_error}）", file=sys.stderr)
        return False


def verified_payload(source: Path, target_arches: dict) -> bytes:
    payload = source.read_bytes()
    if source.parent.name == "payload":
        manifest = source.parent.parent / "manifest.json"
        record = json.loads(manifest.read_text(encoding="utf-8"))
        if not isinstance(record, dict) or record.get("dylib_sha256") != sha256(payload):
            raise ValueError("安装包的插件文件校验失败，请重新取得完整安装包。")
    if not target_arches.keys() <= macho_load.slices(payload).keys():
        raise ValueError("插件架构与此 Resolve 安装不兼容。")
    return payload


def matching_backup(backup: Path, current: bytes, unmounted: bytes) -> Path | None:
    if not backup.is_dir():
        return None
    original = backup / "original.dylib"
    metadata = backup / "metadata.json"
    validate_path(original)
    validate_path(metadata)
    try:
        record = json.loads(metadata.read_text(encoding="utf-8"))
        if not isinstance(record, dict) or record.get("installed_sha256") != sha256(current):
            return None
        before = original.read_bytes()
        if record.get("original_sha256") != sha256(before):
            return None
        before_paths = macho_load.slices(before)
        remaining_paths = macho_load.slices(unmounted)
        if {cpu: row["paths"] for cpu, row in before_paths.items()} != {
            cpu: row["paths"] for cpu, row in remaining_paths.items()
        }:
            return None
        verify_binary(original)
    except (OSError, ValueError, subprocess.CalledProcessError):
        return None
    return original


def load_config() -> dict:
    cfg_file = get_config_file()
    if cfg_file.is_file():
        try:
            loaded = json.loads(cfg_file.read_text(encoding="utf-8"))
            if isinstance(loaded, dict):
                return loaded
        except Exception:
            pass
    return {"enabled": True, "livePreview": True, "renderFontPreview": True, "favorites": [], "recents": []}


def save_config(cfg: dict) -> None:
    cfg_dir = get_config_dir()
    cfg_dir.mkdir(parents=True, exist_ok=True)
    cfg_file = get_config_file()
    cfg_file.write_text(json.dumps(cfg, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    sudo_uid = os.environ.get("SUDO_UID")
    sudo_gid = os.environ.get("SUDO_GID")
    if sudo_uid and sudo_gid:
        try:
            os.chown(cfg_dir, int(sudo_uid), int(sudo_gid))
            os.chown(cfg_file, int(sudo_uid), int(sudo_gid))
        except Exception:
            pass


def bundle_paths(app_path: Path) -> tuple[Path, Path, Path]:
    target = app_path / TARGET_REL
    dest_dylib = target.with_name(DYLIB_NAME)
    backup = target.with_name(BACKUP_DIR)
    validate_path(target)
    validate_path(dest_dylib)
    validate_path(backup, directory=True)
    if not target.is_file():
        raise FileNotFoundError(f"未找到 {target}，请确认已安装 DaVinci Resolve。")
    return target, dest_dylib, backup


def cmd_install(app_path: Path, apply: bool) -> int:
    target, dest_dylib, backup = bundle_paths(app_path)
    source = find_payload(Path(__file__).resolve().parent)
    orig_bytes = target.read_bytes()
    slices = macho_load.slices(orig_bytes)
    mounted_count = sum(LOAD_PATH in row["paths"] for row in slices.values())
    patched = macho_load.add_load_all_arches(orig_bytes, LOAD_PATH)
    payload = verified_payload(source, slices)

    if not apply:
        print(f"[演练] 目标：{target}")
        print(f"[演练] 插件：{source}")
        print(f"[演练] 当前挂载：{mounted_count}/{len(slices)} 个架构。架构与挂载空间检查通过。")
        return 0
    require_resolve_closed(app_path)

    with BundleTransaction(target.parent) as txn:
        staged_payload = txn.stage / DYLIB_NAME
        staged_payload.write_bytes(payload)
        staged_payload.chmod(0o755)
        verify_binary(staged_payload)
        staged_target = txn.stage / target.name
        staged_backup = txn.stage / BACKUP_DIR
        if patched != orig_bytes:
            stage_target(staged_target, target, patched)
            signed = staged_target.read_bytes()
            if not all(LOAD_PATH in row["paths"] for row in macho_load.slices(signed).values()):
                raise RuntimeError("签名后挂载验证失败。")
            if mounted_count == 0:
                verify_binary(target)
                staged_backup.mkdir(mode=0o700)
                os.link(target, staged_backup / "original.dylib")
                (staged_backup / "metadata.json").write_text(json.dumps({
                    "original_sha256": sha256(orig_bytes), "installed_sha256": sha256(signed)
                }) + "\n", encoding="utf-8")
        if target.read_bytes() != orig_bytes:
            raise RuntimeError("宿主库在准备期间被其他程序改动，请重新运行。")
        require_resolve_closed(app_path)
        if staged_backup.is_dir():
            txn.remove(backup)
            txn.add_directory(staged_backup, backup)
        txn.replace_file(staged_payload, dest_dylib)
        if staged_target.is_file():
            txn.replace_file(staged_target, target)
        verify_binary(dest_dylib)
        verify_binary(target)

    print("✓ 安装完成。启动 DaVinci Resolve 后即可使用，保留现有字体选择器设置。")
    print("  按住 Option 点击字体框可打开原版下拉菜单。")
    return 0


def cmd_rollback(app_path: Path, apply: bool) -> int:
    target, dest_dylib, backup = bundle_paths(app_path)
    current = target.read_bytes()
    unmounted = macho_load.remove_load_all_arches(current, LOAD_PATH)
    original = matching_backup(backup, current, unmounted) if unmounted != current else None
    if not apply:
        mode = "还原安装前的宿主库" if original else "只摘除本插件挂载" if unmounted != current else "无挂载需要摘除"
        print(f"[演练] {mode}。插件文件{'存在' if dest_dylib.exists() else '不存在'}：{dest_dylib}")
        return 0
    require_resolve_closed(app_path)
    if unmounted == current and not dest_dylib.exists() and not backup.exists():
        print("字体快速搜索插件已卸载，无需修改。")
        return 0

    with BundleTransaction(target.parent) as txn:
        staged_target = txn.stage / target.name
        if original:
            shutil.copy2(original, staged_target)
            copy_owner(original, staged_target)
            verify_binary(staged_target)
        elif unmounted != current:
            stage_target(staged_target, target, unmounted)
        if target.read_bytes() != current:
            raise RuntimeError("宿主库在准备期间被其他程序改动，请重新运行。")
        require_resolve_closed(app_path)
        if staged_target.is_file():
            txn.replace_file(staged_target, target)
            verify_binary(target)
        txn.remove(dest_dylib)
        txn.remove(backup)

    print("✓ 字体快速搜索插件已卸载，个人配置已保留。")
    if original:
        print("  宿主库已还原到安装前的文件和签名。")
    elif unmounted != current:
        print("  已从当前宿主库摘除本插件并重签，保留其他加载项。")
    return 0


def cmd_status(app_path: Path) -> int:
    target = app_path / TARGET_REL
    dest_dylib = target.with_name(DYLIB_NAME)
    slices = macho_load.slices(target.read_bytes()) if target.is_file() else {}
    mounted = sum(LOAD_PATH in row["paths"] for row in slices.values())
    deployed = dest_dylib.is_file()
    cfg = load_config()
    if not slices:
        status = "未找到宿主库"
    elif mounted == len(slices) and deployed:
        status = "已挂载，尚未验证运行时加载" if cfg.get("enabled", True) else "已挂载，配置已关闭"
    elif deployed or mounted:
        status = "安装不完整，建议重新安装或卸载"
    else:
        status = "未安装"
    print(f"达芬奇路径：{app_path}")
    print(f"安装状态：{status}")
    print(f"插件文件：{'已复制' if deployed else '未复制'}")
    print(f"挂载架构：{mounted}/{len(slices)}")
    print(f"实时预览设置：{'开启' if cfg.get('livePreview', True) else '关闭'}")
    print(f"配置文件：{get_config_file()}")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description="DaVinci Resolve 字体快速搜索插件 macOS 管理工具")
    parser.add_argument("--app", type=Path, default=DEFAULT_APP, help="DaVinci Resolve.app 路径")
    sub = parser.add_subparsers(dest="cmd", required=True)

    p_inst = sub.add_parser("install", help="安装插件")
    p_inst.add_argument("--apply", action="store_true", help="执行实际写入")

    p_rb = sub.add_parser("rollback", help="卸载还原")
    p_rb.add_argument("--apply", action="store_true", help="执行实际写入")

    sub.add_parser("status", help="查看安装与配置状态")

    p_tog = sub.add_parser("toggle", help="启用或关闭插件")
    g = p_tog.add_mutually_exclusive_group(required=True)
    g.add_argument("--on", action="store_true")
    g.add_argument("--off", action="store_true")

    args = parser.parse_args()
    if args.cmd == "install":
        return cmd_install(args.app, args.apply)
    if args.cmd == "rollback":
        return cmd_rollback(args.app, args.apply)
    if args.cmd == "status":
        return cmd_status(args.app)
    if args.cmd == "toggle":
        cfg = load_config()
        cfg["enabled"] = bool(args.on)
        save_config(cfg)
        print(f"已设置为: {'开启' if cfg['enabled'] else '关闭'}")
        return 0
    return 1


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except KeyboardInterrupt:
        print("操作已取消。", file=sys.stderr)
        raise SystemExit(130)
    except (OSError, RuntimeError, ValueError, subprocess.CalledProcessError) as exc:
        detail = exc.stderr.strip() if isinstance(exc, subprocess.CalledProcessError) and exc.stderr else str(exc)
        print(f"操作失败：{detail}", file=sys.stderr)
        raise SystemExit(1)
