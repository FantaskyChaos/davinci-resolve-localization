#!/usr/bin/env python3
"""打包脏鱼项目路径锁（ProjectPathLock）macOS Universal 原生深色 .app 安装器。"""
from __future__ import annotations

import shutil
import subprocess
from pathlib import Path

VERSION = "1.0.0"
MIN_MACOS = "11.0"

BASE = Path(__file__).resolve().parents[1]
REPO_ROOT = BASE.parent
BUILD_DIR = BASE / "build"
DIST_DIR = BASE / "dist"
APP_NAME = "脏鱼项目路径锁安装器.app"

SRC_MAC_GUI = BASE / "src" / "mac_installer_gui.mm"
DYLIB_PATH = BUILD_DIR / "ProjectPathLock.dylib"
BRIDGE_PATH = BASE / "src" / "resolve_path_bridge.py"
INSTALL_SCRIPT = BASE / "scripts" / "install_macos.py"
MACHO_LOAD = REPO_ROOT / "font-search-picker" / "scripts" / "macho_load.py"

HD_AVATAR_SRC = Path("/Users/hentaisparkguy/Pictures/00000000脏鱼/脏鱼6_2压缩.jpeg")
FALLBACK_ICNS = REPO_ROOT / "font-search-picker" / "assets" / "dirty-fish-avatar.icns"
FALLBACK_PNG = REPO_ROOT / "font-search-picker" / "assets" / "dirty-fish-logo-hd.png"


def run(cmd: list[str]) -> None:
    subprocess.run(cmd, check=True)


def build_brand_icons(res_dir: Path) -> None:
    """从 4000x4000 高清原图派生 .icns 与头像 PNG。"""
    avatar_png = res_dir / "avatar.png"
    icns_out = res_dir / "AppIcon.icns"

    if HD_AVATAR_SRC.exists():
        run(["sips", "-s", "format", "png", "-z", "512", "512", str(HD_AVATAR_SRC), "--out", str(avatar_png)])
        iconset = BUILD_DIR / "AppIcon.iconset"
        if iconset.exists():
            shutil.rmtree(iconset)
        iconset.mkdir(parents=True)
        for sz in (16, 32, 128, 256, 512):
            run(["sips", "-s", "format", "png", "-z", str(sz), str(sz), str(HD_AVATAR_SRC),
                 "--out", str(iconset / f"icon_{sz}x{sz}.png")])
            run(["sips", "-s", "format", "png", "-z", str(sz * 2), str(sz * 2), str(HD_AVATAR_SRC),
                 "--out", str(iconset / f"icon_{sz}x{sz}@2x.png")])
        run(["iconutil", "-c", "icns", str(iconset), "-o", str(icns_out)])
    else:
        if FALLBACK_PNG.exists():
            shutil.copy2(FALLBACK_PNG, avatar_png)
        if FALLBACK_ICNS.exists():
            shutil.copy2(FALLBACK_ICNS, icns_out)


def main() -> None:
    # 1. 确保先编译最新 Universal dylib
    run(["python3", str(BASE / "scripts" / "build_macos.py")])

    # 2. 编译 Universal 原生安装器二进制
    slices = []
    for arch in ("x86_64", "arm64"):
        out_bin = BUILD_DIR / f"PPLInstaller.{arch}"
        run([
            "clang++", "-std=c++17", "-O2", "-fobjc-arc",
            "-arch", arch,
            f"-mmacosx-version-min={MIN_MACOS}",
            f'-DPPL_VERSION="{VERSION}"',
            "-framework", "Cocoa",
            str(SRC_MAC_GUI),
            "-o", str(out_bin),
        ])
        slices.append(str(out_bin))

    DIST_DIR.mkdir(parents=True, exist_ok=True)
    app_bundle = DIST_DIR / APP_NAME
    if app_bundle.exists():
        shutil.rmtree(app_bundle)

    macos_dir = app_bundle / "Contents" / "MacOS"
    res_dir = app_bundle / "Contents" / "Resources"
    scripts_dir = res_dir / "scripts"
    payload_dir = res_dir / "payload"
    for d in (macos_dir, res_dir, scripts_dir, payload_dir):
        d.mkdir(parents=True, exist_ok=True)

    exe_path = macos_dir / "PPLInstaller"
    run(["lipo", "-create", *slices, "-output", str(exe_path)])
    exe_path.chmod(0o755)

    # 3. 写入 Info.plist
    info_plist = f"""<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
  <key>CFBundleName</key><string>脏鱼项目路径锁安装器</string>
  <key>CFBundleDisplayName</key><string>脏鱼项目路径锁安装器</string>
  <key>CFBundleIdentifier</key><string>com.dirtyfish.resolve.projectpathlock.installer</string>
  <key>CFBundleVersion</key><string>{VERSION}</string>
  <key>CFBundleShortVersionString</key><string>{VERSION}</string>
  <key>CFBundleExecutable</key><string>PPLInstaller</string>
  <key>CFBundlePackageType</key><string>APPL</string>
  <key>CFBundleIconFile</key><string>AppIcon</string>
  <key>LSMinimumSystemVersion</key><string>{MIN_MACOS}</string>
  <key>NSHighResolutionCapable</key><true/>
</dict>
</plist>
"""
    (app_bundle / "Contents" / "Info.plist").write_text(info_plist, encoding="utf-8")

    # 4. 复制载荷与脚本、生成高清品牌图标
    shutil.copy2(DYLIB_PATH, payload_dir / "ProjectPathLock.dylib")
    shutil.copy2(BRIDGE_PATH, payload_dir / "resolve_path_bridge.py")
    shutil.copy2(INSTALL_SCRIPT, scripts_dir / "install_macos.py")
    shutil.copy2(MACHO_LOAD, scripts_dir / "macho_load.py")
    (scripts_dir / "install_macos.py").chmod(0o755)
    build_brand_icons(res_dir)

    # 5. 对 .app 执行 ad-hoc 签名并校验
    run(["codesign", "--force", "--deep", "--sign", "-", "--timestamp=none", str(app_bundle)])
    run(["codesign", "--verify", "--deep", "--strict", str(app_bundle)])
    print(f"OK: {app_bundle}")


if __name__ == "__main__":
    main()
