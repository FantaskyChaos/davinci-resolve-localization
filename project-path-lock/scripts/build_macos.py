#!/usr/bin/env python3
"""编译 macOS Universal（arm64 + x86_64）独立插件 ProjectPathLock.dylib。"""
from __future__ import annotations

import shutil
import subprocess
from pathlib import Path

MIN_MACOS = "11.0"
BASE = Path(__file__).resolve().parents[1]
SRC_MM = BASE / "src" / "project_path_lock.mm"
BRIDGE_PY = BASE / "src" / "resolve_path_bridge.py"
BUILD_DIR = BASE / "build"
OUT_DYLIB = BUILD_DIR / "ProjectPathLock.dylib"

QT_CORE_INC = Path("/Users/hentaisparkguy/Documents/ResolveFusionTemplate/validation/native-localization-probe-2026-10-09/deps/include")
QT_WIDGETS_INC = Path("/Users/hentaisparkguy/Documents/ResolveFusionTemplate/validation/fairlight-fx-localization-research-2026-10-23/pilot-r3/include")


def run(cmd: list[str]) -> None:
    subprocess.run(cmd, check=True)


def main() -> None:
    BUILD_DIR.mkdir(parents=True, exist_ok=True)
    slices = []
    for arch in ("x86_64", "arm64"):
        slice_path = BUILD_DIR / f"ProjectPathLock.{arch}.dylib"
        run([
            "clang++", "-std=c++17", "-O2", "-Wall", "-Wextra",
            "-ObjC++", "-fobjc-arc", "-shared", "-fPIC", "-fblocks",
            "-arch", arch,
            f"-mmacosx-version-min={MIN_MACOS}",
            "-install_name", "@rpath/ProjectPathLock.dylib",
            "-I", str(QT_CORE_INC),
            "-I", str(QT_WIDGETS_INC),
            "-framework", "Cocoa",
            "-undefined", "dynamic_lookup",
            str(SRC_MM),
            "-o", str(slice_path),
        ])
        slices.append(str(slice_path))

    run(["lipo", "-create", *slices, "-output", str(OUT_DYLIB)])
    OUT_DYLIB.chmod(0o755)
    run(["codesign", "--force", "--sign", "-", "--timestamp=none", str(OUT_DYLIB)])
    run(["codesign", "--verify", "--strict", str(OUT_DYLIB)])
    shutil.copy2(BRIDGE_PY, BUILD_DIR / "resolve_path_bridge.py")
    (BUILD_DIR / "resolve_path_bridge.py").chmod(0o755)
    print(f"OK: {OUT_DYLIB}")


if __name__ == "__main__":
    main()
