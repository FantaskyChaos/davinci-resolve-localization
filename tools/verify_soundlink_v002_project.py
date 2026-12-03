#!/usr/bin/env python3
"""Read-only lifecycle verification for the SoundLink V002 test timeline."""

from __future__ import annotations

import argparse
import json

from setup_soundlink_v002_test_project import PROJECT_NAME, TIMELINE_NAME, resolve_api


MARKER_PREFIX = "fsc.soundlink.v002|"


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--expect", choices=("linked", "deleted"), required=True)
    parser.add_argument("--variant", type=int, choices=(1, 2, 3))
    parser.add_argument("--offset", type=int)
    args = parser.parse_args()

    resolve = resolve_api()
    manager = resolve.GetProjectManager() if resolve else None
    project = manager.GetCurrentProject() if manager else None
    timeline = project.GetCurrentTimeline() if project else None
    if not project or project.GetName() != PROJECT_NAME:
        raise SystemExit(f"unexpected active project: {project.GetName() if project else None}")
    if not timeline or timeline.GetName() != TIMELINE_NAME:
        raise SystemExit(f"unexpected active timeline: {timeline.GetName() if timeline else None}")

    audio_items = []
    missing_media = []
    for track_index in range(1, timeline.GetTrackCount("audio") + 1):
        track_name = timeline.GetTrackName("audio", track_index)
        for item in timeline.GetItemListInTrack("audio", track_index) or []:
            media_item = item.GetMediaPoolItem()
            path = media_item.GetClipProperty("File Path") if media_item else None
            record = {
                "trackIndex": track_index,
                "trackName": track_name,
                "name": item.GetName(),
                "start": item.GetStart(True),
                "end": item.GetEnd(True),
                "path": path,
            }
            audio_items.append(record)
            if not path or not str(path).endswith(".wav"):
                missing_media.append(path)

    markers = [
        {"frame": frame, **marker}
        for frame, marker in (timeline.GetMarkers() or {}).items()
        if str(marker.get("customData") or "").startswith(MARKER_PREFIX)
    ]
    linked_items = [item for item in audio_items if item["name"].startswith("FSC_SL_V002_")]
    passed = not missing_media
    if args.expect == "linked":
        passed = passed and len(linked_items) == 1 and len(markers) == 1
        if args.variant:
            passed = passed and linked_items[0]["name"].endswith(f"_{args.variant}")
        if args.offset is not None:
            data = str(markers[0].get("customData") or "") if markers else ""
            passed = passed and f"|offset={args.offset}" in data
    else:
        passed = passed and not linked_items and not markers

    report = {
        "resolveVersion": resolve.GetVersionString(),
        "project": project.GetName(),
        "timeline": timeline.GetName(),
        "currentTimecode": timeline.GetCurrentTimecode(),
        "audioItems": audio_items,
        "soundLinkMarkers": markers,
        "expected": args.expect,
        "passed": passed,
    }
    print(json.dumps(report, ensure_ascii=False, indent=2))
    if not passed:
        raise SystemExit("SoundLink V002 lifecycle verification failed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
