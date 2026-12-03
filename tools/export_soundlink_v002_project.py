#!/usr/bin/env python3
"""Export the verified SoundLink V002 Resolve project artifact."""

from __future__ import annotations

from pathlib import Path

from setup_soundlink_v002_test_project import PROJECT_NAME, TIMELINE_NAME, VERSION_DIR, resolve_api


def main() -> int:
    resolve = resolve_api()
    manager = resolve.GetProjectManager() if resolve else None
    project = manager.GetCurrentProject() if manager else None
    timeline = project.GetCurrentTimeline() if project else None
    if not project or project.GetName() != PROJECT_NAME or not timeline or timeline.GetName() != TIMELINE_NAME:
        raise SystemExit("SoundLink V002 test project is not active")
    output = VERSION_DIR / "测试工程" / "FSC_检查器音效按钮测试_V002.drp"
    output.parent.mkdir(parents=True, exist_ok=True)
    manager.SaveProject()
    if output.exists():
        output.unlink()
    if not manager.ExportProject(PROJECT_NAME, str(output)):
        raise SystemExit("Resolve project export failed")
    if not output.is_file() or output.stat().st_size == 0:
        raise SystemExit("Resolve reported success but the DRP is missing")
    print(f"{output}\nbytes={output.stat().st_size}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
