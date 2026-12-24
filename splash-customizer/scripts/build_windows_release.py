#!/usr/bin/env python3
"""Build Windows x64 SplashCustomizer.dll + shared version.dll proxy and release zip."""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import shutil
import subprocess
import zipfile
from pathlib import Path

RELEASE_VERSION = "1.0.0"
BASE = Path(__file__).resolve().parents[1]
SRC_PLUGIN = BASE / "src/splash_customizer.cpp"
SRC_PROXY = BASE / "src/win_version_proxy.cpp"
SRC_PROXY_DEF = BASE / "src/win_version_proxy.def"
DEFAULT_IMG = BASE / "assets/default_splash.png"
BUILD_DIR = BASE / "build/win64"


def run(cmd: list[str]) -> None:
    subprocess.run(cmd, check=True)


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        while chunk := f.read(1024 * 1024):
            h.update(chunk)
    return h.hexdigest()


def find_qt_root() -> Path:
    for env_key in ("Qt5_DIR", "QTDIR", "QT_ROOT_DIR"):
        val = os.environ.get(env_key)
        if val:
            p = Path(val)
            if (p / "include").is_dir() and (p / "lib").is_dir():
                return p
            if p.parent.parent.parent.is_dir() and (p.parent.parent.parent / "include").is_dir():
                return p.parent.parent.parent
    raise FileNotFoundError("Qt 5.15.2 MSVC x64 directory not found (set QTDIR or Qt5_DIR).")


def render_bat(action: str, title: str, version: str) -> str:
    return (
        "@echo off\r\n"
        "chcp 65001 >nul\r\n"
        "setlocal\r\n"
        "net session >nul 2>&1\r\n"
        "if %errorlevel% neq 0 (\r\n"
        "  powershell -NoProfile -Command \"Start-Process -FilePath '%~f0' -Verb RunAs\"\r\n"
        "  exit /b\r\n"
        ")\r\n"
        f"echo ==================================================\r\n"
        f"echo   DaVinci Resolve 启动图自定义补丁 v{version} ({title})\r\n"
        f"echo ==================================================\r\n"
        f"powershell -NoProfile -ExecutionPolicy Bypass -File \"%~dp0scripts\\install_splash_win.ps1\" -Action {action}\r\n"
        "echo.\r\n"
        "pause\r\n"
    )


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--version", default=RELEASE_VERSION)
    args = parser.parse_args()

    qt_root = find_qt_root()
    qt_inc = qt_root / "include"
    qt_lib = qt_root / "lib"

    BUILD_DIR.mkdir(parents=True, exist_ok=True)
    out_plugin = BUILD_DIR / "SplashCustomizer.dll"
    out_proxy = BUILD_DIR / "version.dll"

    # 1. Compile SplashCustomizer.dll
    run([
        "cl", "/nologo", "/std:c++17", "/utf-8", "/EHsc", "/O2", "/MD", "/LD",
        f"/I{qt_inc}",
        f"/I{qt_inc / 'QtCore'}",
        f"/I{qt_inc / 'QtGui'}",
        f"/I{qt_inc / 'QtWidgets'}",
        str(SRC_PLUGIN),
        f"/Fe:{out_plugin}",
        f"/Fo:{BUILD_DIR / 'splash_customizer.obj'}",
        "/link",
        f"/LIBPATH:{qt_lib}",
        "Qt5Core.lib", "Qt5Gui.lib", "Qt5Widgets.lib", "user32.lib", "shell32.lib",
    ])

    # 2. Compile shared version.dll proxy
    run([
        "cl", "/nologo", "/std:c++17", "/utf-8", "/EHsc", "/O2", "/MT", "/LD",
        str(SRC_PROXY),
        f"/Fe:{out_proxy}",
        f"/Fo:{BUILD_DIR / 'win_version_proxy.obj'}",
        "/link",
        f"/DEF:{SRC_PROXY_DEF}",
    ])

    rel_dir = BASE / f"release/DaVinci-Resolve-Splash-Customizer-v{args.version}/Windows-x64"
    if rel_dir.exists():
        shutil.rmtree(rel_dir)
    (rel_dir / "payload").mkdir(parents=True)
    (rel_dir / "scripts").mkdir(parents=True)

    shutil.copy2(out_plugin, rel_dir / "payload/SplashCustomizer.dll")
    shutil.copy2(out_proxy, rel_dir / "payload/version.dll")
    if DEFAULT_IMG.is_file():
        shutil.copy2(DEFAULT_IMG, rel_dir / "payload/default_splash.png")
    shutil.copy2(BASE / "scripts/install_splash_win.ps1", rel_dir / "scripts/install_splash_win.ps1")

    (rel_dir / "安装启动图自定义补丁.bat").write_text(
        render_bat("install", "安装", args.version), encoding="utf-8"
    )
    (rel_dir / "卸载还原启动图补丁.bat").write_text(
        render_bat("uninstall", "卸载", args.version), encoding="utf-8"
    )
    (rel_dir / "检测补丁状态.bat").write_text(
        render_bat("status", "状态检测", args.version), encoding="utf-8"
    )

    manifest = {
        "name": "DaVinci Resolve Splash Customizer",
        "version": args.version,
        "platform": "Windows-x64",
        "plugin_sha256": sha256_file(out_plugin),
        "proxy_sha256": sha256_file(out_proxy),
    }
    (rel_dir / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")

    zip_path = BASE / f"release/DaVinci-Resolve-Splash-Customizer-v{args.version}-Windows-x64.zip"
    with zipfile.ZipFile(zip_path, "w", compression=zipfile.ZIP_DEFLATED) as zf:
        for p in sorted(rel_dir.rglob("*")):
            if p.is_file():
                zf.write(p, p.relative_to(rel_dir))
    (zip_path.with_suffix(".zip.sha256")).write_text(
        f"{sha256_file(zip_path)}  {zip_path.name}\n", encoding="utf-8"
    )
    print(f"Windows 发布包构建完成: {zip_path}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
