#!/usr/bin/env python3
"""Build the V001 Fusion Inspector -> timeline SFX proof of concept."""

from __future__ import annotations

import json
import math
import random
import shutil
import struct
import wave
import zipfile
from pathlib import Path

from fusion_author_metadata import apply_author_metadata, quote


ROOT = Path(__file__).resolve().parents[1]
FAMILY_DIR = ROOT / "其他" / "Fusion检查器音效联动测试_InspectorSFXLink"
VERSION_DIR = FAMILY_DIR / "V001"
RESOURCE_DIR = VERSION_DIR / "Resources" / "Audio"
SETTING_PATH = VERSION_DIR / "FSC_检查器音效联动测试.setting"
COMP_PATH = VERSION_DIR / "FSC_检查器音效联动测试.comp"
WAV_PATH = RESOURCE_DIR / "FSC_InspectorSFX_Test.wav"
PACKAGE_PATH = VERSION_DIR / "FSC_检查器音效联动测试_V001.drfx"
DIST_PATH = ROOT / "dist" / PACKAGE_PATH.name

PACKAGE_FOLDER = "FSC_InspectorSFXLink_Test"
TEMPLATE_AUDIO_PATH = (
    f"Templates:/Edit/Titles/{PACKAGE_FOLDER}/Resources/Audio/{WAV_PATH.name}"
)


def button_script() -> str:
    return f'''local PREFIX = "[FSC音效联动测试] "
local function fail(message)
    print(PREFIX .. "失败：" .. tostring(message))
end

local resolve = nil
if bmd and bmd.scriptapp then
    local ok, value = pcall(function() return bmd.scriptapp("Resolve") end)
    if ok then resolve = value end
end
if not resolve then fail("检查器 Lua 无法取得 Resolve 对象"); return end

local projectManager = resolve:GetProjectManager()
local project = projectManager and projectManager:GetCurrentProject() or nil
local timeline = project and project:GetCurrentTimeline() or nil
local mediaPool = project and project:GetMediaPool() or nil
if not project or not timeline or not mediaPool then
    fail("没有活动工程或时间线")
    return
end

local audioPath = nil
local mapper = comp and comp:GetApp() or nil
if mapper and mapper.MapPath then
    local ok, value = pcall(function() return mapper:MapPath({quote(TEMPLATE_AUDIO_PATH)}) end)
    if ok then audioPath = value end
end
if (not audioPath or audioPath == "") and comp and comp.MapPath then
    local ok, value = pcall(function() return comp:MapPath({quote(TEMPLATE_AUDIO_PATH)}) end)
    if ok then audioPath = value end
end
if not audioPath or audioPath == "" then
    fail("无法解析内置音效路径")
    return
end
local probe = io.open(audioPath, "rb")
if not probe then fail("找不到内置音效：" .. audioPath); return end
probe:close()

local fps = tonumber(timeline:GetSetting("timelineFrameRate"))
    or tonumber(project:GetSetting("timelineFrameRate"))
    or 30
local nominalFps = math.max(1, math.floor(fps + 0.5))
local timecode = timeline:GetCurrentTimecode()
local hh, mm, ss, ff = tostring(timecode):match("^(%d+):(%d+):(%d+)[:;](%d+)$")
if not hh then fail("无法解析播放头时间码：" .. tostring(timecode)); return end
hh, mm, ss, ff = tonumber(hh), tonumber(mm), tonumber(ss), tonumber(ff)
local recordFrame = ((hh * 3600 + mm * 60 + ss) * nominalFps) + ff
if tostring(timecode):find(";", 1, true) and (nominalFps == 30 or nominalFps == 60) then
    local droppedPerMinute = nominalFps == 60 and 4 or 2
    local totalMinutes = hh * 60 + mm
    recordFrame = recordFrame - droppedPerMinute * (totalMinutes - math.floor(totalMinutes / 10))
end

local markerKey = "fsc.inspector-sfx-link.v001@" .. tostring(recordFrame)
for _, marker in pairs(timeline:GetMarkers() or {{}}) do
    if marker.customData == markerKey then
        print(PREFIX .. "该播放头已经添加过测试音效，已阻止重复插入")
        return
    end
end

local trackIndex = nil
for index = 1, timeline:GetTrackCount("audio") do
    if timeline:GetTrackName("audio", index) == "SFX_TEST" then
        trackIndex = index
        break
    end
end
if not trackIndex then
    if not timeline:AddTrack("audio", "stereo") then
        fail("无法创建立体声音轨")
        return
    end
    trackIndex = timeline:GetTrackCount("audio")
    timeline:SetTrackName("audio", trackIndex, "SFX_TEST")
end

local mediaItem = nil
local folder = mediaPool:GetCurrentFolder()
for _, item in ipairs((folder and folder:GetClipList()) or {{}}) do
    local itemPath = item:GetClipProperty("File Path")
    if itemPath == audioPath then mediaItem = item; break end
end
if not mediaItem then
    local storage = resolve:GetMediaStorage()
    local imported = storage and storage:AddItemListToMediaPool({{audioPath}}) or nil
    if imported then
        for _, item in ipairs(imported) do mediaItem = item; break end
    end
end
if not mediaItem then fail("音效导入媒体池失败"); return end

local sourceFrames = tonumber(mediaItem:GetClipProperty("Frames"))
if not sourceFrames or sourceFrames < 1 then sourceFrames = math.max(1, math.floor(fps * 0.8 + 0.5)) end
local appended = mediaPool:AppendToTimeline({{{{
    mediaPoolItem = mediaItem,
    startFrame = 0,
    endFrame = sourceFrames - 1,
    mediaType = 2,
    trackIndex = trackIndex,
    recordFrame = recordFrame
}}}})
local inserted = nil
if appended then for _, item in ipairs(appended) do inserted = item; break end end
if not inserted then fail("Resolve 拒绝在播放头插入音频"); return end

pcall(function() inserted:SetName("FSC_检查器按钮测试音效") end)
pcall(function() inserted:SetClipColor("Cyan") end)
local timelineStart = tonumber(timeline:GetStartFrame()) or recordFrame
local markerFrame = math.max(0, recordFrame - timelineStart)
timeline:AddMarker(markerFrame, "Cyan", "FSC 音效按钮成功", "由检查器 ButtonControl 插入", 1, markerKey)
projectManager:SaveProject()
print(PREFIX .. "成功：" .. timecode .. " / A" .. tostring(trackIndex) .. " / " .. audioPath)
'''


def group_text() -> str:
    script = button_script()
    raw = f'''{{
\tTools = ordered() {{
\t\t["FSC_检查器音效联动测试"] = GroupOperator {{
\t\t\tCtrlWZoom = false,
\t\t\tNameSet = true,
\t\t\tInputs = ordered() {{
\t\t\t\tText1_StyledText = InstanceInput {{ SourceOp = "Text1", Source = "StyledText", Name = "说明文字", Page = "Controls", }},
\t\t\t}},
\t\t\tOutputs = {{
\t\t\t\tMainOutput1 = InstanceOutput {{ SourceOp = "Merge1", Source = "Output", }},
\t\t\t}},
\t\t\tViewInfo = GroupInfo {{
\t\t\t\tPos = {{ 330, 49.5 }},
\t\t\t\tFlags = {{ AllowPan = false, GridSnap = true, AutoSnap = true, RemoveRouters = true }},
\t\t\t\tSize = {{ 330, 180, 165, 24 }},
\t\t\t\tDirection = "Horizontal",
\t\t\t\tPipeStyle = "Direct",
\t\t\t}},
\t\t\tTools = ordered() {{
\t\t\t\tBackground1 = Background {{
\t\t\t\t\tCtrlWShown = false,
\t\t\t\t\tInputs = {{
\t\t\t\t\t\tWidth = Input {{ Value = 1920, }}, Height = Input {{ Value = 1080, }},
\t\t\t\t\t\tUseFrameFormatSettings = Input {{ Value = 1, }},
\t\t\t\t\t\tTopLeftRed = Input {{ Value = 0.025, }}, TopLeftGreen = Input {{ Value = 0.04, }}, TopLeftBlue = Input {{ Value = 0.07, }}, TopLeftAlpha = Input {{ Value = 0.92, }},
\t\t\t\t\t}},
\t\t\t\t\tViewInfo = OperatorInfo {{ Pos = {{ -110, 0 }} }},
\t\t\t\t}},
\t\t\t\tText1 = TextPlus {{
\t\t\t\t\tCtrlWShown = false,
\t\t\t\t\tInputs = {{
\t\t\t\t\t\tGlobalIn = Input {{ Value = 0, }}, GlobalOut = Input {{ Value = 149, }},
\t\t\t\t\t\tWidth = Input {{ Value = 1920, }}, Height = Input {{ Value = 1080, }}, UseFrameFormatSettings = Input {{ Value = 1, }},
\t\t\t\t\t\tStyledText = Input {{ Value = "选择本测试节点，然后在检查器点击\\n🔊 添加测试音效到播放头", }},
\t\t\t\t\t\tFont = Input {{ Value = "Open Sans", }}, Style = Input {{ Value = "Regular", }}, Size = Input {{ Value = 0.065, }},
\t\t\t\t\t\tRed1 = Input {{ Value = 0.2, }}, Green1 = Input {{ Value = 0.88, }}, Blue1 = Input {{ Value = 1, }}, Alpha1 = Input {{ Value = 1, }},
\t\t\t\t\t\tHorizontalJustificationNew = Input {{ Value = 3, }}, VerticalJustificationNew = Input {{ Value = 3, }},
\t\t\t\t\t}},
\t\t\t\t\tViewInfo = OperatorInfo {{ Pos = {{ -110, -70 }} }},
\t\t\t\t}},
\t\t\t\tMerge1 = Merge {{
\t\t\t\t\tCtrlWShown = false,
\t\t\t\t\tInputs = {{ Background = Input {{ SourceOp = "Background1", Source = "Output", }}, Foreground = Input {{ SourceOp = "Text1", Source = "Output", }}, PerformDepthMerge = Input {{ Value = 0, }}, }},
\t\t\t\t\tViewInfo = OperatorInfo {{ Pos = {{ 55, 0 }} }},
\t\t\t\t}},
\t\t\t}},
\t\t\tUserControls = ordered() {{
\t\t\t\tAddTestSFX = {{
\t\t\t\t\tLINKS_Name = "🔊 添加测试音效到播放头",
\t\t\t\t\tLINKID_DataType = "Number",
\t\t\t\t\tINPID_InputControl = "ButtonControl",
\t\t\t\t\tINP_Integer = false,
\t\t\t\t\tINP_External = false,
\t\t\t\t\tBTNCS_Execute = {quote(script)},
\t\t\t\t\tICS_ControlPage = "Controls",
\t\t\t\t}},
\t\t\t}},
\t\t}},
\t}},
\tActiveTool = "FSC_检查器音效联动测试"
}}'''
    return apply_author_metadata(raw, semver="0.1.0", iteration="V001") + "\n"


def comp_text(setting_text: str) -> str:
    marker = '\n\tActiveTool = "FSC_检查器音效联动测试"\n}'
    if marker not in setting_text:
        raise RuntimeError("unexpected generated setting footer")
    media_out = '''\n\t\tMediaOut1 = MediaOut {\n\t\t\tInputs = { Input = Input { SourceOp = "FSC_检查器音效联动测试", Source = "MainOutput1", }, },\n\t\t\tViewInfo = OperatorInfo { Pos = { 550, 49.5 } },\n\t\t},'''
    tools_end = '\n\t},\n\tActiveTool = "FSC_检查器音效联动测试"\n}'
    return setting_text.replace(tools_end, media_out + tools_end, 1)


def write_test_wav(path: Path) -> None:
    sample_rate = 48_000
    duration = 0.82
    frame_count = round(sample_rate * duration)
    rng = random.Random(2139948)
    path.parent.mkdir(parents=True, exist_ok=True)
    with wave.open(str(path), "wb") as output:
        output.setnchannels(2)
        output.setsampwidth(2)
        output.setframerate(sample_rate)
        frames = bytearray()
        previous = 0.0
        for index in range(frame_count):
            time = index / sample_rate
            whoosh_env = math.sin(math.pi * min(1.0, time / duration)) ** 1.6
            noise = rng.uniform(-1.0, 1.0)
            previous = previous * 0.82 + noise * 0.18
            whoosh = previous * whoosh_env * 0.28
            hit_time = time - 0.36
            hit_env = math.exp(-max(0.0, hit_time) * 22.0) if hit_time >= 0 else 0.0
            hit = math.sin(2 * math.pi * 780 * hit_time) * hit_env * 0.48
            value = max(-0.95, min(0.95, whoosh + hit))
            sample = int(value * 32767)
            frames.extend(struct.pack("<hh", sample, sample))
        output.writeframes(frames)


def write_metadata() -> None:
    FAMILY_DIR.mkdir(parents=True, exist_ok=True)
    (FAMILY_DIR / "template.series.json").write_text(
        json.dumps(
            {
                "familyId": "com.fsc.resolve.inspector-sfx-link-test",
                "displayName": "Fusion 检查器音效联动测试",
                "category": "其他/测试",
                "defaultIteration": 1,
            },
            ensure_ascii=False,
            indent=2,
        )
        + "\n",
        encoding="utf-8",
    )
    (VERSION_DIR / "version.json").write_text(
        json.dumps(
            {
                "iteration": "V001",
                "version": "0.1.0",
                "status": "experimental",
                "setting": SETTING_PATH.name,
                "fusionComp": COMP_PATH.name,
                "package": PACKAGE_PATH.name,
                "testProject": "测试工程/FSC_检查器音效按钮测试_V001.drp",
            },
            ensure_ascii=False,
            indent=2,
        )
        + "\n",
        encoding="utf-8",
    )


def build_package() -> None:
    package_setting = f"Edit/Titles/{PACKAGE_FOLDER}/{SETTING_PATH.name}"
    package_audio = f"Edit/Titles/{PACKAGE_FOLDER}/Resources/Audio/{WAV_PATH.name}"
    with zipfile.ZipFile(PACKAGE_PATH, "w", zipfile.ZIP_DEFLATED) as archive:
        archive.write(SETTING_PATH, package_setting)
        archive.write(WAV_PATH, package_audio)
    DIST_PATH.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(PACKAGE_PATH, DIST_PATH)


def build() -> None:
    VERSION_DIR.mkdir(parents=True, exist_ok=True)
    text = group_text()
    SETTING_PATH.write_text(text, encoding="utf-8")
    COMP_PATH.write_text(comp_text(text), encoding="utf-8")
    write_test_wav(WAV_PATH)
    write_metadata()
    build_package()
    print(SETTING_PATH)
    print(COMP_PATH)
    print(WAV_PATH)
    print(PACKAGE_PATH)
    print(DIST_PATH)


if __name__ == "__main__":
    build()
