#!/usr/bin/env python3
"""Build macOS 11.0+ Universal ColorPageLocalizer.dylib, native installer launcher, release dir, and DMG."""
from __future__ import annotations

import argparse
import datetime as dt
import hashlib
import json
import os
import plistlib
import re
import shutil
import subprocess
from pathlib import Path

RELEASE_VERSION = "1.0.4"
MIN_MACOS = "11.0"

BASE = Path(__file__).resolve().parents[1]
SRC_CPP = BASE / "src/color_localizer.cpp"
SRC_LAUNCHER = BASE / "src/launcher.c"
SRC_APPLESCRIPT = BASE / "src/installer_gui.applescript"
SRC_ICNS = BASE / "src/applet.icns"
SRC_INSTALL_PY = BASE / "scripts/install_color_cn.py"
SRC_MACHO_PY = BASE / "scripts/macho_load.py"

QT_CORE_INC = Path("/Users/hentaisparkguy/Documents/ResolveFusionTemplate/validation/native-localization-probe-2026-10-09/deps/include")
QT_WIDGETS_INC = Path("/Users/hentaisparkguy/Documents/ResolveFusionTemplate/validation/fairlight-fx-localization-research-2026-10-23/pilot-r3/include")

BUILD_DIR = BASE / "build"
STAGE_DIR = BUILD_DIR / "dmg_stage"
APP_NAME = "DaVinci Resolve 调色汉化安装器.app"


def version_paths(version: str) -> tuple[Path, Path, Path]:
    release_root = BASE / f"release/DaVinci-Resolve-ColorPage-Localization-v{version}"
    release_macos = release_root / "macOS"
    dmg_path = BASE / f"release/DaVinci-Resolve-ColorPage-Localization-v{version}-macOS.dmg"
    return release_root, release_macos, dmg_path


DEFAULT_RELEASE_ROOT, DEFAULT_RELEASE_MACOS, DEFAULT_DMG_PATH = version_paths(RELEASE_VERSION)


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        while chunk := f.read(1024 * 1024):
            h.update(chunk)
    return h.hexdigest()


def run(cmd: list[str]) -> subprocess.CompletedProcess:
    return subprocess.run(cmd, check=True, capture_output=True, text=True)


def render_install_command(script_rel: str, version: str) -> str:
    return f"""#!/usr/bin/env bash
set -euo pipefail
DIR="$(cd "$(dirname "$0")" && pwd)"
PY_BIN=""
for c in /usr/bin/python3 /Library/Frameworks/Python.framework/Versions/Current/bin/python3 /opt/homebrew/bin/python3 /usr/local/bin/python3; do
  if [[ -x "$c" ]] && "$c" -c 'import sys' >/dev/null 2>&1; then
    PY_BIN="$c"
    break
  fi
done

clear || true
echo "=================================================="
echo "  DaVinci Resolve 调色页面官方汉化补丁 v{version}（安装）"
echo "  支持 macOS 11+ (Intel x86_64 & Apple Silicon)"
echo "=================================================="
echo ""

if [[ -z "$PY_BIN" ]]; then
  echo "错误: 未检测到可用的 Python 3 运行环境，请先安装 Xcode Command Line Tools (xcode-select --install)。"
  read -r -p "按回车键退出..." _
  exit 1
fi

echo "提示: 接下来请输入本机 Mac 开机密码（输入时不显示字符），然后按回车。"
echo ""
set +e
sudo "$PY_BIN" -B "$DIR/{script_rel}" install --apply
RC=$?
set -e

echo ""
if [[ "$RC" -eq 0 ]]; then
  echo "安装已完成！请打开 DaVinci Resolve 检验调色页面右键菜单。"
else
  echo "安装未完成（退出码: $RC），请查看上方错误信息。"
fi
echo ""
read -r -p "按回车键退出..." _
exit "$RC"
"""


def render_rollback_command(script_rel: str, version: str) -> str:
    return f"""#!/usr/bin/env bash
set -euo pipefail
DIR="$(cd "$(dirname "$0")" && pwd)"
PY_BIN=""
for c in /usr/bin/python3 /Library/Frameworks/Python.framework/Versions/Current/bin/python3 /opt/homebrew/bin/python3 /usr/local/bin/python3; do
  if [[ -x "$c" ]] && "$c" -c 'import sys' >/dev/null 2>&1; then
    PY_BIN="$c"
    break
  fi
done

clear || true
echo "=================================================="
echo "  DaVinci Resolve 调色页面汉化补丁 v{version}（卸载还原）"
echo "=================================================="
echo ""

if [[ -z "$PY_BIN" ]]; then
  echo "错误: 未检测到可用的 Python 3 运行环境。"
  read -r -p "按回车键退出..." _
  exit 1
fi

echo "提示: 接下来请输入本机 Mac 开机密码（输入时不显示字符），然后按回车。"
echo ""
set +e
sudo "$PY_BIN" -B "$DIR/{script_rel}" rollback --apply
RC=$?
set -e

echo ""
if [[ "$RC" -eq 0 ]]; then
  echo "已 100% 原子还原为 DaVinci Resolve 官方原版！"
else
  echo "卸载未完成（退出码: $RC），请查看上方错误信息。"
fi
echo ""
read -r -p "按回车键退出..." _
exit "$RC"
"""


def render_usage_txt(version: str) -> str:
    return f"""DaVinci Resolve 调色页面官方汉化恢复补丁 v{version}（macOS 通用版）
================================================================

【适用范围】
- 系统要求：macOS 11.0 (Big Sur) 及以上全部版本
- 芯片支持：Intel (x86_64) 与 Apple Silicon (M1~M5 arm64) 通用二进制
- 达芬奇版本：DaVinci Resolve / Studio 19.x ~ 22.x 跨版本（不支持 App Store 商店版）
- 特点：100% 原厂内置官方 zh_CN 译文；仅对 libBMDDavUI.dylib 做单文件原子热更新，不改动 Resolve 主程序本体，自动兼容 Fairlight / Fusion 汉化补丁共存。

【v{version} 更新说明】
- 修复 Apple 原生 /usr/bin/python3 (Python 3.9) 类型注解兼容报错（图形安装器与 .command 均已实测通过）；
- 最低系统兼容降至 macOS 11.0（补齐 Intel x86_64 与低版本 macOS 启动支持）；
- 改为单文件热替换与独立备份（支持无损还原旧版备份），新增「终端备用安装」一键兜底。

【使用方法】
1. 请先完全退出正在运行的 DaVinci Resolve。
2. 双击「DaVinci Resolve 调色汉化安装器.app」：
   - 首次打开若提示“无法验证开发者”，请按住 Control 键点击图标 -> 选择「打开」（或在「系统设置 -> 隐私与安全性」点击「仍要打开」）。
   - 在弹窗中点击「安装调色汉化」并输入开机密码即可。
3. 如果当前 macOS 因「App 管理」隐私限制拦截了图形安装器（或提示 Permission denied），可直接点击弹窗里的「在终端中安装」，或者双击「终端备用安装」文件夹内的「安装调色页面汉化.command」。
4. 随时还原：打开安装器点击「卸载 / 回滚」，或运行「卸载回滚调色汉化.command」即可 100% 恢复原版签名文件。
"""


def write_exec(path: Path, content: str) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(content.replace("\r\n", "\n").encode("utf-8"))
    path.chmod(0o755)


def verify_macho_universal_minos(path: Path, expected_minos: str, expected_id: str | None = None) -> dict:
    lipo_out = run(["lipo", "-info", str(path)]).stdout.strip()
    if "x86_64" not in lipo_out or "arm64" not in lipo_out:
        raise AssertionError(f"Expected universal x86_64 + arm64 binary at {path}, got: {lipo_out}")
    info = {}
    for arch in ("x86_64", "arm64"):
        otool_out = run(["otool", "-arch", arch, "-l", str(path)]).stdout
        m = re.search(r"cmd LC_BUILD_VERSION\s+cmdsize \d+\s+platform \d+\s+minos ([0-9.]+)\s+sdk ([0-9.]+)", otool_out)
        if not m:
            raise AssertionError(f"Missing LC_BUILD_VERSION in {path} ({arch})")
        minos, sdk = m.group(1), m.group(2)
        if minos != expected_minos:
            raise AssertionError(f"Unexpected minos in {path} ({arch}): {minos} != {expected_minos}")
        arch_info = {"minos": minos, "sdk": sdk}
        if expected_id:
            m_id = re.search(r"cmd LC_ID_DYLIB.*?name\s+(\S+)", otool_out, re.S)
            if not m_id or m_id.group(1) != expected_id:
                raise AssertionError(
                    f"Unexpected LC_ID_DYLIB in {path} ({arch}): {m_id.group(1) if m_id else None} != {expected_id}"
                )
            arch_info["id"] = m_id.group(1)
        info[arch] = arch_info
    return info


def compile_universal_dylib(out_dylib: Path) -> dict:
    if not QT_CORE_INC.is_dir() or not QT_WIDGETS_INC.is_dir():
        raise FileNotFoundError(f"Missing Qt5 header directories: {QT_CORE_INC}, {QT_WIDGETS_INC}")

    BUILD_DIR.mkdir(parents=True, exist_ok=True)
    arch_slices = []
    for arch in ("x86_64", "arm64"):
        slice_path = BUILD_DIR / f"ColorPageLocalizer.{arch}.dylib"
        cmd = [
            "clang++",
            "-std=c++17",
            "-O2",
            "-shared",
            "-fPIC",
            "-fblocks",
            "-arch",
            arch,
            f"-mmacosx-version-min={MIN_MACOS}",
            "-install_name",
            "@rpath/ColorPageLocalizer.dylib",
            "-I",
            str(QT_CORE_INC),
            "-I",
            str(QT_WIDGETS_INC),
            "-undefined",
            "dynamic_lookup",
            str(SRC_CPP),
            "-o",
            str(slice_path),
        ]
        run(cmd)
        arch_slices.append(str(slice_path))

    out_dylib.parent.mkdir(parents=True, exist_ok=True)
    run(["lipo", "-create", *arch_slices, "-output", str(out_dylib)])
    out_dylib.chmod(0o755)
    run(["codesign", "--force", "--sign", "-", "--timestamp=none", str(out_dylib)])
    run(["codesign", "--verify", "--strict", str(out_dylib)])
    return verify_macho_universal_minos(out_dylib, MIN_MACOS, expected_id="@rpath/ColorPageLocalizer.dylib")


def compile_universal_launcher(out_exe: Path) -> dict:
    out_exe.parent.mkdir(parents=True, exist_ok=True)
    cmd = [
        "clang",
        "-O2",
        "-Wall",
        "-Wextra",
        "-arch",
        "x86_64",
        "-arch",
        "arm64",
        f"-mmacosx-version-min={MIN_MACOS}",
        str(SRC_LAUNCHER),
        "-o",
        str(out_exe),
    ]
    run(cmd)
    out_exe.chmod(0o755)
    return verify_macho_universal_minos(out_exe, MIN_MACOS)


def clean_junk(root: Path) -> None:
    for p in list(root.rglob(".DS_Store")) + list(root.rglob("._*")):
        if p.is_file():
            p.unlink()
    for d in list(root.rglob("__pycache__")):
        if d.is_dir():
            shutil.rmtree(d)


def rendered_applescript(version: str) -> str:
    raw = SRC_APPLESCRIPT.read_text(encoding="utf-8")
    updated, count = re.subn(
        r'^property\s+appVersion\s*:\s*"[^"]*"',
        f'property appVersion : "{version}"',
        raw,
        count=1,
        flags=re.M,
    )
    if count != 1:
        raise ValueError("Expected `property appVersion : \"...\"` header in installer_gui.applescript")
    return updated


def load_cached_icns() -> bytes | None:
    stage_icns = STAGE_DIR / APP_NAME / "Contents/Resources/applet.icns"
    if not SRC_ICNS.is_file() and stage_icns.is_file():
        SRC_ICNS.write_bytes(stage_icns.read_bytes())
    if SRC_ICNS.is_file():
        return SRC_ICNS.read_bytes()
    if stage_icns.is_file():
        return stage_icns.read_bytes()
    return None


def populate_macos_release_tree(dylib_src: Path, release_root: Path, release_macos: Path, version: str) -> None:
    if release_macos.exists():
        shutil.rmtree(release_macos)
    release_macos.mkdir(parents=True, exist_ok=True)
    (release_macos / "payload").mkdir(parents=True, exist_ok=True)
    (release_macos / "scripts").mkdir(parents=True, exist_ok=True)

    shutil.copy2(dylib_src, release_macos / "payload/ColorPageLocalizer.dylib")
    (release_macos / "payload/ColorPageLocalizer.dylib").chmod(0o755)
    write_exec(release_macos / "scripts/install_color_cn.py", SRC_INSTALL_PY.read_text(encoding="utf-8"))
    (release_macos / "scripts/macho_load.py").write_text(SRC_MACHO_PY.read_text(encoding="utf-8"), encoding="utf-8")
    (release_macos / "scripts/macho_load.py").chmod(0o644)

    write_exec(release_macos / "安装调色页面汉化.command", render_install_command("scripts/install_color_cn.py", version))
    write_exec(release_macos / "卸载回滚调色汉化.command", render_rollback_command("scripts/install_color_cn.py", version))
    clean_junk(release_macos)

    readme = release_root / "README.md"
    if not readme.is_file():
        readme.write_text(
            f"# DaVinci Resolve 调色页面（Color Page）官方汉化恢复补丁 v{version}\n\n"
            "本目录包含 macOS 通用版（支持 macOS 11.0+ Intel `x86_64` 与 Apple Silicon `arm64`）安装程序。\n"
            "- 单文件原子更新 `Contents/Libraries/libBMDDavUI.dylib`，完整保留原版文件备份并支持随时一键回滚。\n",
            encoding="utf-8",
        )


def build_app_and_dmg(
    dylib_src: Path,
    dmg_path: Path,
    version: str,
    cached_icns: bytes | None,
) -> tuple[dict, dict]:
    if STAGE_DIR.exists():
        shutil.rmtree(STAGE_DIR)
    STAGE_DIR.mkdir(parents=True, exist_ok=True)

    app_dir = STAGE_DIR / APP_NAME
    contents = app_dir / "Contents"
    macos_dir = contents / "MacOS"
    res_dir = contents / "Resources"
    scripts_dir = res_dir / "Scripts"
    py_scripts_dir = res_dir / "scripts"
    payload_dir = res_dir / "payload"

    for d in (macos_dir, scripts_dir, py_scripts_dir, payload_dir):
        d.mkdir(parents=True, exist_ok=True)

    launcher_info = compile_universal_launcher(macos_dir / "ColorPageInstaller")

    plist_data = {
        "CFBundleAllowMixedLocalizations": True,
        "CFBundleDevelopmentRegion": "zh_CN",
        "CFBundleExecutable": "ColorPageInstaller",
        "CFBundleIdentifier": "com.fusiontemplate.colorpage-localizer-installer",
        "CFBundleInfoDictionaryVersion": "6.0",
        "CFBundleName": "DaVinci Resolve 调色汉化安装器",
        "CFBundlePackageType": "APPL",
        "CFBundleShortVersionString": version,
        "CFBundleVersion": version,
        "LSMinimumSystemVersion": MIN_MACOS,
        "LSApplicationCategoryType": "public.app-category.utilities",
        "NSHighResolutionCapable": True,
        "NSSystemAdministrationUsageDescription": "安装或还原 DaVinci Resolve 调色页面汉化补丁需要管理员权限。",
    }
    if cached_icns:
        (res_dir / "applet.icns").write_bytes(cached_icns)
        plist_data["CFBundleIconFile"] = "applet"

    with (contents / "Info.plist").open("wb") as f:
        plistlib.dump(plist_data, f)
    (contents / "PkgInfo").write_bytes(b"APPL????")

    as_text = rendered_applescript(version)
    staged_as = scripts_dir / "installer_gui.applescript"
    staged_as.write_text(as_text, encoding="utf-8")
    tmp_scpt = BUILD_DIR / "installer_gui_check.scpt"
    run(["osacompile", "-o", str(tmp_scpt), str(staged_as)])
    tmp_scpt.unlink(missing_ok=True)

    shutil.copy2(dylib_src, payload_dir / "ColorPageLocalizer.dylib")
    (payload_dir / "ColorPageLocalizer.dylib").chmod(0o755)
    write_exec(py_scripts_dir / "install_color_cn.py", SRC_INSTALL_PY.read_text(encoding="utf-8"))
    (py_scripts_dir / "macho_load.py").write_text(SRC_MACHO_PY.read_text(encoding="utf-8"), encoding="utf-8")
    (py_scripts_dir / "macho_load.py").chmod(0o644)

    write_exec(res_dir / "安装调色页面汉化.command", render_install_command("scripts/install_color_cn.py", version))
    write_exec(res_dir / "卸载回滚调色汉化.command", render_rollback_command("scripts/install_color_cn.py", version))

    term_dir = STAGE_DIR / "终端备用安装"
    write_exec(
        term_dir / "安装调色页面汉化.command",
        render_install_command(f"../{APP_NAME}/Contents/Resources/scripts/install_color_cn.py", version),
    )
    write_exec(
        term_dir / "卸载回滚调色汉化.command",
        render_rollback_command(f"../{APP_NAME}/Contents/Resources/scripts/install_color_cn.py", version),
    )

    (STAGE_DIR / "使用说明.txt").write_text(render_usage_txt(version), encoding="utf-8")

    clean_junk(STAGE_DIR)
    run(["codesign", "--force", "--sign", "-", "--timestamp=none", str(payload_dir / "ColorPageLocalizer.dylib")])
    run(["codesign", "--force", "--sign", "-", "--timestamp=none", str(app_dir)])
    run(["codesign", "--verify", "--deep", "--strict", str(app_dir)])

    dmg_path.parent.mkdir(parents=True, exist_ok=True)
    for stale in dmg_path.parent.glob("*.dmg.tmp*"):
        stale.unlink(missing_ok=True)
    tmp_dmg = dmg_path.with_name(dmg_path.stem + ".tmp.dmg")
    if tmp_dmg.exists():
        tmp_dmg.unlink()
    run([
        "hdiutil",
        "create",
        "-volname",
        f"DaVinci Resolve 调色汉化 v{version}",
        "-srcfolder",
        str(STAGE_DIR),
        "-ov",
        "-format",
        "UDZO",
        str(tmp_dmg),
    ])
    os.replace(tmp_dmg, dmg_path)
    return launcher_info, {
        "dmg": str(dmg_path),
        "dmg_bytes": dmg_path.stat().st_size,
        "dmg_sha256": sha256_file(dmg_path),
    }


def write_manifest(
    release_macos: Path,
    version: str,
    dylib_info: dict,
    launcher_info: dict,
    dmg_info: dict,
) -> Path:
    manifest = {
        "package": "DaVinci-Resolve-ColorPage-Localization",
        "version": version,
        "built_at": dt.datetime.now(dt.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
        "min_macos": MIN_MACOS,
        "dylib_arches": sorted(dylib_info.keys()),
        "launcher_arches": sorted(launcher_info.keys()),
        "dmg_name": Path(dmg_info["dmg"]).name,
        "dmg_bytes": dmg_info["dmg_bytes"],
        "dmg_sha256": dmg_info["dmg_sha256"],
        "payload_sha256": sha256_file(release_macos / "payload/ColorPageLocalizer.dylib"),
        "changelog": [
            "v1.0.4: Paint-only HDR zone label localization via QPainter without mutating widget text(), fixing HDR zone splitting, saturation reset, and color shift",
            "v1.0.2: Added `from __future__ import annotations` for Apple built-in /usr/bin/python3 (Python 3.9.6) compatibility in both GUI and .command scripts, plus verified legacy backup rollback",
            "v1.0.1: Lowered macOS deployment target from 26.0/26.5 to 11.0 (Universal x86_64 + arm64)",
            "v1.0.1: Replaced full-app ditto/os.rename with atomic single-dylib libBMDDavUI patching",
            "v1.0.1: Passed exact Resources directory from native C launcher to AppleScript GUI and fixed codesign --entitlements - --xml parsing",
        ],
    }
    manifest_path = release_macos / "manifest.json"
    manifest_path.write_text(json.dumps(manifest, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    return manifest_path


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--version", default=RELEASE_VERSION)
    args = parser.parse_args()
    version = args.version

    release_root, release_macos, dmg_path = version_paths(version)
    cached_icns = load_cached_icns()
    universal_dylib = BUILD_DIR / "ColorPageLocalizer.universal.dylib"
    dylib_info = compile_universal_dylib(universal_dylib)
    populate_macos_release_tree(universal_dylib, release_root, release_macos, version)
    launcher_info, dmg_info = build_app_and_dmg(universal_dylib, dmg_path, version, cached_icns)
    manifest_path = write_manifest(release_macos, version, dylib_info, launcher_info, dmg_info)
    print(json.dumps({
        "version": version,
        "min_macos": MIN_MACOS,
        "dylib": dylib_info,
        "launcher": launcher_info,
        "manifest": str(manifest_path),
        **dmg_info,
    }, ensure_ascii=False, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
