#!/usr/bin/env python3
"""Build macOS 11.0+ Universal SplashCustomizer.dylib and release package."""
from __future__ import annotations

import argparse
import hashlib
import json
import shutil
import subprocess
from pathlib import Path

RELEASE_VERSION = "1.0.0"
MIN_MACOS = "11.0"

BASE = Path(__file__).resolve().parents[1]
SRC_CPP = BASE / "src/splash_customizer.cpp"
DEFAULT_IMG = BASE / "assets/default_splash.png"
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
        slice_path = BUILD_DIR / f"SplashCustomizer.{arch}.dylib"
        run([
            "clang++", "-std=c++17", "-O2", "-shared", "-fPIC", "-fblocks",
            "-arch", arch,
            f"-mmacosx-version-min={MIN_MACOS}",
            "-install_name", "@rpath/SplashCustomizer.dylib",
            "-I", str(QT_CORE_INC),
            "-I", str(QT_WIDGETS_INC),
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
echo "  DaVinci Resolve 启动图自定义补丁 v{version}（{title}）"
echo "=================================================="
echo ""
echo "提示: 请输入本机 Mac 开机密码（输入时不显示字符），然后按回车。"
echo ""
set +e
sudo /usr/bin/python3 -B "$DIR/scripts/install_splash_macos.py" {action} --apply
RC=$?
set -e
echo ""
read -r -p "按回车键退出..." _
exit "$RC"
"""


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--version", default=RELEASE_VERSION)
    args = parser.parse_args()

    out_dylib = BUILD_DIR / "SplashCustomizer.dylib"
    compile_universal_dylib(out_dylib)

    rel_dir = BASE / f"release/DaVinci-Resolve-Splash-Customizer-v{args.version}/macOS"
    if rel_dir.exists():
        shutil.rmtree(rel_dir)
    (rel_dir / "payload").mkdir(parents=True)
    (rel_dir / "scripts").mkdir(parents=True)

    shutil.copy2(out_dylib, rel_dir / "payload/SplashCustomizer.dylib")
    if DEFAULT_IMG.is_file():
        shutil.copy2(DEFAULT_IMG, rel_dir / "payload/default_splash.png")
    samples_src = BASE / "assets/samples"
    if samples_src.is_dir():
        shutil.copytree(samples_src, rel_dir / "samples", dirs_exist_ok=True)
    shutil.copy2(BASE / "scripts/install_splash_macos.py", rel_dir / "scripts/install_splash_macos.py")
    shutil.copy2(BASE / "scripts/macho_load.py", rel_dir / "scripts/macho_load.py")

    write_exec(rel_dir / "安装启动图自定义补丁.command", render_cmd("install", "安装", args.version))
    write_exec(rel_dir / "卸载还原启动图补丁.command", render_cmd("rollback", "卸载还原", args.version))

    manifest = {
        "name": "DaVinci Resolve Splash Customizer",
        "version": args.version,
        "platform": "macOS-universal",
        "min_macos": MIN_MACOS,
        "dylib_sha256": sha256_file(out_dylib),
    }
    (rel_dir / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    print(f"macOS 发布包构建完成: {rel_dir}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
