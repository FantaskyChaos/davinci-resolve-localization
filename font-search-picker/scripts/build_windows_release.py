#!/usr/bin/env python3
"""Build the Windows x64 plugin and single-file native GUI installer."""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import shutil
import struct
import subprocess
import zipfile
from pathlib import Path

BASE = Path(__file__).resolve().parents[1]
SRC_PLUGIN = BASE / "src" / "font_search_picker.cpp"
SRC_PROXY = BASE / "src" / "win_hid_proxy.cpp"
SRC_INSTALLER = BASE / "src" / "win_installer_gui.cpp"
SRC_MANIFEST = BASE / "src" / "win_installer_gui.manifest"
SRC_APP_ICON = BASE / "assets" / "dirty-fish-avatar.ico"
SRC_AVATAR = BASE / "assets" / "dirty-fish-logo-hd.png"
BUILD_DIR = BASE / "build" / "win64"
RELEASE_DEFAULT = "1.1.19"
EXPECTED_HID_EXPORTS = {"HidD_GetHidGuid", "HidD_GetAttributes", "HidP_GetCaps"}


def run(command: list[str]) -> None:
    print("+", subprocess.list2cmdline([str(part) for part in command]))
    subprocess.run([str(part) for part in command], check=True)


def sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        while chunk := stream.read(1024 * 1024):
            digest.update(chunk)
    return digest.hexdigest()


def detect_version() -> str:
    configured = os.environ.get("FONT_PICKER_VERSION", "").strip()
    if configured:
        return configured
    readme = BASE / "README.md"
    if readme.is_file():
        match = re.search(
            r"^###\s+v([0-9]+(?:\.[0-9]+){1,3})\s*$",
            readme.read_text(encoding="utf-8"),
            re.MULTILINE,
        )
        if match:
            return match.group(1)
    return RELEASE_DEFAULT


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


def write_version_header(version: str) -> Path:
    BUILD_DIR.mkdir(parents=True, exist_ok=True)
    header = BUILD_DIR / "win_installer_version.h"
    escaped = version.replace("\\", "\\\\").replace('"', '\\"')
    header.write_text(f'#define FONT_PICKER_VERSION L"{escaped}"\n', encoding="utf-8")
    return header


def compile_plugin(qt_root: Path) -> Path:
    output = BUILD_DIR / "FontSearchPicker.dll"
    qt_include = qt_root / "include"
    qt_lib = qt_root / "lib"
    run(
        [
            "cl", "/nologo", "/std:c++17", "/utf-8", "/EHsc", "/O2", "/MD", "/LD",
            "/DUNICODE", "/D_UNICODE",
            f"/I{qt_include}", f"/I{qt_include / 'QtCore'}",
            f"/I{qt_include / 'QtGui'}", f"/I{qt_include / 'QtWidgets'}",
            str(SRC_PLUGIN), f"/Fe:{output}", f"/Fo:{BUILD_DIR / 'font_search_picker.obj'}",
            "/link", f"/LIBPATH:{qt_lib}", "Qt5Core.lib", "Qt5Gui.lib", "Qt5Widgets.lib",
            "user32.lib", "gdi32.lib", "shell32.lib", "advapi32.lib", "ole32.lib",
            "imm32.lib", "winmm.lib", "dwmapi.lib", "uxtheme.lib", "version.lib", "dwrite.lib",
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


def compile_resources(plugin: Path, proxy: Path) -> Path:
    rc_file = BUILD_DIR / "font_picker_installer.rc"
    rc_file.write_text(
        "#include <winres.h>\n"
        "#define IDI_APP_ICON 100\n"
        "#define IDR_FONT_PICKER_DLL 101\n"
        "#define IDR_VERSION_PROXY_DLL 102\n"
        "#define IDR_AVATAR_PNG 103\n"
        f'IDI_APP_ICON ICON "{rc_path(SRC_APP_ICON)}"\n'
        f'IDR_FONT_PICKER_DLL RCDATA "{rc_path(plugin)}"\n'
        f'IDR_VERSION_PROXY_DLL RCDATA "{rc_path(proxy)}"\n'
        f'IDR_AVATAR_PNG RCDATA "{rc_path(SRC_AVATAR)}"\n'
        f'1 24 "{rc_path(SRC_MANIFEST)}"\n',
        encoding="utf-8",
    )
    output = BUILD_DIR / "font_picker_installer.res"
    run(["rc", "/nologo", f"/fo{output}", str(rc_file)])
    return output


def compile_installer(resources: Path, version_header: Path, version: str) -> Path:
    output = BUILD_DIR / f"脏鱼达芬奇字体选择器-v{version}-Windows安装器.exe"
    run(
        [
            "cl", "/nologo", "/std:c++17", "/utf-8", "/EHsc", "/O2", "/MT",
            "/DUNICODE", "/D_UNICODE", f"/I{version_header.parent}", str(SRC_INSTALLER),
            str(resources), f"/Fe:{output}", f"/Fo:{BUILD_DIR / 'win_installer_gui.obj'}",
            "/link", "/SUBSYSTEM:WINDOWS", "/MANIFEST:NO",
            "user32.lib", "gdi32.lib", "shell32.lib", "comctl32.lib", "advapi32.lib", "ole32.lib",
            "gdiplus.lib", "dwmapi.lib", "uuid.lib",
        ]
    )
    return output


def usage_text(version: str) -> str:
    return f"""脏鱼达芬奇字体选择器 v{version}（Windows x64）

使用方法
1. 双击运行「脏鱼达芬奇字体选择器-v{version}-Windows安装器.exe」，按提示授权管理员权限。
2. 安装器会自动检测 DaVinci Resolve 目录。也可以点击“浏览…”选择包含 Resolve.exe 的目录。
3. 点击“一键安装 / 更新”，完成后重启 DaVinci Resolve。
4. 卸载时先关闭 DaVinci Resolve，再点击“一键卸载还原”。如果目录中还有其他共存补丁，安装器会保留共享 version.dll。

安装器为单文件 EXE，FontSearchPicker.dll 和 version.dll 已直接嵌入其中，无需任何命令行脚本。
"""


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--version", default=None, help="release version, defaults to README or 1.1.17")
    args = parser.parse_args()
    version = args.version or detect_version()
    if not re.fullmatch(r"[0-9]+(?:\.[0-9]+){1,3}", version):
        parser.error("version must contain two to four numeric components, for example 1.1.12")

    qt_root = find_qt_root()
    BUILD_DIR.mkdir(parents=True, exist_ok=True)
    plugin = compile_plugin(qt_root)
    proxy = compile_proxy()
    resources = compile_resources(plugin, proxy)
    version_header = write_version_header(version)
    installer = compile_installer(resources, version_header, version)

    release = BASE / f"release/DaVinci-Resolve-Font-Search-Picker-v{version}"
    rel_dir = release / "Windows-x64"
    if rel_dir.exists():
        shutil.rmtree(rel_dir)
    rel_dir.mkdir(parents=True, exist_ok=True)
    release_zip = BASE / f"release/脏鱼达芬奇字体选择器-v{version}-Windows-x64.zip"
    if release_zip.exists():
        release_zip.unlink()

    final_installer = rel_dir / installer.name
    shutil.copy2(installer, final_installer)
    (rel_dir / "使用说明.txt").write_text(usage_text(version), encoding="utf-8")
    manifest = {
        "name": "脏鱼达芬奇字体选择器",
        "version": version,
        "platform": "Windows-x64",
        "installer": final_installer.name,
        "installer_sha256": sha256_file(final_installer),
        "embedded_payloads": ["FontSearchPicker.dll", "version.dll"],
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

