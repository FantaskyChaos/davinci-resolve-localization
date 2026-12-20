"""Cross-version Mach-O loader-command helper for universal or thin Resolve dylibs."""
from __future__ import annotations

import struct

FAT_MAGIC = 0xCAFEBABE
MH_MAGIC_64 = 0xFEEDFACF
LC_SEGMENT_64 = 0x19
LC_LOAD_DYLIB = 0xC
LC_CODE_SIGNATURE = 0x1D
ARCHES = {0x01000007: "x86_64", 0x0100000C: "arm64"}


def _parse_thin(data: bytes, start: int, length: int) -> dict:
    if length < 32 or struct.unpack_from("<I", data, start)[0] != MH_MAGIC_64:
        raise ValueError("expected 64-bit Mach-O slice")
    cpu = struct.unpack_from("<i", data, start + 4)[0] & 0xFFFFFFFF
    if cpu not in ARCHES:
        raise ValueError(f"unsupported cpu type: {hex(cpu)}")
    command_count, command_bytes = struct.unpack_from("<II", data, start + 16)
    command_end = start + 32 + command_bytes
    if command_end > start + length:
        raise ValueError("load commands exceed slice")
    position = start + 32
    paths = []
    first_section = None
    signature_offset = None
    for _ in range(command_count):
        if position + 8 > command_end:
            raise ValueError("truncated load command")
        command, size = struct.unpack_from("<II", data, position)
        if size < 8 or position + size > command_end:
            raise ValueError("invalid load command size")
        if command == LC_LOAD_DYLIB:
            name_offset = struct.unpack_from("<I", data, position + 8)[0]
            if name_offset >= size:
                raise ValueError("invalid dylib name offset")
            raw = data[position + name_offset : position + size].split(b"\0", 1)[0]
            paths.append(raw.decode("utf-8", errors="replace"))
        elif command == LC_CODE_SIGNATURE:
            if size < 16 or signature_offset is not None:
                raise ValueError("invalid code signature command")
            sig_off, sig_size = struct.unpack_from("<II", data, position + 8)
            if sig_off + sig_size > length:
                raise ValueError("code signature exceeds slice")
            signature_offset = start + sig_off
        elif command == LC_SEGMENT_64:
            section_count = struct.unpack_from("<I", data, position + 64)[0]
            if 72 + section_count * 80 > size:
                raise ValueError("invalid section table")
            for s in range(section_count):
                file_offset = struct.unpack_from("<I", data, position + 72 + s * 80 + 48)[0]
                if file_offset and (first_section is None or file_offset < first_section):
                    first_section = file_offset
        position += size
    if position != command_end or first_section is None:
        raise ValueError("invalid Mach-O command table")
    return {
        "arch": ARCHES[cpu],
        "cpu": cpu,
        "start": start,
        "slice_end": start + length,
        "end": command_end,
        "first_section": start + first_section,
        "signature_offset": signature_offset,
        "command_count": command_count,
        "command_bytes": command_bytes,
        "paths": paths,
    }


def slices(data: bytes) -> dict[int, dict]:
    if len(data) < 32:
        raise ValueError("file too small")
    magic_be = struct.unpack_from(">I", data)[0]
    if magic_be == FAT_MAGIC:
        count = struct.unpack_from(">I", data, 4)[0]
        if count < 1 or len(data) < 8 + count * 20:
            raise ValueError("truncated universal Mach-O header")
        found = {}
        for idx in range(count):
            cpu, _, start, length, _ = struct.unpack_from(">IIIII", data, 8 + idx * 20)
            if start + length > len(data):
                raise ValueError("slice exceeds file")
            info = _parse_thin(data, start, length)
            if info["cpu"] != cpu or cpu in found:
                raise ValueError("Mach-O architecture table mismatch")
            found[cpu] = info
        return found
    info = _parse_thin(data, 0, len(data))
    return {info["cpu"]: info}


def add_load_all_arches(data: bytes, path: str) -> bytes:
    raw = path.encode("utf-8") + b"\0"
    command_size = (24 + len(raw) + 7) & ~7
    info = slices(data)
    output = bytearray(data)
    for item in info.values():
        if path in item["paths"]:
            continue
        end = item["end"]
        if end + command_size > item["first_section"]:
            raise ValueError(f"insufficient load-command padding in {item['arch']}")
        if any(output[end : end + command_size]):
            raise ValueError(f"nonzero header padding in {item['arch']}")
        struct.pack_into("<II", output, end, LC_LOAD_DYLIB, command_size)
        struct.pack_into("<IIII", output, end + 8, 24, 0, 0, 0)
        output[end + 24 : end + 24 + len(raw)] = raw
        struct.pack_into(
            "<II",
            output,
            item["start"] + 16,
            item["command_count"] + 1,
            item["command_bytes"] + command_size,
        )
    updated = bytes(output)
    changed = slices(updated)
    if not all(path in item["paths"] for item in changed.values()):
        raise ValueError("new load command failed validation")
    return updated


def remove_load_all_arches(data: bytes, path: str) -> bytes:
    """Remove a specific LC_LOAD_DYLIB entry from all slices while preserving other plugins."""
    info = slices(data)
    output = bytearray(data)
    for item in info.values():
        if path not in item["paths"]:
            continue
        start = item["start"]
        command_count = item["command_count"]
        command_bytes = item["command_bytes"]
        pos = start + 32
        command_end = pos + command_bytes
        kept = bytearray()
        removed_count = 0
        removed_bytes = 0
        for _ in range(command_count):
            cmd, size = struct.unpack_from("<II", output, pos)
            is_match = False
            if cmd == LC_LOAD_DYLIB:
                name_offset = struct.unpack_from("<I", output, pos + 8)[0]
                raw = bytes(output[pos + name_offset : pos + size]).split(b"\0", 1)[0]
                if raw.decode("utf-8", errors="replace") == path:
                    is_match = True
            if is_match:
                removed_count += 1
                removed_bytes += size
            else:
                kept.extend(output[pos : pos + size])
            pos += size
        if removed_count > 0:
            output[start + 32 : start + 32 + len(kept)] = kept
            output[start + 32 + len(kept) : command_end] = b"\0" * removed_bytes
            struct.pack_into(
                "<II",
                output,
                start + 16,
                command_count - removed_count,
                command_bytes - removed_bytes,
            )
    updated = bytes(output)
    changed = slices(updated)
    if any(path in item["paths"] for item in changed.values()):
        raise ValueError("failed to remove load command cleanly")
    return updated
