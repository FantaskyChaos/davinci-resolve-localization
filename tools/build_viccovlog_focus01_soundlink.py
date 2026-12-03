#!/usr/bin/env python3
from __future__ import annotations
import json, shutil
from pathlib import Path
from fusion_author_metadata import quote

ROOT=Path(__file__).resolve().parents[1]
SOURCE=ROOT/'Edit 2/Transitions/ViccoVlog/标准转场 V2/焦点 01.setting'
OUT=ROOT/'其他/桌面交互模板/ViccoVlog焦点01音效联动/V003'
SETTING=OUT/'焦点 01_快门联动.setting'; AUDIO_OUT=OUT/'Resources/相机快门声_佳能.wav'; ENGINE=OUT/'Resources/FSC_SoundLinkEngine.lua'; PACKAGE=OUT/'焦点 01_快门联动.drfx'
AUDIO=ROOT/'其他/桌面交互模板/ViccoVlog焦点01音效联动/V002/Resources/相机快门声_佳能.wav'
INSTALL_FOLDER='ViccoVlog_Focus01_ShutterLink'
EFFECT_ID='com.viccovlog.standard.focus01'
ENGINE_SOURCE=ROOT/'其他/Fusion检查器音效联动测试_InspectorSFXLink/V002/Resources/Scripts/FSC_SoundLinkEngine.lua'

def runner(action):
    ep=quote(f'Templates:/Edit/Transitions/{INSTALL_FOLDER}/Resources/FSC_SoundLinkEngine.lua')
    ap=quote(f'Templates:/Edit/Transitions/{INSTALL_FOLDER}/Resources/{AUDIO_OUT.name}')
    return f'''local mapper=comp and comp:GetApp() or nil\nlocal enginePath=mapper and mapper:MapPath({ep}) or nil\nif not enginePath then print("[ViccoVlog Focus01] 联动引擎路径无法解析"); return end\nlocal ok,module=pcall(dofile,enginePath)\nif not ok or not module then print("[ViccoVlog Focus01] 联动引擎加载失败："..tostring(module)); return end\nmodule.run({{action={quote(action)},effectId={quote(EFFECT_ID)},tool=tool,comp=comp,resources={{{ap}}}}})'''

def build():
    if not SOURCE.is_file() or not AUDIO.is_file(): raise SystemExit('source setting or audio missing')
    OUT.mkdir(parents=True,exist_ok=True); (OUT/'Resources').mkdir(exist_ok=True)
    text=SOURCE.read_text(encoding='utf-8')
    text=text.replace('焦点 01', '焦点 01_快门联动')
    text=text.replace('ActiveTool = "Focus01_快门联动"', 'ActiveTool = "Focus01"')
    text=text.replace('Setting:SettingPackage/Resources/', 'Setting:Resources/')
    anchor='''\t\t\t\tUIManagerButton = {'''
    pos=text.find(anchor)
    if pos<0: raise SystemExit('outer UIManagerButton not found')
    end=text.find('\n\t\t\t\t}',pos)
    controls=f'''\t\t\t\tSoundLinkAnchor = {{ {{ CCS_AddString = "当前播放头" }}, LINKS_Name = "快门声对齐锚点", LINKID_DataType = "Number", INPID_InputControl = "ComboControl", INP_MinAllowed = 0, INP_MaxAllowed = 0, INP_Default = 0, ICS_ControlPage = "SoundLink", }},\n\t\t\t\tSoundLinkOffset = {{ LINKS_Name = "快门声偏移（帧）", LINKID_DataType = "Number", INPID_InputControl = "SliderControl", INP_Integer = true, INP_MinAllowed = -90, INP_MaxAllowed = 90, INP_Default = 0, ICS_ControlPage = "SoundLink", }},\n\t\t\t\tSoundLinkTrack = {{ LINKS_Name = "目标音轨名称", LINKID_DataType = "Text", INPID_InputControl = "TextEditControl", TEC_Lines = 1, ICS_ControlPage = "SoundLink", }},\n\t\t\t\tAddShutterSound = {{ LINKS_Name = "🔊 添加佳能快门声", LINKID_DataType = "Number", INPID_InputControl = "ButtonControl", INP_External = false, BTNCS_Execute = {quote(runner('add'))}, ICS_ControlPage = "SoundLink", }},\n\t\t\t\tResyncShutterSound = {{ LINKS_Name = "↻ 重新同步快门声", LINKID_DataType = "Number", INPID_InputControl = "ButtonControl", INP_External = false, BTNCS_Execute = {quote(runner('resync'))}, ICS_ControlPage = "SoundLink", }},\n\t\t\t\tDeleteShutterSound = {{ LINKS_Name = "− 删除快门声", LINKID_DataType = "Number", INPID_InputControl = "ButtonControl", INP_External = false, BTNCS_Execute = {quote(runner('delete'))}, ICS_ControlPage = "SoundLink", }},\n\t\t\t\tSoundLinkStatus = {{ LINKS_Name = "快门声关联状态", LINKID_DataType = "Text", INPID_InputControl = "TextEditControl", INP_Passive = true, ICS_ControlPage = "SoundLink", }},\n'''
    controls=controls.replace('SoundLinkTrack = { LINKS_Name = "目标音轨名称", LINKID_DataType = "Text", INPID_InputControl = "TextEditControl", TEC_Lines = 1, ICS_ControlPage = "SoundLink", },', 'SoundLinkTrackIndex = { LINKS_Name = "目标音轨编号（A1/A2…）", LINKID_DataType = "Number", INPID_InputControl = "SliderControl", INP_Integer = true, INP_MinAllowed = 1, INP_MaxAllowed = 999, INP_MinScale = 1, INP_MaxScale = 8, INP_Default = 1, ICS_ControlPage = "SoundLink", },')
    text=text[:pos]+controls+text[pos:]
    text=text.replace('Inputs = ordered() {\n\t\t\t\tComments', 'Inputs = ordered() {\n\t\t\t\tSoundLinkAnchor = Input { Value = 0, }, SoundLinkOffset = Input { Value = 0, }, SoundLinkTrackIndex = Input { Value = 1, }, SoundLinkStatus = Input { Value = "未关联", },\n\t\t\t\tComments',1)
    SETTING.write_text(text,encoding='utf-8')
    if AUDIO.resolve() != AUDIO_OUT.resolve(): shutil.copy2(AUDIO,AUDIO_OUT)
    engine=ENGINE_SOURCE.read_text(encoding='utf-8')
    for old,new in [('AnchorMode','SoundLinkAnchor'),('OffsetFrames','SoundLinkOffset'),('TrackName','SoundLinkTrackIndex'),('StatusText','SoundLinkStatus')]: engine=engine.replace(f'"{old}"',f'"{new}"')
    engine=engine.replace('local function ensure_track(timeline, name)\n    for index = 1, timeline:GetTrackCount("audio") do\n        if timeline:GetTrackName("audio", index) == name then return index end\n    end\n    if not timeline:AddTrack("audio", "stereo") then return nil end\n    local index = timeline:GetTrackCount("audio")\n    timeline:SetTrackName("audio", index, name)\n    return index\nend', 'local function ensure_track(timeline, requested)\n    local wanted = math.max(1, math.floor(tonumber(requested) or 1))\n    while timeline:GetTrackCount("audio") < wanted do\n        if not timeline:AddTrack("audio", "stereo") then return nil end\n    end\n    return wanted\nend')
    engine=engine.replace('local function resolve_context()\n    local resolve = nil\n    if bmd and bmd.scriptapp then', 'local function resolve_context(activeComp)\n    local resolve = nil\n    if activeComp and activeComp.GetApp then\n        pcall(function() resolve = activeComp:GetApp():GetResolve() end)\n    end\n    if not resolve and bmd and bmd.scriptapp then')
    engine=engine.replace('function M.run(options)\n    local resolve', 'function M.run(options)\n    status(options.tool, "正在执行：" .. tostring(options.action), false)\n    local resolve')
    engine=engine.replace('resolve_context()\n    if not resolve', 'resolve_context(options.comp)\n    if not resolve')
    # Stage markers make Resolve 21.1 failures observable instead of leaving a generic spinner.
    engine=engine.replace('    local anchor, owner, originalTc = anchor_for(timeline, project, mode, options.comp)', '    status(options.tool, "阶段1：工程和时间线已取得", false)\n    local anchor, owner, originalTc = anchor_for(timeline, project, mode, options.comp)')
    engine=engine.replace('    local markerFrame, marker, data = find_link(timeline, options.effectId, owner, anchor)', '    status(options.tool, "阶段2：正在定位转场片段", false)\n    local markerFrame, marker, data = find_link(timeline, options.effectId, owner, anchor)')
    engine=engine.replace('    local trackIndex = ensure_track(timeline, ctx.trackName)', '    status(ctx.tool, "阶段3：正在读取或创建音轨", false)\n    local trackIndex = ensure_track(timeline, ctx.trackName)')
    engine=engine.replace('    local path = map_path(ctx.comp, ctx.resources[variant + 1])', '    status(ctx.tool, "阶段4：正在解析音效路径", false)\n    local path = map_path(ctx.comp, ctx.resources[variant + 1])')
    engine=engine.replace('    local mediaItem = find_media(mediaPool:GetRootFolder(), path)', '    status(ctx.tool, "阶段5：正在检查媒体池", false)\n    local mediaItem = find_media(mediaPool:GetRootFolder(), path)')
    engine=engine.replace('        local imported = resolve:GetMediaStorage():AddItemListToMediaPool({path}) or {}', '        status(ctx.tool, "阶段6：正在导入媒体池", false)\n        local imported = resolve:GetMediaStorage():AddItemListToMediaPool({path}) or {}')
    engine=engine.replace('    local appended = mediaPool:AppendToTimeline({{', '    status(ctx.tool, "阶段7：正在插入时间线", false)\n    local appended = mediaPool:AppendToTimeline({{')
    engine=engine.replace('if mapper and mapper.MapPath then','if mapper and mapper.MapPath then').replace('    return nil\nend\n\nlocal function timecode_frame','    if tostring(value):sub(1,1) == "/" then return value end\n    return nil\nend\n\nlocal function timecode_frame')
    ENGINE.write_text(engine,encoding='utf-8')
    with __import__('zipfile').ZipFile(PACKAGE,'w',__import__('zipfile').ZIP_DEFLATED) as z:
        root=f'Edit/Transitions/{INSTALL_FOLDER}'; z.write(SETTING,f'{root}/{SETTING.name}'); z.write(ENGINE,f'{root}/Resources/{ENGINE.name}'); z.write(AUDIO_OUT,f'{root}/Resources/{AUDIO_OUT.name}')
    (OUT/'version.json').write_text(json.dumps({'iteration':'V003','version':'0.3.0','status':'experimental','source':str(SOURCE.relative_to(ROOT)),'audio':'Resources/相机快门声_佳能.wav'},ensure_ascii=False,indent=2)+'\n',encoding='utf-8')
    (ROOT/'dist').mkdir(exist_ok=True); shutil.copy2(PACKAGE,ROOT/'dist'/PACKAGE.name)
    print(SETTING); print(PACKAGE)
if __name__=='__main__': build()
