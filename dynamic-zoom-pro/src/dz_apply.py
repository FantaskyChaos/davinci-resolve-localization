#!/usr/bin/env python3
"""DynamicZoomPro v0.3.0 应用引擎（官方 DaVinci Resolve Scripting API）。

支持：
  - 缩放推进/拉远（按速度 %/秒 + 轴心 Pivot）
  - 平移运镜：左移 / 右移 / 上移 / 下移（按速度 %/秒，自动计算防黑边安全缩放）
  - 缓动：linear / in / out / in_out
  - 表达式随片段长度自动拉伸，支持多选批量应用与一键清除
"""
from __future__ import annotations

import argparse
import json
import sys

RESOLVE_MODULES = "/Library/Application Support/Blackmagic Design/DaVinci Resolve/Developer/Scripting/Modules"
if RESOLVE_MODULES not in sys.path:
    sys.path.append(RESOLVE_MODULES)

TOOL_NAME = "DF_DynamicZoomPro"


def get_resolve_context():
    import DaVinciResolveScript as dvr  # type: ignore

    resolve = dvr.scriptapp("Resolve")
    if not resolve:
        raise RuntimeError("未连接到正在运行的 DaVinci Resolve")
    pm = resolve.GetProjectManager()
    proj = pm.GetCurrentProject() if pm else None
    if not proj:
        raise RuntimeError("当前没有打开的工程")
    tl = proj.GetCurrentTimeline()
    if not tl:
        raise RuntimeError("当前没有打开的时间线")
    fps_raw = tl.GetSetting("timelineFrameRate")
    try:
        fps = float(fps_raw)
    except Exception:
        fps = 25.0
    if fps <= 0:
        fps = 25.0
    return resolve, proj, tl, fps


def get_target_items(tl):
    selected = []
    if hasattr(tl, "GetSelectedClips"):
        try:
            for it in tl.GetSelectedClips() or []:
                if it is not None:
                    props = it.GetProperty()
                    if isinstance(props, dict) and "ZoomX" in props:
                        selected.append(it)
        except Exception:
            pass
    if selected:
        return selected
    cur = tl.GetCurrentVideoItem()
    return [cur] if cur else []


def ease_factor_expr(ease: str) -> str:
    t = "max(0, min(1, (time - comp.RenderStart) / max(1, comp.RenderEnd - comp.RenderStart)))"
    if ease == "linear":
        return t
    if ease == "in":
        return f"({t}) * ({t})"
    if ease == "out":
        return f"1 - (1 - ({t})) * (1 - ({t}))"
    return f"({t}) * ({t}) * (3 - 2 * ({t}))"


def build_lerp_expr(ease: str, start_val: float, end_val: float) -> str:
    delta = end_val - start_val
    k = ease_factor_expr(ease)
    return f"{start_val:.6f} + ({delta:.6f}) * ({k})"


def find_or_create_transform(comp):
    tools = comp.GetToolList(False, "Transform") or {}
    for _, tool in tools.items():
        if tool and tool.Name == TOOL_NAME:
            return tool
    media_out = comp.FindToolByID("MediaOut")
    if not media_out:
        raise RuntimeError("片段 Fusion 合成缺少 MediaOut 节点")
    src = None
    inp = media_out.FindMainInput(1)
    if inp:
        connected = inp.GetConnectedOutput()
        if connected:
            src = connected.GetTool()
    xf = comp.AddTool("Transform", 2, 0)
    xf.SetAttrs({"TOOLS_Name": TOOL_NAME})
    if src and src != xf:
        xf.ConnectInput("Input", src)
    media_out.ConnectInput("Input", xf)
    return xf


def cmd_info() -> dict:
    _, _, tl, fps = get_resolve_context()
    items = get_target_items(tl)
    if not items:
        return {"ok": True, "count": 0, "fps": fps, "durationSec": 0.0}
    dur_frames = int(items[0].GetDuration() or 0)
    return {
        "ok": True,
        "count": len(items),
        "fps": fps,
        "durationFrames": dur_frames,
        "durationSec": round(dur_frames / fps, 3) if fps > 0 else 0.0,
        "firstName": items[0].GetName(),
    }


def apply_motion_to_xf(xf, motion: str, speed_pct: float, dur_sec: float,
                       anchor_x: float, anchor_y: float, ease: str) -> None:
    """将动作表达式写入 Transform 节点。"""
    # 清除旧表达式
    try:
        xf.Size.SetExpression(None)
        xf.Center.SetExpression(None)
    except Exception:
        pass

    if motion == "zoom":
        # 推近/拉远：以用户选定的轴心 Pivot 为中心按速度缩放
        start_s = 1.0
        end_s = 1.0 + (speed_pct / 100.0) * dur_sec
        if speed_pct < 0:
            # 负数拉远：从 (1 + |速度|*时长) 拉回到 100%，确保全程不露黑边
            start_s = min(5.0, 1.0 + (abs(speed_pct) / 100.0) * dur_sec)
            end_s = 1.0
        else:
            end_s = max(1.0, min(5.0, end_s))
        xf.SetInput("Pivot", {1: anchor_x, 2: anchor_y})
        xf.SetInput("Center", {1: 0.5, 2: 0.5})
        xf.Size.SetExpression(build_lerp_expr(ease, start_s, end_s))
        return

    # 平移运镜：左右 / 上下移动，自动补足安全缩放防止露出黑边
    total_shift = max(0.0, min(0.45, (abs(speed_pct) / 100.0) * dur_sec))
    half = total_shift * 0.5
    safe_size = max(1.02, min(3.0, 1.0 + total_shift * 1.05 + 0.01))
    k = ease_factor_expr(ease)

    xf.SetInput("Pivot", {1: 0.5, 2: 0.5})
    xf.SetInput("Size", safe_size)

    if motion == "pan_left":
        # 画面内容向左移动（视角向右移）：X 从 0.5+half → 0.5-half
        x_expr = f"{0.5 + half:.6f} + ({-total_shift:.6f}) * ({k})"
        xf.Center.SetExpression(f"Point({x_expr}, 0.5)")
    elif motion == "pan_right":
        x_expr = f"{0.5 - half:.6f} + ({total_shift:.6f}) * ({k})"
        xf.Center.SetExpression(f"Point({x_expr}, 0.5)")
    elif motion == "pan_up":
        # Fusion 坐标系 Y=0 为底、Y=1 为顶：画面内容向上移
        y_expr = f"{0.5 - half:.6f} + ({total_shift:.6f}) * ({k})"
        xf.Center.SetExpression(f"Point(0.5, {y_expr})")
    elif motion == "pan_down":
        y_expr = f"{0.5 + half:.6f} + ({-total_shift:.6f}) * ({k})"
        xf.Center.SetExpression(f"Point(0.5, {y_expr})")
    else:
        raise ValueError(f"未知的运镜模式: {motion}")


def cmd_apply(params: dict) -> dict:
    _, _, tl, fps = get_resolve_context()
    items = get_target_items(tl)
    if not items:
        return {"ok": False, "error": "请先在剪辑页选中至少一个视频片段"}

    motion = str(params.get("motion", "zoom"))  # zoom / pan_left / pan_right / pan_up / pan_down
    speed_pct = float(params.get("speedPctPerSec", 3.0))
    anchor_x = max(0.0, min(1.0, float(params.get("anchorX", 0.5))))
    anchor_y = max(0.0, min(1.0, float(params.get("anchorY", 0.5))))
    ease = str(params.get("ease", "linear"))

    applied = 0
    for item in items:
        dur_frames = max(1, int(item.GetDuration() or 1))
        dur_sec = dur_frames / fps

        # 关闭原生 DynamicZoom 避免双重叠加
        try:
            item.SetProperty("DynamicZoomEnabled", False)
        except Exception:
            pass

        comp_count = int(item.GetFusionCompCount() or 0)
        comp = item.GetFusionCompByIndex(comp_count) if comp_count > 0 else item.AddFusionComp()
        if not comp:
            continue

        comp.Lock()
        try:
            xf = find_or_create_transform(comp)
            apply_motion_to_xf(xf, motion, speed_pct, dur_sec, anchor_x, anchor_y, ease)
            applied += 1
        finally:
            comp.Unlock()

    if applied == 0:
        return {"ok": False, "error": "未能为选中片段应用效果"}
    return {"ok": True, "applied": applied, "fps": fps, "motion": motion}


def cmd_clear() -> dict:
    _, _, tl, _ = get_resolve_context()
    items = get_target_items(tl)
    if not items:
        return {"ok": False, "error": "请先在剪辑页选中至少一个视频片段"}

    removed = 0
    for item in items:
        comp_count = int(item.GetFusionCompCount() or 0)
        for i in range(1, comp_count + 1):
            comp = item.GetFusionCompByIndex(i)
            if not comp:
                continue
            tools = comp.GetToolList(False, "Transform") or {}
            for _, tool in tools.items():
                if tool and tool.Name == TOOL_NAME:
                    media_out = comp.FindToolByID("MediaOut")
                    src = None
                    in_port = tool.FindMainInput(1)
                    if in_port and in_port.GetConnectedOutput():
                        src = in_port.GetConnectedOutput().GetTool()
                    comp.Lock()
                    try:
                        if media_out and src:
                            media_out.ConnectInput("Input", src)
                        tool.Delete()
                        removed += 1
                    finally:
                        comp.Unlock()
    return {"ok": True, "removed": removed}


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("action", choices=["info", "apply", "clear"])
    ap.add_argument("--params", default="{}")
    args = ap.parse_args()
    try:
        if args.action == "info":
            res = cmd_info()
        elif args.action == "apply":
            res = cmd_apply(json.loads(args.params))
        else:
            res = cmd_clear()
        print(json.dumps(res, ensure_ascii=False))
        return 0 if res.get("ok") else 1
    except Exception as exc:
        print(json.dumps({"ok": False, "error": str(exc)}, ensure_ascii=False))
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
