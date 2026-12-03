#!/usr/bin/env python3
"""Build the localized Resolve package with the Film Strip composite SFX link."""

from __future__ import annotations

import hashlib
import json
import re
import shutil
import wave
import zipfile
from pathlib import Path

from fusion_author_metadata import emit_author_comments_input, emit_author_user_control, quote


ROOT = Path(__file__).resolve().parents[1]
BASE_PACKAGE = ROOT / "dist/resolve-template-localization/21.0.4/Templates汉化版_21.1.1.drfx"
VERSION_DIR = ROOT / "resolve_template_localization/custom/FilmStripSFX/V001"
RESOURCE_DIR = VERSION_DIR / "Resources"
AUDIO_DIR = RESOURCE_DIR / "Audio"
SCRIPT_DIR = RESOURCE_DIR / "Scripts"
START_AUDIO = AUDIO_DIR / "ProjectorReel_Start.wav"
END_AUDIO = AUDIO_DIR / "ProjectorReel_End.wav"
ENGINE_SOURCE = VERSION_DIR / "Resources/Scripts/FSC_FilmStrip_SoundLink.lua"
PACKAGE_PATH = VERSION_DIR / "Packages/Templates汉化版_21.1.1_定制版.drfx"
DIST_PATH = ROOT / "dist/resolve-template-localization/21.0.4/Templates汉化版_21.1.1_定制版.drfx"
REPORT_PATH = DIST_PATH.with_suffix(".report.json")
TARGET_MEMBER = "Edit/Transitions/胶片条丨Film Strip.setting"
RESOURCE_ROOT = "Edit/Transitions/Resources/FSC_FilmStrip_SFX"
PACKAGE_ENGINE = f"{RESOURCE_ROOT}/Scripts/{ENGINE_SOURCE.name}"
PACKAGE_START_AUDIO = f"{RESOURCE_ROOT}/Audio/{START_AUDIO.name}"
PACKAGE_END_AUDIO = f"{RESOURCE_ROOT}/Audio/{END_AUDIO.name}"
EFFECT_ID = "com.fsc.film-strip-sfx"


def sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as handle:
        for block in iter(lambda: handle.read(1024 * 1024), b""):
            digest.update(block)
    return digest.hexdigest()


def sound_link_script(action: str) -> str:
    # Resolve users may install this review template by dragging a .drfx or
    # by copying the standalone folder. Probe all supported roots so the
    # Setting does not depend on one packaging layout.
    engine_refs = [
        f"Templates:/{PACKAGE_ENGINE}",
        f"Templates:/Edit/Transitions/FSC_FilmStrip_SFX/Resources/Scripts/{ENGINE_SOURCE.name}",
        f"Templates:/Edit/Transitions/FilmStrip_SFX_V001/Resources/Scripts/{ENGINE_SOURCE.name}",
    ]
    start_refs = [
        f"Templates:/{PACKAGE_START_AUDIO}",
        f"Templates:/Edit/Transitions/FSC_FilmStrip_SFX/Resources/Audio/{START_AUDIO.name}",
        f"Templates:/Edit/Transitions/FilmStrip_SFX_V001/Resources/Audio/{START_AUDIO.name}",
    ]
    end_refs = [
        f"Templates:/{PACKAGE_END_AUDIO}",
        f"Templates:/Edit/Transitions/FSC_FilmStrip_SFX/Resources/Audio/{END_AUDIO.name}",
        f"Templates:/Edit/Transitions/FilmStrip_SFX_V001/Resources/Audio/{END_AUDIO.name}",
    ]
    def lua_list(values: list[str]) -> str:
        return "{" + ",".join(quote(value) for value in values) + "}"
    return (
        "local mapper=comp and comp:GetApp() or nil\n"
        "local function existing(refs)\n"
        "  if not mapper or not mapper.MapPath then return nil end\n"
        "  for _,ref in ipairs(refs) do\n"
        "    local mapped=mapper:MapPath(ref)\n"
        "    local probe=mapped and io.open(mapped,\"rb\") or nil\n"
        "    if probe then probe:close(); return ref end\n"
        "  end\n"
        "  return nil\n"
        "end\n"
        f"local engineRef=existing({lua_list(engine_refs)})\n"
        "local enginePath=engineRef and mapper:MapPath(engineRef) or nil\n"
        "if not enginePath then print(\"[FSC Film Strip SFX] 无法解析联动引擎，请确认 Resources/Scripts 与 Setting 一起安装\"); return end\n"
        "local startRef=existing(" + lua_list(start_refs) + ")\n"
        "local endRef=existing(" + lua_list(end_refs) + ")\n"
        "if not startRef or not endRef then print(\"[FSC Film Strip SFX] 无法解析 ProjectorReel 音效，请确认 Resources/Audio 与 Setting 一起安装\"); return end\n"
        "local ok,module=pcall(dofile,enginePath)\n"
        "if not ok or not module then print(\"[FSC Film Strip SFX] 联动引擎加载失败：\"..tostring(module)); return end\n"
        "module.run({action=" + quote(action)
        + ",effectId=" + quote(EFFECT_ID)
        + ",tool=tool,comp=comp,track=tool:GetInput(\"FilmSFXTrack\"),autoTrack=tool:GetInput(\"FilmSFXAutoTrack\"),resources={startRef,endRef}})"
    )


def setting_text(base: str) -> str:
    # Replace the old localization-only attribution with the production
    # attribution helper, then add composite-SFX controls to the outer group.
    base = re.sub(
        r"\n\t\t\t\tComments = Input \{ Value = [^\n]*, \},",
        "",
        base,
        count=1,
    )
    comments = emit_author_comments_input(indent="\t\t\t\t", semver="1.0.0", iteration="V001")
    status_input = '\t\t\t\tFilmSFXStatus = Input { Value = "未添加", },'
    inputs_marker = "\n\t\t\tInputs = ordered() {"
    if base.count(inputs_marker) != 1:
        raise RuntimeError("Film Strip outer Inputs marker is ambiguous")
    base = base.replace(inputs_marker, inputs_marker + "\n" + comments + "\n" + status_input, 1)

    controls = f'''\n\t\t\tUserControls = ordered() {{
{emit_author_user_control(indent="\t\t\t\t")}
\t\t\t\tFilmSFXTrack = {{
\t\t\t\t\tLINKS_Name = "音效轨道",
\t\t\t\t\tLINKID_DataType = "Number",
\t\t\t\t\tINPID_InputControl = "SliderControl",
\t\t\t\t\tINP_Integer = true,
\t\t\t\t\tINP_Default = 7,
\t\t\t\t\tINP_MinScale = 1,
\t\t\t\t\tINP_MaxScale = 8,
\t\t\t\t\tINP_MinAllowed = 1,
\t\t\t\t\tINP_MaxAllowed = 999,
\t\t\t\t\tINP_External = false,
\t\t\t\t\tICS_ControlPage = "SoundLink",
\t\t\t\t}},
\t\t\t\tFilmSFXAutoTrack = {{
\t\t\t\t\tLINKS_Name = "添加到空轨道",
\t\t\t\t\tLINKID_DataType = "Number",
\t\t\t\t\tINPID_InputControl = "CheckboxControl",
\t\t\t\t\tCBC_TriState = false,
\t\t\t\t\tINP_Integer = true,
\t\t\t\t\tINP_Default = 0,
\t\t\t\t\tINP_External = false,
\t\t\t\t\tICS_ControlPage = "SoundLink",
\t\t\t\t}},
\t\t\t\tAddFilmSFX = {{
\t\t\t\t\tLINKS_Name = "🔊 添加胶片放映机组合音效",
\t\t\t\t\tLINKID_DataType = "Number",
\t\t\t\t\tINPID_InputControl = "ButtonControl",
\t\t\t\t\tINP_External = false,
\t\t\t\t\tBTNCS_Execute = {quote(sound_link_script("add"))},
\t\t\t\t\tICS_ControlPage = "SoundLink",
\t\t\t\t}},
\t\t\t\tResyncFilmSFX = {{
\t\t\t\t\tLINKS_Name = "↻ 重新同步组合音效",
\t\t\t\t\tLINKID_DataType = "Number",
\t\t\t\t\tINPID_InputControl = "ButtonControl",
\t\t\t\t\tINP_External = false,
\t\t\t\t\tBTNCS_Execute = {quote(sound_link_script("resync"))},
\t\t\t\t\tICS_ControlPage = "SoundLink",
\t\t\t\t}},
\t\t\t\tDeleteFilmSFX = {{
\t\t\t\t\tLINKS_Name = "− 删除组合音效",
\t\t\t\t\tLINKID_DataType = "Number",
\t\t\t\t\tINPID_InputControl = "ButtonControl",
\t\t\t\t\tINP_External = false,
\t\t\t\t\tBTNCS_Execute = {quote(sound_link_script("delete"))},
\t\t\t\t\tICS_ControlPage = "SoundLink",
\t\t\t\t}},
\t\t\t\tFilmSFXStatus = {{
\t\t\t\t\tLINKS_Name = "组合音效关联状态",
\t\t\t\t\tLINKID_DataType = "Text",
\t\t\t\t\tINPID_InputControl = "TextEditControl",
\t\t\t\t\tTEC_Lines = 1,
\t\t\t\t\tINP_Passive = true,
\t\t\t\t\tICS_ControlPage = "SoundLink",
\t\t\t\t}},
\t\t\t}},'''
    marker = '\n\t\t\t},\n\t\t},\n\t\tAnimCurves3 = LUTLookup {'
    if base.count(marker) != 1:
        raise RuntimeError("Film Strip outer GroupOperator footer is ambiguous")
    base = base.replace(marker, "\n\t\t\t}," + controls + "\n\t\t},\n\t\tAnimCurves3 = LUTLookup {", 1)
    if base.count("{") != base.count("}"):
        raise RuntimeError("modified Film Strip setting has unbalanced braces")
    return base


def wave_info(path: Path) -> dict[str, int | float]:
    with wave.open(str(path), "rb") as audio:
        return {
            "channels": audio.getnchannels(),
            "sampleRate": audio.getframerate(),
            "sampleWidth": audio.getsampwidth(),
            "frames": audio.getnframes(),
            "durationSeconds": audio.getnframes() / audio.getframerate(),
        }


def build() -> None:
    for path in (BASE_PACKAGE, ENGINE_SOURCE):
        if not path.is_file():
            raise SystemExit(f"required input is missing: {path}")
    VERSION_DIR.joinpath("Packages").mkdir(parents=True, exist_ok=True)
    AUDIO_DIR.mkdir(parents=True, exist_ok=True)
    # Rebuild from the audio committed with this workspace.
    for path in (START_AUDIO, END_AUDIO):
        if not path.is_file():
            raise SystemExit(f"required audio is missing: {path}")
    with zipfile.ZipFile(BASE_PACKAGE) as source_zip:
        names = source_zip.namelist()
        if TARGET_MEMBER not in names:
            raise SystemExit(f"target member is missing: {TARGET_MEMBER}")
        original_setting = source_zip.read(TARGET_MEMBER).decode("utf-8")
        modified_setting = setting_text(original_setting)
        with zipfile.ZipFile(PACKAGE_PATH, "w", zipfile.ZIP_DEFLATED) as output_zip:
            for name in names:
                if name == TARGET_MEMBER:
                    output_zip.writestr(name, modified_setting.encode("utf-8"))
                else:
                    output_zip.writestr(name, source_zip.read(name))
            output_zip.write(ENGINE_SOURCE, PACKAGE_ENGINE)
            output_zip.write(START_AUDIO, PACKAGE_START_AUDIO)
            output_zip.write(END_AUDIO, PACKAGE_END_AUDIO)
    DIST_PATH.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(PACKAGE_PATH, DIST_PATH)
    (VERSION_DIR / "胶片条丨Film Strip.setting").write_text(modified_setting, encoding="utf-8")
    report = {
        "package": DIST_PATH.name,
        "basePackage": str(BASE_PACKAGE),
        "baseSha256": sha256(BASE_PACKAGE),
        "packageSha256": sha256(DIST_PATH),
        "edition": "custom",
        "iteration": "V001",
        "semver": "1.0.0",
        "modifiedMembers": [TARGET_MEMBER],
        "addedMembers": [PACKAGE_ENGINE, PACKAGE_START_AUDIO, PACKAGE_END_AUDIO],
        "audio": {
            "start": wave_info(START_AUDIO),
            "end": wave_info(END_AUDIO),
        },
        "alignment": {
            "start": "ProjectorReel_Start 首帧 = Film Strip 转场首帧",
            "end": "Film Strip 转场尾帧 = ProjectorReel_End 尾帧 - 24 帧",
            "endPriority": "两段使用选择的同一音轨；End 覆盖重叠 Start，截去被覆盖的 Start 尾部",
            "endRecordFrameFormula": "transitionEndExclusive + 24 - endClipFrames",
            "trackDefault": 7,
            "autoTrackOption": "添加到空轨道",
        },
        "effectId": EFFECT_ID,
    }
    REPORT_PATH.write_text(json.dumps(report, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    (VERSION_DIR / "version.json").write_text(json.dumps({
        "iteration": "V001",
        "version": "1.0.0",
        "status": "experimental",
        "basedOn": BASE_PACKAGE.name,
        "package": DIST_PATH.name,
        "setting": "胶片条丨Film Strip.setting",
        "engine": "Resources/Scripts/FSC_FilmStrip_SoundLink.lua",
        "audio": ["Resources/Audio/ProjectorReel_Start.wav", "Resources/Audio/ProjectorReel_End.wav"],
        "alignment": report["alignment"],
        "track": {"default": 7, "autoOption": "添加到空轨道"},
    }, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    print(DIST_PATH)
    print(REPORT_PATH)


if __name__ == "__main__":
    build()
