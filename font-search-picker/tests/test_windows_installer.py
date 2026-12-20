#!/usr/bin/env python3
"""Exercise the real Windows installer executable against a disposable Resolve fixture."""
from __future__ import annotations

import argparse
import os
import subprocess
import tempfile
import time
from pathlib import Path


def run(installer: Path, operation: str, directory: Path, expected: int = 0) -> None:
    completed = subprocess.run(
        [str(installer), operation, str(directory)],
        check=False,
        capture_output=True,
        text=True,
        timeout=30,
    )
    if completed.returncode != expected:
        raise RuntimeError(
            f"{operation} returned {completed.returncode}, expected {expected}\n"
            f"stdout={completed.stdout}\nstderr={completed.stderr}"
        )


def main() -> int:
    if os.name != "nt":
        print("Windows installer integration test skipped on this host")
        return 0
    parser = argparse.ArgumentParser()
    parser.add_argument("--installer", required=True, type=Path)
    args = parser.parse_args()
    installer = args.installer.resolve()
    if not installer.is_file():
        raise FileNotFoundError(installer)

    with tempfile.TemporaryDirectory(prefix="font-picker-resolve-") as raw:
        resolve_dir = Path(raw)
        resolve_source = resolve_dir / "resolve_fixture.cpp"
        resolve_source.write_text(
            "#include <windows.h>\nint WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int) { Sleep(30000); return 0; }\n",
            encoding="utf-8",
        )
        subprocess.run(
            [
                "cl",
                "/nologo",
                "/O2",
                "/MT",
                f"/Fo:{resolve_dir / 'resolve_fixture.obj'}",
                str(resolve_source),
                f"/Fe:{resolve_dir / 'Resolve.exe'}",
                "/link",
                "/SUBSYSTEM:WINDOWS",
            ],
            check=True,
            timeout=60,
        )
        run(installer, "--verify-install", resolve_dir)
        assert (resolve_dir / "FontSearchPicker.dll").is_file()
        assert (resolve_dir / "version.dll").is_file()
        run(installer, "--verify-install", resolve_dir)
        assert (resolve_dir / "FontSearchPicker.dll").is_file()
        assert (resolve_dir / "version.dll").is_file()

        resolve_process = subprocess.Popen([str(resolve_dir / "Resolve.exe")])
        try:
            time.sleep(0.3)
            run(installer, "--verify-install", resolve_dir, expected=3)
            run(installer, "--verify-uninstall", resolve_dir, expected=3)
        finally:
            resolve_process.terminate()
            resolve_process.wait(timeout=10)

        # A coexisting patch keeps the shared proxy during FontSearchPicker removal.
        (resolve_dir / "SplashCustomizer.dll").write_bytes(b"other patch")
        run(installer, "--verify-uninstall", resolve_dir)
        assert not (resolve_dir / "FontSearchPicker.dll").exists()
        assert (resolve_dir / "version.dll").is_file()

        (resolve_dir / "SplashCustomizer.dll").unlink()
        run(installer, "--verify-uninstall", resolve_dir)
        assert not (resolve_dir / "version.dll").exists()
    print("Windows installer install/coexist/uninstall verification passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

