#!/usr/bin/env python3
"""Build the unified SoundLink preview package (3 official templates) for Resolve 21.2 verification."""

from __future__ import annotations

import json
import math
import random
import re
import shutil
import struct
import subprocess
import wave
import zipfile
from pathlib import Path

from fusion_author_metadata import emit_author_comments_input, emit_author_user_control, quote


ROOT = Path(__file__).resolve().parents[1]
V228_DRFX = Path(
    "/Users/hentaisparkguy/Documents/ResolveFusionTemplate/交付/"
    "ResolveFusionTemplates-V2.28-纯中文命名/"
    "Templates-汉化版V2.28(纯中文）-基于达芬奇21.2.drfx"
)
V3_DIGITAL_GLITCH_DIR = Path(
    "/Users/hentaisparkguy/Documents/ResolveFusionTemplate/交付/"
    "ResolveFusionTemplates-V3-标题动画第一轮修改-修正05/"
    "标题模板/Edit/Titles/ Fusion标题/动画标题"
)
FILMSTRIP_AUDIO_DIR = ROOT / "resolve_template_localization/custom/FilmStripSFX/V001/Resources/Audio"

VERSION_DIR = ROOT / "resolve_template_localization/custom/SoundLink/V001"
RESOURCE_DIR = VERSION_DIR / "Resources"
SCRIPT_DIR = RESOURCE_DIR / "Scripts"
AUDIO_DIR = RESOURCE_DIR / "Audio"
ENGINE_PATH = SCRIPT_DIR / "FSC_SoundLinkEngine.lua"

DIST_DIR = ROOT / "dist/FSC_音效联动预览测试包_V001"
DIST_DRFX = ROOT / "dist/FSC_音效联动预览测试包_V001.drfx"

TARGET_SOURCE_PEAK_DBFS = -3.0
TARGET_TIMELINE_VOLUME_DB = -12  # -3.0 dBFS source + (-12 dB) gain = -15.0 dBFS peak
SAMPLE_RATE = 48_000
CONTROL_PAGE = "音效联动"


def _skip_string(text: str, idx: int) -> int:
    quote_char = text[idx]
    idx += 1
    while idx < len(text):
        ch = text[idx]
        if ch == "\\":
            idx += 2
        elif ch == quote_char:
            return idx + 1
        else:
            idx += 1
    return idx


def _skip_long_bracket(text: str, idx: int) -> int | None:
    if text[idx] != "[":
        return None
    eq_end = idx + 1
    while eq_end < len(text) and text[eq_end] == "=":
        eq_end += 1
    if eq_end >= len(text) or text[eq_end] != "[":
        return None
    closing = "]" + ("=" * (eq_end - idx - 1)) + "]"
    end = text.find(closing, eq_end + 1)
    return len(text) if end < 0 else end + len(closing)


def find_matching_brace(text: str, open_idx: int) -> int:
    if text[open_idx] != "{":
        raise ValueError("expected '{'")
    depth = 0
    idx = open_idx
    length = len(text)
    while idx < length:
        ch = text[idx]
        if ch in ('"', "'"):
            idx = _skip_string(text, idx)
            continue
        if ch == "-" and idx + 1 < length and text[idx + 1] == "-":
            if idx + 2 < length and text[idx + 2] == "[":
                lb = _skip_long_bracket(text, idx + 2)
                if lb is not None:
                    idx = lb
                    continue
            nl = text.find("\n", idx + 2)
            idx = length if nl < 0 else nl + 1
            continue
        if ch == "[":
            lb = _skip_long_bracket(text, idx)
            if lb is not None:
                idx = lb
                continue
        if ch == "{":
            depth += 1
        elif ch == "}":
            depth -= 1
            if depth == 0:
                return idx
        idx += 1
    raise ValueError("unbalanced braces in Lua table")


def find_top_level_key(text: str, start_brace: int, end_brace: int, key_pattern: str) -> tuple[int, int] | None:
    """Find a direct child `key = ... { ... }` inside a Lua table at depth 1."""
    depth = 0
    idx = start_brace
    regex = re.compile(key_pattern)
    while idx <= end_brace:
        ch = text[idx]
        if ch in ('"', "'"):
            idx = _skip_string(text, idx)
            continue
        if ch == "-" and idx + 1 <= end_brace and text[idx + 1] == "-":
            nl = text.find("\n", idx + 2)
            idx = end_brace + 1 if nl < 0 else nl + 1
            continue
        if ch == "[":
            lb = _skip_long_bracket(text, idx)
            if lb is not None:
                idx = lb
                continue
        if ch == "{":
            depth += 1
            idx += 1
            continue
        if ch == "}":
            depth -= 1
            idx += 1
            continue
        if depth == 1:
            m = regex.match(text, idx)
            if m:
                brace_open = m.end() - 1
                brace_close = find_matching_brace(text, brace_open)
                return m.start(), brace_close
        idx += 1
    return None


def inject_group_controls(
    setting_text: str,
    *,
    inputs_entries: list[str],
    user_controls_entries: list[str],
    semver: str = "1.0.0",
    iteration: str = "V001",
) -> str:
    outer_match = re.search(r"GroupOperator\s*\{", setting_text)
    if not outer_match:
        raise RuntimeError("outer GroupOperator not found")
    group_open = outer_match.end() - 1
    group_close = find_matching_brace(setting_text, group_open)

    # Replace top-level Comments or insert cleanly inside outer Inputs.
    inputs_span = find_top_level_key(setting_text, group_open, group_close, r"Inputs\s*=\s*ordered\s*\(\s*\)\s*\{")
    if not inputs_span:
        raise RuntimeError("outer GroupOperator Inputs not found")
    inputs_open = setting_text.find("{", inputs_span[0])
    inputs_close = inputs_span[1]
    inputs_block = setting_text[inputs_open + 1 : inputs_close]
    comments_re = re.compile(r"\n?\s*Comments\s*=\s*Input\s*\{.*?\},\s*", re.DOTALL)
    inputs_block_clean = comments_re.sub("\n", inputs_block, count=1)

    new_comments = emit_author_comments_input(indent="\t\t\t\t", semver=semver, iteration=iteration)
    injected_inputs = "\n" + new_comments + "\n" + "\n".join(inputs_entries) + inputs_block_clean
    setting_text = setting_text[: inputs_open + 1] + injected_inputs + setting_text[inputs_close:]

    # Re-locate outer GroupOperator bounds after Inputs modification.
    outer_match = re.search(r"GroupOperator\s*\{", setting_text)
    assert outer_match is not None
    group_open = outer_match.end() - 1
    group_close = find_matching_brace(setting_text, group_open)

    uc_span = find_top_level_key(setting_text, group_open, group_close, r"UserControls\s*=\s*ordered\s*\(\s*\)\s*\{")
    author_ctrl = emit_author_user_control(indent="\t\t\t\t")
    all_controls = "\n".join([author_ctrl, *user_controls_entries])

    if uc_span:
        uc_open = setting_text.find("{", uc_span[0])
        uc_close = uc_span[1]
        existing_uc = setting_text[uc_open + 1 : uc_close].rstrip()
        if existing_uc and not existing_uc.endswith(","):
            existing_uc += ","
        replacement = existing_uc + "\n" + all_controls + "\n\t\t\t"
        setting_text = setting_text[: uc_open + 1] + replacement + setting_text[uc_close:]
    else:
        before_close = setting_text[:group_close].rstrip()
        if not before_close.endswith(","):
            before_close += ","
        uc_block = f"\n\t\t\tUserControls = ordered() {{\n{all_controls}\n\t\t\t}},\n\t\t"
        setting_text = before_close + uc_block + setting_text[group_close:]

    if setting_text.count("{") != setting_text.count("}"):
        raise RuntimeError("injected setting has unbalanced braces")
    return setting_text


def normalize_wav_to_48k_peak(src: Path, dst: Path, target_peak_dbfs: float = TARGET_SOURCE_PEAK_DBFS) -> dict[str, float | int]:
    """Convert any WAV to 48 kHz 16-bit stereo and normalize sample peak to target_peak_dbfs."""
    dst.parent.mkdir(parents=True, exist_ok=True)
    tmp = dst.with_suffix(".tmp.wav")
    subprocess.run(
        [
            "ffmpeg", "-y", "-v", "error", "-i", str(src),
            "-ar", str(SAMPLE_RATE), "-ac", "2", "-sample_fmt", "s16",
            str(tmp),
        ],
        check=True,
    )
    with wave.open(str(tmp), "rb") as w:
        ch, sw, sr, nf = w.getnchannels(), w.getsampwidth(), w.getframerate(), w.getnframes()
        raw = w.readframes(nf)
    tmp.unlink()
    if ch != 2 or sw != 2 or sr != SAMPLE_RATE:
        raise RuntimeError(f"unexpected converted wav format: {ch}ch {sw*8}bit {sr}Hz")
    samples = list(struct.unpack(f"<{len(raw) // 2}h", raw))
    peak = max((abs(s) for s in samples), default=0)
    if peak == 0:
        raise RuntimeError(f"silent audio asset: {src}")
    target_linear = 10.0 ** (target_peak_dbfs / 20.0)
    scale = (target_linear * 32767.0) / peak
    scaled = [max(-32767, min(32767, int(round(s * scale)))) for s in samples]
    with wave.open(str(dst), "wb") as out:
        out.setnchannels(2)
        out.setsampwidth(2)
        out.setframerate(SAMPLE_RATE)
        out.writeframes(struct.pack(f"<{len(scaled)}h", *scaled))
    return wav_stats(dst)


def write_pcm_normalized(dst: Path, stereo_floats: list[tuple[float, float]], target_peak_dbfs: float = TARGET_SOURCE_PEAK_DBFS) -> dict[str, float | int]:
    dst.parent.mkdir(parents=True, exist_ok=True)
    peak = max((max(abs(l), abs(r)) for l, r in stereo_floats), default=0.0)
    if peak <= 0.0:
        raise RuntimeError("generated silent audio")
    target_linear = 10.0 ** (target_peak_dbfs / 20.0)
    scale = (target_linear * 32767.0) / peak
    frames = bytearray()
    for l, r in stereo_floats:
        li = max(-32767, min(32767, int(round(l * scale))))
        ri = max(-32767, min(32767, int(round(r * scale))))
        frames.extend(struct.pack("<hh", li, ri))
    with wave.open(str(dst), "wb") as out:
        out.setnchannels(2)
        out.setsampwidth(2)
        out.setframerate(SAMPLE_RATE)
        out.writeframes(frames)
    return wav_stats(dst)


def generate_crash_zoom_variants(out_dir: Path) -> dict[str, dict[str, float | int]]:
    """Synthesize 3 clean stereo 48 kHz whoosh-impact preview WAVs normalized to -3 dBFS."""
    specs = [
        ("CrashZoom_Light.wav", 0.56, 480.0, 0.35, 101),
        ("CrashZoom_Medium.wav", 0.68, 620.0, 0.55, 202),
        ("CrashZoom_Heavy.wav", 0.82, 340.0, 0.85, 303),
    ]
    stats = {}
    for name, duration, hit_freq, punch, seed in specs:
        rng = random.Random(seed)
        total = round(SAMPLE_RATE * duration)
        hit_t = duration * 0.45
        lp = 0.0
        buf: list[tuple[float, float]] = []
        for i in range(total):
            t = i / SAMPLE_RATE
            whoosh_env = math.sin(math.pi * min(1.0, t / duration)) ** 1.7
            lp = lp * 0.82 + rng.uniform(-1.0, 1.0) * 0.18
            whoosh = lp * whoosh_env * 0.42
            dt = t - hit_t
            if dt >= 0:
                sub = math.sin(2.0 * math.pi * (85.0 + 45.0 * math.exp(-dt * 24.0)) * dt) * math.exp(-dt * 14.0) * punch
                snap = math.sin(2.0 * math.pi * hit_freq * dt) * math.exp(-dt * 28.0) * (0.45 * punch)
                hit = sub + snap
            else:
                # Subtle reverse suction leading into hit
                lead = math.exp((dt) * 10.0) * 0.22 * punch
                hit = lp * lead
            val = whoosh + hit
            buf.append((val, val))
        stats[name] = write_pcm_normalized(out_dir / name, buf)
    return stats


def generate_glitch_title_sfx(out_dir: Path) -> dict[str, dict[str, float | int]]:
    """Synthesize clean stereo 48 kHz digital glitch in/out preview WAVs normalized to -3 dBFS."""
    specs = [
        ("DigitalGlitch_In.wav", 0.42, 1180.0, 404),
        ("DigitalGlitch_Out.wav", 0.36, 940.0, 505),
    ]
    stats = {}
    for name, duration, base_freq, seed in specs:
        rng = random.Random(seed)
        total = round(SAMPLE_RATE * duration)
        buf: list[tuple[float, float]] = []
        burst = 0.0
        hold_l, hold_r = 0.0, 0.0
        for i in range(total):
            t = i / SAMPLE_RATE
            if i % 160 == 0:
                burst = 1.0 if rng.random() < 0.58 else 0.18
                hold_l = rng.uniform(-0.7, 0.7)
                hold_r = rng.uniform(-0.7, 0.7)
            env = math.exp(-t * 6.5) * math.sin(math.pi * min(1.0, t / duration)) ** 0.45
            tone = math.sin(2.0 * math.pi * base_freq * t) * 0.35 + math.sin(2.0 * math.pi * (base_freq * 1.49) * t) * 0.22
            l = (tone * 0.55 + hold_l * 0.45) * burst * env
            r = (tone * 0.55 + hold_r * 0.45) * burst * env
            buf.append((l, r))
        stats[name] = write_pcm_normalized(out_dir / name, buf)
    return stats


def wav_stats(path: Path) -> dict[str, float | int]:
    with wave.open(str(path), "rb") as w:
        ch, sw, sr, nf = w.getnchannels(), w.getsampwidth(), w.getframerate(), w.getnframes()
        raw = w.readframes(nf)
    samples = struct.unpack(f"<{len(raw) // 2}h", raw)
    peak = max((abs(s) for s in samples), default=0) / 32767.0
    rms = math.sqrt(sum((s / 32767.0) ** 2 for s in samples) / max(1, len(samples)))
    return {
        "channels": ch,
        "sampleRate": sr,
        "bits": sw * 8,
        "frames": nf,
        "durationSeconds": round(nf / sr, 4),
        "sourcePeakDbfs": round(20.0 * math.log10(peak), 2) if peak > 0 else -999.0,
        "timelinePeakDbfsAtMinus12dB": round((20.0 * math.log10(peak)) + TARGET_TIMELINE_VOLUME_DB, 2) if peak > 0 else -999.0,
        "sourceRmsDbfs": round(20.0 * math.log10(rms), 2) if rms > 0 else -999.0,
    }


def runner_lua(
    *,
    action: str,
    effect_id: str,
    short_id: str,
    mode: str,
    host_type: str,
    fallback_category: str,
    audio_rel_paths: list[str],
    extra_opts: dict[str, object] | None = None,
) -> str:
    package_name = DIST_DRFX.name
    engine_rel = "Edit/Transitions/Resources/FSC_SoundLink/Scripts/FSC_SoundLinkEngine.lua"
    fallback_engine_rel = f"Edit/{fallback_category}/Resources/FSC_SoundLink/Scripts/FSC_SoundLinkEngine.lua"
    audio_rels = [f"Edit/Transitions/Resources/FSC_SoundLink/Audio/{rel}" for rel in audio_rel_paths]

    def lua_str_list(values: list[str]) -> str:
        return "{" + ",".join(quote(v) for v in values) + "}"

    extra_kv = ""
    if extra_opts:
        parts = []
        for k, v in extra_opts.items():
            if isinstance(v, bool):
                parts.append(f"{k}={'true' if v else 'false'}")
            elif isinstance(v, (int, float)):
                parts.append(f"{k}={v}")
            else:
                parts.append(f"{k}={quote(str(v))}")
        extra_kv = "," + ",".join(parts)

    return (
        "local mapper=comp and comp:GetApp() or nil\n"
        "local sep=package.config:sub(1,1)\n"
        "local function fail(msg)\n"
        "  local t='失败：'..tostring(msg)\n"
        "  if tool then pcall(function() tool:SetInput('SoundLinkStatus',t) end) end\n"
        "  print('[FSC 音效联动] '..t)\n"
        "end\n"
        "local function fileExists(p)\n"
        "  if not p or p=='' then return false end\n"
        "  local f=io.open(p,'rb')\n"
        "  if f then f:close(); return true end\n"
        "  return false\n"
        "end\n"
        "local function trimSep(p)\n"
        "  return tostring(p or ''):gsub('[/\\\\]+$','')\n"
        "end\n"
        "local function splitPaths(raw)\n"
        "  local list={}\n"
        "  for seg in tostring(raw or ''):gmatch('[^;]+') do\n"
        "    local s=trimSep(seg)\n"
        "    if s~='' then table.insert(list,s) end\n"
        "  end\n"
        "  return list\n"
        "end\n"
        "local function mapOne(v)\n"
        "  if not mapper or not mapper.MapPath then return nil end\n"
        "  local ok,p=pcall(function() return mapper:MapPath(v) end)\n"
        "  if not ok or not p or p=='' or p==v then return nil end\n"
        "  return p\n"
        "end\n"
        "local function resolveRel(base,rel)\n"
        "  local p=trimSep(base)..'/'..rel\n"
        "  if sep=='\\\\' then p=p:gsub('/','\\\\') end\n"
        "  return p\n"
        "end\n"
        "local function findCacheBase()\n"
        "  local fdir=mapOne('Fusion:/')\n"
        "  if fdir then\n"
        "    local first=splitPaths(fdir)[1]\n"
        "    if first then return resolveRel(first,'SoundLinkCache/V001') end\n"
        "  end\n"
        "  local home=os.getenv('HOME')\n"
        "  if sep=='/' and home then\n"
        "    return home..'/Library/Application Support/Blackmagic Design/DaVinci Resolve/Fusion/SoundLinkCache/V001'\n"
        "  end\n"
        "  local appdata=os.getenv('APPDATA')\n"
        "  if sep=='\\\\' and appdata then\n"
        "    return appdata..'\\\\Blackmagic Design\\\\DaVinci Resolve\\\\Support\\\\Fusion\\\\SoundLinkCache\\\\V001'\n"
        "  end\n"
        "  return nil\n"
        "end\n"
        "local function findDrfx()\n"
        "  local dirs={}\n"
        "  for _,d in ipairs(splitPaths(mapOne('Templates:/'))) do table.insert(dirs,d) end\n"
        "  local home=os.getenv('HOME')\n"
        "  if sep=='/' and home then table.insert(dirs,home..'/Library/Application Support/Blackmagic Design/DaVinci Resolve/Fusion/Templates') end\n"
        "  local appdata=os.getenv('APPDATA')\n"
        "  if sep=='\\\\' and appdata then table.insert(dirs,appdata..'\\\\Blackmagic Design\\\\DaVinci Resolve\\\\Support\\\\Fusion\\\\Templates') end\n"
        "  for _,dir in ipairs(dirs) do\n"
        f"    local cand=resolveRel(dir,{quote(package_name)})\n"
        "    if fileExists(cand) then return cand end\n"
        "    if bmd and bmd.readdir then\n"
        "      local ok,entries=pcall(function() return bmd.readdir(resolveRel(dir,'*.drfx')) end)\n"
        "      if ok and type(entries)=='table' then\n"
        "        for _,e in ipairs(entries) do\n"
        "          local n=type(e)=='table' and e.Name or nil\n"
        "          if n and (n:find('音效联动',1,true) or n:find('SoundLink',1,true) or n:find('Templates',1,true)) then\n"
        "            local p=resolveRel(dir,n)\n"
        "            if fileExists(p) then return p end\n"
        "          end\n"
        "        end\n"
        "      end\n"
        "    end\n"
        "  end\n"
        "  return nil\n"
        "end\n"
        "local function shQuote(s) return '\"'..tostring(s):gsub('\"','\\\\\"')..'\"' end\n"
        "local function ensureExtracted(cacheBase)\n"
        "  if not cacheBase then return false end\n"
        f"  local marker=resolveRel(cacheBase,{quote(engine_rel)})\n"
        "  if fileExists(marker) then return true end\n"
        "  local drfx=findDrfx()\n"
        "  if not drfx then return false end\n"
        "  if tool then pcall(function() tool:SetInput('SoundLinkStatus','正在初始化内置音效资源...') end) end\n"
        "  if sep=='/' then\n"
        "    os.execute('mkdir -p '..shQuote(cacheBase)..' && unzip -oq '..shQuote(drfx)..' \"Edit/*/Resources/FSC_SoundLink/*\" -d '..shQuote(cacheBase))\n"
        "  else\n"
        "    os.execute('if not exist '..shQuote(cacheBase)..' mkdir '..shQuote(cacheBase)..' & tar -xf '..shQuote(drfx)..' -C '..shQuote(cacheBase)..' \"Edit/Transitions/Resources/FSC_SoundLink\" \"Edit/Titles/Resources/FSC_SoundLink\"')\n"
        "  end\n"
        "  return fileExists(marker)\n"
        "end\n"
        "local cacheBase=findCacheBase()\n"
        "local engPath=nil\n"
        f"for _,ref in ipairs({{'Templates:/'..{quote(engine_rel)},'Templates:/'..{quote(fallback_engine_rel)}}}) do\n"
        "  local p=mapOne(ref)\n"
        "  if fileExists(p) then engPath=p; break end\n"
        "end\n"
        "if not engPath and ensureExtracted(cacheBase) then\n"
        f"  engPath=resolveRel(cacheBase,{quote(engine_rel)})\n"
        "end\n"
        "if not engPath or not fileExists(engPath) then\n"
        "  fail('找不到共享引擎（Templates:/ 映射：'..tostring(mapOne('Templates:/'))..'；缓存：'..tostring(cacheBase)..'）')\n"
        "  return\n"
        "end\n"
        "print('[FSC 音效联动] 引擎已定位：'..tostring(engPath))\n"
        f"local audioRels={lua_str_list(audio_rels)}\n"
        "local resolvedRes={}\n"
        "for i,rel in ipairs(audioRels) do\n"
        "  local p=mapOne('Templates:/'..rel)\n"
        "  if not fileExists(p) and cacheBase then p=resolveRel(cacheBase,rel) end\n"
        "  resolvedRes[i]=p\n"
        "end\n"
        "local ok,mod=pcall(dofile,engPath)\n"
        "if not ok or not mod then fail('引擎加载失败：'..tostring(mod)); return end\n"
        f"mod.run({{action={quote(action)},effectId={quote(effect_id)},shortId={quote(short_id)},"
        f"mode={quote(mode)},hostType={quote(host_type)},volumeDb={TARGET_TIMELINE_VOLUME_DB},"
        f"tool=tool,comp=comp,resources=resolvedRes{extra_kv}}})"
    )


def track_and_action_controls(
    *,
    effect_id: str,
    short_id: str,
    mode: str,
    host_type: str,
    fallback_category: str,
    audio_rel_paths: list[str],
    add_label: str,
    resync_label: str,
    delete_label: str,
    extra_opts: dict[str, object] | None = None,
) -> list[str]:
    def btn(ctrl_id: str, label: str, action: str) -> str:
        script = runner_lua(
            action=action,
            effect_id=effect_id,
            short_id=short_id,
            mode=mode,
            host_type=host_type,
            fallback_category=fallback_category,
            audio_rel_paths=audio_rel_paths,
            extra_opts=extra_opts,
        )
        return (
            f"\t\t\t\t{ctrl_id} = {{\n"
            f"\t\t\t\t\tLINKS_Name = {quote(label)},\n"
            "\t\t\t\t\tLINKID_DataType = \"Number\",\n"
            "\t\t\t\t\tINPID_InputControl = \"ButtonControl\",\n"
            "\t\t\t\t\tINP_External = false,\n"
            f"\t\t\t\t\tBTNCS_Execute = {quote(script)},\n"
            f"\t\t\t\t\tICS_ControlPage = {quote(CONTROL_PAGE)},\n"
            "\t\t\t\t},"
        )

    return [
        (
            "\t\t\t\tSoundLinkTrackMode = {\n"
            "\t\t\t\t\t{ CCS_AddString = \"添加到空轨道\" },\n"
            "\t\t\t\t\t{ CCS_AddString = \"指定轨道\" },\n"
            "\t\t\t\t\tLINKS_Name = \"音轨策略\",\n"
            "\t\t\t\t\tLINKID_DataType = \"Number\",\n"
            "\t\t\t\t\tINPID_InputControl = \"ComboControl\",\n"
            "\t\t\t\t\tINP_Integer = true,\n"
            "\t\t\t\t\tINP_MinAllowed = 0,\n"
            "\t\t\t\t\tINP_MaxAllowed = 1,\n"
            "\t\t\t\t\tINP_Default = 0,\n"
            "\t\t\t\t\tINP_External = false,\n"
            f"\t\t\t\t\tICS_ControlPage = {quote(CONTROL_PAGE)},\n"
            "\t\t\t\t},"
        ),
        (
            "\t\t\t\tSoundLinkTrackIndex = {\n"
            "\t\t\t\t\tLINKS_Name = \"起始 / 指定音轨\",\n"
            "\t\t\t\t\tLINKID_DataType = \"Number\",\n"
            "\t\t\t\t\tINPID_InputControl = \"SliderControl\",\n"
            "\t\t\t\t\tINP_Integer = true,\n"
            "\t\t\t\t\tINP_Default = 1,\n"
            "\t\t\t\t\tINP_MinScale = 1,\n"
            "\t\t\t\t\tINP_MaxScale = 8,\n"
            "\t\t\t\t\tINP_MinAllowed = 1,\n"
            "\t\t\t\t\tINP_MaxAllowed = 999,\n"
            "\t\t\t\t\tINP_External = false,\n"
            f"\t\t\t\t\tICS_ControlPage = {quote(CONTROL_PAGE)},\n"
            "\t\t\t\t},"
        ),
        btn("SoundLinkAdd", add_label, "add"),
        btn("SoundLinkResync", resync_label, "resync"),
        btn("SoundLinkDelete", delete_label, "delete"),
        (
            "\t\t\t\tSoundLinkStatus = {\n"
            "\t\t\t\t\tLINKS_Name = \"联动状态\",\n"
            "\t\t\t\t\tLINKID_DataType = \"Text\",\n"
            "\t\t\t\t\tINPID_InputControl = \"TextEditControl\",\n"
            "\t\t\t\t\tTEC_Lines = 1,\n"
            "\t\t\t\t\tINP_Passive = true,\n"
            f"\t\t\t\t\tICS_ControlPage = {quote(CONTROL_PAGE)},\n"
            "\t\t\t\t},"
        ),
    ]


def build_filmstrip(src_setting: str) -> str:
    inputs = [
        "\t\t\t\tSoundLinkTrackMode = Input { Value = 0, },",
        "\t\t\t\tSoundLinkTrackIndex = Input { Value = 1, },",
        "\t\t\t\tSoundLinkRecords = Input { Value = \"\", },",
        "\t\t\t\tSoundLinkStatus = Input { Value = \"未关联\", },",
    ]
    controls = track_and_action_controls(
        effect_id="com.fsc.soundlink.film-strip",
        short_id="FILM",
        mode="dual_bookend",
        host_type="transition",
        fallback_category="Transitions",
        audio_rel_paths=["FilmStrip/ProjectorReel_Start.wav", "FilmStrip/ProjectorReel_End.wav"],
        add_label="🔊 添加放映机组合音效",
        resync_label="↻ 重新同步组合音效",
        delete_label="− 删除组合音效",
        extra_opts={"endOffsetFrames": 24},
    )
    return inject_group_controls(src_setting, inputs_entries=inputs, user_controls_entries=controls)


def build_crash_zoom(src_setting: str) -> str:
    inputs = [
        "\t\t\t\tSoundLinkAnchor = Input { Value = 0, },",
        "\t\t\t\tSoundLinkVariant = Input { Value = 1, },",
        "\t\t\t\tSoundLinkOffset = Input { Value = -10, },",
        "\t\t\t\tSoundLinkTrackMode = Input { Value = 0, },",
        "\t\t\t\tSoundLinkTrackIndex = Input { Value = 1, },",
        "\t\t\t\tSoundLinkRecords = Input { Value = \"\", },",
        "\t\t\t\tSoundLinkStatus = Input { Value = \"未关联\", },",
    ]
    extra_controls = [
        (
            "\t\t\t\tSoundLinkAnchor = {\n"
            "\t\t\t\t\t{ CCS_AddString = \"转场中点\" },\n"
            "\t\t\t\t\t{ CCS_AddString = \"转场首帧\" },\n"
            "\t\t\t\t\t{ CCS_AddString = \"转场末帧\" },\n"
            "\t\t\t\t\t{ CCS_AddString = \"当前播放头\" },\n"
            "\t\t\t\t\tLINKS_Name = \"对齐锚点\",\n"
            "\t\t\t\t\tLINKID_DataType = \"Number\",\n"
            "\t\t\t\t\tINPID_InputControl = \"ComboControl\",\n"
            "\t\t\t\t\tINP_Integer = true,\n"
            "\t\t\t\t\tINP_MinAllowed = 0,\n"
            "\t\t\t\t\tINP_MaxAllowed = 3,\n"
            "\t\t\t\t\tINP_Default = 0,\n"
            "\t\t\t\t\tINP_External = false,\n"
            f"\t\t\t\t\tICS_ControlPage = {quote(CONTROL_PAGE)},\n"
            "\t\t\t\t},"
        ),
        (
            "\t\t\t\tSoundLinkVariant = {\n"
            "\t\t\t\t\t{ CCS_AddString = \"轻 · 轻掠\" },\n"
            "\t\t\t\t\t{ CCS_AddString = \"中 · 撞击\" },\n"
            "\t\t\t\t\t{ CCS_AddString = \"重 · 重击\" },\n"
            "\t\t\t\t\tLINKS_Name = \"声音变体\",\n"
            "\t\t\t\t\tLINKID_DataType = \"Number\",\n"
            "\t\t\t\t\tINPID_InputControl = \"ComboControl\",\n"
            "\t\t\t\t\tINP_Integer = true,\n"
            "\t\t\t\t\tINP_MinAllowed = 0,\n"
            "\t\t\t\t\tINP_MaxAllowed = 2,\n"
            "\t\t\t\t\tINP_Default = 1,\n"
            "\t\t\t\t\tINP_External = false,\n"
            f"\t\t\t\t\tICS_ControlPage = {quote(CONTROL_PAGE)},\n"
            "\t\t\t\t},"
        ),
        (
            "\t\t\t\tSoundLinkOffset = {\n"
            "\t\t\t\t\tLINKS_Name = \"帧偏移\",\n"
            "\t\t\t\t\tLINKID_DataType = \"Number\",\n"
            "\t\t\t\t\tINPID_InputControl = \"SliderControl\",\n"
            "\t\t\t\t\tINP_Integer = true,\n"
            "\t\t\t\t\tINP_MinAllowed = -90,\n"
            "\t\t\t\t\tINP_MaxAllowed = 90,\n"
            "\t\t\t\t\tINP_MinScale = -30,\n"
            "\t\t\t\t\tINP_MaxScale = 30,\n"
            "\t\t\t\t\tINP_Default = -10,\n"
            "\t\t\t\t\tINP_External = false,\n"
            f"\t\t\t\t\tICS_ControlPage = {quote(CONTROL_PAGE)},\n"
            "\t\t\t\t},"
        ),
    ]
    controls = extra_controls + track_and_action_controls(
        effect_id="com.fsc.soundlink.crash-zoom",
        short_id="ZOOM",
        mode="single_anchor",
        host_type="transition",
        fallback_category="Transitions",
        audio_rel_paths=[
            "CrashZoom/CrashZoom_Light.wav",
            "CrashZoom/CrashZoom_Medium.wav",
            "CrashZoom/CrashZoom_Heavy.wav",
        ],
        add_label="🔊 添加撞击缩放音效",
        resync_label="↻ 重新同步音效",
        delete_label="− 删除音效",
        extra_opts={"requireHost": False},
    )
    return inject_group_controls(src_setting, inputs_entries=inputs, user_controls_entries=controls)


def build_digital_glitch_title(src_setting: str) -> str:
    inputs = [
        "\t\t\t\tSoundLinkOffset = Input { Value = 0, },",
        "\t\t\t\tSoundLinkTrackMode = Input { Value = 0, },",
        "\t\t\t\tSoundLinkTrackIndex = Input { Value = 1, },",
        "\t\t\t\tSoundLinkRecords = Input { Value = \"\", },",
        "\t\t\t\tSoundLinkStatus = Input { Value = \"未关联\", },",
    ]
    extra_controls = [
        (
            "\t\t\t\tSoundLinkOffset = {\n"
            "\t\t\t\t\tLINKS_Name = \"帧偏移\",\n"
            "\t\t\t\t\tLINKID_DataType = \"Number\",\n"
            "\t\t\t\t\tINPID_InputControl = \"SliderControl\",\n"
            "\t\t\t\t\tINP_Integer = true,\n"
            "\t\t\t\t\tINP_MinAllowed = -90,\n"
            "\t\t\t\t\tINP_MaxAllowed = 90,\n"
            "\t\t\t\t\tINP_MinScale = -30,\n"
            "\t\t\t\t\tINP_MaxScale = 30,\n"
            "\t\t\t\t\tINP_Default = 0,\n"
            "\t\t\t\t\tINP_External = false,\n"
            f"\t\t\t\t\tICS_ControlPage = {quote(CONTROL_PAGE)},\n"
            "\t\t\t\t},"
        ),
    ]
    controls = extra_controls + track_and_action_controls(
        effect_id="com.fsc.soundlink.digital-glitch-title",
        short_id="GLITCH",
        mode="title_inout",
        host_type="title",
        fallback_category="Titles",
        audio_rel_paths=[
            "DigitalGlitch/DigitalGlitch_In.wav",
            "DigitalGlitch/DigitalGlitch_Out.wav",
        ],
        add_label="🔊 联动入/出场故障音效",
        resync_label="↻ 重新同步入/出场音效",
        delete_label="− 删除关联音效",
    )
    return inject_group_controls(src_setting, inputs_entries=inputs, user_controls_entries=controls)


def build() -> None:
    for required in (V228_DRFX, V3_DIGITAL_GLITCH_DIR, ENGINE_PATH, FILMSTRIP_AUDIO_DIR):
        if not required.exists():
            raise SystemExit(f"required input missing: {required}")

    AUDIO_DIR.mkdir(parents=True, exist_ok=True)
    audio_stats: dict[str, dict[str, float | int]] = {}
    audio_stats["FilmStrip/ProjectorReel_Start.wav"] = normalize_wav_to_48k_peak(
        FILMSTRIP_AUDIO_DIR / "ProjectorReel_Start.wav",
        AUDIO_DIR / "FilmStrip/ProjectorReel_Start.wav",
    )
    audio_stats["FilmStrip/ProjectorReel_End.wav"] = normalize_wav_to_48k_peak(
        FILMSTRIP_AUDIO_DIR / "ProjectorReel_End.wav",
        AUDIO_DIR / "FilmStrip/ProjectorReel_End.wav",
    )
    for k, v in generate_crash_zoom_variants(AUDIO_DIR / "CrashZoom").items():
        audio_stats[f"CrashZoom/{k}"] = v
    for k, v in generate_glitch_title_sfx(AUDIO_DIR / "DigitalGlitch").items():
        audio_stats[f"DigitalGlitch/{k}"] = v

    if DIST_DIR.exists():
        shutil.rmtree(DIST_DIR)
    DIST_DIR.mkdir(parents=True, exist_ok=True)

    outputs: dict[str, tuple[str, bytes]] = {}
    with zipfile.ZipFile(V228_DRFX) as v228:
        film_src = v228.read("Edit/Transitions/ Fusion转场/风格化/胶片条.setting").decode("utf-8")
        zoom_src = v228.read("Edit/Transitions/ Fusion转场/缩放与旋转/撞击缩放.setting").decode("utf-8")

        film_out = build_filmstrip(film_src)
        zoom_out = build_crash_zoom(zoom_src)

        outputs["Edit/Transitions/音效联动测试/胶片条（音效联动）.setting"] = ("胶片条（音效联动）", film_out.encode("utf-8"))
        outputs["Edit/Transitions/音效联动测试/撞击缩放（音效联动）.setting"] = ("撞击缩放（音效联动）", zoom_out.encode("utf-8"))

        for member in v228.namelist():
            if member.startswith("Edit/Transitions/ Fusion转场/风格化/胶片条.") and not member.endswith(".setting"):
                suffix = member.split("胶片条.", 1)[1]
                outputs[f"Edit/Transitions/音效联动测试/胶片条（音效联动）.{suffix}"] = ("thumb", v228.read(member))
            elif member.startswith("Edit/Transitions/ Fusion转场/缩放与旋转/撞击缩放.") and not member.endswith(".setting"):
                suffix = member.split("撞击缩放.", 1)[1]
                outputs[f"Edit/Transitions/音效联动测试/撞击缩放（音效联动）.{suffix}"] = ("thumb", v228.read(member))

    glitch_setting_path = V3_DIGITAL_GLITCH_DIR / "数字故障·标题条丨Digital Glitch.setting"
    glitch_out = build_digital_glitch_title(glitch_setting_path.read_text(encoding="utf-8"))
    outputs["Edit/Titles/音效联动测试/数字故障·标题条（音效联动）.setting"] = ("数字故障·标题条（音效联动）", glitch_out.encode("utf-8"))
    for png in V3_DIGITAL_GLITCH_DIR.glob("数字故障·标题条丨Digital Glitch.*.png"):
        suffix = png.name.split("数字故障·标题条丨Digital Glitch.", 1)[1]
        outputs[f"Edit/Titles/音效联动测试/数字故障·标题条（音效联动）.{suffix}"] = ("thumb", png.read_bytes())

    with zipfile.ZipFile(DIST_DRFX, "w", zipfile.ZIP_DEFLATED) as drfx:
        for rel_path, (_, payload) in sorted(outputs.items()):
            drfx.writestr(rel_path, payload)
            target = DIST_DIR / rel_path
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes(payload)

        # Primary shared resource root under Edit/Transitions/Resources (verified convention);
        # also stage Titles fallback for DigitalGlitch in case Resolve scopes Templates:/ by root category.
        drfx.write(ENGINE_PATH, "Edit/Transitions/Resources/FSC_SoundLink/Scripts/FSC_SoundLinkEngine.lua")
        drfx.write(ENGINE_PATH, "Edit/Titles/Resources/FSC_SoundLink/Scripts/FSC_SoundLinkEngine.lua")
        for rel_audio in sorted(audio_stats):
            drfx.write(AUDIO_DIR / rel_audio, f"Edit/Transitions/Resources/FSC_SoundLink/Audio/{rel_audio}")
            if rel_audio.startswith("DigitalGlitch/"):
                drfx.write(AUDIO_DIR / rel_audio, f"Edit/Titles/Resources/FSC_SoundLink/Audio/{rel_audio}")

    shutil.copytree(RESOURCE_DIR, DIST_DIR / "Edit/Transitions/Resources/FSC_SoundLink", dirs_exist_ok=True)
    shutil.copytree(RESOURCE_DIR, DIST_DIR / "Edit/Titles/Resources/FSC_SoundLink", dirs_exist_ok=True)

    report = {
        "package": DIST_DRFX.name,
        "version": "1.0.0",
        "iteration": "V001",
        "controlPage": CONTROL_PAGE,
        "defaultTrackMode": "添加到空轨道 (0)",
        "targetSourcePeakDbfs": TARGET_SOURCE_PEAK_DBFS,
        "targetTimelineVolumeDb": TARGET_TIMELINE_VOLUME_DB,
        "expectedTimelinePeakDbfs": TARGET_SOURCE_PEAK_DBFS + TARGET_TIMELINE_VOLUME_DB,
        "templates": [
            "Edit/Transitions/音效联动测试/胶片条（音效联动）.setting",
            "Edit/Transitions/音效联动测试/撞击缩放（音效联动）.setting",
            "Edit/Titles/音效联动测试/数字故障·标题条（音效联动）.setting",
        ],
        "audioStats": audio_stats,
        "status": "offline-built; Resolve 21.2 verification pending",
    }
    (DIST_DIR / "build-report.json").write_text(
        json.dumps(report, ensure_ascii=False, indent=2) + "\n", encoding="utf-8"
    )
    print(DIST_DRFX)
    print(DIST_DIR / "build-report.json")


if __name__ == "__main__":
    build()
