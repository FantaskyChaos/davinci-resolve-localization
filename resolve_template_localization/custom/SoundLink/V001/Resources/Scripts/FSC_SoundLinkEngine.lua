local M = {}

local PREFIX = "[FSC 音效联动] "
local DEFAULT_TARGET_VOLUME_DB = -12
local DEFAULT_END_OFFSET_FRAMES = 24

local function log(message)
    print(PREFIX .. tostring(message))
end

local function status(tool, message, isError)
    local text = (isError and "失败：" or "") .. tostring(message)
    if tool then
        pcall(function() tool:SetInput("SoundLinkStatus", text) end)
    end
    log(text)
    return not isError
end

local function sanitize_key(value)
    local key = tostring(value or ""):gsub("[^%w%-]", "_")
    if key == "" then return "unknown" end
    return key
end

local function resolve_context(activeComp)
    local resolve = nil
    if activeComp and activeComp.GetApp then
        pcall(function() resolve = activeComp:GetApp():GetResolve() end)
    end
    if not resolve and bmd and bmd.scriptapp then
        local ok, value = pcall(function() return bmd.scriptapp("Resolve") end)
        if ok then resolve = value end
    end
    local manager = resolve and resolve:GetProjectManager() or nil
    local project = manager and manager:GetCurrentProject() or nil
    local timeline = project and project:GetCurrentTimeline() or nil
    local mediaPool = project and project:GetMediaPool() or nil
    return resolve, manager, project, timeline, mediaPool
end

local function map_path(comp, value)
    if not value or value == "" then return nil end
    local mapper = comp and comp:GetApp() or nil
    if mapper and mapper.MapPath then
        local ok, path = pcall(function() return mapper:MapPath(value) end)
        if ok and path and path ~= "" then return path end
    end
    if tostring(value):sub(1, 1) == "/" or tostring(value):match("^%a:[\\/]") then
        return value
    end
    return nil
end

local function timecode_frame(timeline, fps)
    local tc = tostring(timeline:GetCurrentTimecode() or "")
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

local function item_matches_host(item, hostType)
    if not item then return false end
    local ok, itemType = pcall(function() return item:GetType() end)
    if not ok then
        return hostType ~= "transition"
    end
    if hostType == "transition" then
        return itemType == "transition"
    elseif hostType == "title" then
        return itemType ~= "transition"
    end
    return true
end

local function comp_owner(timeline, activeComp, hostType)
    if not activeComp then return nil, "", "activeComp 为空" end
    local activeKey = tostring(activeComp)
    local trackCount = tonumber(timeline:GetTrackCount("video")) or 0
    local inspected = 0
    for trackIndex = 1, trackCount do
        for _, item in ipairs(timeline:GetItemListInTrack("video", trackIndex) or {}) do
            inspected = inspected + 1
            if item_matches_host(item, hostType) then
                local okCount, count = pcall(function() return tonumber(item:GetFusionCompCount()) or 0 end)
                if okCount and count > 0 then
                    for compIndex = 1, count do
                        local candidate = item:GetFusionCompByIndex(compIndex)
                        if candidate and tostring(candidate) == activeKey then
                            local idOk, id = pcall(function() return item:GetUniqueId() end)
                            return item, idOk and tostring(id or "") or "", "comp_owner"
                        end
                    end
                end
            end
        end
    end
    return nil, "", string.format("comp_owner 未命中（遍历 %d 条轨 / %d 个片段）", trackCount, inspected)
end

local function selected_owner(timeline, hostType)
    local okSel, selected = pcall(function() return timeline:GetSelectedClips() end)
    if not okSel or type(selected) ~= "table" then
        return nil, "", "GetSelectedClips 不可用"
    end
    for _, item in ipairs(selected) do
        if item_matches_host(item, hostType) then
            local idOk, id = pcall(function() return item:GetUniqueId() end)
            return item, idOk and tostring(id or "") or "", "selected_owner"
        end
    end
    return nil, "", string.format("selected_owner 未命中（选中 %d 项）", #selected)
end

local function locate_host(timeline, activeComp, hostType)
    local item, owner, via1 = comp_owner(timeline, activeComp, hostType)
    if item then return item, owner, via1 end
    local selItem, selOwner, via2 = selected_owner(timeline, hostType)
    if selItem then return selItem, selOwner, via2 end
    return nil, "", via1 .. "；" .. via2
end

local function item_bounds(item)
    if not item then return nil, nil end
    local startOk, startFrame = pcall(function() return tonumber(item:GetStart(true)) end)
    local endOk, endFrame = pcall(function() return tonumber(item:GetEnd(true)) end)
    if not startOk or not endOk or not startFrame or not endFrame or endFrame <= startFrame then
        return nil, nil
    end
    return math.floor(startFrame + 0.5), math.floor(endFrame + 0.5)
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

local function media_item(resolve, mediaPool, path)
    local item = find_media(mediaPool:GetRootFolder(), path)
    if item then return item end
    local storage = resolve:GetMediaStorage()
    local imported = storage and storage:AddItemListToMediaPool({path}) or {}
    return imported[1]
end

local function little_endian(bytes)
    local value = 0
    for index = #bytes, 1, -1 do
        value = value * 256 + bytes:byte(index)
    end
    return value
end

local function wav_frames(path, fps)
    -- Resolve leaves Frames blank for WAVs; compute exact frames from RIFF PCM data.
    local file = io.open(path, "rb")
    if not file then return nil end
    local header = file:read(12)
    if not header or header:sub(1, 4) ~= "RIFF" or header:sub(9, 12) ~= "WAVE" then
        file:close()
        return nil
    end
    local byteRate, dataSize = nil, nil
    while true do
        local chunk = file:read(8)
        if not chunk or #chunk < 8 then break end
        local id, size = chunk:sub(1, 4), little_endian(chunk:sub(5, 8))
        if id == "fmt " and size >= 16 then
            local fmt = file:read(16)
            if not fmt or #fmt < 16 then break end
            byteRate = little_endian(fmt:sub(9, 12))
            file:seek("cur", size - 16 + size % 2)
        else
            if id == "data" then dataSize = size end
            file:seek("cur", size + size % 2)
        end
        if byteRate and dataSize then break end
    end
    file:close()
    if not byteRate or byteRate <= 0 or not dataSize then return nil end
    return math.max(1, math.floor(dataSize / byteRate * fps + 0.5))
end

local function media_frames(item, fps, path)
    local samplesLength = path and wav_frames(path, fps) or nil
    if samplesLength then return samplesLength end
    local frames = tonumber(item:GetClipProperty("Frames"))
    if frames and frames > 0 then return math.max(1, math.floor(frames + 0.5)) end
    local duration = item:GetClipProperty("Duration")
    if type(duration) == "number" and duration > 0 then
        return math.max(1, math.floor(duration * fps + 0.5))
    end
    local text = tostring(duration or "")
    local hh, mm, ss, ff = text:match("^(%d+):(%d+):(%d+)[:;](%d+)$")
    if hh then
        local sourceFps = tonumber(item:GetClipProperty("FPS")) or fps
        local seconds = tonumber(hh) * 3600 + tonumber(mm) * 60 + tonumber(ss)
            + tonumber(ff) / math.max(1, sourceFps)
        return math.max(1, math.floor(seconds * fps + 0.5))
    end
    return math.max(1, math.floor(fps + 0.5))
end

local function track_has_overlap(timeline, trackIndex, ranges)
    for _, existing in ipairs(timeline:GetItemListInTrack("audio", trackIndex) or {}) do
        local okStart, existingStart = pcall(function() return tonumber(existing:GetStart(true)) end)
        local okEnd, existingEnd = pcall(function() return tonumber(existing:GetEnd(true)) end)
        if not okStart or not okEnd or not existingStart or not existingEnd then
            return true
        end
        for _, range in ipairs(ranges or {}) do
            if range.finish > range.start
                and existingStart < range.finish and existingEnd > range.start then
                return true
            end
        end
    end
    return false
end

local function ensure_track_index(timeline, requested, newTrackName)
    local index = math.min(999, math.max(1, math.floor(tonumber(requested) or 1)))
    local created = (tonumber(timeline:GetTrackCount("audio")) or 0) < index
    while (tonumber(timeline:GetTrackCount("audio")) or 0) < index do
        if not timeline:AddTrack("audio", "stereo") then return nil end
    end
    if newTrackName and created then
        pcall(function() timeline:SetTrackName("audio", index, newTrackName) end)
    end
    return index
end

local function choose_empty_track(timeline, requested, ranges, excluded, newTrackName)
    local count = tonumber(timeline:GetTrackCount("audio")) or 0
    local startAt = math.min(999, math.max(1, math.floor(tonumber(requested) or 1)))
    if count > 0 then
        local first = math.min(count, startAt)
        for offset = 0, count - 1 do
            local index = ((first - 1 + offset) % count) + 1
            if index ~= excluded and not track_has_overlap(timeline, index, ranges) then
                return index
            end
        end
    end
    local createAt = math.max(count + 1, startAt)
    if excluded and createAt == excluded then createAt = createAt + 1 end
    return ensure_track_index(timeline, createAt, newTrackName or "音效联动")
end

local function resolve_track_for_ranges(timeline, trackMode, requestedTrack, ranges, excluded, newTrackName)
    -- trackMode: 0 = 添加到空轨道（默认）, 1 = 指定轨道
    if tonumber(trackMode or 0) == 0 then
        local track = choose_empty_track(timeline, requestedTrack, ranges, excluded, newTrackName)
        if not track then return nil, "无法创建空音轨" end
        return track, nil
    end
    local track = ensure_track_index(timeline, requestedTrack, newTrackName or "音效联动")
    if not track then return nil, "无法创建指定音轨 A" .. tostring(requestedTrack) end
    if track_has_overlap(timeline, track, ranges) then
        return nil, string.format("A%d 目标时间段已有音频，请改用「添加到空轨道」或更换轨号", track)
    end
    return track, nil
end

local function append_audio(mediaPool, media, trackIndex, recordFrame, length, name)
    local appended = mediaPool:AppendToTimeline({{
        mediaPoolItem = media,
        startFrame = 0,
        endFrame = length,
        mediaType = 2,
        trackIndex = trackIndex,
        recordFrame = recordFrame,
    }}) or {}
    local inserted = appended[1]
    if not inserted then return nil end
    pcall(function() inserted:SetName(name) end)
    pcall(function() inserted:SetClipColor("Cyan") end)
    return inserted
end

local function set_audio_volume(item, volumeDb)
    if not item then return true end
    local target = tonumber(volumeDb) or DEFAULT_TARGET_VOLUME_DB
    local ok, result = pcall(function()
        return item:SetProperties({AudioVolume = target})
    end)
    if ok and result ~= false then
        local readOk, properties = pcall(function() return item:GetProperties() end)
        local value = readOk and properties and tonumber(properties.AudioVolume) or nil
        if value == nil or math.abs(value - target) < 0.05 then return true end
    end
    local fallbackOk, fallbackResult = pcall(function()
        return item:SetProperty("Volume", target)
    end)
    return fallbackOk and fallbackResult ~= false
end

local function split_records(text)
    local names = {}
    for token in tostring(text or ""):gmatch("[^;|]+") do
        if token ~= "" then table.insert(names, token) end
    end
    return names
end

local function read_tool_input(tool, name, default)
    if not tool then return default end
    local ok, value = pcall(function() return tool:GetInput(name) end)
    if not ok or value == nil then return default end
    return value
end

local function owner_prefix(shortId, owner)
    return "FSC_SL_" .. sanitize_key(shortId) .. "_" .. sanitize_key(owner) .. "_"
end

local function find_owned_audio_items(timeline, tool, shortId, owner)
    local saved = split_records(read_tool_input(tool, "SoundLinkRecords", ""))
    local wanted = {}
    for _, name in ipairs(saved) do wanted[name] = true end
    local prefix = owner and owner ~= "" and owner_prefix(shortId, owner) or nil
    local matches = {}
    local seen = {}
    local trackCount = tonumber(timeline:GetTrackCount("audio")) or 0
    for index = 1, trackCount do
        for _, item in ipairs(timeline:GetItemListInTrack("audio", index) or {}) do
            local name = tostring(item:GetName() or "")
            local matchedByRecord = wanted[name] == true
            local matchedByPrefix = prefix ~= nil and name:sub(1, #prefix) == prefix
            if (matchedByRecord or matchedByPrefix) and not seen[item] then
                seen[item] = true
                table.insert(matches, item)
            end
        end
    end
    return matches
end

local function remove_owned_audio(timeline, tool, shortId, owner)
    local doomed = find_owned_audio_items(timeline, tool, shortId, owner)
    if #doomed == 0 then return false, 0 end
    local ok = timeline:DeleteClips(doomed, false)
    if not ok then return false, #doomed end
    pcall(function() tool:SetInput("SoundLinkRecords", "") end)
    return true, #doomed
end

local function resolve_audio_asset(ctx, resourceRef)
    local path = map_path(ctx.comp, resourceRef)
    if not path then return nil, nil, "无法解析内置音效路径：" .. tostring(resourceRef) end
    local probe = io.open(path, "rb")
    if not probe then return nil, nil, "找不到内置音效文件：" .. path end
    probe:close()
    local media = media_item(ctx.resolve, ctx.mediaPool, path)
    if not media then return nil, nil, "音效导入媒体池失败：" .. path end
    local frames = media_frames(media, ctx.fps, path)
    return media, frames, nil
end

local function insert_and_configure(ctx, placements)
    local inserted = {}
    local names = {}
    for _, p in ipairs(placements) do
        local item = append_audio(ctx.mediaPool, p.media, p.track, p.recordFrame, p.length, p.name)
        if not item then
            if #inserted > 0 then pcall(function() ctx.timeline:DeleteClips(inserted, false) end) end
            return nil, "Resolve 拒绝插入音效片段"
        end
        table.insert(inserted, item)
        table.insert(names, p.name)
        if not set_audio_volume(item, p.volumeDb or ctx.volumeDb) then
            pcall(function() ctx.timeline:DeleteClips(inserted, false) end)
            return nil, "无法写入初始峰值电平（-15 dBFS 校准）"
        end
    end
    pcall(function() ctx.tool:SetInput("SoundLinkRecords", table.concat(names, ";")) end)
    return inserted, nil
end

local function run_dual_bookend(ctx, item, owner)
    local startFrame, endFrame = item_bounds(item)
    if not startFrame then
        return status(ctx.tool, "请选中转场片段并打开其检查器", true)
    end
    local timelineStart = tonumber(ctx.timeline:GetStartFrame()) or 0
    local startMedia, startLength, startErr = resolve_audio_asset(ctx, ctx.resources[1])
    if not startMedia then return status(ctx.tool, startErr, true) end
    local endMedia, endLength, endErr = resolve_audio_asset(ctx, ctx.resources[2])
    if not endMedia then return status(ctx.tool, endErr, true) end

    local endOffset = tonumber(ctx.endOffsetFrames) or DEFAULT_END_OFFSET_FRAMES
    local endLastFrame = endFrame - 1 + endOffset
    local endRecordFrame = endLastFrame - endLength + 1
    if startFrame < timelineStart or endRecordFrame < timelineStart then
        return status(ctx.tool, "音效对齐点早于时间线起点", true)
    end

    local availableStartLength = math.max(0, endRecordFrame - startFrame)
    local startInsertLength = math.min(startLength, availableStartLength)
    if startInsertLength < 2 then
        startInsertLength = math.min(startLength, 2)
    end

    local startRange = {start = startFrame, finish = startFrame + startInsertLength}
    local endRange = {start = endRecordFrame, finish = endRecordFrame + endLength}
    local overlapsStartAndEnd = endRecordFrame < startFrame + startInsertLength

    local startTrack, endTrack, trackErr
    if overlapsStartAndEnd then
        startTrack, trackErr = resolve_track_for_ranges(
            ctx.timeline, ctx.trackMode, ctx.trackIndex, {startRange}, nil, "胶片条音效"
        )
        if not startTrack then return status(ctx.tool, trackErr, true) end
        local endMode = ctx.trackMode
        local endReq = startTrack + 1
        endTrack, trackErr = resolve_track_for_ranges(
            ctx.timeline, endMode, endReq, {endRange}, startTrack, "胶片条结束音"
        )
        if not endTrack then return status(ctx.tool, trackErr, true) end
    else
        startTrack, trackErr = resolve_track_for_ranges(
            ctx.timeline, ctx.trackMode, ctx.trackIndex, {startRange, endRange}, nil, "胶片条音效"
        )
        if not startTrack then return status(ctx.tool, trackErr, true) end
        endTrack = startTrack
    end

    local prefix = owner_prefix(ctx.shortId, owner)
    local placements = {}
    if startInsertLength > 0 then
        table.insert(placements, {
            media = startMedia, track = startTrack, recordFrame = startFrame,
            length = startInsertLength, name = prefix .. "START",
        })
    end
    table.insert(placements, {
        media = endMedia, track = endTrack, recordFrame = endRecordFrame,
        length = endLength, name = prefix .. "END",
    })

    local inserted, err = insert_and_configure(ctx, placements)
    ctx.timeline:SetCurrentTimecode(ctx.originalTc)
    if not inserted then return status(ctx.tool, err, true) end

    local placeMsg = endTrack == startTrack
        and string.format("同轨 A%d", startTrack)
        or string.format("Start A%d / End A%d", startTrack, endTrack)
    return status(ctx.tool, string.format("已联动：%s（峰值≈-15 dBFS）", placeMsg), false)
end

local function run_single_anchor(ctx, item, owner)
    local anchorFrame = nil
    local anchorMode = math.floor(tonumber(read_tool_input(ctx.tool, "SoundLinkAnchor", 0)) or 0)
    -- 0=转场中点, 1=转场首帧, 2=转场末帧, 3=当前播放头
    if anchorMode == 3 or not item then
        if anchorMode ~= 3 and ctx.requireHost then
            return status(ctx.tool, "请选中目标转场并打开其检查器", true)
        end
        anchorFrame = ctx.playhead
    else
        local startFrame, endFrame = item_bounds(item)
        if not startFrame then
            return status(ctx.tool, "无法读取宿主片段起止帧", true)
        end
        if anchorMode == 1 then
            anchorFrame = startFrame
        elseif anchorMode == 2 then
            anchorFrame = math.max(startFrame, endFrame - 1)
        else
            anchorFrame = math.floor((startFrame + endFrame) / 2 + 0.5)
        end
    end
    if not anchorFrame then return status(ctx.tool, "无法解析对齐锚点", true) end

    local variantIdx = math.floor(tonumber(read_tool_input(ctx.tool, "SoundLinkVariant", 1)) or 1)
    variantIdx = math.max(0, math.min(#ctx.resources - 1, variantIdx))
    local offset = math.floor(tonumber(read_tool_input(ctx.tool, "SoundLinkOffset", 0)) or 0)
    local targetFrame = anchorFrame + offset
    local timelineStart = tonumber(ctx.timeline:GetStartFrame()) or 0
    if targetFrame < timelineStart then
        return status(ctx.tool, "偏移后的音频起点早于时间线起点", true)
    end

    local media, length, err = resolve_audio_asset(ctx, ctx.resources[variantIdx + 1])
    if not media then return status(ctx.tool, err, true) end

    local range = {start = targetFrame, finish = targetFrame + length}
    local track, trackErr = resolve_track_for_ranges(
        ctx.timeline, ctx.trackMode, ctx.trackIndex, {range}, nil, "转场音效"
    )
    if not track then return status(ctx.tool, trackErr, true) end

    local itemName = owner_prefix(ctx.shortId, owner ~= "" and owner or tostring(anchorFrame))
        .. "V" .. tostring(variantIdx + 1)
    local inserted, insertErr = insert_and_configure(ctx, {{
        media = media, track = track, recordFrame = targetFrame,
        length = length, name = itemName,
    }})
    ctx.timeline:SetCurrentTimecode(ctx.originalTc)
    if not inserted then return status(ctx.tool, insertErr, true) end

    return status(
        ctx.tool,
        string.format("已联动：A%d / 变体 %d / 偏移 %d 帧（峰值≈-15 dBFS）", track, variantIdx + 1, offset),
        false
    )
end

local function read_v3_timing(ctx, spanFrames)
    local enableInVal = read_tool_input(ctx.tool, "V3EnableIn", nil)
    if enableInVal == nil then enableInVal = read_tool_input(ctx.tool, "MotionTimingEnableIn", nil) end
    local enableOutVal = read_tool_input(ctx.tool, "V3EnableOut", nil)
    if enableOutVal == nil then enableOutVal = read_tool_input(ctx.tool, "MotionTimingEnableOut", nil) end
    local inFramesVal = read_tool_input(ctx.tool, "V3InFrames", nil)
    if inFramesVal == nil then inFramesVal = read_tool_input(ctx.tool, "MotionTimingInFrames", nil) end
    local outFramesVal = read_tool_input(ctx.tool, "V3OutFrames", nil)
    if outFramesVal == nil then outFramesVal = read_tool_input(ctx.tool, "MotionTimingOutFrames", nil) end

    local motionTool = ctx.comp and ctx.comp.FindTool and ctx.comp:FindTool("MotionTiming") or nil
    if motionTool then
        if enableInVal == nil then enableInVal = read_tool_input(motionTool, "EnableIn", 1) end
        if enableOutVal == nil then enableOutVal = read_tool_input(motionTool, "EnableOut", 1) end
        if inFramesVal == nil then inFramesVal = read_tool_input(motionTool, "InFrames", 24) end
        if outFramesVal == nil then outFramesVal = read_tool_input(motionTool, "OutFrames", 16) end
    end

    local enableIn = tonumber(enableInVal or 1) > 0.5
    local enableOut = tonumber(enableOutVal or 1) > 0.5
    local reqIn = enableIn and math.max(1, math.floor(tonumber(inFramesVal or 24) + 0.5)) or 0
    local reqOut = enableOut and math.max(1, math.floor(tonumber(outFramesVal or 16) + 0.5)) or 0

    local actualIn, actualOut = reqIn, reqOut
    if spanFrames > 0 and (reqIn + reqOut) > spanFrames then
        if enableIn and enableOut then
            actualIn = math.max(1, math.floor(spanFrames * reqIn / math.max(1, reqIn + reqOut)))
            actualOut = math.max(1, spanFrames - actualIn)
        elseif enableIn then
            actualIn = spanFrames
        elseif enableOut then
            actualOut = spanFrames
        end
    end
    return enableIn, enableOut, actualIn, actualOut
end

local function run_title_inout(ctx, item, owner)
    local startFrame, endFrame = item_bounds(item)
    if not startFrame then
        return status(ctx.tool, "请选中目标标题片段并打开其检查器", true)
    end
    local spanFrames = math.max(0, endFrame - startFrame - 1)
    local enableIn, enableOut, actualIn, actualOut = read_v3_timing(ctx, spanFrames)
    if not enableIn and not enableOut then
        return status(ctx.tool, "当前标题的入场与出场动画均已关闭，未添加音效", true)
    end

    local offset = math.floor(tonumber(read_tool_input(ctx.tool, "SoundLinkOffset", 0)) or 0)
    local timelineStart = tonumber(ctx.timeline:GetStartFrame()) or 0
    local inRes = ctx.resources[1]
    local outRes = ctx.resources[2] or ctx.resources[1]

    local inMedia, inLength, outMedia, outLength, err
    if enableIn then
        inMedia, inLength, err = resolve_audio_asset(ctx, inRes)
        if not inMedia then return status(ctx.tool, err, true) end
    end
    if enableOut then
        outMedia, outLength, err = resolve_audio_asset(ctx, outRes)
        if not outMedia then return status(ctx.tool, err, true) end
    end

    local inRecord = startFrame + offset
    local outRecord = math.max(startFrame, endFrame - 1 - actualOut) + offset
    if (enableIn and inRecord < timelineStart) or (enableOut and outRecord < timelineStart) then
        return status(ctx.tool, "偏移后的入/出场音效早于时间线起点", true)
    end

    local prefix = owner_prefix(ctx.shortId, owner)
    local placements = {}
    if enableIn and enableOut then
        local inEnd = inRecord + inLength
        local outEnd = outRecord + outLength
        local overlaps = (inRecord < outEnd) and (inEnd > outRecord)
        local inRange = {start = inRecord, finish = inEnd}
        local outRange = {start = outRecord, finish = outEnd}
        local inTrack, outTrack, trackErr
        if overlaps then
            inTrack, trackErr = resolve_track_for_ranges(
                ctx.timeline, ctx.trackMode, ctx.trackIndex, {inRange}, nil, "标题音效"
            )
            if not inTrack then return status(ctx.tool, trackErr, true) end
            outTrack, trackErr = resolve_track_for_ranges(
                ctx.timeline, 0, inTrack + 1, {outRange}, inTrack, "标题出场音"
            )
            if not outTrack then return status(ctx.tool, trackErr, true) end
        else
            inTrack, trackErr = resolve_track_for_ranges(
                ctx.timeline, ctx.trackMode, ctx.trackIndex, {inRange, outRange}, nil, "标题音效"
            )
            if not inTrack then return status(ctx.tool, trackErr, true) end
            outTrack = inTrack
        end
        table.insert(placements, {
            media = inMedia, track = inTrack, recordFrame = inRecord, length = inLength, name = prefix .. "IN",
        })
        table.insert(placements, {
            media = outMedia, track = outTrack, recordFrame = outRecord, length = outLength, name = prefix .. "OUT",
        })
    elseif enableIn then
        local inTrack, trackErr = resolve_track_for_ranges(
            ctx.timeline, ctx.trackMode, ctx.trackIndex, {{start = inRecord, finish = inRecord + inLength}}, nil, "标题音效"
        )
        if not inTrack then return status(ctx.tool, trackErr, true) end
        table.insert(placements, {
            media = inMedia, track = inTrack, recordFrame = inRecord, length = inLength, name = prefix .. "IN",
        })
    else
        local outTrack, trackErr = resolve_track_for_ranges(
            ctx.timeline, ctx.trackMode, ctx.trackIndex, {{start = outRecord, finish = outRecord + outLength}}, nil, "标题音效"
        )
        if not outTrack then return status(ctx.tool, trackErr, true) end
        table.insert(placements, {
            media = outMedia, track = outTrack, recordFrame = outRecord, length = outLength, name = prefix .. "OUT",
        })
    end

    local inserted, insertErr = insert_and_configure(ctx, placements)
    ctx.timeline:SetCurrentTimecode(ctx.originalTc)
    if not inserted then return status(ctx.tool, insertErr, true) end

    local segs = {}
    if enableIn then table.insert(segs, string.format("入场(%d帧)", actualIn)) end
    if enableOut then table.insert(segs, string.format("出场(%d帧)", actualOut)) end
    return status(
        ctx.tool,
        string.format("已联动：%s → A%d（峰值≈-15 dBFS）", table.concat(segs, " + "), placements[1].track),
        false
    )
end

function M.run(options)
    if not options or not options.tool then
        log("缺少 tool 参数")
        return false
    end
    local resolve, manager, project, timeline, mediaPool = resolve_context(options.comp)
    if not resolve or not project or not timeline or not mediaPool then
        return status(options.tool, "没有活动工程或时间线", true)
    end

    local fps = tonumber(timeline:GetSetting("timelineFrameRate"))
        or tonumber(project:GetSetting("timelineFrameRate")) or 30
    local playhead, originalTc = timecode_frame(timeline, fps)
    if not playhead then
        return status(options.tool, "无法解析当前时间线时间码：" .. tostring(originalTc), true)
    end

    local hostType = options.hostType or "auto"
    local mode = options.mode or "single_anchor"
    local shortId = options.shortId or options.effectId or "SL"

    local item, owner, locateDetail = locate_host(timeline, options.comp, hostType)
    if not item then
        log("宿主反查细节：" .. tostring(locateDetail))
    end

    local existing = find_owned_audio_items(timeline, options.tool, shortId, owner)
    if options.action == "delete" then
        if #existing == 0 then
            return status(options.tool, "当前模板没有已关联的音效", true)
        end
        local removed, count = remove_owned_audio(timeline, options.tool, shortId, owner)
        if not removed then
            return status(options.tool, "删除关联音效失败", true)
        end
        return status(options.tool, string.format("已删除 %d 段关联音效", count), false)
    end

    if options.action == "add" and #existing > 0 then
        return status(options.tool, "已关联音效，未重复添加（如需更新请点重新同步）", false)
    end

    if options.action == "resync" and #existing > 0 then
        local removed = remove_owned_audio(timeline, options.tool, shortId, owner)
        if not removed then
            return status(options.tool, "重新同步前删除旧音效失败", true)
        end
    end

    local ctx = {
        resolve = resolve,
        manager = manager,
        project = project,
        timeline = timeline,
        mediaPool = mediaPool,
        tool = options.tool,
        comp = options.comp,
        fps = fps,
        playhead = playhead,
        originalTc = originalTc,
        effectId = options.effectId or "com.fsc.soundlink",
        shortId = shortId,
        mode = mode,
        hostType = hostType,
        requireHost = options.requireHost ~= false,
        endOffsetFrames = options.endOffsetFrames or DEFAULT_END_OFFSET_FRAMES,
        volumeDb = options.volumeDb or DEFAULT_TARGET_VOLUME_DB,
        resources = options.resources or {},
        trackMode = tonumber(read_tool_input(options.tool, "SoundLinkTrackMode", 0)) or 0,
        trackIndex = tonumber(read_tool_input(options.tool, "SoundLinkTrackIndex", 1)) or 1,
    }

    if mode == "dual_bookend" then
        return run_dual_bookend(ctx, item, owner)
    elseif mode == "title_inout" then
        return run_title_inout(ctx, item, owner)
    else
        return run_single_anchor(ctx, item, owner)
    end
end

return M
