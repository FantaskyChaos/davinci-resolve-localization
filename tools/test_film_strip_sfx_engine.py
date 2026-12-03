"""Execute the actual Lua engine with a Resolve API fixture, using lupa."""
from pathlib import Path
import unittest
from lupa.lua51 import LuaRuntime
import json
import re

ROOT = Path(__file__).resolve().parents[1]
SOURCE = ROOT / "resolve_template_localization/custom/FilmStripSFX/V001"

FIXTURE = r'''
state = {items={}, markers={}, tracks=2, appends=0, deleted=0, saves=0,
         markerReject=false, transitionStart=90112, transitionEnd=90137, fps=25}
transition = {}
function transition:GetType() return "transition" end
function transition:GetStart() return state.transitionStart end
function transition:GetEnd() return state.transitionEnd end
function transition:GetUniqueId() return "fixture-owner" end
function transition:GetFusionCompCount() return 0 end
timeline = {}
function timeline:GetTrackCount(kind) return kind == "video" and 1 or state.tracks end
function timeline:GetItemListInTrack(kind, index)
    if kind == "video" then return {transition} end
    local result = {}
    for _, item in ipairs(state.items) do
        if item.track == index then table.insert(result, item) end
    end
    return result
end
function timeline:GetSelectedClips() return {transition} end
function timeline:GetStartFrame() return 90000 end
function timeline:GetEndFrame() return 90400 end
function timeline:GetSetting() return state.fps end
function timeline:GetCurrentTimecode() return "01:00:04:12" end
function timeline:SetCurrentTimecode(tc) state.tc = tc; return true end
function timeline:AddTrack() state.tracks=state.tracks+1; return true end
function timeline:GetTrackName(index) return "User Track" end
function timeline:SetTrackName() return true end
function timeline:GetMarkers() return state.markers end
function timeline:AddMarker(frame, color, name, note, duration, data)
    if state.markerReject or state.markers[frame] then return false end
    state.markers[frame]={name=name, customData=data}; return true
end
function timeline:DeleteMarkerAtFrame(frame) state.markers[frame]=nil; return true end
function timeline:DeleteClips(items)
    for _, doomed in ipairs(items) do
        for index=#state.items,1,-1 do
            if state.items[index] == doomed then
                table.remove(state.items,index); state.deleted=state.deleted+1
            end
        end
    end
    return true
end
function makeItem(name, track, start, finish)
    local item={name=name, track=track, start=start, finish=finish,
                properties={AudioVolume=0}}
    function item:GetName() return self.name end
    function item:SetName(value) self.name=value; return true end
    function item:SetClipColor() return true end
    function item:SetProperties(values)
        for key, value in pairs(values) do self.properties[key]=value end
        return true
    end
    function item:GetProperties() return self.properties end
    function item:SetProperty(key, value) self.properties[key]=value; return true end
    function item:GetStart() return self.start end
    function item:GetEnd() return self.finish end
    return item
end
function makeMedia(path)
    local media={path=path}
    function media:GetClipProperty(key)
        if key=="File Path" then return self.path end
        if key=="Frames" then return "" end
        if key=="Duration" then return "00:00:01:00" end -- intentionally rounded
        if key=="FPS" then return 25 end
        return ""
    end
    return media
end
folder = {}
function folder:GetClipList() return {} end
function folder:GetSubFolderList() return {} end
pool = {}
function pool:GetRootFolder() return folder end
function pool:AppendToTimeline(clips)
    local result={}
    for _, c in ipairs(clips) do
        local item=makeItem("source", c.trackIndex, c.recordFrame,
                            c.recordFrame+c.endFrame-c.startFrame)
        item.sourceStart=c.startFrame; item.sourceEnd=c.endFrame-1
        state.appends=state.appends+1
        table.insert(state.items,item); table.insert(result,item)
    end
    return result
end
storage = {}
function storage:AddItemListToMediaPool(paths) return {makeMedia(paths[1])} end
project = {}
function project:GetCurrentTimeline() return timeline end
function project:GetMediaPool() return pool end
function project:GetSetting() return state.fps end
manager = {}
function manager:GetCurrentProject() return project end
function manager:SaveProject() state.saves=state.saves+1; return true end
resolve = {}
function resolve:GetProjectManager() return manager end
function resolve:GetMediaStorage() return storage end
app = {}
function app:GetResolve() return resolve end
function app:MapPath(value) return value end
comp = {}
function comp:GetApp() return app end
tool = {}
function tool:SetInput(key,value) state.status=value; return true end
function run(action, track, autoTrack)
    return engine.run({action=action, track=track, autoTrack=autoTrack, tool=tool, comp=comp,
                       resources={startPath,endPath}})
end
'''


class EngineBehavior(unittest.TestCase):
    def setUp(self):
        self.lua = LuaRuntime(unpack_returned_tuples=True)
        self.lua.execute(FIXTURE)
        g = self.lua.globals()
        g.startPath = str(SOURCE / "Resources/Audio/ProjectorReel_Start.wav")
        g.endPath = str(SOURCE / "Resources/Audio/ProjectorReel_End.wav")
        g.engine = self.lua.execute((SOURCE / "Resources/Scripts/FSC_FilmStrip_SoundLink.lua").read_text())
        self.g, self.state = g, g.state

    def test_setting_and_embedded_button_lua_compile(self):
        text = (SOURCE / "胶片条丨Film Strip.setting").read_text()
        self.lua.execute("return function() return " + text + " end")
        buttons = re.findall(r'BTNCS_Execute\s*=\s*("(?:\\.|[^"\\])*")', text)
        self.assertEqual(len(buttons), 4)
        for encoded in buttons:
            self.lua.execute("return function() " + json.loads(encoded) + " end")

    def test_same_track_end_priority_exact_alignment_and_track_value(self):
        self.assertTrue(self.g.run("add", 6))
        start, end = self.state["items"][1], self.state["items"][2]
        self.assertEqual((start.track, end.track, self.state.tracks), (6, 6, 6))
        self.assertEqual((start.start, start.finish), (90112, 90127))
        self.assertEqual((end.start, end.finish), (90127, 90161))
        self.assertEqual(end.finish - 1 - 24, self.state.transitionEnd - 1)
        self.assertEqual((start.sourceStart, start.sourceEnd), (0, 14))
        self.assertEqual((end.sourceStart, end.sourceEnd), (0, 33))
        self.assertEqual((start.properties.AudioVolume, end.properties.AudioVolume), (-13, -13))
        self.assertEqual(start.finish, end.start)

    def test_occupied_marker_preserves_original_and_uses_free_frame(self):
        self.lua.execute('state.markers[112]={name="User marker",customData="user"}')
        self.assertTrue(self.g.run("add", 1))
        self.assertEqual(self.state.markers[112].customData, "user")
        self.assertIsNotNone(self.state.markers[113])
        self.assertEqual(len(self.state["items"]), 2)

    def test_marker_failure_retains_audio_and_supports_duplicate_resync_delete(self):
        self.state.markerReject = True
        self.assertTrue(self.g.run("add", 1))
        self.assertEqual(len(self.state["items"]), 2)
        self.assertEqual(self.state.deleted, 0)
        self.assertTrue(self.g.run("add", 1))
        self.assertEqual(self.state.appends, 2)
        self.assertTrue(self.g.run("resync", 2))
        self.assertEqual(len(self.state["items"]), 2)
        self.assertEqual(self.state["items"][1].track, 2)
        self.assertTrue(self.g.run("delete", 2))
        self.assertEqual(len(self.state["items"]), 0)

    def test_auto_track_uses_empty_existing_track(self):
        self.lua.execute('table.insert(state.items, makeItem("Busy", 1, 90100, 90200))')
        self.assertTrue(self.g.run("add", 7, 1))
        start, end = self.state["items"][2], self.state["items"][3]
        self.assertEqual((start.track, end.track), (2, 2))
        self.assertEqual(self.state.tracks, 2)

    def test_default_track_creates_track_seven_when_auto_disabled(self):
        self.assertTrue(self.g.run("add", 7, 0))
        start, end = self.state["items"][1], self.state["items"][2]
        self.assertEqual((start.track, end.track), (7, 7))
        self.assertEqual(self.state.tracks, 7)

    def test_existing_audio_is_not_overwritten(self):
        self.lua.execute('table.insert(state.items, makeItem("User audio",1,90120,90130))')
        self.assertFalse(self.g.run("add", 1))
        self.assertEqual(len(self.state["items"]), 1)
        self.assertEqual(self.state.appends, 0)

    def test_sample_duration_scales_to_actual_timeline_fps(self):
        for fps, end_frames in ((24, 33), (25, 34), (30, 41), (60, 82)):
            with self.subTest(fps=fps):
                self.setUp()
                self.state.fps = fps
                self.state.transitionEnd = 90212
                self.assertTrue(self.g.run("add", 1))
                end = self.state["items"][2]
                self.assertEqual(end.finish-end.start, end_frames)
                self.assertEqual(end.finish-1-24, self.state.transitionEnd-1)

    def test_minimum_two_frame_start_uses_priority_track_only_when_needed(self):
        self.state.transitionEnd = 90114
        self.assertTrue(self.g.run("add", 1))
        start, end = self.state["items"][1], self.state["items"][2]
        self.assertEqual(start.finish-start.start, 2)
        self.assertEqual((start.track, end.track), (1, 2))


if __name__ == "__main__":
    unittest.main()
