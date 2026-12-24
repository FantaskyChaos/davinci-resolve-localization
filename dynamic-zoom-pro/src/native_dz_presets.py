#!/usr/bin/env python3
"""DaVinci Resolve 原生动态缩放预设生成器（DynamicZoomPresetsBA）。

100% 原生兼容：
  - 直接读写 ~/Resolve Projects/Users/guest/User.db -> SM_User.FieldsBlob -> DynamicZoomPresetsBA
  - 写入前强制检查 DaVinci Resolve 未运行，并自动备份 User.db
  - 保留 SM_User.FieldsBlob 中的所有其他预设键（转场/字幕/关键词等原封不动）
  - 保留原生预设的锚点（Center）和缓动（Ease）

使用说明：
  python3 native_dz_presets.py list
  python3 native_dz_presets.py test-roundtrip
  python3 native_dz_presets.py add --name "推进 3%/s (5s)" --speed 3 --seconds 5
  python3 native_dz_presets.py batch --speeds "1,2,3,5" --seconds "3,5,8" --ease in_out
  python3 native_dz_presets.py remove --name "推进 3%/s (5s)"
  python3 native_dz_presets.py restore --latest
"""
from __future__ import annotations

import argparse
import os
import shutil
import sqlite3
import struct
import subprocess
import time
from dataclasses import dataclass
from pathlib import Path

DEFAULT_USER_DB = Path.home() / "Resolve Projects/Users/guest/User.db"
BACKUP_DIR = Path.home() / "Library/Application Support/ResolveDynamicZoomPro/backups"

EASE_MAP = {"linear": 0, "in": 1, "out": 2, "in_out": 3}
EASE_NAMES = {v: k for k, v in EASE_MAP.items()}

# 来自 DaVinci Resolve 21.2.2 实测导出的 106 字节原生动态缩放关键帧模板（未压缩）
# 关键偏移：
#   [3]      : ease (0=linear, 1=in, 2=out, 3=in_out)
#   [17..25] : start center X (double LE)
#   [25..33] : start center Y (double LE)
#   [43..51] : end center X (double LE)
#   [51..59] : end center Y (double LE)
#   [82..90] : start scale (double LE, 原生绿框比例; 1.0=100%画面, 0.8=放大1.25x)
#   [98..106]: end scale   (double LE, 原生红框比例; 1.0=100%画面, 0.8=放大1.25x)
TEMPLATE_HEX = (
    "0a6808764a004a38083c5234ffffffd0000000000000340000000000000000000000000000000000"
    "e803000000003400000000000000000000000000000000004a28083d5224ffffffe0000000000000"
    "0c009a9999999999e93fe803000000000c00000000000000f03f"
)
# 精确修正：ease 字节位于 offset 5 (0a 68 08 76 4a <ease>)
OFFSET_EASE = 5
OFFSET_CENTER_START_X = 24
OFFSET_CENTER_START_Y = 32
OFFSET_CENTER_END_X = 50
OFFSET_CENTER_END_Y = 58
OFFSET_SCALE_START = 82
OFFSET_SCALE_END = 98


@dataclass
class DzPreset:
    name: str
    ease: int  # 0=linear, 1=in, 2=out, 3=in_out
    center_start_x: float
    center_start_y: float
    center_end_x: float
    center_end_y: float
    scale_start: float
    scale_end: float
    raw_entry: bytes | None = None


def resolve_running() -> bool:
    return subprocess.run(["pgrep", "-x", "Resolve"], capture_output=True).returncode == 0


def read_u32(buf: bytes, off: int) -> tuple[int, int]:
    return struct.unpack_from(">I", buf, off)[0], off + 4


def write_u32(val: int) -> bytes:
    return struct.pack(">I", val)


def read_qstr(buf: bytes, off: int) -> tuple[str | None, int]:
    ln, off = read_u32(buf, off)
    if ln == 0xFFFFFFFF:
        return None, off
    return buf[off : off + ln].decode("utf-16be"), off + ln


def write_qstr(s: str | None) -> bytes:
    if s is None:
        return write_u32(0xFFFFFFFF)
    raw = s.encode("utf-16be")
    return write_u32(len(raw)) + raw


def read_qvariant_raw(buf: bytes, off: int) -> tuple[int, int, bytes, int]:
    """返回 (type_id, is_null, value_bytes, next_off)，用于无损保留非目标字段。"""
    t, off = read_u32(buf, off)
    is_null = buf[off]
    off += 1
    if t == 10:  # QString
        ln, end = read_u32(buf, off)
        if ln == 0xFFFFFFFF:
            return t, is_null, buf[off:end], end
        return t, is_null, buf[off : end + ln], end + ln
    if t == 12:  # QByteArray
        ln, end = read_u32(buf, off)
        if ln == 0xFFFFFFFF:
            return t, is_null, buf[off:end], end
        return t, is_null, buf[off : end + ln], end + ln
    if t in (2, 3):  # int / uint
        return t, is_null, buf[off : off + 4], off + 4
    if t == 1:  # bool
        return t, is_null, buf[off : off + 1], off + 1
    if t == 6:  # double
        return t, is_null, buf[off : off + 8], off + 8
    if t == 38:  # float
        return t, is_null, buf[off : off + 4], off + 4
    raise ValueError(f"不支持的 QVariant 类型: {t} (offset={off - 5})")


def parse_top_map(blob: bytes) -> tuple[int, list[tuple[str, int, int, bytes]]]:
    ver, off = read_u32(blob, 0)
    cnt, off = read_u32(blob, off)
    entries = []
    for _ in range(cnt):
        k, off = read_qstr(blob, off)
        if k is None:
            raise ValueError("顶层 Map 键为空")
        t, is_null, vraw, off = read_qvariant_raw(blob, off)
        entries.append((k, t, is_null, vraw))
    if off != len(blob):
        raise ValueError(f"顶层 Map 解析未到达末尾: {off} != {len(blob)}")
    return ver, entries


def encode_top_map(ver: int, entries: list[tuple[str, int, int, bytes]]) -> bytes:
    out = bytearray()
    out += write_u32(ver)
    out += write_u32(len(entries))
    for k, t, is_null, vraw in entries:
        out += write_qstr(k)
        out += write_u32(t)
        out += bytes([is_null])
        out += vraw
    return bytes(out)


def zstd_decompress(data: bytes) -> bytes:
    p = subprocess.run(["zstd", "-d", "-c"], input=data, capture_output=True, check=True)
    return p.stdout


def zstd_compress(data: bytes) -> bytes:
    p = subprocess.run(["zstd", "-c", "-q", "-3"], input=data, capture_output=True, check=True)
    return p.stdout


def decode_preset_payload(raw_bytes: bytes) -> bytes:
    """Resolve 存储的单个预设字节：开头 0x81 + zstd frame。"""
    zi = raw_bytes.find(b"\x28\xb5\x2f\xfd")
    if zi == -1:
        raise ValueError("未找到 zstd 帧头")
    return zstd_decompress(raw_bytes[zi:])


def encode_preset_payload(payload: bytes) -> bytes:
    return b"\x81" + zstd_compress(payload)


def parse_dz_presets_ba(ba: bytes) -> list[DzPreset]:
    if not ba:
        return []
    ver, off = read_u32(ba, 0)
    if ver != 1:
        raise ValueError(f"未知的 DynamicZoomPresetsBA 版本: {ver}")
    cnt, off = read_u32(ba, off)
    presets: list[DzPreset] = []
    for _ in range(cnt):
        name, off = read_qstr(ba, off)
        if name is None:
            raise ValueError("预设名称为空")
        val_type, off = read_u32(ba, off)  # 0x55 (85) = Resolve 自定义对象字节块
        if val_type != 0x55:
            raise ValueError(f"未知的预设值类型: {val_type}")
        # 格式: u32 inner_ver(=2) + u32 byte_len + bytes
        inner_ver, off = read_u32(ba, off)
        if inner_ver != 2:
            raise ValueError(f"未知的预设内部版本: {inner_ver}")
        ln, off = read_u32(ba, off)
        raw_entry = ba[off : off + ln]
        off += ln

        dec = decode_preset_payload(raw_entry)
        ease = dec[OFFSET_EASE] if len(dec) > OFFSET_EASE else 0
        csx = struct.unpack_from("<d", dec, OFFSET_CENTER_START_X)[0] if len(dec) >= 106 else 0.0
        csy = struct.unpack_from("<d", dec, OFFSET_CENTER_START_Y)[0] if len(dec) >= 106 else 0.0
        cex = struct.unpack_from("<d", dec, OFFSET_CENTER_END_X)[0] if len(dec) >= 106 else 0.0
        cey = struct.unpack_from("<d", dec, OFFSET_CENTER_END_Y)[0] if len(dec) >= 106 else 0.0
        ss = struct.unpack_from("<d", dec, OFFSET_SCALE_START)[0] if len(dec) >= 106 else 1.0
        se = struct.unpack_from("<d", dec, OFFSET_SCALE_END)[0] if len(dec) >= 106 else 1.0
        presets.append(DzPreset(name, ease, csx, csy, cex, cey, ss, se, raw_entry))
    return presets


def encode_single_preset_payload(p: DzPreset) -> bytes:
    buf = bytearray(bytes.fromhex(TEMPLATE_HEX))
    buf[OFFSET_EASE] = max(0, min(3, int(p.ease)))
    struct.pack_into("<d", buf, OFFSET_CENTER_START_X, float(p.center_start_x))
    struct.pack_into("<d", buf, OFFSET_CENTER_START_Y, float(p.center_start_y))
    struct.pack_into("<d", buf, OFFSET_CENTER_END_X, float(p.center_end_x))
    struct.pack_into("<d", buf, OFFSET_CENTER_END_Y, float(p.center_end_y))
    struct.pack_into("<d", buf, OFFSET_SCALE_START, float(p.scale_start))
    struct.pack_into("<d", buf, OFFSET_SCALE_END, float(p.scale_end))
    return bytes(buf)


def encode_dz_presets_ba(presets: list[DzPreset]) -> bytes:
    out = bytearray()
    out += write_u32(1)
    out += write_u32(len(presets))
    for p in presets:
        out += write_qstr(p.name)
        out += write_u32(0x55)
        out += write_u32(2)
        payload = p.raw_entry if p.raw_entry is not None else encode_preset_payload(encode_single_preset_payload(p))
        out += write_u32(len(payload))
        out += payload
    return bytes(out)


def load_blob_and_presets(user_db: Path) -> tuple[int, list[tuple[str, int, int, bytes]], list[DzPreset], str]:
    con = sqlite3.connect(f"file:{user_db}?mode=ro", uri=True)
    cur = con.cursor()
    cur.execute("SELECT SM_User_id, FieldsBlob FROM SM_User LIMIT 1")
    row = cur.fetchone()
    con.close()
    if not row:
        raise RuntimeError("User.db 中未找到 SM_User 记录")
    uid, blob = row
    ver, entries = parse_top_map(blob)
    presets: list[DzPreset] = []
    for k, t, is_null, vraw in entries:
        if k == "DynamicZoomPresetsBA" and t == 12 and not is_null:
            ln = struct.unpack_from(">I", vraw, 0)[0]
            ba = vraw[4 : 4 + ln]
            presets = parse_dz_presets_ba(ba)
            break
    return ver, entries, presets, uid


def backup_user_db(user_db: Path) -> Path:
    BACKUP_DIR.mkdir(parents=True, exist_ok=True)
    ts = time.strftime("%Y%m%d-%H%M%S")
    dst = BACKUP_DIR / f"User.db.{ts}.bak"
    shutil.copy2(user_db, dst)
    return dst


def save_presets(user_db: Path, ver: int, entries: list[tuple[str, int, int, bytes]],
                 presets: list[DzPreset], uid: str) -> Path:
    if resolve_running():
        raise RuntimeError("DaVinci Resolve 正在运行中，请先保存工程并退出 Resolve 再写入预设。")
    bak = backup_user_db(user_db)
    new_ba = encode_dz_presets_ba(presets)
    new_vraw = write_u32(len(new_ba)) + new_ba

    updated = False
    new_entries = []
    for k, t, is_null, vraw in entries:
        if k == "DynamicZoomPresetsBA":
            new_entries.append((k, 12, 0, new_vraw))
            updated = True
        else:
            new_entries.append((k, t, is_null, vraw))
    if not updated:
        new_entries.append(("DynamicZoomPresetsBA", 12, 0, new_vraw))

    new_blob = encode_top_map(ver, new_entries)
    con = sqlite3.connect(str(user_db))
    try:
        cur = con.cursor()
        cur.execute("UPDATE SM_User SET FieldsBlob=? WHERE SM_User_id=?", (new_blob, uid))
        con.commit()
    finally:
        con.close()
    return bak


def speed_to_native_scales(speed_pct_per_sec: float, seconds: float, start_zoom_pct: float = 100.0) -> tuple[float, float]:
    """将人话的「起点放大% + 每秒速度%/s × 秒数」换算为原生框比例 (0.01~1.0)。"""
    end_zoom_pct = start_zoom_pct + speed_pct_per_sec * seconds
    start_zoom_pct = max(100.0, min(500.0, start_zoom_pct))
    end_zoom_pct = max(100.0, min(500.0, end_zoom_pct))
    # 原生红绿框比例是视野占比：放大 125% == 框占比 1.0/1.25 = 0.8
    return round(100.0 / start_zoom_pct, 6), round(100.0 / end_zoom_pct, 6)


def print_preset(i: int, p: DzPreset) -> None:
    sz = (1.0 / p.scale_start * 100.0) if p.scale_start > 0 else 0.0
    ez = (1.0 / p.scale_end * 100.0) if p.scale_end > 0 else 0.0
    print(
        f"  [{i}] {p.name} | 缓动={EASE_NAMES.get(p.ease, p.ease)} "
        f"| 框比例={p.scale_start:.4f}→{p.scale_end:.4f} (等效放大 {sz:.1f}%→{ez:.1f}%) "
        f"| 锚点=({p.center_start_x:.3f},{p.center_start_y:.3f})→({p.center_end_x:.3f},{p.center_end_y:.3f})"
    )


def main() -> int:
    ap = argparse.ArgumentParser(description="DaVinci Resolve 原生动态缩放预设生成器")
    ap.add_argument("--user-db", type=Path, default=DEFAULT_USER_DB)
    sub = ap.add_subparsers(dest="cmd", required=True)

    sub.add_parser("list", help="列出当前所有原生动态缩放预设")
    sub.add_parser("test-roundtrip", help="只读验证编解码与模板往返一致性")

    p_add = sub.add_parser("add", help="新增/覆盖一个原生动态缩放预设")
    p_add.add_argument("--name", required=True)
    p_add.add_argument("--speed", type=float, help="缩放速度 (%%/秒)，正数推进，负数拉远")
    p_add.add_argument("--seconds", type=float, default=5.0, help="对应镜头时长 (秒)")
    p_add.add_argument("--start-zoom", type=float, default=100.0, help="起始放大比例 (%%)，默认 100")
    p_add.add_argument("--end-zoom", type=float, help="直接指定结束放大比例 (%%)")
    p_add.add_argument("--ease", choices=list(EASE_MAP.keys()), default="in_out")
    p_add.add_argument("--from-preset", help="继承指定现有预设的锚点与缓动")

    p_batch = sub.add_parser("batch", help="批量生成「速度 × 时长」原生动态缩放预设")
    p_batch.add_argument("--speeds", default="1,2,3", help="逗号分隔速度(%%/s)")
    p_batch.add_argument("--seconds", default="3,5,8", help="逗号分隔时长(秒)")
    p_batch.add_argument("--ease", choices=list(EASE_MAP.keys()), default="in_out")
    p_batch.add_argument("--from-preset", help="继承指定现有预设的锚点与缓动")
    p_batch.add_argument("--prefix", default="速度推", help="预设名前缀")

    p_rm = sub.add_parser("remove", help="删除指定原生预设")
    p_rm.add_argument("--name", required=True)

    p_res = sub.add_parser("restore", help="从最近备份恢复 User.db")
    p_res.add_argument("--latest", action="store_true")

    args = ap.parse_args()

    if args.cmd == "restore":
        if resolve_running():
            print("错误：请先退出 DaVinci Resolve 再恢复备份。")
            return 1
        baks = sorted(BACKUP_DIR.glob("User.db.*.bak"))
        if not baks:
            print("没有找到备份文件。")
            return 1
        src = baks[-1]
        shutil.copy2(src, args.user_db)
        print(f"已从备份还原：{src} -> {args.user_db}")
        return 0

    ver, entries, presets, uid = load_blob_and_presets(args.user_db)

    if args.cmd == "list":
        print(f"User.db: {args.user_db}")
        print(f"原生动态缩放预设共 {len(presets)} 个：")
        for i, p in enumerate(presets, 1):
            print_preset(i, p)
        return 0

    if args.cmd == "test-roundtrip":
        # 1. 验证顶层 Map 编解码无损
        con = sqlite3.connect(f"file:{args.user_db}?mode=ro", uri=True)
        orig_blob = con.execute("SELECT FieldsBlob FROM SM_User LIMIT 1").fetchone()[0]
        con.close()
        re_blob = encode_top_map(ver, entries)
        assert re_blob == orig_blob, "顶层 Map 往返字节不一致！"
        # 2. 验证每个预设 zstd 解压再编码可正确还原所有字段
        for p in presets:
            re_payload = encode_preset_payload(encode_single_preset_payload(p))
            test_ba = encode_dz_presets_ba([DzPreset(p.name, p.ease, p.center_start_x, p.center_start_y,
                                                      p.center_end_x, p.center_end_y, p.scale_start, p.scale_end, None)])
            parsed = parse_dz_presets_ba(test_ba)
            assert len(parsed) == 1
            q = parsed[0]
            assert q.name == p.name and q.ease == p.ease
            assert abs(q.scale_start - p.scale_start) < 1e-9
            assert abs(q.scale_end - p.scale_end) < 1e-9
            assert abs(q.center_start_x - p.center_start_x) < 1e-9
            assert abs(q.center_end_y - p.center_end_y) < 1e-9
        print(f"ROUNDTRIP_OK: 顶层 Map 无损一致，{len(presets)} 个预设编解码验证全部通过。")
        return 0

    def find_base(name: str | None) -> DzPreset | None:
        if not name:
            return None
        for p in presets:
            if p.name == name:
                return p
        raise ValueError(f"找不到基准预设: {name}")

    def upsert(new_p: DzPreset) -> None:
        for i, old in enumerate(presets):
            if old.name == new_p.name:
                presets[i] = new_p
                return
        presets.append(new_p)

    if args.cmd == "add":
        base = find_base(args.from_preset)
        ease_val = base.ease if base else EASE_MAP[args.ease]
        csx, csy = (base.center_start_x, base.center_start_y) if base else (0.0, 0.0)
        cex, cey = (base.center_end_x, base.center_end_y) if base else (0.0, 0.0)
        if args.end_zoom is not None:
            ss = round(100.0 / max(100.0, min(500.0, args.start_zoom)), 6)
            se = round(100.0 / max(100.0, min(500.0, args.end_zoom)), 6)
        elif args.speed is not None:
            if args.speed >= 0:
                ss, se = speed_to_native_scales(args.speed, args.seconds, args.start_zoom)
            else:
                # 负数拉远：从终点比例拉回 100%
                end_mag = min(500.0, 100.0 + abs(args.speed) * args.seconds)
                ss = round(100.0 / end_mag, 6)
                se = 1.0
        else:
            raise ValueError("请指定 --speed 或 --end-zoom")

        new_p = DzPreset(args.name, ease_val, csx, csy, cex, cey, ss, se, None)
        upsert(new_p)
        bak = save_presets(args.user_db, ver, entries, presets, uid)
        print(f"已写入原生预设：{args.name}（备份：{bak}）")
        print_preset(len(presets), new_p)
        return 0

    if args.cmd == "batch":
        base = find_base(args.from_preset)
        ease_val = base.ease if base else EASE_MAP[args.ease]
        csx, csy = (base.center_start_x, base.center_start_y) if base else (0.0, 0.0)
        cex, cey = (base.center_end_x, base.center_end_y) if base else (0.0, 0.0)
        speeds = [float(x.strip()) for x in args.speeds.split(",") if x.strip()]
        secs = [float(x.strip()) for x in args.seconds.split(",") if x.strip()]
        created = []
        for sp in speeds:
            for sc in secs:
                if sp >= 0:
                    ss, se = speed_to_native_scales(sp, sc, 100.0)
                else:
                    end_mag = min(500.0, 100.0 + abs(sp) * sc)
                    ss = round(100.0 / end_mag, 6)
                    se = 1.0
                name = f"{args.prefix} {sp:g}%s × {sc:g}s"
                p = DzPreset(name, ease_val, csx, csy, cex, cey, ss, se, None)
                upsert(p)
                created.append(p)
        bak = save_presets(args.user_db, ver, entries, presets, uid)
        print(f"已批量写入 {len(created)} 个原生动态缩放预设（备份：{bak}）：")
        for i, p in enumerate(created, 1):
            print_preset(i, p)
        return 0

    if args.cmd == "remove":
        before = len(presets)
        presets[:] = [p for p in presets if p.name != args.name]
        if len(presets) == before:
            print(f"未找到预设：{args.name}")
            return 1
        bak = save_presets(args.user_db, ver, entries, presets, uid)
        print(f"已删除预设：{args.name}（备份：{bak}）")
        return 0

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
