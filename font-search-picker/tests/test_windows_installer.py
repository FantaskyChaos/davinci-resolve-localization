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
        plugins = resolve_dir / "FantaSkyChaosPlugins"
        legacy_plugins = resolve_dir / "DirtyFishPlugins"
        plugin = plugins / "FontSearchPicker.dll"
        legacy_slot = legacy_plugins / "FontSearchPicker.dll"
        legacy = resolve_dir / "FontSearchPicker.dll"
        proxy = resolve_dir / "hid.dll"
        legacy_version = resolve_dir / "version.dll"
        legacy.write_bytes(b"legacy picker")
        legacy_plugins.mkdir()
        legacy_slot.write_bytes(b"old dirtyfish slot picker")
        legacy_version.write_bytes(b"old ResolveSharedVersionProxy binary")
        for _ in range(2):
            run(installer, "--verify-install", resolve_dir)
            assert plugin.is_file()
            assert not legacy.exists()
            assert not legacy_slot.exists()
            assert not legacy_plugins.exists()
            assert not legacy_version.exists()
            assert proxy.is_file()

        resolve_process = subprocess.Popen([str(resolve_dir / "Resolve.exe")])
        try:
            time.sleep(0.3)
            run(installer, "--verify-install", resolve_dir, expected=3)
            run(installer, "--verify-uninstall", resolve_dir, expected=3)
        finally:
            resolve_process.terminate()
            resolve_process.wait(timeout=10)

        other = plugins / "OtherTool.dll"
        other.write_bytes(b"other tool")
        legacy.write_bytes(b"legacy picker")
        run(installer, "--verify-uninstall", resolve_dir)
        assert not plugin.exists()
        assert not legacy.exists()
        assert other.read_bytes() == b"other tool"
        assert proxy.is_file()

        other.unlink()
        splash = resolve_dir / "SplashCustomizer.dll"
        splash.write_bytes(b"other patch")
        run(installer, "--verify-install", resolve_dir)
        run(installer, "--verify-uninstall", resolve_dir)
        assert not plugin.exists()
        assert splash.read_bytes() == b"other patch"
        assert proxy.is_file()

        splash.unlink()
        loc = resolve_dir / "MainUiLocalizer.dll"
        loc.write_bytes(b"localization module")
        run(installer, "--verify-install", resolve_dir)
        run(installer, "--verify-uninstall", resolve_dir)
        assert not plugin.exists()
        assert loc.read_bytes() == b"localization module"
        assert proxy.is_file()

        loc.unlink()
        run(installer, "--verify-install", resolve_dir)
        run(installer, "--verify-uninstall", resolve_dir)
        assert not proxy.exists()
        assert not plugins.exists()
    print("Windows installer install/coexist/uninstall verification passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

