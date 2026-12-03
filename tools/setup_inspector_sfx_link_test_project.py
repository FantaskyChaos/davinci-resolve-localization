#!/usr/bin/env python3
"""Create the isolated Resolve project used by the Inspector SFX test."""

from __future__ import annotations

import os
import sys
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
VERSION_DIR = ROOT / "其他" / "Fusion检查器音效联动测试_InspectorSFXLink" / "V001"
COMP_PATH = VERSION_DIR / "FSC_检查器音效联动测试.comp"
PROJECT_NAME = "FSC_检查器音效按钮测试"
TIMELINE_NAME = "ButtonSFX_30fps_V001"


def resolve_api():
    api_root = Path(
        os.environ.get(
            "RESOLVE_SCRIPT_API",
            "/Library/Application Support/Blackmagic Design/DaVinci Resolve/Developer/Scripting",
        )
    )
    sys.path.insert(0, str(api_root / "Modules"))
    import DaVinciResolveScript as dvr_script  # type: ignore

    return dvr_script.scriptapp("Resolve")


def main() -> int:
    if not COMP_PATH.is_file():
        raise SystemExit(f"missing test composition: {COMP_PATH}")
    resolve = resolve_api()
    if not resolve:
        raise SystemExit("Resolve is not running or local scripting is disabled")
    manager = resolve.GetProjectManager()
    existing = manager.LoadProject(PROJECT_NAME)
    project = existing or manager.CreateProject(PROJECT_NAME)
    if not project:
        raise SystemExit(f"could not create or load project: {PROJECT_NAME}")

    project.SetSetting("timelineFrameRate", "30")
    project.SetSetting("timelinePlaybackFrameRate", "30")
    project.SetSetting("timelineResolutionWidth", "1920")
    project.SetSetting("timelineResolutionHeight", "1080")
    media_pool = project.GetMediaPool()

    timeline = None
    for index in range(1, project.GetTimelineCount() + 1):
        candidate = project.GetTimelineByIndex(index)
        if candidate and candidate.GetName() == TIMELINE_NAME:
            timeline = candidate
            break
    if timeline is None:
        timeline = media_pool.CreateEmptyTimeline(TIMELINE_NAME)
    if not timeline or not project.SetCurrentTimeline(timeline):
        raise SystemExit("could not activate the test timeline")

    if timeline.GetEndFrame() <= timeline.GetStartFrame():
        item = timeline.InsertFusionTitleIntoTimeline("FSC_检查器音效联动测试")
        if not item:
            item = timeline.InsertFusionCompositionIntoTimeline()
            if not item:
                raise SystemExit("could not insert the test Fusion Title or Composition")
            imported_comp = item.ImportFusionComp(str(COMP_PATH))
            if not imported_comp:
                raise SystemExit("could not import the test Fusion composition")
        item.SetName("FSC_检查器音效联动测试")
    else:
        video_items = timeline.GetItemListInTrack("video", 1) or []
        item = next((candidate for candidate in video_items if candidate.GetName() == "FSC_检查器音效联动测试"), None)
        if item is None:
            raise SystemExit("existing test timeline is not empty and lacks the expected test clip")

    timeline.SetCurrentTimecode(timeline.GetStartTimecode())
    manager.SaveProject()
    print(f"version={resolve.GetVersionString()}")
    print(f"project={project.GetName()}")
    print(f"timeline={timeline.GetName()}")
    print(f"start={timeline.GetStartFrame()} end={timeline.GetEndFrame()}")
    print(f"video_items={len(timeline.GetItemListInTrack('video', 1) or [])}")
    print(f"audio_tracks={timeline.GetTrackCount('audio')}")
    print(f"page={resolve.GetCurrentPage()}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
