#!/usr/bin/env python3
"""配合 DynamicTransformProbe 测试「100% 剪辑页原生变换自动 K 帧」的最小闭环脚本。"""
from __future__ import annotations

import json
import sys

RESOLVE_MODULES = "/Library/Application Support/Blackmagic Design/DaVinci Resolve/Developer/Scripting/Modules"
if RESOLVE_MODULES not in sys.path:
    sys.path.append(RESOLVE_MODULES)


def frame_to_tc(frame: int, fps: int) -> str:
    h = frame // (fps * 3600)
    rem = frame % (fps * 3600)
    m = rem // (fps * 60)
    rem %= fps * 60
    s = rem // fps
    f = rem % fps
    return f"{h:02d}:{m:02d}:{s:02d}:{f:02d}"


def get_ctx():
    import DaVinciResolveScript as dvr  # type: ignore

    r = dvr.scriptapp("Resolve")
    if not r:
        raise RuntimeError("未连接到 Resolve")
    proj = r.GetProjectManager().GetCurrentProject()
    tl = proj.GetCurrentTimeline()
    fps = int(round(float(tl.GetSetting("timelineFrameRate") or 25)))
    item = None
    if hasattr(tl, "GetSelectedClips"):
        for c in tl.GetSelectedClips() or []:
            if c and isinstance(c.GetProperty(), dict) and "ZoomX" in c.GetProperty():
                item = c
                break
    if not item:
        item = tl.GetCurrentVideoItem()
    if not item:
        raise RuntimeError("未选中视频片段")
    return tl, item, fps


def main() -> int:
    step = sys.argv[1] if len(sys.argv) > 1 else "verify"
    try:
        tl, item, fps = get_ctx()
        start_f = int(item.GetStart())
        end_f = int(item.GetEnd()) - 1
        mid_f = (start_f + end_f) // 2

        if step == "jump_start":
            tc = frame_to_tc(start_f, fps)
            ok_tc = tl.SetCurrentTimecode(tc)
            print(json.dumps({"step": "jump_start", "tc": tc, "ok_tc": ok_tc}))
        elif step == "jump_end":
            tc = frame_to_tc(end_f, fps)
            ok_tc = tl.SetCurrentTimecode(tc)
            print(json.dumps({"step": "jump_end", "tc": tc, "ok_tc": ok_tc}))
        elif step == "step1":
            tc = frame_to_tc(start_f, fps)
            ok_tc = tl.SetCurrentTimecode(tc)
            ok_x = item.SetProperty("ZoomX", 1.0)
            ok_y = item.SetProperty("ZoomY", 1.0)
            print(json.dumps({"step": "step1", "tc": tc, "ok_tc": ok_tc, "ok_x": ok_x, "ok_y": ok_y}))
        elif step == "step2":
            tc = frame_to_tc(end_f, fps)
            ok_tc = tl.SetCurrentTimecode(tc)
            ok_x = item.SetProperty("ZoomX", 1.15)
            ok_y = item.SetProperty("ZoomY", 1.15)
            print(json.dumps({"step": "step2", "tc": tc, "ok_tc": ok_tc, "ok_x": ok_x, "ok_y": ok_y}))
        else:
            tc = frame_to_tc(mid_f, fps)
            tl.SetCurrentTimecode(tc)
            zx = item.GetProperty("ZoomX")
            zy = item.GetProperty("ZoomY")
            print(json.dumps({"step": "verify", "mid_tc": tc, "ZoomX": zx, "ZoomY": zy}))
        return 0
    except Exception as e:
        print(json.dumps({"ok": False, "error": str(e)}, ensure_ascii=False))
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
