#!/usr/bin/env python3
"""Build Windows x64 FairlightCompleteLocalizer.dll, shared version.dll proxy, installer bundle, and release ZIP."""
from __future__ import annotations

import argparse
import datetime as dt
import hashlib
import json
import os
import re
import shutil
import subprocess
import zipfile
from pathlib import Path

RELEASE_VERSION = "2.0.0"
TARGET_QT_VERSION = "5.15.2"

BASE = Path(__file__).resolve().parents[1]
SRC_DIR = BASE / "src"
SRC_FAIRLIGHT_CPPS = (
    SRC_DIR / "startup.cpp",
    SRC_DIR / "effect_name_localizer.generated.cpp",
    SRC_DIR / "mixer_menu_localizer.generated.cpp",
    SRC_DIR / "mixer_slot_localizer.generated.cpp",
    SRC_DIR / "panel_heading_localizer.generated.cpp",
    SRC_DIR / "preset_localizer.generated.cpp",
    SRC_DIR / "plugin_ui_localizer.cpp",
)
SRC_PROXY_CPP = SRC_DIR / "win_version_proxy.cpp"
SRC_PROXY_DEF = SRC_DIR / "win_version_proxy.def"
SRC_INSTALL_PS1 = BASE / "scripts/install_fairlight_cn_win.ps1"
BUILD_DIR = BASE / "build/win64"

EXPECTED_PROXY_EXPORTS = (
    "GetFileVersionInfoA",
    "GetFileVersionInfoByHandle",
    "GetFileVersionInfoExA",
    "GetFileVersionInfoExW",
    "GetFileVersionInfoSizeA",
    "GetFileVersionInfoSizeExA",
    "GetFileVersionInfoSizeExW",
    "GetFileVersionInfoSizeW",
    "GetFileVersionInfoW",
    "VerFindFileA",
    "VerFindFileW",
    "VerInstallFileA",
    "VerInstallFileW",
    "VerLanguageNameA",
    "VerLanguageNameW",
    "VerQueryValueA",
    "VerQueryValueW",
    "ColorPageVersionProxyMarker",
)

EXPECTED_LOCALIZER_EXPORTS = (
    "FairlightCompleteLocalizerInit",
    "FairlightCompleteLocalizerMarker",
)


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        while chunk := f.read(1024 * 1024):
            h.update(chunk)
    return h.hexdigest()


def run_cmd(cmd: list[str], cwd: Path | None = None, env: dict[str, str] | None = None) -> subprocess.CompletedProcess[str]:
    return subprocess.run(cmd, cwd=cwd, env=env, check=True, capture_output=True, text=True)


def detect_qt_dir(explicit_qt_dir: str | None) -> Path:
    candidates: list[Path] = []
    if explicit_qt_dir:
        candidates.append(Path(explicit_qt_dir))
    for env_key in ("QT_ROOT_DIR", "Qt5_DIR", "QTDIR"):
        val = os.environ.get(env_key)
        if val:
            candidates.append(Path(val))
    for path_entry in os.environ.get("PATH", "").split(os.pathsep):
        p = Path(path_entry)
        if p.name.lower() == "bin" and (p / "qmake.exe").is_file():
            candidates.append(p.parent)
    # Check local workspace .tools fallback if present
    for parent in BASE.parents:
        cand = parent / ".tools/Qt/5.15.2/msvc2019_64"
        if cand.is_dir():
            candidates.append(cand)
            break

    for root in candidates:
        inc = root / "include"
        lib = root / "lib"
        if (inc / "QtCore/QCoreApplication").is_file() and (lib / "Qt5Core.lib").is_file():
            return root.resolve()

    raise FileNotFoundError(
        "Could not locate Windows Qt5 MSVC x64 installation. "
        "Pass --qt-dir or set QT_ROOT_DIR with include/QtCore and lib/Qt5Core.lib."
    )


def has_dynamic_stl_lib(env: dict[str, str]) -> bool:
    for entry in env.get("LIB", "").split(os.pathsep):
        if entry and (Path(entry) / "msvcprt.lib").is_file():
            return True
    return False


def compile_windows_binaries(qt_dir: Path, build_dir: Path) -> tuple[Path, Path]:
    build_dir.mkdir(parents=True, exist_ok=True)
    qt_inc = qt_dir / "include"
    qt_lib = qt_dir / "lib"

    env = os.environ.copy()
    crt_flag = "/MD" if has_dynamic_stl_lib(env) else "/MT"

    localizer_dll = build_dir / "FairlightCompleteLocalizer.dll"
    proxy_dll = build_dir / "version.dll"

    localizer_cmd = [
        "cl.exe",
        "/nologo",
        "/std:c++17",
        "/O2",
        crt_flag,
        "/EHsc",
        "/utf-8",
        "/DNDEBUG",
        "/DUNICODE",
        "/D_UNICODE",
        "/DWIN32_LEAN_AND_MEAN",
        "/DNOMINMAX",
        f"/I{qt_inc}",
        "/LD",
        *[str(p) for p in SRC_FAIRLIGHT_CPPS],
        f"/Fo:{build_dir}\\",
        f"/Fe:{localizer_dll}",
        "/link",
        f"/LIBPATH:{qt_lib}",
        "Qt5Core.lib",
        "Qt5Gui.lib",
        "Qt5Widgets.lib",
        "user32.lib",
        "kernel32.lib",
        f"/IMPLIB:{build_dir / 'FairlightCompleteLocalizer.lib'}",
    ]
    run_cmd(localizer_cmd, cwd=build_dir, env=env)

    proxy_cmd = [
        "cl.exe",
        "/nologo",
        "/std:c++17",
        "/O2",
        "/MT",
        "/EHsc",
        "/utf-8",
        "/DNDEBUG",
        "/DUNICODE",
        "/D_UNICODE",
        "/DWIN32_LEAN_AND_MEAN",
        "/DNOMINMAX",
        "/LD",
        str(SRC_PROXY_CPP),
        f"/Fo:{build_dir / 'win_version_proxy.obj'}",
        f"/Fe:{proxy_dll}",
        "/link",
        f"/DEF:{SRC_PROXY_DEF}",
        "kernel32.lib",
        f"/IMPLIB:{build_dir / 'version_proxy.lib'}",
    ]
    run_cmd(proxy_cmd, cwd=build_dir, env=env)

    return localizer_dll, proxy_dll


def verify_pe_exports_and_deps(localizer_dll: Path, proxy_dll: Path) -> dict[str, list[str]]:
    if not shutil.which("dumpbin.exe"):
        raise FileNotFoundError("dumpbin.exe not found in PATH; run inside MSVC Developer Command Prompt")

    proxy_exports_out = run_cmd(["dumpbin.exe", "/EXPORTS", str(proxy_dll)]).stdout
    exported_names = set(re.findall(r"^\s*\d+\s+[0-9A-Fa-f]+\s+[0-9A-Fa-f]+\s+([A-Za-z0-9_@?]+)", proxy_exports_out, flags=re.M))
    missing = [name for name in EXPECTED_PROXY_EXPORTS if name not in exported_names]
    if missing:
        raise RuntimeError(f"version.dll missing expected exports: {missing}")

    loc_exports_out = run_cmd(["dumpbin.exe", "/EXPORTS", str(localizer_dll)]).stdout
    loc_exported_names = set(re.findall(r"^\s*\d+\s+[0-9A-Fa-f]+\s+[0-9A-Fa-f]+\s+([A-Za-z0-9_@?]+)", loc_exports_out, flags=re.M))
    for required_export in EXPECTED_LOCALIZER_EXPORTS:
        if required_export not in loc_exported_names:
            raise RuntimeError(f"FairlightCompleteLocalizer.dll missing {required_export} export")

    proxy_deps_out = run_cmd(["dumpbin.exe", "/DEPENDENTS", str(proxy_dll)]).stdout
    proxy_deps = re.findall(r"^\s*([A-Za-z0-9_.-]+\.dll)\s*$", proxy_deps_out, flags=re.M | re.I)
    for dep in proxy_deps:
        if "qt5" in dep.lower() or "vcruntime" in dep.lower() or "msvcp" in dep.lower():
            raise RuntimeError(f"version.dll unexpectedly depends on {dep}; expected static CRT + Win32 only")

    loc_deps_out = run_cmd(["dumpbin.exe", "/DEPENDENTS", str(localizer_dll)]).stdout
    loc_deps = re.findall(r"^\s*([A-Za-z0-9_.-]+\.dll)\s*$", loc_deps_out, flags=re.M | re.I)
    loc_deps_lower = {d.lower() for d in loc_deps}
    for required in ("qt5core.dll", "qt5widgets.dll"):
        if required not in loc_deps_lower:
            raise RuntimeError(f"FairlightCompleteLocalizer.dll missing expected dependency {required}: {loc_deps}")

    # Verify zero debug /tmp/ paths in release DLL
    loc_bytes = localizer_dll.read_bytes()
    if b"/tmp/fairlight-" in loc_bytes:
        raise RuntimeError("FairlightCompleteLocalizer.dll contains /tmp/fairlight- debug path")

    return {
        "proxy_exports": sorted(exported_names),
        "localizer_exports": sorted(loc_exported_names),
        "proxy_dependents": proxy_deps,
        "localizer_dependents": loc_deps,
    }


def write_crlf(path: Path, text: str, bom: bool = False) -> None:
    cleaned = text.lstrip("\ufeff")
    normalized = cleaned.replace("\r\n", "\n").replace("\n", "\r\n")
    encoding = "utf-8-sig" if bom else "ascii"
    path.write_bytes(normalized.encode(encoding))


def render_bat_launcher(action: str) -> str:
    elevate_block = ""
    if action in ("install", "uninstall"):
        elevate_block = (
            "net session >nul 2>&1\n"
            "if errorlevel 1 (\n"
            "    echo Requesting administrator privileges via UAC...\n"
            "    powershell.exe -NoLogo -NoProfile -Command \"Start-Process -FilePath '%~f0' -Verb RunAs\"\n"
            "    if errorlevel 1 (\n"
            "        echo [ERROR] Failed to elevate. Please right-click and choose Run as administrator.\n"
            "        pause\n"
            "        exit /b 1\n"
            "    )\n"
            "    exit /b 0\n"
            ")\n"
        )
    return (
        "@echo off\n"
        "setlocal\n"
        "chcp 65001 >nul 2>&1\n"
        f"{elevate_block}"
        "pushd \"%~dp0\" >nul 2>&1\n"
        "if errorlevel 1 (\n"
        "    echo [ERROR] Failed to switch to script directory. Please extract the full ZIP archive first.\n"
        "    pause\n"
        "    exit /b 1\n"
        ")\n"
        "if not exist \"scripts\\install_fairlight_cn_win.ps1\" (\n"
        "    echo [ERROR] Missing scripts\\install_fairlight_cn_win.ps1. Please extract the entire ZIP archive before running.\n"
        "    popd >nul 2>&1\n"
        "    pause\n"
        "    exit /b 1\n"
        ")\n"
        f"powershell.exe -NoLogo -NoProfile -ExecutionPolicy Bypass -File \".\\scripts\\install_fairlight_cn_win.ps1\" -Action {action}\n"
        "set \"RC=%ERRORLEVEL%\"\n"
        "popd >nul 2>&1\n"
        "if not \"%RC%\"==\"0\" (\n"
        "    echo.\n"
        "    echo [ERROR] Operation exited with code %RC%.\n"
        "    pause\n"
        ")\n"
        "exit /b %RC%\n"
    )


def render_readme_txt(version: str) -> str:
    return f"""DaVinci Resolve 音效页面（Fairlight）汉化补丁 v{version}（Windows x64 版）
==========================================================================

【适用范围与覆盖内容】
- 系统要求：Windows 10 / Windows 11 (64 位 x64)
- 适用版本：DaVinci Resolve 21.2.x（基于 Qt {TARGET_QT_VERSION} 编译）
- 加载机制：零修改达芬奇官方原文件（仅在安装目录旁路放置共享 version.dll 与 FairlightCompleteLocalizer.dll）
- 汉化范围：
  1. 外层四大入口 + 共享 Qt 标签：效果库名称、混音器插件菜单（含分类）、混音器槽位名称、插件面板标题与侧链/槽位共享标签；
  2. 8 个 Fairlight 内置插件弹窗内部纯英文控件与静态文本（Foley Sampler、Fairlight EQ、Dialogue Processor、Chain FX、Vocal Channel、Limiter、Stereo Fixer、Loudness Meter）：在 DaVinci Resolve 21.2.0 Windows x64 上通过严格虚表与函数序言校验精确激活，未验证偏移版本将自动安全降级，绝不误改内存；
  3. 完整保留全部达芬奇官方中文翻译，无调试探针、无默认写盘日志。

【与调色页面汉化补丁共存】
- 本包内置的 version.dll 为共享代理，同时支持加载 ColorPageLocalizer.dll 与 FairlightCompleteLocalizer.dll。
- 两者可任意顺序安装；卸载音效汉化时若检测到 ColorPageLocalizer.dll 仍在，将自动保留共享 version.dll，不影响调色汉化。

【一、安装步骤】
1. 请先将整个压缩包**解压到普通文件夹**（不要直接在压缩包预览窗口中双击）。
2. 确保 DaVinci Resolve 已完全关闭。
3. 双击运行「安装音效页面汉化.bat」，如弹出管理员权限确认窗口（UAC），点“是”放行。
4. 看到“安装成功！”提示后即可关闭窗口并启动 DaVinci Resolve。

【二、卸载与还原】
- 随时双击运行「卸载还原音效汉化.bat」，确认放行管理员权限，即可安全移除音效汉化补丁。
- 若未安装调色页面汉化，将一并移除 version.dll，恢复为 100% 官方原版状态。

【三、自定义路径与状态检查】
- 可随时双击「检测音效补丁状态.bat」查看当前安装与共存状态。
- 若达芬奇安装在非标准路径，可用管理员 PowerShell 运行：
  powershell -ExecutionPolicy Bypass -File .\\scripts\\install_fairlight_cn_win.ps1 -Action install -ResolveDir "D:\\YourPath\\DaVinci Resolve"
"""


def package_windows_release(
    localizer_dll: Path,
    proxy_dll: Path,
    version: str,
    pe_info: dict[str, list[str]] | None = None,
) -> tuple[Path, Path, Path]:
    release_root = BASE / f"release/DaVinci-Resolve-Fairlight-Localization-v{version}"
    release_win = release_root / "Windows-x64"
    zip_path = BASE / f"release/DaVinci-Resolve-Fairlight-Localization-v{version}-Windows-x64.zip"

    if release_win.exists():
        shutil.rmtree(release_win)
    (release_win / "payload").mkdir(parents=True, exist_ok=True)
    (release_win / "scripts").mkdir(parents=True, exist_ok=True)

    shutil.copy2(localizer_dll, release_win / "payload/FairlightCompleteLocalizer.dll")
    shutil.copy2(proxy_dll, release_win / "payload/version.dll")
    write_crlf(release_win / "scripts/install_fairlight_cn_win.ps1", SRC_INSTALL_PS1.read_text(encoding="utf-8-sig"), bom=True)

    write_crlf(release_win / "安装音效页面汉化.bat", render_bat_launcher("install"), bom=False)
    write_crlf(release_win / "卸载还原音效汉化.bat", render_bat_launcher("uninstall"), bom=False)
    write_crlf(release_win / "检测音效补丁状态.bat", render_bat_launcher("inspect"), bom=False)
    write_crlf(release_win / "README.txt", render_readme_txt(version), bom=True)

    manifest = {
        "package": "DaVinci-Resolve-Fairlight-Localization",
        "platform": "windows-x64",
        "version": version,
        "target_qt_version": TARGET_QT_VERSION,
        "built_at": dt.datetime.now(dt.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
        "localizer_dll_sha256": sha256_file(release_win / "payload/FairlightCompleteLocalizer.dll"),
        "proxy_dll_sha256": sha256_file(release_win / "payload/version.dll"),
        "pe_verification": pe_info or {"skipped": ["package-only mode"]},
    }
    manifest_path = release_win / "manifest.json"
    manifest_path.write_text(json.dumps(manifest, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")

    zip_path.parent.mkdir(parents=True, exist_ok=True)
    if zip_path.exists():
        zip_path.unlink()
    bundle_top = f"DaVinci-Resolve-Fairlight-Localization-v{version}-Windows-x64"
    with zipfile.ZipFile(zip_path, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=9) as zf:
        for file_path in sorted(release_win.rglob("*")):
            if file_path.is_file():
                rel = file_path.relative_to(release_win)
                zf.write(file_path, arcname=f"{bundle_top}/{rel.as_posix()}")

    sha_path = zip_path.with_suffix(".zip.sha256")
    sha_path.write_text(f"{sha256_file(zip_path)}  {zip_path.name}\n", encoding="utf-8")
    return release_win, zip_path, sha_path


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--version", default=RELEASE_VERSION)
    parser.add_argument("--qt-dir", default=None, help="Path to Qt 5.15.2 MSVC x64 installation")
    parser.add_argument("--package-only", action="store_true", help="Skip cl.exe compilation and package given DLLs")
    parser.add_argument("--localizer-dll", type=Path, default=BUILD_DIR / "FairlightCompleteLocalizer.dll")
    parser.add_argument("--proxy-dll", type=Path, default=BUILD_DIR / "version.dll")
    args = parser.parse_args()

    pe_info: dict[str, list[str]] | None = None
    if args.package_only:
        localizer_dll = args.localizer_dll
        proxy_dll = args.proxy_dll
        if not localizer_dll.is_file() or not proxy_dll.is_file():
            raise FileNotFoundError(f"Missing prebuilt DLLs for --package-only: {localizer_dll}, {proxy_dll}")
    else:
        qt_dir = detect_qt_dir(args.qt_dir)
        localizer_dll, proxy_dll = compile_windows_binaries(qt_dir, BUILD_DIR)
        pe_info = verify_pe_exports_and_deps(localizer_dll, proxy_dll)

    release_win, zip_path, sha_path = package_windows_release(localizer_dll, proxy_dll, args.version, pe_info)
    print(json.dumps({
        "version": args.version,
        "release_dir": str(release_win),
        "zip": str(zip_path),
        "zip_bytes": zip_path.stat().st_size,
        "zip_sha256": sha256_file(zip_path),
        "sha256_file": str(sha_path),
    }, ensure_ascii=False, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
