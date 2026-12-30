#!/usr/bin/env python3
"""Exercise the real ProjectPathLock Windows installer against a disposable Resolve fixture."""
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

    with tempfile.TemporaryDirectory(prefix="ppl-resolve-") as raw:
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
        plugin = plugins / "ProjectPathLock.dll"
        bridge = plugins / "resolve_path_bridge.exe"
        proxy = resolve_dir / "hid.dll"

        # 1. 连续覆盖安装两次
        for _ in range(2):
            run(installer, "--verify-install", resolve_dir)
            assert plugin.is_file()
            assert bridge.is_file()
            assert proxy.is_file()

        # 2. 达芬奇运行中拦截安装与卸载
        resolve_process = subprocess.Popen([str(resolve_dir / "Resolve.exe")])
        try:
            time.sleep(0.3)
            run(installer, "--verify-install", resolve_dir, expected=3)
            run(installer, "--verify-uninstall", resolve_dir, expected=3)
        finally:
            resolve_process.terminate()
            resolve_process.wait(timeout=10)

        # 3. 与其他独立插件（如字体选择器）共存，卸载路径锁后保留 hid.dll 与其他插件
        other = plugins / "FontSearchPicker.dll"
        other.write_bytes(b"font picker")
        run(installer, "--verify-uninstall", resolve_dir)
        assert not plugin.exists()
        assert not bridge.exists()
        assert other.read_bytes() == b"font picker"
        assert proxy.is_file()

        # 4. 与汉化模块共存
        other.unlink()
        loc = resolve_dir / "MainUiLocalizer.dll"
        loc.write_bytes(b"localization module")
        run(installer, "--verify-install", resolve_dir)
        run(installer, "--verify-uninstall", resolve_dir)
        assert not plugin.exists()
        assert not bridge.exists()
        assert loc.read_bytes() == b"localization module"
        assert proxy.is_file()

        # 5. 无其他插件时彻底卸载干净
        loc.unlink()
        run(installer, "--verify-install", resolve_dir)
        run(installer, "--verify-uninstall", resolve_dir)
        assert not proxy.exists()
        assert not plugins.exists()

    print("ProjectPathLock Windows installer install/coexist/uninstall verification passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
