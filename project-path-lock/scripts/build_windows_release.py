#!/usr/bin/env python3
"""Build the Windows x64 ProjectPathLock plugin, standalone bridge, and single-file native GUI installer."""
from __future__ import annotations

import argparse
import hashlib
import io
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import zipfile
from pathlib import Path

BASE = Path(__file__).resolve().parents[1]
REPO_ROOT = BASE.parent
SRC_PLUGIN = BASE / "src" / "project_path_lock_win.cpp"
SRC_BRIDGE = BASE / "src" / "resolve_path_bridge.py"
SRC_PROXY = REPO_ROOT / "font-search-picker" / "src" / "win_hid_proxy.cpp"
SRC_INSTALLER = BASE / "src" / "win_installer_gui.cpp"
SRC_MANIFEST = BASE / "src" / "win_installer_gui.manifest"
SRC_APP_ICON = REPO_ROOT / "font-search-picker" / "assets" / "dirty-fish-avatar.ico"
SRC_AVATAR = BASE / "assets" / "dirty-fish-ip.png"
BUILD_DIR = BASE / "build" / "win64"
RELEASE_DEFAULT = "1.0.1"
EXPECTED_HID_EXPORTS = {"HidD_GetHidGuid", "HidD_GetAttributes", "HidP_GetCaps"}


def run(command: list[str]) -> None:
    line = subprocess.list2cmdline([str(part) for part in command])
    try:
        print("+", line)
    except UnicodeEncodeError:
        print("+", line.encode("utf-8", errors="replace").decode("ascii", errors="replace"))
    subprocess.run([str(part) for part in command], check=True)


def sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        while chunk := stream.read(1024 * 1024):
            digest.update(chunk)
    return digest.hexdigest()


def find_qt_root() -> Path:
    candidates: list[Path] = []
    for key in ("Qt5_DIR", "QTDIR", "QT_ROOT_DIR"):
        value = os.environ.get(key, "").strip()
        if value:
            candidates.append(Path(value))
    candidates.extend(
        Path(path)
        for path in (
            r"C:\Qt\5.15.2\msvc2019_64",
            r"C:\Qt\5.15.2\msvc2017_64",
        )
    )
    for candidate in candidates:
        roots = [candidate, *candidate.parents]
        for root in roots:
            if (root / "include" / "QtCore").is_dir() and (root / "lib").is_dir():
                return root
    raise FileNotFoundError("Qt 5.15.2 MSVC x64 not found. Set Qt5_DIR or QTDIR.")


def prepare_avatar_header() -> Path:
    """将高清头像压缩为 256x256 PNG 并生成 C 数组头文件。"""
    BUILD_DIR.mkdir(parents=True, exist_ok=True)
    out_png = BUILD_DIR / "dirty_fish_avatar_256.png"
    out_header = BUILD_DIR / "dirty_fish_avatar_data.h"
    try:
        from PIL import Image  # type: ignore

        with Image.open(SRC_AVATAR) as im:
            im = im.convert("RGBA").resize((256, 256), Image.LANCZOS)
            buf = io.BytesIO()
            im.save(buf, format="PNG", optimize=True)
            data = buf.getvalue()
        out_png.write_bytes(data)
    except Exception:
        data = SRC_AVATAR.read_bytes()
        out_png.write_bytes(data)

    lines = [", ".join(f"0x{b:02x}" for b in data[i:i + 12]) for i in range(0, len(data), 12)]
    out_header.write_text(
        "#pragma once\n#include <stddef.h>\nstatic const unsigned char kDirtyFishAvatarPng[] = {\n"
        + ",\n".join(lines)
        + "\n};\nstatic const size_t kDirtyFishAvatarPngLen = sizeof(kDirtyFishAvatarPng);\n",
        encoding="ascii",
    )
    return out_header


def write_version_header(version: str) -> Path:
    BUILD_DIR.mkdir(parents=True, exist_ok=True)
    header = BUILD_DIR / "win_installer_version.h"
    escaped = version.replace("\\", "\\\\").replace('"', '\\"')
    header.write_text(f'#define PPL_VERSION L"{escaped}"\n', encoding="utf-8")
    return header


def compile_bridge_exe() -> Path:
    """使用 PyInstaller 将 resolve_path_bridge.py 打包为无控制台单文件 EXE，零 Python 依赖。"""
    dist_dir = BUILD_DIR / "bridge_dist"
    work_dir = BUILD_DIR / "bridge_work"
    spec_dir = BUILD_DIR / "bridge_spec"
    for d in (dist_dir, work_dir, spec_dir):
        if d.exists():
            shutil.rmtree(d)
    run(
        [
            sys.executable, "-m", "PyInstaller",
            "--onefile",
            "--noconsole",
            "--clean",
            "--name", "resolve_path_bridge",
            "--distpath", str(dist_dir),
            "--workpath", str(work_dir),
            "--specpath", str(spec_dir),
            str(SRC_BRIDGE),
        ]
    )
    out_exe = dist_dir / "resolve_path_bridge.exe"
    if not out_exe.is_file():
        raise FileNotFoundError(f"PyInstaller did not produce {out_exe}")
    return out_exe


def compile_plugin(qt_root: Path) -> Path:
    prepare_avatar_header()
    output = BUILD_DIR / "ProjectPathLock.dll"
    qt_include = qt_root / "include"
    qt_lib = qt_root / "lib"
    run(
        [
            "cl", "/nologo", "/std:c++17", "/utf-8", "/EHsc", "/O2", "/MD", "/LD",
            "/DUNICODE", "/D_UNICODE",
            f"/I{BUILD_DIR}",
            f"/I{qt_include}", f"/I{qt_include / 'QtCore'}",
            f"/I{qt_include / 'QtGui'}", f"/I{qt_include / 'QtWidgets'}",
            str(SRC_PLUGIN), f"/Fe:{output}", f"/Fo:{BUILD_DIR / 'project_path_lock_win.obj'}",
            "/link", f"/LIBPATH:{qt_lib}", "Qt5Core.lib", "Qt5Gui.lib", "Qt5Widgets.lib",
            "user32.lib", "shell32.lib", "advapi32.lib", "ole32.lib",
        ]
    )
    return output


def read_pe_exports(data: bytes) -> list[str]:
    if len(data) < 0x40 or data[:2] != b"MZ":
        raise ValueError("Invalid PE header")
    pe_off = struct.unpack_from("<I", data, 0x3C)[0]
    if data[pe_off : pe_off + 4] != b"PE\0\0":
        raise ValueError("Invalid PE signature")
    num_sections = struct.unpack_from("<H", data, pe_off + 6)[0]
    opt_size = struct.unpack_from("<H", data, pe_off + 20)[0]
    opt_off = pe_off + 24
    magic = struct.unpack_from("<H", data, opt_off)[0]
    dd_off = opt_off + (112 if magic == 0x20B else 96)
    export_rva, export_size = struct.unpack_from("<II", data, dd_off)
    if export_rva == 0 or export_size == 0:
        return []

    sec_off = opt_off + opt_size
    sections = []
    for i in range(num_sections):
        off = sec_off + i * 40
        vsize, vaddr, rsize, rptr = struct.unpack_from("<IIII", data, off + 8)
        sections.append((vaddr, max(vsize, rsize), rptr))

    def rva_to_off(rva: int) -> int:
        for vaddr, span, rptr in sections:
            if vaddr <= rva < vaddr + span:
                return rptr + (rva - vaddr)
        raise ValueError(f"RVA out of range: 0x{rva:x}")

    exp_off = rva_to_off(export_rva)
    num_names = struct.unpack_from("<I", data, exp_off + 24)[0]
    names_rva = struct.unpack_from("<I", data, exp_off + 32)[0]
    names_off = rva_to_off(names_rva)
    exports: list[str] = []
    for i in range(num_names):
        name_rva = struct.unpack_from("<I", data, names_off + i * 4)[0]
        off = rva_to_off(name_rva)
        end = data.index(b"\0", off)
        exports.append(data[off:end].decode("ascii"))
    return sorted(set(exports))


def generate_hid_proxy_sources(build_dir: Path, system_hid_path: Path | None = None) -> list[str]:
    build_dir.mkdir(parents=True, exist_ok=True)
    if system_hid_path is None:
        sys_root = Path(os.environ.get("SystemRoot", r"C:\Windows"))
        system_hid_path = sys_root / "System32" / "hid.dll"
    exports = read_pe_exports(system_hid_path.read_bytes())
    missing = EXPECTED_HID_EXPORTS - set(exports)
    if missing:
        raise ValueError(f"System hid.dll missing expected exports: {sorted(missing)}")

    hpp_lines = [
        "// Generated from System32\\hid.dll; do not edit.",
        "#pragma once",
        f"inline constexpr int kHidExportCount = {len(exports)};",
        "inline constexpr const char *const kHidExportNames[kHidExportCount] = {",
        *[f'    "{name}",' for name in exports],
        "};",
        "",
    ]
    (build_dir / "win_hid_proxy_exports.generated.hpp").write_text("\n".join(hpp_lines), encoding="utf-8")

    asm_lines = [
        "EXTERN g_hidExports : QWORD",
        "EXTERN resolveHidExport : PROC",
        "",
        ".code",
        "",
        "resolve_and_jump PROC",
        "    sub rsp, 136",
        "    movdqa xmmword ptr [rsp+32], xmm0",
        "    movdqa xmmword ptr [rsp+48], xmm1",
        "    movdqa xmmword ptr [rsp+64], xmm2",
        "    movdqa xmmword ptr [rsp+80], xmm3",
        "    mov qword ptr [rsp+96], rcx",
        "    mov qword ptr [rsp+104], rdx",
        "    mov qword ptr [rsp+112], r8",
        "    mov qword ptr [rsp+120], r9",
        "    mov ecx, eax",
        "    call resolveHidExport",
        "    mov rcx, qword ptr [rsp+96]",
        "    mov rdx, qword ptr [rsp+104]",
        "    mov r8, qword ptr [rsp+112]",
        "    mov r9, qword ptr [rsp+120]",
        "    movdqa xmm0, xmmword ptr [rsp+32]",
        "    movdqa xmm1, xmmword ptr [rsp+48]",
        "    movdqa xmm2, xmmword ptr [rsp+64]",
        "    movdqa xmm3, xmmword ptr [rsp+80]",
        "    add rsp, 136",
        "    test rax, rax",
        "    jz short fail_ret",
        "    jmp rax",
        "fail_ret:",
        "    xor eax, eax",
        "    ret",
        "resolve_and_jump ENDP",
        "",
    ]
    for idx, _name in enumerate(exports):
        asm_lines.extend([
            f"PUBLIC Proxy_{idx}",
            f"Proxy_{idx} PROC",
            f"    mov rax, qword ptr [g_hidExports + {idx * 8}]",
            "    test rax, rax",
            "    jnz short @f",
            f"    mov eax, {idx}",
            "    jmp resolve_and_jump",
            "@@:",
            "    jmp rax",
            f"Proxy_{idx} ENDP",
            "",
        ])
    asm_lines.extend(["END", ""])
    (build_dir / "win_hid_proxy_thunks.asm").write_text("\n".join(asm_lines), encoding="utf-8")

    def_lines = ["LIBRARY hid", "EXPORTS"] + [f"    {name} = Proxy_{idx}" for idx, name in enumerate(exports)] + [""]
    (build_dir / "win_hid_proxy.def").write_text("\n".join(def_lines), encoding="utf-8")
    return exports


def compile_proxy() -> Path:
    generate_hid_proxy_sources(BUILD_DIR)
    thunks_obj = BUILD_DIR / "win_hid_proxy_thunks.obj"
    run(["ml64", "/nologo", "/c", f"/Fo{thunks_obj}", str(BUILD_DIR / "win_hid_proxy_thunks.asm")])
    output = BUILD_DIR / "hid.dll"
    run(
        [
            "cl", "/nologo", "/std:c++17", "/utf-8", "/EHsc", "/O2", "/MT", "/LD",
            "/DUNICODE", "/D_UNICODE", "/DWIN32_LEAN_AND_MEAN", "/DNOMINMAX",
            f"/I{BUILD_DIR}",
            str(SRC_PROXY), str(thunks_obj),
            f"/Fe:{output}", f"/Fo:{BUILD_DIR / 'win_hid_proxy.obj'}",
            "/link", "/MACHINE:X64", f"/DEF:{BUILD_DIR / 'win_hid_proxy.def'}", "kernel32.lib",
        ]
    )
    return output


def rc_path(path: Path) -> str:
    return str(path.resolve()).replace("\\", "/").replace('"', '""')


def compile_resources(plugin: Path, proxy: Path, bridge_exe: Path) -> Path:
    avatar_res = BUILD_DIR / "dirty_fish_avatar_256.png"
    if not avatar_res.is_file():
        avatar_res = SRC_AVATAR
    rc_file = BUILD_DIR / "ppl_installer.rc"
    rc_file.write_text(
        "#include <winres.h>\n"
        "#define IDI_APP_ICON 100\n"
        "#define IDR_PLUGIN_DLL 101\n"
        "#define IDR_PROXY_DLL 102\n"
        "#define IDR_AVATAR_PNG 103\n"
        "#define IDR_BRIDGE_EXE 104\n"
        f'IDI_APP_ICON ICON "{rc_path(SRC_APP_ICON)}"\n'
        f'IDR_PLUGIN_DLL RCDATA "{rc_path(plugin)}"\n'
        f'IDR_PROXY_DLL RCDATA "{rc_path(proxy)}"\n'
        f'IDR_AVATAR_PNG RCDATA "{rc_path(avatar_res)}"\n'
        f'IDR_BRIDGE_EXE RCDATA "{rc_path(bridge_exe)}"\n'
        f'1 24 "{rc_path(SRC_MANIFEST)}"\n',
        encoding="utf-8",
    )
    output = BUILD_DIR / "ppl_installer.res"
    run(["rc", "/nologo", f"/fo{output}", str(rc_file)])
    return output


def compile_installer(resources: Path, version_header: Path, version: str) -> Path:
    ascii_output = BUILD_DIR / "ppl_installer_win64.exe"
    output = BUILD_DIR / f"脏鱼达芬奇项目路径锁-v{version}-Windows安装器.exe"
    run(
        [
            "cl", "/nologo", "/std:c++17", "/utf-8", "/EHsc", "/O2", "/MT",
            "/DUNICODE", "/D_UNICODE", f"/I{version_header.parent}", str(SRC_INSTALLER),
            str(resources), f"/Fe:{ascii_output}", f"/Fo:{BUILD_DIR / 'win_installer_gui.obj'}",
            "/link", "/SUBSYSTEM:WINDOWS", "/MANIFEST:NO",
            "user32.lib", "gdi32.lib", "shell32.lib", "comctl32.lib", "advapi32.lib", "ole32.lib",
            "gdiplus.lib", "dwmapi.lib", "uuid.lib",
        ]
    )
    shutil.copy2(ascii_output, output)
    return output


def usage_text(version: str) -> str:
    return f"""脏鱼达芬奇项目路径锁 v{version}（Windows x64）

使用方法
1. 先保存工程并完全退出 DaVinci Resolve。
2. 双击运行「脏鱼达芬奇项目路径锁-v{version}-Windows安装器.exe」，按提示授权管理员权限。
3. 安装器会自动检测 DaVinci Resolve 目录（也可点击“浏览…”手动选择包含 Resolve.exe 的目录）。
4. 点击“一键安装 / 更新”，完成后重启 DaVinci Resolve，在顶部菜单「帮助 → 脏鱼_FantaSkyChaos 插件 → 脏鱼项目路径锁」即可使用。
5. 卸载时先关闭 DaVinci Resolve，再双击安装器点击“卸载还原”即可彻底清除本插件（不影响字体选择器、汉化包等其他插件）。

说明：安装器为单文件原生 EXE，插件与独立桥接服务已全部内置，无需安装 Python，无需运行命令行脚本。
"""


def main() -> int:
    for stream in (sys.stdout, sys.stderr):
        reconf = getattr(stream, "reconfigure", None)
        if callable(reconf):
            try:
                reconf(encoding="utf-8", errors="replace")
            except Exception:
                pass
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--version", default=RELEASE_DEFAULT, help="release version, e.g. 1.0.0")
    args = parser.parse_args()
    version = args.version.strip().lstrip("vV")
    if not re.fullmatch(r"[0-9]+(?:\.[0-9]+){1,3}", version):
        parser.error("version must contain two to four numeric components, for example 1.0.0")

    qt_root = find_qt_root()
    BUILD_DIR.mkdir(parents=True, exist_ok=True)
    plugin = compile_plugin(qt_root)
    bridge_exe = compile_bridge_exe()
    proxy = compile_proxy()
    resources = compile_resources(plugin, proxy, bridge_exe)
    version_header = write_version_header(version)
    installer = compile_installer(resources, version_header, version)

    release = BASE / f"release/DaVinci-Resolve-Project-Path-Lock-v{version}"
    rel_dir = release / "Windows-x64"
    if rel_dir.exists():
        shutil.rmtree(rel_dir)
    rel_dir.mkdir(parents=True, exist_ok=True)
    release_zip = BASE / f"release/脏鱼达芬奇项目路径锁-v{version}-Windows-x64.zip"
    if release_zip.exists():
        release_zip.unlink()

    final_installer = rel_dir / installer.name
    shutil.copy2(installer, final_installer)
    (rel_dir / "使用说明.txt").write_text(usage_text(version), encoding="utf-8")
    manifest = {
        "name": "脏鱼达芬奇项目路径锁",
        "version": version,
        "platform": "Windows-x64",
        "installer": final_installer.name,
        "installer_sha256": sha256_file(final_installer),
        "embedded_payloads": ["ProjectPathLock.dll", "resolve_path_bridge.exe", "hid.dll"],
        "single_file": True,
    }
    (rel_dir / "manifest.json").write_text(
        json.dumps(manifest, ensure_ascii=False, indent=2) + "\n", encoding="utf-8"
    )
    with zipfile.ZipFile(release_zip, "w", compression=zipfile.ZIP_DEFLATED) as archive:
        for path in sorted(rel_dir.rglob("*")):
            if path.is_file():
                archive.write(path, path.relative_to(rel_dir))
    checksum = release_zip.with_suffix(release_zip.suffix + ".sha256")
    checksum.write_text(f"{sha256_file(release_zip)}  {release_zip.name}\n", encoding="utf-8")
    print(f"Windows 发布包构建完成: {release_zip}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
