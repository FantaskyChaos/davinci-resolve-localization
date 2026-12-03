#!/usr/bin/env python3
"""Set SoundLink V002 Inspector inputs through Resolve's official API."""

from __future__ import annotations

import argparse

from setup_soundlink_v002_test_project import PROJECT_NAME, TIMELINE_NAME, TITLE_NAME, resolve_api


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--anchor", choices=("playhead", "start", "center", "end"), default="playhead")
    parser.add_argument("--variant", type=int, choices=(1, 2, 3), required=True)
    parser.add_argument("--offset", type=int, choices=range(-90, 91), required=True)
    parser.add_argument("--track", default="SFX")
    args = parser.parse_args()

    resolve = resolve_api()
    manager = resolve.GetProjectManager() if resolve else None
    project = manager.GetCurrentProject() if manager else None
    timeline = project.GetCurrentTimeline() if project else None
    if not project or project.GetName() != PROJECT_NAME or not timeline or timeline.GetName() != TIMELINE_NAME:
        raise SystemExit("SoundLink V002 test timeline is not active")
    item = next(
        (clip for clip in (timeline.GetItemListInTrack("video", 1) or []) if clip.GetName() == TITLE_NAME),
        None,
    )
    comp = item.GetFusionCompByIndex(1) if item else None
    tool = comp.FindTool(TITLE_NAME) if comp else None
    if not tool:
        raise SystemExit("SoundLink V002 GroupOperator was not found")
    changes = {
        "AnchorMode": {"playhead": 0, "start": 1, "center": 2, "end": 3}[args.anchor],
        "Variant": args.variant - 1,
        "OffsetFrames": args.offset,
        "TrackName": args.track,
    }
    for name, value in changes.items():
        tool.SetInput(name, value)
    failures = []
    for name, expected in changes.items():
        actual = tool.GetInput(name)
        if isinstance(expected, str):
            matches = str(actual) == expected
        else:
            matches = abs(float(actual) - float(expected)) < 0.001
        if not matches:
            failures.append(name)
    if failures:
        raise SystemExit(f"Resolve rejected inputs: {', '.join(failures)}")
    manager.SaveProject()
    print(f"anchor={args.anchor} variant={args.variant} offset={args.offset} track={args.track}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
