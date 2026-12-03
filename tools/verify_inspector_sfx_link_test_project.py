#!/usr/bin/env python3
"""Read-only verification for the Inspector SFX link Resolve project."""

from __future__ import annotations

import json

from setup_inspector_sfx_link_test_project import PROJECT_NAME, TIMELINE_NAME, resolve_api


def main() -> int:
    resolve = resolve_api()
    if not resolve:
        raise SystemExit("Resolve is not available")
    manager = resolve.GetProjectManager()
    project = manager.GetCurrentProject()
    timeline = project.GetCurrentTimeline() if project else None
    if not project or project.GetName() != PROJECT_NAME:
        raise SystemExit(f"unexpected active project: {project.GetName() if project else None}")
    if not timeline or timeline.GetName() != TIMELINE_NAME:
        raise SystemExit(f"unexpected active timeline: {timeline.GetName() if timeline else None}")

    tracks = []
    inserted = []
    missing_media = []
    for track_index in range(1, timeline.GetTrackCount("audio") + 1):
        name = timeline.GetTrackName("audio", track_index)
        items = timeline.GetItemListInTrack("audio", track_index) or []
        tracks.append({"index": track_index, "name": name, "itemCount": len(items)})
        for item in items:
            media_item = item.GetMediaPoolItem()
            path = media_item.GetClipProperty("File Path") if media_item else None
            record = {
                "trackIndex": track_index,
                "trackName": name,
                "name": item.GetName(),
                "start": item.GetStart(True),
                "end": item.GetEnd(True),
                "sourceStart": item.GetSourceStartFrame(),
                "sourceEnd": item.GetSourceEndFrame(),
                "path": path,
            }
            inserted.append(record)
            if media_item and media_item.GetClipProperty("Clip Name") == "Media Offline":
                missing_media.append(path)

    markers = []
    for frame, marker in (timeline.GetMarkers() or {}).items():
        markers.append(
            {
                "frame": frame,
                "name": marker.get("name"),
                "note": marker.get("note"),
                "customData": marker.get("customData"),
            }
        )

    expected = [item for item in inserted if item["trackName"] == "SFX_TEST"]
    expected_markers = [
        marker for marker in markers if str(marker.get("customData") or "").startswith("fsc.inspector-sfx-link.v001@")
    ]
    report = {
        "resolveVersion": resolve.GetVersionString(),
        "project": project.GetName(),
        "timeline": timeline.GetName(),
        "timelineStart": timeline.GetStartFrame(),
        "timelineEnd": timeline.GetEndFrame(),
        "currentTimecode": timeline.GetCurrentTimecode(),
        "videoItemCount": sum(
            len(timeline.GetItemListInTrack("video", index) or [])
            for index in range(1, timeline.GetTrackCount("video") + 1)
        ),
        "audioTracks": tracks,
        "audioItems": inserted,
        "markers": markers,
        "missingMedia": missing_media,
        "passed": len(expected) == 1 and len(expected_markers) == 1 and not missing_media,
    }
    print(json.dumps(report, ensure_ascii=False, indent=2))
    if not report["passed"]:
        raise SystemExit("Inspector SFX insertion verification failed")
    manager.SaveProject()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
