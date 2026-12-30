#!/usr/bin/env python3
"""打包脏鱼达芬奇项目路径锁（ProjectPathLock）macOS Universal 原生深色 .app 安装器与正式版 .dmg。"""
from __future__ import annotations

import argparse
import hashlib
import json
import shutil
import subprocess
from pathlib import Path

VERSION_DEFAULT = "1.0.0"
MIN_MACOS = "11.0"

BASE = Path(__file__).resolve().parents[1]
REPO_ROOT = BASE.parent
BUILD_DIR = BASE / "build"
DIST_DIR = BASE / "dist"
RELEASE_DIR = BASE / "release"

SRC_MAC_GUI = BASE / "src" / "mac_installer_gui.mm"
DYLIB_PATH = BUILD_DIR / "ProjectPathLock.dylib"
BRIDGE_PATH = BASE / "src" / "resolve_path_bridge.py"
INSTALL_SCRIPT = BASE / "scripts" / "install_macos.py"
MACHO_LOAD = REPO_ROOT / "font-search-picker" / "scripts" / "macho_load.py"

HD_AVATAR_SRC = Path("/Users/hentaisparkguy/Pictures/00000000脏鱼/脏鱼6_2压缩.jpeg")
FALLBACK_ICNS = REPO_ROOT / "font-search-picker" / "assets" / "dirty-fish-avatar.icns"
FALLBACK_PNG = BASE / "assets" / "dirty-fish-ip.png"


def run(cmd: list[str]) -> None:
    subprocess.run(cmd, check=True)


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        while chunk := f.read(1024 * 1024):
            h.update(chunk)
    return h.hexdigest()


def build_brand_icons(res_dir: Path) -> None:
    """从高清无透明源图派生满幅 AppIcon.icns 与头像 PNG（兼容 macOS 26 满幅图标规范）。"""
    avatar_png = res_dir / "avatar.png"
    icns_out = res_dir / "AppIcon.icns"

    if FALLBACK_PNG.exists():
        run(["sips", "-s", "format", "png", "-z", "512", "512", str(FALLBACK_PNG), "--out", str(avatar_png)])
    elif HD_AVATAR_SRC.exists():
        run(["sips", "-s", "format", "png", "-z", "512", "512", str(HD_AVATAR_SRC), "--out", str(avatar_png)])

    if FALLBACK_ICNS.exists():
        shutil.copy2(FALLBACK_ICNS, icns_out)
    elif HD_AVATAR_SRC.exists():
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


def build_installer_app(app_bundle: Path, version: str) -> None:
    slices = []
    for arch in ("x86_64", "arm64"):
        out_bin = BUILD_DIR / f"PPLInstaller.{arch}"
        run([
            "clang++", "-std=c++17", "-O2", "-fobjc-arc",
            "-arch", arch,
            f"-mmacosx-version-min={MIN_MACOS}",
            f'-DPPL_VERSION="{version}"',
            "-framework", "Cocoa",
            str(SRC_MAC_GUI),
            "-o", str(out_bin),
        ])
        slices.append(str(out_bin))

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

    info_plist = f"""<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
  <key>CFBundleDevelopmentRegion</key><string>zh_CN</string>
  <key>CFBundleName</key><string>脏鱼达芬奇项目路径锁 安装器</string>
  <key>CFBundleDisplayName</key><string>脏鱼达芬奇项目路径锁 安装器</string>
  <key>CFBundleIdentifier</key><string>com.fantaskychaos.resolve.projectpathlock.installer</string>
  <key>CFBundleVersion</key><string>{version}</string>
  <key>CFBundleShortVersionString</key><string>{version}</string>
  <key>CFBundleExecutable</key><string>PPLInstaller</string>
  <key>CFBundlePackageType</key><string>APPL</string>
  <key>CFBundleIconFile</key><string>AppIcon</string>
  <key>LSMinimumSystemVersion</key><string>{MIN_MACOS}</string>
  <key>NSHighResolutionCapable</key><true/>
</dict>
</plist>
"""
    (app_bundle / "Contents" / "Info.plist").write_text(info_plist, encoding="utf-8")

    shutil.copy2(DYLIB_PATH, payload_dir / "ProjectPathLock.dylib")
    shutil.copy2(BRIDGE_PATH, payload_dir / "resolve_path_bridge.py")
    shutil.copy2(INSTALL_SCRIPT, scripts_dir / "install_macos.py")
    shutil.copy2(MACHO_LOAD, scripts_dir / "macho_load.py")
    (scripts_dir / "install_macos.py").chmod(0o755)
    build_brand_icons(res_dir)

    run(["codesign", "--force", "--deep", "--sign", "-", "--timestamp=none", str(app_bundle)])
    run(["codesign", "--verify", "--deep", "--strict", str(app_bundle)])


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--version", default=VERSION_DEFAULT)
    args = parser.parse_args()
    version = args.version.strip().lstrip("vV")

    # 1. 确保先编译最新 Universal dylib
    run(["python3", str(BASE / "scripts" / "build_macos.py")])

    # 2. 同步刷新 dist/ 快捷测试包
    DIST_DIR.mkdir(parents=True, exist_ok=True)
    dist_app = DIST_DIR / "脏鱼项目路径锁安装器.app"
    build_installer_app(dist_app, version)

    # 3. 产出正式版 release 目录、DMG 与 ZIP
    release_root = RELEASE_DIR / f"DaVinci-Resolve-Project-Path-Lock-v{version}"
    rel_mac = release_root / "macOS"
    if rel_mac.exists():
        shutil.rmtree(rel_mac)
    rel_mac.mkdir(parents=True, exist_ok=True)

    app_name = f"脏鱼达芬奇项目路径锁-v{version}-macOS安装器.app"
    app_bundle = rel_mac / app_name
    shutil.copytree(dist_app, app_bundle, symlinks=True)

    usage_txt = f"""脏鱼达芬奇项目路径锁 v{version}（macOS Universal）

使用方法
1. 先保存工程并完全退出 DaVinci Resolve（Command + Q）。
2. 双击打开「{app_name}」（首次如提示无法验证开发者，右键点“打开”即可）。
3. 点击「一键安装 / 更新」，按提示输入 Mac 开机密码授权，完成后重启达芬奇，在顶部菜单「帮助 → 脏鱼_FantaSkyChaos 插件 → 脏鱼项目路径锁」即可使用。
4. 卸载时同样双击本安装器，点击「卸载还原」即可彻底移除本插件（不影响字体选择器、汉化包等其他插件）。

说明：仅支持官网下载的 DaVinci Resolve（不支持 Mac App Store 沙盒版）。
"""
    (rel_mac / "使用说明.txt").write_text(usage_txt, encoding="utf-8")
    if (BASE / "README.md").is_file():
        shutil.copy2(BASE / "README.md", release_root / "使用说明.md")

    manifest = {
        "name": "脏鱼达芬奇项目路径锁",
        "version": version,
        "platform": "macOS-universal",
        "min_macos": MIN_MACOS,
        "installer_app": app_name,
        "dylib_sha256": sha256_file(DYLIB_PATH),
    }
    (rel_mac / "manifest.json").write_text(json.dumps(manifest, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")

    mac_zip = RELEASE_DIR / f"脏鱼达芬奇项目路径锁-v{version}-macOS.zip"
    if mac_zip.exists():
        mac_zip.unlink()
    run(["ditto", "-c", "-k", "--sequesterRsrc", "--keepParent", str(rel_mac), str(mac_zip)])

    dmg_stage = BUILD_DIR / f"dmg-stage-v{version}"
    if dmg_stage.exists():
        shutil.rmtree(dmg_stage)
    dmg_stage.mkdir(parents=True)
    shutil.copytree(app_bundle, dmg_stage / app_name, symlinks=True)
    shutil.copy2(rel_mac / "使用说明.txt", dmg_stage / "使用说明.txt")

    mac_dmg = RELEASE_DIR / f"脏鱼达芬奇项目路径锁-v{version}-macOS.dmg"
    if mac_dmg.exists():
        mac_dmg.unlink()
    run([
        "hdiutil", "create",
        "-volname", f"脏鱼达芬奇项目路径锁 v{version}",
        "-srcfolder", str(dmg_stage),
        "-ov", "-format", "UDZO",
        str(mac_dmg),
    ])
    shutil.rmtree(dmg_stage)

    dmg_sha = mac_dmg.with_suffix(mac_dmg.suffix + ".sha256")
    dmg_sha.write_text(f"{sha256_file(mac_dmg)}  {mac_dmg.name}\n", encoding="utf-8")

    print(f"OK macOS DMG: {mac_dmg} ({mac_dmg.stat().st_size} bytes)")
    print(f"OK macOS ZIP: {mac_zip} ({mac_zip.stat().st_size} bytes)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
