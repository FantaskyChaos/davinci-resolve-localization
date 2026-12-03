#!/usr/bin/env python3
"""Build SoundLink V002 with a shared runtime engine and lifecycle controls."""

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
VERSION_DIR = FAMILY_DIR / "V002"
RESOURCE_DIR = VERSION_DIR / "Resources"
AUDIO_DIR = RESOURCE_DIR / "Audio"
SCRIPT_DIR = RESOURCE_DIR / "Scripts"
SETTING_NAME = "FSC_检查器音效联动测试_增强版"
SETTING_PATH = VERSION_DIR / f"{SETTING_NAME}.setting"
COMP_PATH = VERSION_DIR / f"{SETTING_NAME}.comp"
ENGINE_PATH = SCRIPT_DIR / "FSC_SoundLinkEngine.lua"
PACKAGE_PATH = VERSION_DIR / "FSC_检查器音效联动测试_V002.drfx"
DIST_PATH = ROOT / "dist" / PACKAGE_PATH.name
PACKAGE_FOLDER = "FSC_InspectorSFXLink_Test_V002"
EFFECT_ID = "com.fsc.test.soundlink.inspector"
VARIANTS = (
    ("FSC_SoundLink_Light.wav", 0.68, 640.0, 0.32),
    ("FSC_SoundLink_Medium.wav", 0.82, 780.0, 0.44),
    ("FSC_SoundLink_Heavy.wav", 0.96, 520.0, 0.58),
)


ENGINE_LUA = r'''local M = {}
local PREFIX = "[FSC SoundLink V002] "
local MARKER_PREFIX = "fsc.soundlink.v002|"

local function status(tool, message, isError)
    local text = (isError and "失败：" or "") .. tostring(message)
    if tool then pcall(function() tool:SetInput("StatusText", text) end) end
    print(PREFIX .. text)
    return not isError
end

local function field(data, key)
    return tostring(data or ""):match("|" .. key .. "=([^|]*)")
end

local function resolve_context()
    local resolve = nil
    if bmd and bmd.scriptapp then
        local ok, value = pcall(function() return bmd.scriptapp("Resolve") end)
        if ok then resolve = value end
    end
    local manager = resolve and resolve:GetProjectManager() or nil
    local project = manager and manager:GetCurrentProject() or nil
    return resolve, manager, project, project and project:GetCurrentTimeline() or nil,
        project and project:GetMediaPool() or nil
end

local function map_path(comp, value)
    local mapper = comp and comp:GetApp() or nil
    if mapper and mapper.MapPath then
        local ok, path = pcall(function() return mapper:MapPath(value) end)
        if ok and path and path ~= "" then return path end
    end
    return nil
end

local function timecode_frame(timeline, fps)
    local tc = tostring(timeline:GetCurrentTimecode())
    local h, m, s, f = tc:match("^(%d+):(%d+):(%d+)[:;](%d+)$")
    if not h then return nil, tc end
    h, m, s, f = tonumber(h), tonumber(m), tonumber(s), tonumber(f)
    local nominal = math.max(1, math.floor(fps + 0.5))
    local frame = ((h * 3600 + m * 60 + s) * nominal) + f
    if tc:find(";", 1, true) and (nominal == 30 or nominal == 60) then
        local drop = nominal == 60 and 4 or 2
        local minutes = h * 60 + m
        frame = frame - drop * (minutes - math.floor(minutes / 10))
    end
    return frame, tc
end

local function selected_owner(timeline)
    local selected = timeline:GetSelectedClips() or {}
    local item = selected[1]
    if not item then return nil, "" end
    local ok, id = pcall(function() return item:GetUniqueId() end)
    return item, ok and tostring(id or "") or ""
end

local function comp_owner(timeline, activeComp)
    if not activeComp then return nil, "" end
    local activeKey = tostring(activeComp)
    for trackIndex = 1, timeline:GetTrackCount("video") do
        for _, item in ipairs(timeline:GetItemListInTrack("video", trackIndex) or {}) do
            local count = tonumber(item:GetFusionCompCount()) or 0
            for compIndex = 1, count do
                local candidate = item:GetFusionCompByIndex(compIndex)
                if candidate and tostring(candidate) == activeKey then
                    local ok, id = pcall(function() return item:GetUniqueId() end)
                    return item, ok and tostring(id or "") or ""
                end
            end
        end
    end
    return nil, ""
end

local function anchor_for(timeline, project, mode, activeComp)
    local fps = tonumber(timeline:GetSetting("timelineFrameRate"))
        or tonumber(project:GetSetting("timelineFrameRate")) or 30
    local playhead, tc = timecode_frame(timeline, fps)
    if not playhead then return nil, "", tc end
    local item, owner = comp_owner(timeline, activeComp)
    if not item then item, owner = selected_owner(timeline) end
    if mode == 0 or not item then return playhead, owner, tc end
    local startFrame = tonumber(item:GetStart(true))
    local endFrame = tonumber(item:GetEnd(true))
    if not startFrame or not endFrame then return playhead, owner, tc end
    if mode == 1 then return math.floor(startFrame + 0.5), owner, tc end
    if mode == 2 then return math.floor((startFrame + endFrame) / 2 + 0.5), owner, tc end
    return math.max(math.floor(startFrame + 0.5), math.floor(endFrame - 1 + 0.5)), owner, tc
end

local function find_link(timeline, effectId, owner, anchor)
    for markerFrame, marker in pairs(timeline:GetMarkers() or {}) do
        local data = marker.customData or ""
        if data:sub(1, #MARKER_PREFIX) == MARKER_PREFIX and field(data, "effect") == effectId then
            local markerOwner = field(data, "owner") or ""
            local markerAnchor = tonumber(field(data, "anchor"))
            if (owner ~= "" and markerOwner == owner) or (markerOwner == "" and markerAnchor == anchor) then
                return markerFrame, marker, data
            end
        end
    end
    return nil, nil, nil
end

local function ensure_track(timeline, name)
    for index = 1, timeline:GetTrackCount("audio") do
        if timeline:GetTrackName("audio", index) == name then return index end
    end
    if not timeline:AddTrack("audio", "stereo") then return nil end
    local index = timeline:GetTrackCount("audio")
    timeline:SetTrackName("audio", index, name)
    return index
end

local function find_media(folder, path)
    if not folder then return nil end
    for _, item in ipairs(folder:GetClipList() or {}) do
        if item:GetClipProperty("File Path") == path then return item end
    end
    for _, child in ipairs(folder:GetSubFolderList() or {}) do
        local found = find_media(child, path)
        if found then return found end
    end
    return nil
end

local function remove_link(timeline, data, markerFrame)
    local itemName = field(data, "item")
    local doomed = {}
    for index = 1, timeline:GetTrackCount("audio") do
        for _, item in ipairs(timeline:GetItemListInTrack("audio", index) or {}) do
            if item:GetName() == itemName then table.insert(doomed, item) end
        end
    end
    if #doomed > 0 and not timeline:DeleteClips(doomed, false) then return false end
    timeline:DeleteMarkerAtFrame(markerFrame)
    return true
end

local function add_link(ctx, anchor, owner, originalTc)
    local resolve, manager, project, timeline, mediaPool = ctx.resolve, ctx.manager, ctx.project, ctx.timeline, ctx.mediaPool
    local variant = math.max(0, math.min(#ctx.resources - 1, math.floor(ctx.variant or 0)))
    local offset = math.floor(ctx.offset or 0)
    local targetFrame = anchor + offset
    local timelineStart = tonumber(timeline:GetStartFrame()) or 0
    if targetFrame < timelineStart then return status(ctx.tool, "偏移后的音频早于时间线起点", true) end
    local trackIndex = ensure_track(timeline, ctx.trackName)
    if not trackIndex then return status(ctx.tool, "无法创建或找到音轨 " .. ctx.trackName, true) end
    local path = map_path(ctx.comp, ctx.resources[variant + 1])
    if not path then return status(ctx.tool, "无法解析音效资源", true) end
    local probe = io.open(path, "rb")
    if not probe then return status(ctx.tool, "音效资源不存在：" .. path, true) end
    probe:close()
    local mediaItem = find_media(mediaPool:GetRootFolder(), path)
    if not mediaItem then
        local imported = resolve:GetMediaStorage():AddItemListToMediaPool({path}) or {}
        mediaItem = imported[1]
    end
    if not mediaItem then return status(ctx.tool, "音效导入媒体池失败", true) end
    local fps = tonumber(timeline:GetSetting("timelineFrameRate")) or 30
    local sourceFrames = tonumber(mediaItem:GetClipProperty("Frames")) or math.max(1, math.floor(fps * 0.8))
    local itemName = "FSC_SL_V002_" .. tostring(anchor) .. "_" .. tostring(variant + 1)
    local appended = mediaPool:AppendToTimeline({{
        mediaPoolItem = mediaItem, startFrame = 0, endFrame = sourceFrames - 1,
        mediaType = 2, trackIndex = trackIndex, recordFrame = targetFrame
    }}) or {}
    local inserted = appended[1]
    timeline:SetCurrentTimecode(originalTc)
    if not inserted then return status(ctx.tool, "Resolve 拒绝插入音效", true) end
    inserted:SetName(itemName)
    pcall(function() inserted:SetClipColor("Cyan") end)
    local data = MARKER_PREFIX .. "effect=" .. ctx.effectId .. "|owner=" .. owner
        .. "|anchor=" .. tostring(anchor) .. "|target=" .. tostring(targetFrame)
        .. "|item=" .. itemName .. "|track=" .. ctx.trackName
        .. "|variant=" .. tostring(variant) .. "|offset=" .. tostring(offset)
    local markerFrame = math.max(0, anchor - timelineStart)
    local markerOk = timeline:AddMarker(markerFrame, "Cyan", "FSC SoundLink", "已关联配套音效", 1, data)
    if not markerOk then
        timeline:DeleteClips({inserted}, false)
        return status(ctx.tool, "无法写入关联标记，已回滚音频", true)
    end
    manager:SaveProject()
    return status(ctx.tool, string.format("已关联：%s / %s / 偏移 %d 帧", ctx.trackName, tostring(variant + 1), offset), false)
end

function M.run(options)
    local resolve, manager, project, timeline, mediaPool = resolve_context()
    if not resolve or not project or not timeline or not mediaPool then
        return status(options.tool, "没有活动工程或时间线", true)
    end
    local mode = math.floor(tonumber(options.tool:GetInput("AnchorMode")) or 0)
    local anchor, owner, originalTc = anchor_for(timeline, project, mode, options.comp)
    if not anchor then return status(options.tool, "无法解析当前锚点", true) end
    local markerFrame, marker, data = find_link(timeline, options.effectId, owner, anchor)
    if options.action == "delete" then
        if not data then return status(options.tool, "当前效果没有关联音效", true) end
        if not remove_link(timeline, data, markerFrame) then return status(options.tool, "删除关联音效失败", true) end
        manager:SaveProject()
        return status(options.tool, "关联音效已删除", false)
    end
    if options.action == "add" and data then return status(options.tool, "已经关联，未重复添加", false) end
    if options.action == "resync" and data then
        if not remove_link(timeline, data, markerFrame) then return status(options.tool, "重新同步前删除旧音效失败", true) end
    end
    local ctx = {
        resolve = resolve, manager = manager, project = project, timeline = timeline, mediaPool = mediaPool,
        tool = options.tool, comp = options.comp, effectId = options.effectId, resources = options.resources,
        variant = tonumber(options.tool:GetInput("Variant")) or 0,
        offset = tonumber(options.tool:GetInput("OffsetFrames")) or 0,
        trackName = tostring(options.tool:GetInput("TrackName") or "SFX")
    }
    return add_link(ctx, anchor, owner, originalTc)
end

return M
'''


def runner_script(action: str) -> str:
    resources = ", ".join(
        quote(f"Templates:/Edit/Titles/{PACKAGE_FOLDER}/Resources/Audio/{name}")
        for name, *_ in VARIANTS
    )
    engine = quote(f"Templates:/Edit/Titles/{PACKAGE_FOLDER}/Resources/Scripts/{ENGINE_PATH.name}")
    return f'''local mapper = comp and comp:GetApp() or nil
local enginePath = mapper and mapper:MapPath({engine}) or nil
if not enginePath then print("[FSC SoundLink] 无法解析共享引擎路径"); return end
local ok, module = pcall(dofile, enginePath)
if not ok or not module then print("[FSC SoundLink] 加载共享引擎失败：" .. tostring(module)); return end
module.run({{ action = {quote(action)}, effectId = {quote(EFFECT_ID)}, tool = tool, comp = comp, resources = {{{resources}}} }})'''


def group_text() -> str:
    raw = f'''{{
\tTools = ordered() {{
\t\t["{SETTING_NAME}"] = GroupOperator {{
\t\t\tCtrlWZoom = false, NameSet = true,
\t\t\tInputs = ordered() {{
\t\t\t\tAnchorMode = Input {{ Value = 0, }}, Variant = Input {{ Value = 1, }}, OffsetFrames = Input {{ Value = 0, }},
\t\t\t\tTrackName = Input {{ Value = "SFX", }}, StatusText = Input {{ Value = "未关联", }},
\t\t\t}},
\t\t\tOutputs = {{ MainOutput1 = InstanceOutput {{ SourceOp = "Merge1", Source = "Output", }}, }},
\t\t\tViewInfo = GroupInfo {{ Pos = {{ 330, 49.5 }}, Flags = {{ AllowPan = false, GridSnap = true, AutoSnap = true, RemoveRouters = true }}, Size = {{ 360, 210, 180, 24 }}, Direction = "Horizontal", PipeStyle = "Direct", }},
\t\t\tTools = ordered() {{
\t\t\t\tBackground1 = Background {{ CtrlWShown = false, Inputs = {{ Width = Input {{ Value = 1920, }}, Height = Input {{ Value = 1080, }}, UseFrameFormatSettings = Input {{ Value = 1, }}, TopLeftRed = Input {{ Value = 0.025, }}, TopLeftGreen = Input {{ Value = 0.04, }}, TopLeftBlue = Input {{ Value = 0.07, }}, TopLeftAlpha = Input {{ Value = 0.92, }}, }}, ViewInfo = OperatorInfo {{ Pos = {{ -110, 0 }} }}, }},
\t\t\t\tText1 = TextPlus {{ CtrlWShown = false, Inputs = {{ GlobalIn = Input {{ Value = 0, }}, GlobalOut = Input {{ Value = 149, }}, Width = Input {{ Value = 1920, }}, Height = Input {{ Value = 1080, }}, UseFrameFormatSettings = Input {{ Value = 1, }}, StyledText = Input {{ Value = "FSC SOUNDLINK / V002\\n添加 · 重新同步 · 删除", }}, Font = Input {{ Value = "Open Sans", }}, Style = Input {{ Value = "Regular", }}, Size = Input {{ Value = 0.07, }}, Red1 = Input {{ Value = 0.2, }}, Green1 = Input {{ Value = 0.88, }}, Blue1 = Input {{ Value = 1, }}, Alpha1 = Input {{ Value = 1, }}, HorizontalJustificationNew = Input {{ Value = 3, }}, VerticalJustificationNew = Input {{ Value = 3, }}, }}, ViewInfo = OperatorInfo {{ Pos = {{ -110, -70 }} }}, }},
\t\t\t\tMerge1 = Merge {{ CtrlWShown = false, Inputs = {{ Background = Input {{ SourceOp = "Background1", Source = "Output", }}, Foreground = Input {{ SourceOp = "Text1", Source = "Output", }}, PerformDepthMerge = Input {{ Value = 0, }}, }}, ViewInfo = OperatorInfo {{ Pos = {{ 55, 0 }} }}, }},
\t\t\t}},
\t\t\tUserControls = ordered() {{
\t\t\t\tAnchorMode = {{ {{ CCS_AddString = "当前播放头" }}, {{ CCS_AddString = "选中片段起点" }}, {{ CCS_AddString = "选中片段中心" }}, {{ CCS_AddString = "选中片段终点" }}, LINKS_Name = "对齐锚点", LINKID_DataType = "Number", INPID_InputControl = "ComboControl", INP_MinAllowed = 0, INP_MaxAllowed = 3, INP_Default = 0, ICS_ControlPage = "Controls", }},
\t\t\t\tVariant = {{ {{ CCS_AddString = "轻" }}, {{ CCS_AddString = "中" }}, {{ CCS_AddString = "重" }}, LINKS_Name = "声音变体", LINKID_DataType = "Number", INPID_InputControl = "ComboControl", INP_MinAllowed = 0, INP_MaxAllowed = 2, INP_Default = 1, ICS_ControlPage = "Controls", }},
\t\t\t\tOffsetFrames = {{ LINKS_Name = "时间偏移（帧）", LINKID_DataType = "Number", INPID_InputControl = "SliderControl", INP_Integer = true, INP_MinAllowed = -90, INP_MaxAllowed = 90, INP_MinScale = -30, INP_MaxScale = 30, INP_Default = 0, ICS_ControlPage = "Controls", }},
\t\t\t\tTrackName = {{ LINKS_Name = "目标音轨名称", LINKID_DataType = "Text", INPID_InputControl = "TextEditControl", TEC_Lines = 1, ICS_ControlPage = "Controls", }},
\t\t\t\tAddSound = {{ LINKS_Name = "🔊 添加配套音效", LINKID_DataType = "Number", INPID_InputControl = "ButtonControl", INP_External = false, BTNCS_Execute = {quote(runner_script('add'))}, ICS_ControlPage = "Controls", }},
\t\t\t\tResyncSound = {{ LINKS_Name = "↻ 重新同步", LINKID_DataType = "Number", INPID_InputControl = "ButtonControl", INP_External = false, BTNCS_Execute = {quote(runner_script('resync'))}, ICS_ControlPage = "Controls", }},
\t\t\t\tDeleteSound = {{ LINKS_Name = "− 删除配套音效", LINKID_DataType = "Number", INPID_InputControl = "ButtonControl", INP_External = false, BTNCS_Execute = {quote(runner_script('delete'))}, ICS_ControlPage = "Controls", }},
\t\t\t\tStatusText = {{ LINKS_Name = "关联状态", LINKID_DataType = "Text", INPID_InputControl = "TextEditControl", TEC_Lines = 1, INP_Passive = true, ICS_ControlPage = "Controls", }},
\t\t\t}},
\t\t}},
\t}},
\tActiveTool = "{SETTING_NAME}"
}}'''
    return apply_author_metadata(raw, semver="0.2.0", iteration="V002") + "\n"


def comp_text(setting: str) -> str:
    footer = f'\n\t}},\n\tActiveTool = "{SETTING_NAME}"\n}}'
    media_out = f'''\n\t\tMediaOut1 = MediaOut {{ Inputs = {{ Input = Input {{ SourceOp = "{SETTING_NAME}", Source = "MainOutput1", }}, }}, ViewInfo = OperatorInfo {{ Pos = {{ 550, 49.5 }} }}, }},'''
    if footer not in setting:
        raise RuntimeError("unexpected V002 setting footer")
    return setting.replace(footer, media_out + footer, 1)


def write_wav(path: Path, duration: float, frequency: float, strength: float, seed: int) -> None:
    rate = 48_000
    rng = random.Random(seed)
    previous = 0.0
    frames = bytearray()
    for index in range(round(rate * duration)):
        time = index / rate
        envelope = math.sin(math.pi * min(1.0, time / duration)) ** 1.5
        previous = previous * 0.84 + rng.uniform(-1.0, 1.0) * 0.16
        hit_time = time - duration * 0.44
        hit = 0.0 if hit_time < 0 else math.sin(2 * math.pi * frequency * hit_time) * math.exp(-hit_time * 20) * strength
        sample = int(max(-0.95, min(0.95, previous * envelope * strength * 0.55 + hit)) * 32767)
        frames.extend(struct.pack("<hh", sample, sample))
    path.parent.mkdir(parents=True, exist_ok=True)
    with wave.open(str(path), "wb") as output:
        output.setnchannels(2); output.setsampwidth(2); output.setframerate(rate); output.writeframes(frames)


def build() -> None:
    VERSION_DIR.mkdir(parents=True, exist_ok=True)
    ENGINE_PATH.parent.mkdir(parents=True, exist_ok=True)
    ENGINE_PATH.write_text(ENGINE_LUA, encoding="utf-8")
    setting = group_text()
    SETTING_PATH.write_text(setting, encoding="utf-8")
    COMP_PATH.write_text(comp_text(setting), encoding="utf-8")
    for index, (name, duration, frequency, strength) in enumerate(VARIANTS):
        write_wav(AUDIO_DIR / name, duration, frequency, strength, 2139948 + index)
    (VERSION_DIR / "version.json").write_text(json.dumps({"iteration": "V002", "version": "0.2.0", "status": "experimental", "setting": SETTING_PATH.name, "package": PACKAGE_PATH.name, "engine": f"Resources/Scripts/{ENGINE_PATH.name}", "testProject": "测试工程/FSC_检查器音效按钮测试_V002.drp"}, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    package_root = f"Edit/Titles/{PACKAGE_FOLDER}"
    with zipfile.ZipFile(PACKAGE_PATH, "w", zipfile.ZIP_DEFLATED) as archive:
        archive.write(SETTING_PATH, f"{package_root}/{SETTING_PATH.name}")
        archive.write(ENGINE_PATH, f"{package_root}/Resources/Scripts/{ENGINE_PATH.name}")
        for name, *_ in VARIANTS:
            archive.write(AUDIO_DIR / name, f"{package_root}/Resources/Audio/{name}")
    DIST_PATH.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(PACKAGE_PATH, DIST_PATH)
    family = json.loads((FAMILY_DIR / "template.series.json").read_text(encoding="utf-8"))
    family["defaultIteration"] = 2
    (FAMILY_DIR / "template.series.json").write_text(json.dumps(family, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    for path in (SETTING_PATH, COMP_PATH, ENGINE_PATH, PACKAGE_PATH, DIST_PATH): print(path)


if __name__ == "__main__":
    build()
