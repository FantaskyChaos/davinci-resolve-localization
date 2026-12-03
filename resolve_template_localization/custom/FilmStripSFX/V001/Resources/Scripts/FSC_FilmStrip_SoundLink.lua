local M = {}
local PREFIX = "[FSC Film Strip SFX] "
local MARKER_PREFIX = "fsc.film-strip-sfx.v001|"
local END_OFFSET_FRAMES = 24
local DEFAULT_AUDIO_VOLUME_DB = -13

local function status(tool, message, isError)
    local text = (isError and "失败：" or "") .. tostring(message)
    if tool then pcall(function() tool:SetInput("FilmSFXStatus", text) end) end
    print(PREFIX .. text)
    return not isError
end

local function field(data, key)
    return tostring(data or ""):match("|" .. key .. "=([^|]*)")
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
    return resolve, manager, project, project and project:GetCurrentTimeline() or nil,
        project and project:GetMediaPool() or nil
end

local function map_path(comp, value)
    local mapper = comp and comp:GetApp() or nil
    if mapper and mapper.MapPath then
        local ok, path = pcall(function() return mapper:MapPath(value) end)
        if ok and path and path ~= "" then return path end
    end
    if tostring(value):sub(1, 1) == "/" then return value end
    return nil
end

local function selected_transition(timeline)
    local selected = timeline:GetSelectedClips() or {}
    for _, item in ipairs(selected) do
        local typeOk, itemType = pcall(function() return item:GetType() end)
        if typeOk and itemType == "transition" then
            local idOk, id = pcall(function() return item:GetUniqueId() end)
            return item, idOk and tostring(id or "") or ""
        end
    end
    return nil, ""
end

local function transition_for_comp(timeline, activeComp)
    if not activeComp then return nil, "" end
    local activeKey = tostring(activeComp)
    for trackIndex = 1, timeline:GetTrackCount("video") do
        for _, item in ipairs(timeline:GetItemListInTrack("video", trackIndex) or {}) do
            local typeOk, itemType = pcall(function() return item:GetType() end)
            if typeOk and itemType == "transition" then
                local count = tonumber(item:GetFusionCompCount()) or 0
                for compIndex = 1, count do
                    local candidate = item:GetFusionCompByIndex(compIndex)
                    if candidate and tostring(candidate) == activeKey then
                        local idOk, id = pcall(function() return item:GetUniqueId() end)
                        return item, idOk and tostring(id or "") or ""
                    end
                end
            end
        end
    end
    return nil, ""
end

local function transition_owner(timeline, activeComp)
    local item, owner = transition_for_comp(timeline, activeComp)
    if item then return item, owner end
    return selected_transition(timeline)
end

local function transition_bounds(timeline, activeComp)
    local item, owner = transition_owner(timeline, activeComp)
    if not item then return nil, nil, nil, "请选中 Film Strip 转场并打开其检查器" end
    local startOk, startFrame = pcall(function() return tonumber(item:GetStart(true)) end)
    local endOk, endFrame = pcall(function() return tonumber(item:GetEnd(true)) end)
    if not startOk or not endOk or not startFrame or not endFrame or endFrame <= startFrame then
        return nil, nil, nil, "无法读取 Film Strip 转场的首尾帧"
    end
    return math.floor(startFrame + 0.5), math.floor(endFrame + 0.5), owner, nil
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
    local imported = resolve:GetMediaStorage():AddItemListToMediaPool({path}) or {}
    return imported[1]
end

local function little_endian(bytes)
    local value = 0
    for index = #bytes, 1, -1 do value = value * 256 + bytes:byte(index) end
    return value
end

local function wav_frames(path, fps)
    -- Resolve leaves Frames blank for WAVs. Read duration from PCM samples;
    -- metadata timecodes may already have been rounded or trimmed.
    local file = io.open(path, "rb")
    if not file then return nil end
    local header = file:read(12)
    if not header or header:sub(1, 4) ~= "RIFF" or header:sub(9, 12) ~= "WAVE" then
        file:close(); return nil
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

local function ensure_track_index(timeline, requested, name)
    local index = math.min(999, math.max(1, math.floor(tonumber(requested) or 1)))
    local created = timeline:GetTrackCount("audio") < index
    while timeline:GetTrackCount("audio") < index do
        if not timeline:AddTrack("audio", "stereo") then return nil end
    end
    -- Existing user tracks keep their names and routing untouched.
    if name and created then
        pcall(function() timeline:SetTrackName("audio", index, name) end)
    end
    return index
end

local function track_has_overlap(timeline, track, ranges)
    for _, existing in ipairs(timeline:GetItemListInTrack("audio", track) or {}) do
        local existingStart = tonumber(existing:GetStart(true))
        local existingEnd = tonumber(existing:GetEnd(true))
        if existingStart and existingEnd then
            for _, range in ipairs(ranges or {}) do
                if range.finish > range.start
                    and existingStart < range.finish and existingEnd > range.start then
                    return true
                end
            end
        end
    end
    return false
end

local function choose_empty_track(timeline, requested, ranges, excluded)
    local count = timeline:GetTrackCount("audio")
    if count > 0 then
        local first = math.min(count, math.max(1, math.floor(tonumber(requested) or 1)))
        for offset = 0, count - 1 do
            local index = ((first - 1 + offset) % count) + 1
            if index ~= excluded and not track_has_overlap(timeline, index, ranges) then
                return index
            end
        end
    end
    local createAt = math.max(1, math.floor(tonumber(requested) or 1))
    if excluded and createAt == excluded then createAt = createAt + 1 end
    return ensure_track_index(timeline, createAt, "FSC_FILM_SFX")
end

local function find_audio_by_name(timeline, name)
    if not name or name == "" then return nil end
    for index = 1, timeline:GetTrackCount("audio") do
        for _, item in ipairs(timeline:GetItemListInTrack("audio", index) or {}) do
            if item:GetName() == name then return item end
        end
    end
    return nil
end

local function owner_item_names(owner)
    local ownerKey = tostring(owner or ""):gsub("[^%w%-]", "_")
    if ownerKey == "" then ownerKey = "unknown" end
    return "FSC_FILM_V001_" .. ownerKey .. "_START",
        "FSC_FILM_V001_" .. ownerKey .. "_END"
end

local function find_link_items(timeline, owner)
    local startName, endName = owner_item_names(owner)
    return find_audio_by_name(timeline, startName), find_audio_by_name(timeline, endName)
end

local function remove_named_link(timeline, owner)
    local startItem, endItem = find_link_items(timeline, owner)
    local doomed = {}
    if startItem then table.insert(doomed, startItem) end
    if endItem then table.insert(doomed, endItem) end
    if #doomed > 0 and not timeline:DeleteClips(doomed, false) then return false end
    return true
end

local function append_audio(mediaPool, media, trackIndex, recordFrame, length, name)
    local appended = mediaPool:AppendToTimeline({{
        mediaPoolItem = media,
        startFrame = 0,
        -- Resolve treats endFrame as the exclusive source boundary.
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

local function set_audio_volume(item)
    if not item then return true end
    local ok, result = pcall(function()
        return item:SetProperties({AudioVolume = DEFAULT_AUDIO_VOLUME_DB})
    end)
    if ok and result ~= false then
        local readOk, properties = pcall(function() return item:GetProperties() end)
        local value = readOk and properties and tonumber(properties.AudioVolume) or nil
        if value == nil or math.abs(value - DEFAULT_AUDIO_VOLUME_DB) < 0.05 then return true end
    end
    -- Compatibility fallback for older Resolve builds.
    local fallbackOk, fallbackResult = pcall(function()
        return item:SetProperty("Volume", DEFAULT_AUDIO_VOLUME_DB)
    end)
    return fallbackOk and fallbackResult ~= false
end

local function find_marker(timeline, owner, startFrame, endFrame)
    for markerFrame, marker in pairs(timeline:GetMarkers() or {}) do
        local data = marker.customData or ""
        if data:sub(1, #MARKER_PREFIX) == MARKER_PREFIX
            and field(data, "effect") == "com.fsc.film-strip-sfx"
            and field(data, "owner") == tostring(owner or "") then
            local storedStart = tonumber(field(data, "start"))
            local storedEnd = tonumber(field(data, "end"))
            if storedStart == startFrame and storedEnd == endFrame then
                return markerFrame, data
            end
        end
    end
    return nil, nil
end

local function find_owner_marker(timeline, owner)
    for markerFrame, marker in pairs(timeline:GetMarkers() or {}) do
        local data = marker.customData or ""
        if data:sub(1, #MARKER_PREFIX) == MARKER_PREFIX
            and field(data, "effect") == "com.fsc.film-strip-sfx"
            and field(data, "owner") == tostring(owner or "") then
            return markerFrame, data
        end
    end
    return nil, nil
end

local function remove_link(timeline, markerFrame, data)
    local doomed = {}
    local startItem = find_audio_by_name(timeline, field(data, "startItem"))
    local endItem = find_audio_by_name(timeline, field(data, "endItem"))
    if startItem then table.insert(doomed, startItem) end
    if endItem then table.insert(doomed, endItem) end
    if #doomed > 0 and not timeline:DeleteClips(doomed, false) then return false end
    timeline:DeleteMarkerAtFrame(markerFrame)
    return true
end

local function add_link(ctx, startFrame, endFrame, owner, originalTc)
    local resolve, manager, timeline, mediaPool = ctx.resolve, ctx.manager, ctx.timeline, ctx.mediaPool
    local timelineStart = tonumber(timeline:GetStartFrame()) or 0
    local startPath = map_path(ctx.comp, ctx.resources[1])
    local endPath = map_path(ctx.comp, ctx.resources[2])
    if not startPath or not endPath then return status(ctx.tool, "无法解析内置音效路径", true) end
    local startProbe = io.open(startPath, "rb")
    local endProbe = io.open(endPath, "rb")
    if not startProbe or not endProbe then
        if startProbe then startProbe:close() end
        if endProbe then endProbe:close() end
        return status(ctx.tool, "找不到内置胶片放映机音效", true)
    end
    startProbe:close(); endProbe:close()
    local fps = tonumber(timeline:GetSetting("timelineFrameRate"))
        or tonumber(ctx.project:GetSetting("timelineFrameRate")) or 30
    local startMedia = media_item(resolve, mediaPool, startPath)
    local endMedia = media_item(resolve, mediaPool, endPath)
    if not startMedia or not endMedia then return status(ctx.tool, "音效导入媒体池失败", true) end
    local startLength = media_frames(startMedia, fps, startPath)
    local endLength = media_frames(endMedia, fps, endPath)
    -- transition last == End last - 24. End extends beyond the transition.
    local endLastFrame = endFrame - 1 + END_OFFSET_FRAMES
    local endRecordFrame = endLastFrame - endLength + 1
    if startFrame < timelineStart or endRecordFrame < timelineStart then
        return status(ctx.tool, "音效对齐点早于时间线起点", true)
    end
    -- Higher priority means End overwrites the overlapping Start range, as
    -- shown in the user's same-track reference, rather than mixing two tracks.
    local availableStartLength = math.max(0, endRecordFrame - startFrame)
    local startInsertLength = math.min(startLength, availableStartLength)
    if startInsertLength < 2 then
        startInsertLength = math.min(startLength, 2)
    end
    local requestedTrack = tonumber(ctx.track) or 1
    local startRange = {start = startFrame, finish = startFrame + startInsertLength}
    local endRange = {start = endRecordFrame, finish = endRecordFrame + endLength}
    local overlapsStartAndEnd = endRecordFrame < startFrame + startInsertLength
    local autoTrack = tonumber(ctx.autoTrack or 0) ~= 0
    local startTrack
    local endTrack
    if autoTrack then
        if overlapsStartAndEnd then
            startTrack = choose_empty_track(timeline, requestedTrack, {startRange})
            endTrack = choose_empty_track(timeline, startTrack and startTrack + 1 or requestedTrack, {endRange}, startTrack)
        else
            startTrack = choose_empty_track(timeline, requestedTrack, {startRange, endRange})
            endTrack = startTrack
        end
    else
        startTrack = ensure_track_index(timeline, requestedTrack, "FSC_FILM_SFX")
        endTrack = startTrack
        if overlapsStartAndEnd then
            -- Preserve the minimum two-frame Start hold in this edge case;
            -- End gets the higher track and remains the priority sound.
            endTrack = ensure_track_index(timeline, startTrack + 1, "FSC_FILM_END_PRIORITY")
        end
    end
    if not startTrack then return status(ctx.tool, "无法创建胶片音效音轨", true) end
    if not endTrack then return status(ctx.tool, "无法创建胶片音效优先音轨", true) end
    for _, existing in ipairs(timeline:GetItemListInTrack("audio", startTrack) or {}) do
        local existingStart, existingEnd = tonumber(existing:GetStart(true)), tonumber(existing:GetEnd(true))
        if existingStart and existingEnd then
            local touchesStart = startInsertLength > 0
                and existingStart < startFrame + startInsertLength and existingEnd > startFrame
            local touchesEnd = endTrack == startTrack
                and existingStart < endRecordFrame + endLength and existingEnd > endRecordFrame
            if touchesStart or touchesEnd then
                return status(ctx.tool, "A" .. tostring(startTrack) .. " 的目标范围已有音频，请选择空闲轨道", true)
            end
        end
    end
    if endTrack ~= startTrack and not autoTrack and track_has_overlap(timeline, endTrack, {endRange}) then
        return status(ctx.tool, "A" .. tostring(endTrack) .. " 的 End 目标范围已有音频，请选择空闲轨道", true)
    end
    local startName, endName = owner_item_names(owner)
    local startItem = nil
    if startInsertLength > 0 then
        startItem = append_audio(mediaPool, startMedia, startTrack, startFrame, startInsertLength, startName)
    end
    local endItem = append_audio(mediaPool, endMedia, endTrack, endRecordFrame, endLength, endName)
    timeline:SetCurrentTimecode(originalTc)
    if (startInsertLength > 0 and not startItem) or not endItem then
        local rollback = {}
        if startItem then table.insert(rollback, startItem) end
        if endItem then table.insert(rollback, endItem) end
        if #rollback > 0 then pcall(function() timeline:DeleteClips(rollback, false) end) end
        return status(ctx.tool, "Resolve 拒绝插入组合音效", true)
    end
    if not set_audio_volume(startItem) or not set_audio_volume(endItem) then
        local rollback = {}
        if startItem then table.insert(rollback, startItem) end
        if endItem then table.insert(rollback, endItem) end
        if #rollback > 0 then pcall(function() timeline:DeleteClips(rollback, false) end) end
        return status(ctx.tool, "无法将组合音效音量设置为 -13 dB", true)
    end
    local markerData = MARKER_PREFIX .. "effect=com.fsc.film-strip-sfx"
        .. "|owner=" .. tostring(owner or "") .. "|start=" .. tostring(startFrame)
        .. "|end=" .. tostring(endFrame) .. "|endLast=" .. tostring(endLastFrame)
        .. "|startItem=" .. startName .. "|endItem=" .. endName
        .. "|startTrack=" .. tostring(startTrack) .. "|endTrack=" .. tostring(endTrack)
    local markerFrame = math.max(0, startFrame - timelineStart)
    local markers = timeline:GetMarkers() or {}
    -- Never overwrite a user or stale marker at the transition's first frame.
    -- Ownership and exact transition bounds are stored in customData, so a
    -- nearby free marker frame is equally valid for this link.
    local markerLimit = math.max(markerFrame, (tonumber(timeline:GetEndFrame()) or endFrame) - timelineStart - 1)
    while markers[markerFrame] and markerFrame < markerLimit do
        markerFrame = markerFrame + 1
    end
    local markerCallOk, markerOk = pcall(function()
        if markers[markerFrame] then return false end
        return timeline:AddMarker(markerFrame, "Cyan", "Film Strip 组合音效", "Start 首帧对齐；转场尾帧对齐 End 尾帧减 24 帧；End 覆盖重叠 Start", 1, markerData)
    end)
    if not markerCallOk or not markerOk then
        -- A user marker may already occupy this frame, and some Resolve
        -- builds reject a second marker there. The audio clips themselves
        -- remain valid; names provide a durable fallback for resync/delete.
        manager:SaveProject()
        local placement = endTrack == startTrack
            and string.format("同轨 A%d", startTrack)
            or string.format("End A%d 覆盖 Start A%d", endTrack, startTrack)
        return status(ctx.tool, string.format("已添加：Start→%d；End 尾帧→%d（%s；Marker 写入失败但音效已保留）", startFrame, endLastFrame, placement), false)
    end
    manager:SaveProject()
    local placement = endTrack == startTrack
        and string.format("同轨 A%d", startTrack)
        or string.format("End A%d 覆盖 Start A%d", endTrack, startTrack)
    return status(ctx.tool, string.format("已添加：Start→%d；End 尾帧→%d（%s）", startFrame, endLastFrame, placement), false)
end

function M.run(options)
    local resolve, manager, project, timeline, mediaPool = resolve_context(options.comp)
    if not resolve or not manager or not project or not timeline or not mediaPool then
        return status(options.tool, "没有活动工程或时间线", true)
    end
    local startFrame, endFrame, owner, boundsError = transition_bounds(timeline, options.comp)
    if not startFrame then return status(options.tool, boundsError, true) end
    local markerFrame, data = find_marker(timeline, owner, startFrame, endFrame)
    local linkedStart, linkedEnd = find_link_items(timeline, owner)
    if data and not linkedStart and not linkedEnd then
        -- Remove stale metadata left by an interrupted prior run.
        pcall(function() timeline:DeleteMarkerAtFrame(markerFrame) end)
        markerFrame, data = nil, nil
    end
    if options.action == "delete" then
        if not data then markerFrame, data = find_owner_marker(timeline, owner) end
        if data then
            if not remove_link(timeline, markerFrame, data) then return status(options.tool, "删除组合音效失败", true) end
        elseif linkedStart or linkedEnd then
            if not remove_named_link(timeline, owner) then return status(options.tool, "删除组合音效失败", true) end
        else
            return status(options.tool, "当前 Film Strip 没有关联组合音效", true)
        end
        manager:SaveProject()
        return status(options.tool, "组合音效已删除", false)
    end
    if options.action == "add" and (data or linkedStart or linkedEnd) then return status(options.tool, "已经关联，未重复添加", false) end
    if options.action == "resync" then
        if not data then markerFrame, data = find_owner_marker(timeline, owner) end
        if data then
            if not remove_link(timeline, markerFrame, data) then
                return status(options.tool, "重新同步前删除旧组合音效失败", true)
            end
        elseif linkedStart or linkedEnd then
            if not remove_named_link(timeline, owner) then
                return status(options.tool, "重新同步前删除旧组合音效失败", true)
            end
        end
    end
    local originalTc = timeline:GetCurrentTimecode()
    local ctx = {
        resolve = resolve, manager = manager, project = project, timeline = timeline,
        mediaPool = mediaPool, tool = options.tool, comp = options.comp,
        resources = options.resources, track = options.track, autoTrack = options.autoTrack,
    }
    return add_link(ctx, startFrame, endFrame, owner, originalTc)
end

return M
