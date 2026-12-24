#!/usr/bin/env python3
"""macOS installer, uninstaller, and quick switcher for DaVinci Resolve Splash Customizer."""
from __future__ import annotations

import argparse
import json
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

import macho_load

DYLIB_NAME = "SplashCustomizer.dylib"
DEFAULT_IMG_NAME = "default_splash.png"
LOAD_PATH = f"@rpath/{DYLIB_NAME}"
DEFAULT_APP = Path("/Applications/DaVinci Resolve/DaVinci Resolve.app")
TARGET_REL = Path("Contents/Libraries/libBMDDavUI.dylib")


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
    return get_real_user_home() / "Library/Application Support/ResolveSplashCustomizer"


def get_config_file() -> Path:
    return get_config_dir() / "config.json"


def run_cmd(cmd: list[str]) -> subprocess.CompletedProcess:
    return subprocess.run(cmd, check=True, capture_output=True, text=True)


def find_payload(base_dir: Path) -> tuple[Path, Path | None]:
    candidates = [
        base_dir.parent / "payload" / DYLIB_NAME,
        base_dir.parent / "build" / DYLIB_NAME,
        base_dir / DYLIB_NAME,
    ]
    dylib = next((p for p in candidates if p.is_file()), None)
    if not dylib:
        raise FileNotFoundError(f"找不到 {DYLIB_NAME}，已搜索: {', '.join(str(c) for c in candidates)}")

    img_candidates = [
        base_dir.parent / "payload" / DEFAULT_IMG_NAME,
        base_dir.parent / "assets" / DEFAULT_IMG_NAME,
        base_dir / DEFAULT_IMG_NAME,
    ]
    img = next((p for p in img_candidates if p.is_file()), None)
    return dylib, img


def atomic_replace_binary(target: Path, new_bytes: bytes) -> None:
    tmp_fd, tmp_name = tempfile.mkstemp(prefix=".libBMDDavUI_splash_", dir=str(target.parent))
    tmp_path = Path(tmp_name)
    try:
        with os.fdopen(tmp_fd, "wb") as f:
            f.write(new_bytes)
        tmp_path.chmod(0o755)
        run_cmd(["codesign", "--force", "--sign", "-", "--timestamp=none", str(tmp_path)])
        run_cmd(["codesign", "--verify", "--strict", str(tmp_path)])
        os.replace(tmp_path, target)
    except Exception:
        if tmp_path.exists():
            tmp_path.unlink(missing_ok=True)
        raise


def load_config() -> dict:
    cfg_file = get_config_file()
    if cfg_file.is_file():
        try:
            return json.loads(cfg_file.read_text(encoding="utf-8"))
        except Exception:
            pass
    return {"enabled": True, "imagePath": "", "leftGradient": True, "gradientStrength": 0.85}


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


def cmd_install(app_path: Path, apply: bool) -> int:
    target = app_path / TARGET_REL
    if not target.is_file():
        print(f"错误: 未找到 {target}，请确认已安装 DaVinci Resolve。", file=sys.stderr)
        return 1

    dylib_src, img_src = find_payload(Path(__file__).resolve().parent)
    libs_dir = app_path / "Contents/Libraries"
    dest_dylib = libs_dir / DYLIB_NAME
    dest_img = libs_dir / DEFAULT_IMG_NAME

    orig_bytes = target.read_bytes()
    already_loaded = all(LOAD_PATH in s["paths"] for s in macho_load.slices(orig_bytes).values())

    if not apply:
        print(f"[演练模式] 将安装 {dylib_src} -> {dest_dylib}")
        print(f"[演练模式] 目标宿主: {target} (已挂载={already_loaded})")
        return 0

    backup = libs_dir / "libBMDDavUI.dylib.splash_backup"
    if not backup.exists() and not already_loaded:
        shutil.copy2(target, backup)

    shutil.copy2(dylib_src, dest_dylib)
    dest_dylib.chmod(0o755)
    run_cmd(["codesign", "--force", "--sign", "-", "--timestamp=none", str(dest_dylib)])

    if img_src:
        shutil.copy2(img_src, dest_img)
        dest_img.chmod(0o644)

    if not already_loaded:
        patched = macho_load.add_load_all_arches(orig_bytes, LOAD_PATH)
        atomic_replace_binary(target, patched)

    cfg = load_config()
    if not cfg.get("imagePath") and dest_img.is_file():
        cfg["imagePath"] = str(dest_img)
        cfg["enabled"] = True
        save_config(cfg)

    print("安装成功！")
    print(f"  - 插件已部署: {dest_dylib}")
    print(f"  - 配置文件:   {get_config_file()}")
    print("  - 启动 DaVinci Resolve 后，可在顶部菜单「帮助 → 自定义启动图」中随时开关或更换任意图片。")
    return 0


def cmd_rollback(app_path: Path, apply: bool) -> int:
    target = app_path / TARGET_REL
    if not target.is_file():
        print(f"错误: 未找到 {target}", file=sys.stderr)
        return 1

    libs_dir = app_path / "Contents/Libraries"
    dest_dylib = libs_dir / DYLIB_NAME
    dest_img = libs_dir / DEFAULT_IMG_NAME

    orig_bytes = target.read_bytes()
    has_load = any(LOAD_PATH in s["paths"] for s in macho_load.slices(orig_bytes).values())

    if not apply:
        print(f"[演练模式] 将移除 {LOAD_PATH} (当前存在={has_load}) 并删除 {dest_dylib}")
        return 0

    if has_load:
        cleaned = macho_load.remove_load_all_arches(orig_bytes, LOAD_PATH)
        atomic_replace_binary(target, cleaned)

    if dest_dylib.exists():
        dest_dylib.unlink()
    if dest_img.exists():
        dest_img.unlink()

    print("卸载成功！已精准移除启动图自定义补丁（不影响其他已安装的汉化补丁）。")
    return 0


def cmd_status(app_path: Path) -> int:
    target = app_path / TARGET_REL
    dest_dylib = app_path / "Contents/Libraries" / DYLIB_NAME
    loaded = False
    if target.is_file():
        loaded = all(LOAD_PATH in s["paths"] for s in macho_load.slices(target.read_bytes()).values())
    cfg = load_config()
    print(f"宿主库挂载状态: {'已挂载' if loaded else '未挂载'}")
    print(f"插件文件存在:   {'是' if dest_dylib.is_file() else '否'} ({dest_dylib})")
    print(f"自定义开关:     {'开启' if cfg.get('enabled', True) else '关闭'}")
    print(f"左侧渐变保护:   {'开启' if cfg.get('leftGradient', True) else '关闭'}")
    print(f"当前图片路径:   {cfg.get('imagePath') or '(未设置)'}")
    print(f"配置文件路径:   {get_config_file()}")
    return 0


def cmd_set_image(image_path: str) -> int:
    p = Path(image_path).expanduser().resolve()
    if not p.is_file():
        print(f"错误: 图片文件不存在: {p}", file=sys.stderr)
        return 1
    cfg = load_config()
    cfg["imagePath"] = str(p)
    cfg["enabled"] = True
    save_config(cfg)
    print(f"已更新启动图片并开启自定义开关: {p}")
    return 0


def cmd_toggle(enabled: bool) -> int:
    cfg = load_config()
    cfg["enabled"] = enabled
    save_config(cfg)
    print(f"自定义启动图开关已设为: {'开启' if enabled else '关闭（恢复官方原图）'}")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description="DaVinci Resolve 启动图自定义补丁管理工具 (macOS)")
    parser.add_argument("--app", type=Path, default=DEFAULT_APP, help="DaVinci Resolve.app 路径")
    sub = parser.add_subparsers(dest="action", required=True)

    p_ins = sub.add_parser("install", help="安装补丁")
    p_ins.add_argument("--apply", action="store_true", help="执行实际写入")

    p_rb = sub.add_parser("rollback", help="卸载并还原")
    p_rb.add_argument("--apply", action="store_true", help="执行实际还原")

    sub.add_parser("status", help="查看当前补丁与配置状态")

    p_set = sub.add_parser("set-image", help="设置自定义启动图路径")
    p_set.add_argument("image", help="图片路径 (PNG/JPG/WebP/BMP)")

    p_tog = sub.add_parser("toggle", help="快速开关自定义启动图")
    g = p_tog.add_mutually_exclusive_group(required=True)
    g.add_argument("--on", action="store_true")
    g.add_argument("--off", action="store_true")

    args = parser.parse_args()
    if args.action == "install":
        return cmd_install(args.app, args.apply)
    if args.action == "rollback":
        return cmd_rollback(args.app, args.apply)
    if args.action == "status":
        return cmd_status(args.app)
    if args.action == "set-image":
        return cmd_set_image(args.image)
    if args.action == "toggle":
        return cmd_toggle(args.on)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
