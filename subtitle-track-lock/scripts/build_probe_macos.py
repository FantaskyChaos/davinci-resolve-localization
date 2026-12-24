#!/usr/bin/env python3
"""Build macOS Universal read-only SubtitleTrackProbe.dylib (does NOT modify Resolve)."""
from __future__ import annotations

import subprocess
from pathlib import Path

MIN_MACOS = "11.0"
BASE = Path(__file__).resolve().parents[1]
SRC_CPP = BASE / "src/subtitle_track_probe.cpp"
BUILD_DIR = BASE / "build"
OUT_DYLIB = BUILD_DIR / "SubtitleTrackProbe.dylib"

QT_CORE_INC = Path("/Users/hentaisparkguy/Documents/ResolveFusionTemplate/validation/native-localization-probe-2026-10-09/deps/include")
QT_WIDGETS_INC = Path("/Users/hentaisparkguy/Documents/ResolveFusionTemplate/validation/fairlight-fx-localization-research-2026-10-23/pilot-r3/include")


def run(cmd: list[str]) -> None:
    subprocess.run(cmd, check=True)


def main() -> None:
    BUILD_DIR.mkdir(parents=True, exist_ok=True)
    slices = []
    for arch in ("x86_64", "arm64"):
        slice_path = BUILD_DIR / f"SubtitleTrackProbe.{arch}.dylib"
        run([
            "clang++", "-std=c++17", "-O2", "-Wall", "-Wextra", "-shared", "-fPIC", "-fblocks",
            "-arch", arch,
            f"-mmacosx-version-min={MIN_MACOS}",
            "-install_name", "@rpath/SubtitleTrackProbe.dylib",
            "-I", str(QT_CORE_INC),
            "-I", str(QT_WIDGETS_INC),
            "-undefined", "dynamic_lookup",
            str(SRC_CPP),
            "-o", str(slice_path),
        ])
        slices.append(str(slice_path))

    run(["lipo", "-create", *slices, "-output", str(OUT_DYLIB)])
    OUT_DYLIB.chmod(0o755)
    run(["codesign", "--force", "--sign", "-", "--timestamp=none", str(OUT_DYLIB)])
    run(["codesign", "--verify", "--strict", str(OUT_DYLIB)])
    print(f"OK: {OUT_DYLIB}")


if __name__ == "__main__":
    main()
