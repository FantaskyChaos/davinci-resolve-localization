#!/usr/bin/env python3
"""Build macOS 11.0+ Universal FairlightCompleteLocalizer.dylib, native .pkg installers, release dir, and DMG."""
from __future__ import annotations

import argparse
import datetime as dt
import hashlib
import json
import os
import re
import shutil
import subprocess
from pathlib import Path

RELEASE_VERSION = "2.0.0"
MIN_MACOS = "11.0"

BASE = Path(__file__).resolve().parents[1]
SRC_CPP_FILES = [
    BASE / "src/startup.cpp",
    BASE / "src/effect_name_localizer.generated.cpp",
    BASE / "src/mixer_menu_localizer.generated.cpp",
    BASE / "src/panel_heading_localizer.generated.cpp",
    BASE / "src/mixer_slot_localizer.generated.cpp",
    BASE / "src/preset_localizer.generated.cpp",
    BASE / "src/plugin_ui_localizer.cpp",
]
SRC_INSTALL_PY = BASE / "scripts/install_fairlight_cn.py"
SRC_MACHO_PY = BASE / "scripts/macho_load.py"

QT_CORE_INC = Path("/Users/hentaisparkguy/Documents/ResolveFusionTemplate/validation/native-localization-probe-2026-10-09/deps/include")
QT_WIDGETS_INC = Path("/Users/hentaisparkguy/Documents/ResolveFusionTemplate/validation/fairlight-fx-localization-research-2026-10-23/pilot-r3/include")

BUILD_DIR = BASE / "build"
STAGE_DIR = BUILD_DIR / "dmg_stage"
INSTALL_PKG_NAME = "1. 安装音效页面汉化.pkg"
ROLLBACK_PKG_NAME = "2. 卸载还原音效汉化.pkg"
INSTALL_PKG_ID = "com.fusiontemplate.fairlight-localizer.install"
ROLLBACK_PKG_ID = "com.fusiontemplate.fairlight-localizer.rollback"

PYTHON_DETECT_BLOCK = """PY_BIN=""
for c in \\
  "/Applications/DaVinci Resolve/DaVinci Resolve.app/Contents/Resources/ResolvePython/ResolvePython" \\
  /opt/homebrew/bin/python3 \\
  /usr/local/bin/python3 \\
  /Library/Frameworks/Python.framework/Versions/Current/bin/python3; do
  if [[ -x "$c" ]] && "$c" -c 'import sys' >/dev/null 2>&1; then
    PY_BIN="$c"
    break
  fi
done
if [[ -z "$PY_BIN" ]] && xcode-select -p >/dev/null 2>&1 && [[ -x /usr/bin/python3 ]]; then
  if /usr/bin/python3 -c 'import sys' >/dev/null 2>&1; then
    PY_BIN="/usr/bin/python3"
  fi
fi"""


def version_paths(version: str) -> tuple[Path, Path, Path]:
    release_root = BASE / f"release/DaVinci-Resolve-Fairlight-Localization-v{version}"
    release_macos = release_root / "macOS"
    dmg_path = BASE / f"release/DaVinci-Resolve-Fairlight-Localization-v{version}-macOS.dmg"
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
{PYTHON_DETECT_BLOCK}

clear || true
echo "=================================================="
echo "  DaVinci Resolve 音效页面（Fairlight）汉化补丁 v{version}（安装）"
echo "  支持 macOS 11+ (Intel x86_64 & Apple Silicon)"
echo "=================================================="
echo ""

if [[ -z "$PY_BIN" ]]; then
  echo "错误: 未检测到可用的 Python 3 运行环境，请先确认已安装正版 DaVinci Resolve 或 Python 3。"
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
  echo "安装已完成！请打开 DaVinci Resolve 检验 Fairlight 音效库、调音台与效果面板。"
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
{PYTHON_DETECT_BLOCK}

clear || true
echo "=================================================="
echo "  DaVinci Resolve 音效页面（Fairlight）汉化补丁 v{version}（卸载还原）"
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


def render_pkg_postinstall(action: str) -> str:
    forget_line = ""
    if action == "rollback":
        forget_line = f"""if [[ -z "${{FAIRLIGHT_PKG_TEST_APP:-}}" ]]; then
  pkgutil --forget "{INSTALL_PKG_ID}" >/dev/null 2>&1 || true
fi"""
    return f"""#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
PY_SCRIPT="$SCRIPT_DIR/scripts/install_fairlight_cn.py"

APP_PATH="${{FAIRLIGHT_PKG_TEST_APP:-/Applications/DaVinci Resolve/DaVinci Resolve.app}}"
BACKUP_ROOT="${{FAIRLIGHT_PKG_TEST_BACKUP_ROOT:-/Library/Application Support/Blackmagic Design/DaVinci Resolve/FairlightLocalization}}"

LOG_FILE=""
if [[ -z "${{FAIRLIGHT_PKG_TEST_BACKUP_ROOT:-}}" ]]; then
  mkdir -p "$BACKUP_ROOT"
  chmod 755 "$BACKUP_ROOT"
  LOG_FILE="$BACKUP_ROOT/last-pkg-{action}.log"
fi

log() {{
  if [[ -n "$LOG_FILE" ]]; then
    printf '%s\\n' "$*" >> "$LOG_FILE"
  fi
  printf '%s\\n' "$*" >&2
}}

if [[ -n "$LOG_FILE" ]]; then
  : > "$LOG_FILE"
fi

if pgrep -fl "/Contents/MacOS/Resolve" >/dev/null 2>&1 || pgrep -x "Resolve" >/dev/null 2>&1; then
  log "ERROR: DaVinci Resolve 正在运行，请先完全退出 DaVinci Resolve 后再运行安装器。"
  exit 1
fi

{PYTHON_DETECT_BLOCK}

if [[ -z "$PY_BIN" ]]; then
  log "ERROR: 未找到可用的 Python 3 运行环境（ResolvePython / homebrew / Xcode CLT）。"
  exit 1
fi

ARGS=("{action}" "--app" "$APP_PATH" "--backup-root" "$BACKUP_ROOT" "--apply")
if [[ "${{FAIRLIGHT_PKG_ALLOW_NON_ROOT:-0}}" == "1" ]]; then
  ARGS+=("--allow-non-root-for-test")
fi

log "INFO: running $PY_BIN -B $PY_SCRIPT ${{ARGS[*]}}"
set +e
OUT="$("$PY_BIN" -B "$PY_SCRIPT" "${{ARGS[@]}}" 2>&1)"
RC=$?
set -e
log "$OUT"
if [[ "$RC" -ne 0 ]]; then
  exit "$RC"
fi

{forget_line}
exit 0
"""


def render_pkg_html(kind: str, version: str) -> tuple[str, str]:
    if kind == "install":
        welcome = f"""<!DOCTYPE html>
<html lang="zh-CN">
<head><meta charset="utf-8"><style>
body {{ font-family: -apple-system, BlinkMacSystemFont, "PingFang SC", sans-serif; font-size: 13px; line-height: 1.65; color: #222; }}
h2 {{ margin-top: 0; font-size: 16px; }}
.warn {{ background: #fff5e6; border-left: 4px solid #f08a00; padding: 8px 12px; margin: 10px 0; }}
</style></head>
<body>
<h2>DaVinci Resolve 音效页面（Fairlight）汉化补丁 v{version}</h2>
<p>本安装向导采用 Apple 原生系统安装器（<code>.pkg</code>），自动适配 <b>Apple Silicon (arm64)</b> 与 <b>Intel (x86_64)</b> Mac，不改动 DaVinci Resolve 主程序本体，并兼容调色（Color）/ Fusion 汉化补丁共存。</p>
<ul>
  <li><b>外层入口与共用标签</b>：Fairlight FX 效果库、调音台与效果链 `+` 菜单、调音台短槽位、面板标题、`槽位 / 侧链 / 来源`。</li>
  <li><b>插件内部英文控件</b>：Apple Silicon (<code>arm64</code>) Resolve <code>21.2.0 / 21.2.1</code> 上 8 个内置插件共 99 处纯英文控件，完整保留全部官方中文译文。</li>
</ul>
<div class="warn"><b>安装前必看</b>：请务必<b>先完全退出 DaVinci Resolve</b>（Cmd + Q），再点击“继续”。安装器会自动备份原厂 <code>libBMDAudioPlugins.dylib</code> 供随时一键还原。</div>
</body>
</html>
"""
        conclusion = f"""<!DOCTYPE html>
<html lang="zh-CN">
<head><meta charset="utf-8"><style>
body {{ font-family: -apple-system, BlinkMacSystemFont, "PingFang SC", sans-serif; font-size: 13px; line-height: 1.65; color: #222; }}
h2 {{ margin-top: 0; font-size: 16px; color: #127a3e; }}
</style></head>
<body>
<h2>音效页面汉化 v{version} 已安装完成</h2>
<p>现在可以打开 <b>DaVinci Resolve</b>，切换到 <b>Fairlight（音效）</b> 页面检验效果库、调音台与效果面板中文显示。</p>
<ul>
  <li>原厂未修改的 <code>libBMDAudioPlugins.dylib</code> 已备份至系统目录。</li>
  <li>如需恢复官方原版，直接退出 Resolve 后运行镜像内的 <b>「2. 卸载还原音效汉化.pkg」</b> 即可。</li>
</ul>
</body>
</html>
"""
        return welcome, conclusion

    welcome = f"""<!DOCTYPE html>
<html lang="zh-CN">
<head><meta charset="utf-8"><style>
body {{ font-family: -apple-system, BlinkMacSystemFont, "PingFang SC", sans-serif; font-size: 13px; line-height: 1.65; color: #222; }}
h2 {{ margin-top: 0; font-size: 16px; }}
.warn {{ background: #fff5e6; border-left: 4px solid #f08a00; padding: 8px 12px; margin: 10px 0; }}
</style></head>
<body>
<h2>卸载并还原音效页面（Fairlight）汉化补丁 v{version}</h2>
<p>本卸载向导将把 <code>libBMDAudioPlugins.dylib</code> 100% 原子恢复为安装前保存的原厂签名版本，并移除伴随库 <code>FairlightCompleteLocalizer.dylib</code>（不会影响已安装的调色或 Fusion 汉化补丁）。</p>
<div class="warn"><b>还原前请先完全退出 DaVinci Resolve</b>（Cmd + Q）。</div>
</body>
</html>
"""
    conclusion = f"""<!DOCTYPE html>
<html lang="zh-CN">
<head><meta charset="utf-8"><style>
body {{ font-family: -apple-system, BlinkMacSystemFont, "PingFang SC", sans-serif; font-size: 13px; line-height: 1.65; color: #222; }}
h2 {{ margin-top: 0; font-size: 16px; color: #127a3e; }}
</style></head>
<body>
<h2>已成功还原为 DaVinci Resolve 官方原版音效库</h2>
<p><code>libBMDAudioPlugins.dylib</code> 已恢复原厂校验并通过签名验证。</p>
</body>
</html>
"""
    return welcome, conclusion


def render_distribution_xml(kind: str, comp_pkg_name: str, version: str) -> str:
    title = (
        f"DaVinci Resolve 音效页面汉化 v{version}"
        if kind == "install"
        else f"卸载还原 DaVinci Resolve 音效汉化 v{version}"
    )
    pkg_id = INSTALL_PKG_ID if kind == "install" else ROLLBACK_PKG_ID
    return f"""<?xml version="1.0" encoding="utf-8"?>
<installer-gui-script minSpecVersion="2">
    <title>{title}</title>
    <options customize="never" require-scripts="false" hostArchitectures="x86_64,arm64"/>
    <domains enable_localSystem="true" enable_anywhere="false" enable_currentUserHome="false"/>
    <installation-check script="pm_install_check();"/>
    <welcome file="welcome.html" mime-type="text/html"/>
    <conclusion file="conclusion.html" mime-type="text/html"/>
    <choices-outline>
        <line choice="default">
            <line choice="{pkg_id}"/>
        </line>
    </choices-outline>
    <choice id="default"/>
    <choice id="{pkg_id}" visible="false">
        <pkg-ref id="{pkg_id}"/>
    </choice>
    <pkg-ref id="{pkg_id}" version="{version}" onConclusion="none">{comp_pkg_name}</pkg-ref>
    <script><![CDATA[
function pm_install_check() {{
    if (!system.files.fileExistsAtPath('/Applications/DaVinci Resolve/DaVinci Resolve.app/Contents/Libraries/libBMDAudioPlugins.dylib')) {{
        my.result.type = 'Fatal';
        my.result.title = '未检测到 DaVinci Resolve';
        my.result.message = '未在 /Applications/DaVinci Resolve/ 找到标准安装的 DaVinci Resolve.app。';
        return false;
    }}
    if (system.files.fileExistsAtPath('/Applications/DaVinci Resolve/DaVinci Resolve.app/Contents/_MASReceipt/receipt')) {{
        my.result.type = 'Fatal';
        my.result.title = '不支持 Mac App Store 商店版';
        my.result.message = '检测到 Mac App Store 版 DaVinci Resolve，因沙盒限制不支持修改，请使用官网安装包版本。';
        return false;
    }}
    return true;
}}
]]></script>
</installer-gui-script>
"""


def render_usage_txt(version: str) -> str:
    return f"""DaVinci Resolve 音效页面（Fairlight）汉化补丁 v{version}（macOS 原生安装包）
========================================================================

【为什么改用 .pkg 安装包】
macOS 13 及以上系统会阻止自制 .app 修改 /Applications 下其他软件的文件。
改用苹果官方原生 `.pkg` 安装器向导执行安装与还原，彻底避免「App 管理」权限拦截报错。

【适用范围】
- 系统要求：macOS 11.0 (Big Sur) 及以上全部版本（支持 Apple Silicon arm64 与 Intel x86_64 通用）
- 达芬奇版本：DaVinci Resolve / Studio 21.2.x 及 19.x ~ 22.x（不支持 Mac App Store 商店版）
- 功能覆盖：
  1. 外层四入口（Fairlight FX 效果库、调音台与效果链 `+` 菜单、调音台短槽位、效果面板标题）与面板共用标签（`槽位`、`侧链`、`来源`）支持 Universal 双架构；
  2. 8 个 Fairlight FX 插件内部 99 处纯英文控件支持 Apple Silicon (`arm64`) Resolve 21.2.0 / 21.2.1，完整保留全部官方中文译文；
  3. 单文件原子热更新 `libBMDAudioPlugins.dylib`，自动兼容调色（Color）/ Fusion 汉化补丁共存。

【使用方法（推荐双击 .pkg 向导）】
1. 请先完全退出正在运行的 DaVinci Resolve（按 Cmd + Q）。
2. 打开「1. 安装音效页面汉化.pkg」：
   - 若系统提示“无法验证开发者”，请按住 Control 键点击该 `.pkg` 文件（或右键）-> 选择「打开」，或在「系统设置 -> 隐私与安全性」底部点击「仍要打开」。
   - 按系统安装器向导点击「继续 -> 安装」并输入 Mac 开机密码即可完成。
3. 如需卸载还原：先退出 DaVinci Resolve，再右键打开「2. 卸载还原音效汉化.pkg」即可 100% 恢复原厂文件。
4. 备用方式：若习惯终端执行，也可双击「终端备用安装」中的 `.command` 脚本。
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
        slice_path = BUILD_DIR / f"FairlightCompleteLocalizer.{arch}.dylib"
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
            "@rpath/FairlightCompleteLocalizer.dylib",
            "-I",
            str(QT_CORE_INC),
            "-I",
            str(QT_WIDGETS_INC),
            "-undefined",
            "dynamic_lookup",
            *[str(p) for p in SRC_CPP_FILES],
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
    raw_strings = run(["strings", str(out_dylib)]).stdout
    for forbidden in ("fairlight-ui-dump", "fsc_plugin_ui_probe"):
        if forbidden in raw_strings:
            raise AssertionError(f"Forbidden probe marker found in {out_dylib}: {forbidden}")
    return verify_macho_universal_minos(out_dylib, MIN_MACOS, expected_id="@rpath/FairlightCompleteLocalizer.dylib")


def clean_junk(root: Path) -> None:
    for p in list(root.rglob(".DS_Store")) + list(root.rglob("._*")):
        if p.is_file():
            p.unlink()
    for d in list(root.rglob("__pycache__")):
        if d.is_dir():
            shutil.rmtree(d)


def build_pkg(kind: str, dylib_src: Path, out_pkg: Path, version: str) -> dict:
    assert kind in ("install", "rollback")
    pkg_id = INSTALL_PKG_ID if kind == "install" else ROLLBACK_PKG_ID
    work = BUILD_DIR / f"pkg_work_{kind}"
    if work.exists():
        shutil.rmtree(work)
    scripts_dir = work / "scripts_root"
    res_dir = work / "resources"
    comp_dir = work / "components"
    for d in (scripts_dir / "payload", scripts_dir / "scripts", res_dir, comp_dir):
        d.mkdir(parents=True, exist_ok=True)

    shutil.copy2(dylib_src, scripts_dir / "payload/FairlightCompleteLocalizer.dylib")
    (scripts_dir / "payload/FairlightCompleteLocalizer.dylib").chmod(0o755)
    write_exec(scripts_dir / "scripts/install_fairlight_cn.py", SRC_INSTALL_PY.read_text(encoding="utf-8"))
    (scripts_dir / "scripts/macho_load.py").write_text(SRC_MACHO_PY.read_text(encoding="utf-8"), encoding="utf-8")
    (scripts_dir / "scripts/macho_load.py").chmod(0o644)
    write_exec(scripts_dir / "postinstall", render_pkg_postinstall(kind))

    welcome_html, conclusion_html = render_pkg_html(kind, version)
    (res_dir / "welcome.html").write_text(welcome_html, encoding="utf-8")
    (res_dir / "conclusion.html").write_text(conclusion_html, encoding="utf-8")
    clean_junk(work)

    comp_name = f"FairlightComponent-{kind}.pkg"
    comp_pkg = comp_dir / comp_name
    run([
        "pkgbuild",
        "--nopayload",
        "--identifier",
        pkg_id,
        "--version",
        version,
        "--scripts",
        str(scripts_dir),
        str(comp_pkg),
    ])

    dist_xml = work / "distribution.xml"
    dist_xml.write_text(render_distribution_xml(kind, comp_name, version), encoding="utf-8")

    out_pkg.parent.mkdir(parents=True, exist_ok=True)
    tmp_pkg = out_pkg.with_name(f".{out_pkg.name}.tmp")
    if tmp_pkg.exists():
        tmp_pkg.unlink()
    run([
        "productbuild",
        "--distribution",
        str(dist_xml),
        "--resources",
        str(res_dir),
        "--package-path",
        str(comp_dir),
        str(tmp_pkg),
    ])
    os.replace(tmp_pkg, out_pkg)
    return {
        "name": out_pkg.name,
        "identifier": pkg_id,
        "bytes": out_pkg.stat().st_size,
        "sha256": sha256_file(out_pkg),
    }


def populate_terminal_tree(target_dir: Path, dylib_src: Path, version: str) -> None:
    if target_dir.exists():
        shutil.rmtree(target_dir)
    (target_dir / "payload").mkdir(parents=True, exist_ok=True)
    (target_dir / "scripts").mkdir(parents=True, exist_ok=True)
    shutil.copy2(dylib_src, target_dir / "payload/FairlightCompleteLocalizer.dylib")
    (target_dir / "payload/FairlightCompleteLocalizer.dylib").chmod(0o755)
    write_exec(target_dir / "scripts/install_fairlight_cn.py", SRC_INSTALL_PY.read_text(encoding="utf-8"))
    (target_dir / "scripts/macho_load.py").write_text(SRC_MACHO_PY.read_text(encoding="utf-8"), encoding="utf-8")
    (target_dir / "scripts/macho_load.py").chmod(0o644)
    write_exec(target_dir / "安装音效页面汉化.command", render_install_command("scripts/install_fairlight_cn.py", version))
    write_exec(target_dir / "卸载回滚音效汉化.command", render_rollback_command("scripts/install_fairlight_cn.py", version))
    clean_junk(target_dir)


def populate_macos_release_tree(
    dylib_src: Path,
    release_root: Path,
    release_macos: Path,
    version: str,
) -> tuple[dict, dict]:
    populate_terminal_tree(release_macos, dylib_src, version)
    install_pkg_info = build_pkg("install", dylib_src, release_macos / INSTALL_PKG_NAME, version)
    rollback_pkg_info = build_pkg("rollback", dylib_src, release_macos / ROLLBACK_PKG_NAME, version)
    (release_macos / "使用说明.txt").write_text(render_usage_txt(version), encoding="utf-8")
    clean_junk(release_macos)

    readme = release_root / "README.md"
    readme.write_text(
        f"# DaVinci Resolve 音效页面（Fairlight）汉化补丁 v{version}\n\n"
        "本目录包含 macOS 原生 `.pkg` 安装包与终端备用安装脚本（支持 macOS 11.0+ Intel `x86_64` 与 Apple Silicon `arm64`）。\n"
        f"- `{INSTALL_PKG_NAME}`：系统原生图形向导安装（跳过 macOS App 管理权限拦截）；\n"
        f"- `{ROLLBACK_PKG_NAME}`：100% 原子恢复原厂 `libBMDAudioPlugins.dylib`。\n",
        encoding="utf-8",
    )
    return install_pkg_info, rollback_pkg_info


def build_dmg_from_release(release_macos: Path, dmg_path: Path, version: str) -> dict:
    if STAGE_DIR.exists():
        shutil.rmtree(STAGE_DIR)
    STAGE_DIR.mkdir(parents=True, exist_ok=True)

    shutil.copy2(release_macos / INSTALL_PKG_NAME, STAGE_DIR / INSTALL_PKG_NAME)
    shutil.copy2(release_macos / ROLLBACK_PKG_NAME, STAGE_DIR / ROLLBACK_PKG_NAME)
    shutil.copy2(release_macos / "使用说明.txt", STAGE_DIR / "使用说明.txt")

    term_dir = STAGE_DIR / "终端备用安装"
    shutil.copytree(release_macos / "payload", term_dir / "payload")
    shutil.copytree(release_macos / "scripts", term_dir / "scripts")
    shutil.copy2(release_macos / "安装音效页面汉化.command", term_dir / "安装音效页面汉化.command")
    shutil.copy2(release_macos / "卸载回滚音效汉化.command", term_dir / "卸载回滚音效汉化.command")
    (term_dir / "安装音效页面汉化.command").chmod(0o755)
    (term_dir / "卸载回滚音效汉化.command").chmod(0o755)
    clean_junk(STAGE_DIR)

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
        f"DaVinci Resolve 音效汉化 v{version}",
        "-srcfolder",
        str(STAGE_DIR),
        "-ov",
        "-format",
        "UDZO",
        str(tmp_dmg),
    ])
    os.replace(tmp_dmg, dmg_path)
    return {
        "dmg": str(dmg_path),
        "dmg_bytes": dmg_path.stat().st_size,
        "dmg_sha256": sha256_file(dmg_path),
    }


def write_manifest(
    release_macos: Path,
    version: str,
    dylib_info: dict,
    install_pkg_info: dict,
    rollback_pkg_info: dict,
    dmg_info: dict,
) -> Path:
    manifest = {
        "package": "DaVinci-Resolve-Fairlight-Localization",
        "version": version,
        "built_at": dt.datetime.now(dt.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
        "min_macos": MIN_MACOS,
        "installer_kind": "native_pkg_and_terminal",
        "dylib_arches": sorted(dylib_info.keys()),
        "install_pkg_name": install_pkg_info["name"],
        "install_pkg_sha256": install_pkg_info["sha256"],
        "rollback_pkg_name": rollback_pkg_info["name"],
        "rollback_pkg_sha256": rollback_pkg_info["sha256"],
        "dmg_name": Path(dmg_info["dmg"]).name,
        "dmg_bytes": dmg_info["dmg_bytes"],
        "dmg_sha256": dmg_info["dmg_sha256"],
        "payload_sha256": sha256_file(release_macos / "payload/FairlightCompleteLocalizer.dylib"),
        "arm64_internal_ui_profiles": ["21.2.0", "21.2.1"],
        "notes": [
            "Replaced custom .app installer with native Apple .pkg distribution packages to bypass macOS App Management TCC restrictions",
            "Probe code absent; audit logging disabled unless FAIRLIGHT_LOCALIZER_AUDIT=1",
            "Atomic single-dylib hot patching on Contents/Libraries/libBMDAudioPlugins.dylib",
            "Internal custom-drawn plugin control rewrite activates on arm64 21.2.0 / 21.2.1 with strict vtable + prologue guards",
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
    universal_dylib = BUILD_DIR / "FairlightCompleteLocalizer.universal.dylib"
    dylib_info = compile_universal_dylib(universal_dylib)
    install_pkg_info, rollback_pkg_info = populate_macos_release_tree(
        universal_dylib, release_root, release_macos, version
    )
    dmg_info = build_dmg_from_release(release_macos, dmg_path, version)
    manifest_path = write_manifest(
        release_macos, version, dylib_info, install_pkg_info, rollback_pkg_info, dmg_info
    )
    print(json.dumps({
        "version": version,
        "min_macos": MIN_MACOS,
        "dylib": dylib_info,
        "install_pkg": install_pkg_info,
        "rollback_pkg": rollback_pkg_info,
        "manifest": str(manifest_path),
        **dmg_info,
    }, ensure_ascii=False, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
