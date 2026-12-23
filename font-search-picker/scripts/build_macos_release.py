#!/usr/bin/env python3
"""Build macOS 11.0+ Universal FontSearchPicker.dylib and release package."""
from __future__ import annotations

import argparse
import hashlib
import json
import shutil
import subprocess
from pathlib import Path

RELEASE_VERSION = "1.1.17"
MIN_MACOS = "11.0"

BASE = Path(__file__).resolve().parents[1]
SRC_CPP = BASE / "src/font_search_picker.cpp"
SRC_MAC_GUI = BASE / "src/mac_installer_gui.mm"
AVATAR_PNG = BASE / "assets/dirty-fish-logo-hd.png"
AVATAR_ICNS = BASE / "assets/dirty-fish-avatar.icns"
BUILD_DIR = BASE / "build"

QT_CORE_INC = Path("/Users/hentaisparkguy/Documents/ResolveFusionTemplate/validation/native-localization-probe-2026-10-09/deps/include")
QT_WIDGETS_INC = Path("/Users/hentaisparkguy/Documents/ResolveFusionTemplate/validation/fairlight-fx-localization-research-2026-10-23/pilot-r3/include")


def run(cmd: list[str]) -> subprocess.CompletedProcess:
    return subprocess.run(cmd, check=True, capture_output=True, text=True)


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        while chunk := f.read(1024 * 1024):
            h.update(chunk)
    return h.hexdigest()


def write_exec(path: Path, text: str) -> None:
    path.write_text(text, encoding="utf-8")
    path.chmod(0o755)


def compile_universal_dylib(out_dylib: Path) -> None:
    BUILD_DIR.mkdir(parents=True, exist_ok=True)
    slices = []
    for arch in ("x86_64", "arm64"):
        slice_path = BUILD_DIR / f"FontSearchPicker.{arch}.dylib"
        run([
            "clang++", "-std=c++17", "-O2", "-Wall", "-Wextra", "-shared", "-fPIC", "-fblocks",
            "-arch", arch,
            f"-mmacosx-version-min={MIN_MACOS}",
            "-install_name", "@rpath/FontSearchPicker.dylib",
            "-I", str(QT_CORE_INC),
            "-I", str(QT_WIDGETS_INC),
            "-framework", "CoreText",
            "-framework", "CoreGraphics",
            "-framework", "CoreFoundation",
            "-undefined", "dynamic_lookup",
            str(SRC_CPP),
            "-o", str(slice_path),
        ])
        slices.append(str(slice_path))

    out_dylib.parent.mkdir(parents=True, exist_ok=True)
    run(["lipo", "-create", *slices, "-output", str(out_dylib)])
    out_dylib.chmod(0o755)
    run(["codesign", "--force", "--sign", "-", "--timestamp=none", str(out_dylib)])
    run(["codesign", "--verify", "--strict", str(out_dylib)])


def render_cmd(action: str, title: str, version: str) -> str:
    return f"""#!/usr/bin/env bash
set -euo pipefail
DIR="$(cd "$(dirname "$0")" && pwd)"
clear || true
echo "=================================================="
echo "  DaVinci Resolve 字体快速搜索插件 v{version}（{title}）"
echo "=================================================="
echo ""
if ! /usr/bin/python3 -B "$DIR/scripts/install_font_picker_macos.py" {action}; then
  read -r -p "检查未通过。按回车键退出…" _ || true
  exit 1
fi
echo ""
echo "提示: 请输入本机 Mac 开机密码（输入时不显示字符），然后按回车。"
echo ""
set +e
sudo /usr/bin/python3 -B "$DIR/scripts/install_font_picker_macos.py" {action} --apply
RC=$?
set -e
echo ""
read -r -p "按回车键退出..." _ || true
exit "$RC"
"""


def compile_universal_installer_app(app_bundle: Path, out_dylib: Path, version: str) -> None:
    BUILD_DIR.mkdir(parents=True, exist_ok=True)
    slices = []
    for arch in ("x86_64", "arm64"):
        slice_bin = BUILD_DIR / f"FontPickerInstaller.{arch}"
        run([
            "clang++", "-std=c++17", "-O2", "-fobjc-arc",
            "-arch", arch,
            f"-mmacosx-version-min={MIN_MACOS}",
            f'-DFONT_PICKER_VERSION="{version}"',
            "-framework", "Cocoa",
            "-framework", "QuartzCore",
            str(SRC_MAC_GUI),
            "-o", str(slice_bin),
        ])
        slices.append(str(slice_bin))

    macos_dir = app_bundle / "Contents/MacOS"
    res_dir = app_bundle / "Contents/Resources"
    (res_dir / "payload").mkdir(parents=True, exist_ok=True)
    (res_dir / "scripts").mkdir(parents=True, exist_ok=True)
    macos_dir.mkdir(parents=True, exist_ok=True)

    exe_path = macos_dir / "FontPickerInstaller"
    run(["lipo", "-create", *slices, "-output", str(exe_path)])
    exe_path.chmod(0o755)

    shutil.copy2(out_dylib, res_dir / "payload/FontSearchPicker.dylib")
    shutil.copy2(BASE / "scripts/install_font_picker_macos.py", res_dir / "scripts/install_font_picker_macos.py")
    shutil.copy2(BASE / "scripts/macho_load.py", res_dir / "scripts/macho_load.py")
    if AVATAR_PNG.is_file():
        shutil.copy2(AVATAR_PNG, res_dir / "dirty-fish-avatar.png")
    if AVATAR_ICNS.is_file():
        shutil.copy2(AVATAR_ICNS, res_dir / "AppIcon.icns")

    info_plist = f"""<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
    <key>CFBundleDevelopmentRegion</key>
    <string>zh_CN</string>
    <key>CFBundleDisplayName</key>
    <string>脏鱼达芬奇字体选择器 安装器</string>
    <key>CFBundleExecutable</key>
    <string>FontPickerInstaller</string>
    <key>CFBundleIconFile</key>
    <string>AppIcon</string>
    <key>CFBundleIdentifier</key>
    <string>com.fantaskychaos.resolve.fontpicker.installer</string>
    <key>CFBundleInfoDictionaryVersion</key>
    <string>6.0</string>
    <key>CFBundleName</key>
    <string>脏鱼达芬奇字体选择器 安装器</string>
    <key>CFBundlePackageType</key>
    <string>APPL</string>
    <key>CFBundleShortVersionString</key>
    <string>{version}</string>
    <key>CFBundleVersion</key>
    <string>{version}</string>
    <key>LSMinimumSystemVersion</key>
    <string>{MIN_MACOS}</string>
    <key>NSHighResolutionCapable</key>
    <true/>
</dict>
</plist>
"""
    (app_bundle / "Contents/Info.plist").write_text(info_plist, encoding="utf-8")
    run(["codesign", "--force", "--deep", "--sign", "-", "--timestamp=none", str(app_bundle)])
    run(["codesign", "--verify", "--deep", "--strict", str(app_bundle)])


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--version", default=RELEASE_VERSION)
    args = parser.parse_args()

    release = BASE / f"release/DaVinci-Resolve-Font-Search-Picker-v{args.version}"
    rel_dir = release / "macOS"
    if rel_dir.exists():
        parser.error(f"发布目录已存在，请使用新版本号或单独移动旧目录：{rel_dir}")

    out_dylib = BUILD_DIR / "FontSearchPicker.dylib"
    compile_universal_dylib(out_dylib)

    rel_dir.mkdir(parents=True)
    app_name = f"脏鱼达芬奇字体选择器-v{args.version}-macOS安装器.app"
    app_bundle = rel_dir / app_name
    compile_universal_installer_app(app_bundle, out_dylib, args.version)

    usage_txt = f"""脏鱼达芬奇字体选择器 v{args.version}（macOS Universal）

使用方法
1. 先保存工程并完全退出 DaVinci Resolve（Command + Q）。
2. 双击打开「{app_name}」（首次如提示无法验证开发者，右键点“打开”即可）。
3. 点击「一键安装 / 更新」，输入 Mac 开机密码授权，完成后重启达芬奇即可使用。
4. 卸载时同样双击本安装器，点击「卸载还原」即可无损恢复（不影响汉化包与启动图补丁）。
"""
    (rel_dir / "使用说明.txt").write_text(usage_txt, encoding="utf-8")
    shutil.copy2(BASE / "README.md", release / "使用说明.md")

    manifest = {
        "name": "脏鱼达芬奇字体选择器",
        "version": args.version,
        "platform": "macOS-universal",
        "min_macos": MIN_MACOS,
        "installer_app": app_name,
        "dylib_sha256": sha256_file(out_dylib),
    }
    (rel_dir / "manifest.json").write_text(json.dumps(manifest, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")

    mac_zip = BASE / f"release/脏鱼达芬奇字体选择器-v{args.version}-macOS.zip"
    if mac_zip.exists():
        mac_zip.unlink()
    run(["ditto", "-c", "-k", "--sequesterRsrc", "--keepParent", str(rel_dir), str(mac_zip)])

    dmg_stage = BUILD_DIR / f"dmg-stage-v{args.version}"
    if dmg_stage.exists():
        shutil.rmtree(dmg_stage)
    dmg_stage.mkdir(parents=True)
    shutil.copytree(app_bundle, dmg_stage / app_name, symlinks=True)
    shutil.copy2(rel_dir / "使用说明.txt", dmg_stage / "使用说明.txt")

    mac_dmg = BASE / f"release/脏鱼达芬奇字体选择器-v{args.version}-macOS.dmg"
    if mac_dmg.exists():
        mac_dmg.unlink()
    run([
        "hdiutil", "create",
        "-volname", f"脏鱼达芬奇字体选择器 v{args.version}",
        "-srcfolder", str(dmg_stage),
        "-ov", "-format", "UDZO",
        str(mac_dmg),
    ])
    shutil.rmtree(dmg_stage)

    print(f"macOS 图形化发布包构建完成: {rel_dir}")
    print(f"macOS 分发镜像 (DMG): {mac_dmg}")
    print(f"macOS 备用压缩包 (ZIP): {mac_zip}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
