#!/usr/bin/env python3
"""Build a Chinese-localized DaVinci Resolve Templates.drfx package.

The tool deliberately treats a .drfx as an archive of Fusion settings/assets.
It only rewrites user-visible string fields and presentation filenames; node
IDs, expressions, FuID values, SourceOp/Source references, and technical paths
remain untouched.  The canonical Edit/Fusion category roots are preserved
because Resolve uses them as type contracts (Edit/Titles, Edit/Transitions,
etc.).
"""

from __future__ import annotations

import argparse
import copy
import hashlib
import json
import os
import plistlib
import re
import shlex
import shutil
import subprocess
import sys
import tempfile
import zipfile
from collections import Counter, defaultdict
from dataclasses import dataclass, asdict
from datetime import datetime, timezone
from pathlib import Path
from typing import Iterable


APP_PATH = Path("/Applications/DaVinci Resolve/DaVinci Resolve.app")
APP_ARCHIVE = APP_PATH / "Contents/Resources/Fusion/Templates/Templates.drfx"
DEFAULT_ORIGINAL = Path(
    "/Users/hentaisparkguy/Library/Application Support/Blackmagic Design/"
    "DaVinci Resolve/Codex Backups/Page Curl Rename 2026-09-07/Templates.drfx.original"
)
VERSION = "21.1.0"
BUILD = "21.1.00014"
COMMENT_SIGNATURE = "脏鱼_FantaSkyChaos汉化\\nbilibili@脏鱼_FantaSkyChaos"
CANONICAL_ROOTS = {
    "Edit/Titles",
    "Edit/Generators",
    "Edit/Transitions",
    "Edit/Effects",
    "Fusion/Backgrounds",
    "Fusion/Generators",
    "Fusion/How To",
    "Fusion/Lens Flares",
    "Fusion/Looks",
    "Fusion/Motion Graphics",
    "Fusion/Particles",
    "Fusion/Shaders",
    "Fusion/Styled Text",
    "Fusion/Tools",
}


def formal_package_name(version: str = VERSION, edition: str = "localized") -> str:
    """Official distributable filename for one of the two release editions."""
    suffix = "_定制版" if edition == "custom" else ""
    if edition not in {"localized", "custom"}:
        raise ValueError(f"unsupported edition: {edition}")
    return f"Templates汉化版_{version}{suffix}.drfx"


@dataclass
class GlossaryEntry:
    english: str
    chinese: str
    context: str = "general"
    source: str = "industry"
    confidence: str = "high"
    status: str = "approved"
    notes: str = ""


# High-confidence terms used repeatedly by Resolve/Fusion templates.  The
# glossary is intentionally editable JSON; the script never invents a hidden
# translation for an unapproved entry.
DEFAULT_GLOSSARY = [
    ("Advanced Camera Shake", "高级摄像机抖动"),
    ("Chromatic Aberration", "色差"),
    ("Edge Control", "边缘控制"),
    ("Bokeh Edges", "散景边缘"),
    ("From Text", "文字生成"),
    ("Smokestack", "烟囱"),
    ("Matrix", "矩阵"),
    ("Burning Engine", "燃烧引擎"),
    ("Lens Leaks", "镜头漏光"),
    ("Steam", "蒸汽"),
    ("Blowing Leaves", "飘落树叶"),
    ("Galaxy Swarm", "星系群"),
    ("Bubbles", "气泡"),
    ("Portal Spawn Point", "传送门生成点"),
    ("Glitter", "闪光"),
    ("Shape Drift", "形状漂移"),
    ("Flash Bulbs", "闪光灯"),
    ("Lava", "熔岩"),
    ("Snow", "雪花"),
    ("Fireworks", "烟花"),
    ("Bokeh Full Frame", "全画幅散景"),
    ("Embers", "余烬"),
    ("Fireflies", "萤火虫"),
    ("Bubble Bar", "气泡条"),
    ("Bubbles 3D", "三维气泡"),
    ("Radar", "雷达"),
    ("Scrollbar", "滚动条"),
    ("Radar 2", "雷达 2"),
    ("Crazy Circle", "旋转圆环"),
    ("Circle Values", "圆环数值"),
    ("Circular Cube", "环形立方体"),
    ("Rotate Rays", "旋转光线"),
    ("Bender", "弯曲器"),
    ("Rectangle Fly-Through", "矩形穿越"),
    ("Platform Fly-Through", "平台穿越"),
    ("Bullseye", "靶心"),
    ("Plasmic", "等离子"),
    ("Helix", "螺旋"),
    ("Waver", "波浪"),
    ("Visualizer", "可视化器"),
    ("Blue Rays", "蓝色光线"),
    ("Spot Ground", "聚光地面"),
    ("Optics", "光学"),
    ("Posterize", "色调分离"),
    ("Carbon Fiber", "碳纤维"),
    ("Moon", "月球"),
    ("Rusty Metal", "锈蚀金属"),
    ("Brick", "砖墙"),
    ("Cool Metal", "冷色金属"),
    ("Gold Bump", "金色浮雕"),
    ("Chrome", "铬金属"),
    ("Rock", "岩石"),
    ("Cobblestone", "鹅卵石"),
    ("Tiles", "瓷砖"),
    ("Chrome Checkerplate", "铬色防滑板"),
    ("Checkerplate", "防滑板"),
    ("Cloth", "布料"),
    ("Sand", "沙地"),
    ("Anisotropic", "各向异性"),
    ("Marble", "大理石"),
    ("Plywood", "胶合板"),
    ("Brushed Metal", "拉丝金属"),
    ("Metal Grill", "金属格栅"),
    ("Car Paint", "汽车漆"),
    ("Steel", "钢材"),
    ("Concrete", "混凝土"),
    ("Honeycomb", "蜂窝"),
    ("Planet", "行星"),
    ("Wood", "木材"),
    ("Lizard", "蜥蜴纹理"),
    ("Glass Dot", "玻璃圆点"),
    ("Odometer", "里程表"),
    ("Circle Layout", "圆环布局"),
    ("Fade Rotate", "淡入旋转"),
    ("War Games", "战争游戏"),
    ("Shading 2D", "二维着色"),
    ("Flip Follower", "翻转跟随器"),
    ("Scramble Modifier", "字符扰乱修饰器"),
    ("3D Follower", "三维跟随器"),
    ("Word Level Transforms", "单词级变换"),
    ("Swap Color", "交换颜色"),
    ("Jiggle Follower", "抖动跟随器"),
    ("Path Layout", "路径布局"),
    ("Alien", "外星"),
    ("Rotate Follower", "旋转跟随器"),
    ("Stretch Follower", "拉伸跟随器"),
    ("Character Level Transforms", "字符级变换"),
    ("Color Wheel", "色轮"),
    ("3D Tube Maker", "三维管道生成器"),
    ("Checker", "棋盘格"),
    ("Color Bars", "彩条"),
    ("Reflections", "反射"),
    ("Vari-Blur", "可变模糊"),
    ("Light-Wrap", "光包裹"),
    ("Corner Position Tracking", "角点位置跟踪"),
    ("Ambient Occlusion", "环境光遮蔽"),
    ("Shine", "闪耀"),
    ("Glow Mask", "辉光遮罩"),
    ("Vector-Blur", "矢量模糊"),
    ("Coordinate Rays", "坐标光线"),
    ("Perspective Tracking", "透视跟踪"),
    ("Displace 2D", "二维置换"),
    ("Displace 3D", "三维置换"),
    ("Page Curl", "翻页"),
    ("Text Ripple", "文字波纹"),
    ("Simple Box", "简洁方框"),
    ("Lower Third", "下三分之一"),
    ("Superhero Movie", "超级英雄电影"),
    ("Speed", "速度"),
    ("Retro Chrome", "复古铬金属"),
    ("Candy", "糖果"),
    ("Split Heading", "分割标题"),
    ("Digital Glitch", "数字故障"),
    ("Rise Fade", "上升淡出"),
    ("Drop In", "下落进入"),
    ("Fade On Right Side", "右侧淡入"),
    ("Vertical Reveal", "垂直揭示"),
    ("Text Box Swipe In", "文字框擦入"),
    ("Volcano", "火山"),
    ("Stretch Zoom", "拉伸缩放"),
    ("Rolling Text", "滚动文字"),
    ("Long Title", "长标题"),
    ("Random Write On", "随机书写"),
    ("Chalk", "粉笔"),
    ("Background Reveal", "背景揭示"),
    ("Sign Off", "结束语"),
    ("Spin Twist Drift", "旋转扭曲漂移"),
    ("Flip Over", "翻转"),
    ("Blue Prints", "蓝图"),
    ("Outline Repeat", "轮廓重复"),
    ("Pow!!", "砰!!"),
    ("Barrel", "桶形"),
    ("Slide From Center Line", "从中心线滑入"),
    ("Vertical Slide", "垂直滑动"),
    ("Simple Underline", "简洁下划线"),
    ("Gradient Background", "渐变背景"),
    ("Lava Lamp", "熔岩灯"),
    ("Two Line Slide", "双行滑动"),
    ("Zipper", "拉链"),
    ("Headline", "主标题"),
    ("Horizontal Slide", "水平滑动"),
    ("Text Box", "文字框"),
    ("Statement", "声明"),
    ("Flip Up", "向上翻转"),
    ("Tasteful", "雅致"),
    ("Rotating 3D Text", "旋转三维文字"),
    ("Rotate In and Out", "旋入旋出"),
    ("Ribbon Text", "飘带文字"),
    ("Text Over Shape", "形状上的文字"),
    ("Lift", "抬升"),
    ("Deep", "深邃"),
    ("Slime", "黏液"),
    ("Outline Offset", "轮廓偏移"),
    ("Clean and Simple", "简洁明快"),
    ("Sunrise", "日出"),
    ("Dark Box Text", "深色框文字"),
    ("Summer", "夏日"),
    ("Neon Flicker", "霓虹闪烁"),
    ("Comic Title", "漫画标题"),
    ("Scale Up", "放大"),
    ("Jitter", "抖动"),
    ("Letterbox Text", "宽银幕文字"),
    ("Rainbow", "彩虹"),
    ("Long Shadow", "长阴影"),
    ("Ink Bleed", "墨水渗化"),
    ("Callout", "标注"),
    ("Modern", "现代"),
    ("Simple", "简洁"),
    ("Colorful Split", "彩色分割"),
    ("Glossy Blue", "亮泽蓝"),
    ("Salmon", "鲑红"),
    ("Space", "太空"),
    ("Titles", "标题"),
    ("Subtitles", "字幕"),
    ("Animated", "动画"),
    ("Transitions", "转场"),
    ("Effects", "效果"),
    ("Generators", "生成器"),
    # Inspector/property vocabulary.  These entries are intentionally kept
    # separate from template names so the same label is translated consistently
    # across titles, effects, generators, and transitions.
    ("Curl Angle", "卷曲角度"),
    ("Roll Amount", "滚动量"),
    ("Shading", "着色"),
    ("Shadow Softness", "阴影柔化"),
    ("Shadow Color", "阴影颜色"),
    ("Shadow Blend", "阴影混合"),
    ("Main Text Color", "主文字颜色"),
    ("Text Color", "文字颜色"),
    ("Background Color", "背景颜色"),
    ("Fill Color", "填充颜色"),
    ("Stroke Color", "描边颜色"),
    ("Color", "颜色"),
    ("Size", "大小"),
    ("Width", "宽度"),
    ("Height", "高度"),
    ("Angle", "角度"),
    ("Position", "位置"),
    ("Center", "中心"),
    ("Offset", "偏移"),
    ("Blend", "混合"),
    ("Opacity", "不透明度"),
    ("Softness", "柔化"),
    ("Strength", "强度"),
    ("Amount", "数量"),
    ("Length", "长度"),
    ("Radius", "半径"),
    ("Rotation", "旋转"),
    ("Rotation Angle", "旋转角度"),
    ("Scale", "缩放"),
    ("X Position", "X 位置"),
    ("Y Position", "Y 位置"),
    ("Z Position", "Z 位置"),
    ("Min", "最小值"),
    ("Max", "最大值"),
    ("Start", "开始"),
    ("End", "结束"),
    ("Duration", "持续时间"),
    ("Easing", "缓动"),
    ("Ease In", "缓入"),
    ("Ease Out", "缓出"),
    ("Output", "输出"),
    ("Input", "输入"),
    ("Controls", "控制"),
    ("Text", "文字"),
    ("Main Text Controls", "主文字控制"),
    ("Text Glow Controls", "文字辉光控制"),
    ("Glow Color Controls", "辉光颜色控制"),
    ("Ripple Size Control", "波纹大小控制"),
    ("Glow", "辉光"),
    ("Glow Threshold", "辉光阈值"),
    ("Glow Gain", "辉光增益"),
    ("Glow Blend", "辉光混合"),
    ("Glow Width", "辉光宽度"),
    ("Motion Blur", "运动模糊"),
    ("Wipe Softness", "擦除柔化"),
    ("Wipe", "擦除"),
    ("Reverse", "反向"),
    ("Loop", "循环"),
    ("Clip Name", "片段名称"),
    ("Logo Size", "标志大小"),
    ("Logo Angle", "标志角度"),
    ("Animated Roll", "动画滚动"),
    ("Rotation Radius", "旋转半径"),
    ("Rotation Pivot", "旋转枢轴"),
    ("Animation", "动画"),
    ("Animation Curve", "动画曲线"),
    ("Camera Shake", "摄像机抖动"),
    ("Background", "背景"),
    ("Custom Text", "自定义文字"),
    ("Custom Logo", "自定义标志"),
    ("Custom Position", "自定义位置"),
    ("Blur", "模糊"),
    ("Blur Amount", "模糊量"),
    ("Blur Scale", "模糊缩放"),
    ("Blur Strength", "模糊强度"),
    ("Blur Width", "模糊宽度"),
    ("Border", "边框"),
    ("Border Color", "边框颜色"),
    ("Border Width", "边框宽度"),
    ("Brightness", "亮度"),
    ("Contrast", "对比度"),
    ("Direction", "方向"),
    ("Down", "向下"),
    ("Up", "向上"),
    ("Left", "向左"),
    ("Right", "向右"),
    ("Top", "顶部"),
    ("Bottom", "底部"),
    ("Top Left", "左上"),
    ("Top Right", "右上"),
    ("Bottom Left", "左下"),
    ("Bottom Right", "右下"),
    ("Thickness", "厚度"),
    ("Cell Size", "单元格大小"),
    ("Cell Brightness", "单元格亮度"),
    ("Cell Depth", "单元格深度"),
    ("Edge Color", "边缘颜色"),
    ("Edge Intensity", "边缘强度"),
    ("Edge Offset", "边缘偏移"),
    ("Edge Width", "边缘宽度"),
    ("Circle Color", "圆环颜色"),
    ("Circle Spin", "圆环旋转"),
    ("Circle Thickness", "圆环厚度"),
    ("Circles", "圆环"),
    ("Circles Softness", "圆环柔化"),
    ("Circles Width", "圆环宽度"),
    ("Copies", "副本数量"),
    ("Copy Position", "复制位置"),
    ("Copy Rotation", "复制旋转"),
    ("Copy Size", "复制大小"),
    ("Copy Style", "复制样式"),
    ("Fall Angle", "下落角度"),
    ("Fade", "淡化"),
    ("Fade Amount", "淡化量"),
    ("Fade In", "淡入"),
    ("Fade Out", "淡出"),
    ("Fill", "填充"),
    ("Font", "字体"),
    ("Font Size", "字体大小"),
    ("Font Style", "字体样式"),
    ("Frame", "帧"),
    ("Frame Color", "帧颜色"),
    ("Gradient", "渐变"),
    ("Gradient Angle", "渐变角度"),
    ("Gradient Color", "渐变颜色"),
    ("Horizontal", "水平"),
    ("Vertical", "垂直"),
    ("Intensity", "强度"),
    ("Line Color", "线条颜色"),
    ("Line Width", "线条宽度"),
    ("Margin", "边距"),
    ("Mix", "混合"),
    ("Offset X", "X 偏移"),
    ("Offset Y", "Y 偏移"),
    ("Offset Z", "Z 偏移"),
    ("Pattern", "图案"),
    ("Perspective", "透视"),
    ("Pivot", "枢轴"),
    ("Position X", "X 位置"),
    ("Position Y", "Y 位置"),
    ("Position Z", "Z 位置"),
    ("Random Seed", "随机种子"),
    ("Rotation Speed", "旋转速度"),
    ("Roundness", "圆度"),
    ("Spread", "扩散"),
    ("Style", "样式"),
    ("Text Alignment", "文字对齐"),
    ("Text Position", "文字位置"),
    ("Tracking", "字距"),
    ("Line Spacing", "行距"),
    ("Use Text", "使用文字"),
    ("Use Logo", "使用标志"),
    ("Visible", "可见"),
    ("Size X", "X 大小"),
    ("Size Y", "Y 大小"),
    ("Size Z", "Z 大小"),
    ("Zoom", "缩放"),
    ("Zoom Amount", "缩放量"),
    ("Zoom Speed", "缩放速度"),
]

FIELD_RE = re.compile(
    r'(?P<key>\b(?:Name|LINKS_Name|INPS_Name|LBLC_Name|Comments|Label|Caption|ToolTip|Description|Desc)\s*=\s*")'
    r'(?P<value>(?:\\.|[^"\\])*)"'
)
STRING_RE = re.compile(r'"((?:\\.|[^"\\])*)"')


def sha256(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as fh:
        for block in iter(lambda: fh.read(1024 * 1024), b""):
            h.update(block)
    return h.hexdigest()


def resolve_version(app: Path) -> tuple[str, str]:
    info = app / "Contents/Info.plist"
    with info.open("rb") as fh:
        data = plistlib.load(fh)
    return str(data.get("CFBundleShortVersionString", "unknown")), str(data.get("CFBundleVersion", "unknown"))


def load_glossary(path: Path | None) -> dict[str, GlossaryEntry]:
    if path and path.exists():
        raw = json.loads(path.read_text(encoding="utf-8"))
        entries = raw.get("entries", raw)
        out: dict[str, GlossaryEntry] = {}
        for item in entries:
            entry = GlossaryEntry(**item)
            out[entry.english] = entry
        return out
    return {
        en: GlossaryEntry(en, zh, context="template-name", source="industry", confidence="high", status="approved")
        for en, zh in DEFAULT_GLOSSARY
    }


def write_default_glossary(path: Path) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    entries = [
        asdict(GlossaryEntry(en, zh, context="template-name", source="industry", confidence="high", status="approved"))
        for en, zh in DEFAULT_GLOSSARY
    ]
    path.write_text(json.dumps({"entries": entries}, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")


def inventory(root: Path) -> dict:
    settings = sorted(root.rglob("*.setting"))
    pngs = sorted(root.rglob("*.png"))
    categories = Counter()
    for path in settings:
        rel = path.relative_to(root).as_posix()
        parts = rel.split("/")
        if len(parts) >= 2:
            categories["/".join(parts[:2])] += 1
    return {
        "settings": len(settings),
        "pngs": len(pngs),
        "categories": dict(sorted(categories.items())),
    }


def template_stem(path: Path) -> tuple[str, str]:
    name = path.name
    if name.endswith(".setting"):
        return name[:-8], ".setting"
    if name.endswith(".png"):
        stem = name[:-4]
        m = re.match(r"^(.*?)(\.(?:small|large|wide)(?:\.active|\.hover|\.push)?(?:@2x)?)$", stem)
        return (m.group(1), m.group(2) + ".png") if m else (stem, ".png")
    return name, path.suffix


def load_name_overrides(path: Path) -> dict[str, GlossaryEntry]:
    """Category-scoped names; kept separate from the review UI's global glossary."""
    raw = json.loads(path.read_text(encoding="utf-8"))
    out: dict[str, GlossaryEntry] = {}
    for item in raw["entries"]:
        fields = dict(item)
        category = fields.pop("category")
        if category not in CANONICAL_ROOTS:
            raise ValueError(f"invalid template-name category: {category}")
        entry = GlossaryEntry(**fields)
        key = f"{category}/{entry.english}"
        if key in out:
            raise ValueError(f"duplicate template-name override: {key}")
        out[key] = entry
    return out


def bilingual_filename(
    path: Path,
    glossary: dict[str, GlossaryEntry],
    name_overrides: dict[str, GlossaryEntry] | None = None,
) -> tuple[Path, str | None]:
    """path is archive-relative when using category-scoped overrides."""
    stem, suffix = template_stem(path)
    english = stem.rsplit("丨", 1)[-1]
    override = (name_overrides or {}).get((path.parent / english).as_posix())
    if override:
        if override.status != "approved" or not override.chinese:
            return path, english
        return path.with_name(f"{override.chinese}丨{english}{suffix}"), None
    if "丨" in stem:
        return path, None
    entry = glossary.get(stem)
    if not entry or entry.status != "approved" or not entry.chinese:
        return path, stem
    return path.with_name(f"{entry.chinese}丨{stem}{suffix}"), None


def collect_visible_strings(root: Path) -> list[dict]:
    found: list[dict] = []
    for path in sorted(root.rglob("*.setting")):
        text = path.read_text(encoding="utf-8", errors="replace")
        for line_no, line in enumerate(text.splitlines(), 1):
            match = FIELD_RE.search(line)
            if not match:
                continue
            value = match.group("value")
            found.append({
                "file": path.relative_to(root).as_posix(),
                "line": line_no,
                "field": match.group("key").split("=")[0].strip(),
                "english": value,
            })
    return found


def apply_field_translations(root: Path, glossary: dict[str, GlossaryEntry], log: list[dict]) -> set[str]:
    unknown: set[str] = set()
    for path in sorted(root.rglob("*.setting")):
        original = path.read_text(encoding="utf-8", errors="replace")

        def replace(match: re.Match[str]) -> str:
            key = match.group("key")
            value = match.group("value")
            entry = glossary.get(value)
            if entry and entry.status == "approved" and entry.chinese:
                log.append({"file": path.relative_to(root).as_posix(), "field": key.split("=")[0].strip(), "from": value, "to": entry.chinese})
                return f'{key}{entry.chinese}"'
            if value and any(ch.isalpha() for ch in value) and not value.startswith("FuID"):
                unknown.add(value)
            return match.group(0)

        updated = FIELD_RE.sub(replace, original)
        if updated != original:
            path.write_text(updated, encoding="utf-8")
    return unknown


def rename_templates(
    root: Path, glossary: dict[str, GlossaryEntry], log: list[dict], unknown: set[str],
    name_overrides: dict[str, GlossaryEntry] | None = None,
) -> None:
    renames: list[tuple[Path, Path]] = []
    for path in sorted(root.rglob("*")):
        if not path.is_file() or path.suffix not in {".setting", ".png"}:
            continue
        relative_target, missing = bilingual_filename(path.relative_to(root), glossary, name_overrides)
        target = root / relative_target
        if missing:
            unknown.add(missing)
        elif target != path:
            renames.append((path, target))
    targets = {dst for _, dst in renames}
    if len(targets) != len(renames):
        raise RuntimeError("duplicate localized template filenames detected")
    for src, dst in renames:
        if dst.exists() and dst not in {s for s, _ in renames}:
            raise RuntimeError(f"rename collision: {dst}")
    for src, dst in renames:
        dst.parent.mkdir(parents=True, exist_ok=True)
        src.rename(dst)
        log.append({"kind": "filename", "from": src.relative_to(root).as_posix(), "to": dst.relative_to(root).as_posix()})


def inject_comments(root: Path, signature: str) -> int:
    """Inject a localization-signature Comments into every .setting.

    Appends to an existing Comments (preserving the original author's note);
    otherwise inserts a Comments as the first entry of the top-level
    GroupOperator's Inputs.
    """
    comment_re = re.compile(r'(Comments\s*=\s*Input\s*\{\s*Value\s*=\s*")((?:\\.|[^"\\])*)("\s*,?\s*\})')
    count = 0
    for path in sorted(root.rglob("*.setting")):
        text = path.read_text(encoding="utf-8", errors="replace")
        m = comment_re.search(text)
        if m:
            existing = m.group(2)
            new_value = existing + "\\n" + signature if existing else signature
            updated = text[: m.start()] + m.group(1) + new_value + m.group(3) + text[m.end():]
        else:
            m2 = re.search(r'Inputs\s*=\s*(?:ordered\(\)\s*)?\{', text)
            if not m2:
                continue
            insert_at = text.find("\n", m2.end()) + 1
            line = "\t\t\t\tComments = Input { Value = \"" + signature + "\", },\n"
            updated = text[:insert_at] + line + text[insert_at:]
        if updated != text:
            path.write_text(updated, encoding="utf-8")
            count += 1
    return count


def make_archive(root: Path, output: Path) -> None:
    output.parent.mkdir(parents=True, exist_ok=True)
    if output.exists():
        output.unlink()
    with zipfile.ZipFile(output, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=6) as zf:
        for path in sorted(root.rglob("*")):
            if path.is_file():
                zf.write(path, path.relative_to(root).as_posix())


def validate_archive(path: Path) -> None:
    with zipfile.ZipFile(path) as zf:
        bad = zf.testzip()
        if bad:
            raise RuntimeError(f"corrupt archive member: {bad}")
        names = zf.namelist()
        if len(names) != len(set(names)):
            raise RuntimeError("duplicate archive member names")
        for name in names:
            if "丨" in name and not (name.endswith(".setting") or name.endswith(".png")):
                raise RuntimeError(f"unexpected localized technical path: {name}")


def correct_archive_names(source: Path, output: Path, overrides: dict[str, GlossaryEntry]) -> dict:
    """Correct approved names without retranslating settings or touching any payload."""
    if source.resolve() == output.resolve() or output.exists():
        raise ValueError("name correction requires a new output file; source is preserved")
    validate_archive(source)
    renames = []
    with zipfile.ZipFile(source) as original:
        planned = []
        for info in original.infolist():
            target = info.filename
            if not info.is_dir() and Path(target).suffix in {".setting", ".png"}:
                target = bilingual_filename(Path(target), {}, overrides)[0].as_posix()
            planned.append((info, target))
        if len({target for _, target in planned}) != len(planned):
            raise ValueError("name correction would produce duplicate archive members")
        output.parent.mkdir(parents=True, exist_ok=True)
        with zipfile.ZipFile(output, "x") as corrected:
            corrected.comment = original.comment
            for info, target in planned:
                updated = copy.copy(info)
                updated.filename = target
                corrected.writestr(updated, original.read(info))
                if target != info.filename:
                    renames.append({"from": info.filename, "to": target})
    validate_archive(output)
    with zipfile.ZipFile(source) as original, zipfile.ZipFile(output) as corrected:
        for info, target in planned:
            if original.read(info) != corrected.read(target):
                raise RuntimeError(f"payload changed during name correction: {info.filename}")
    report = {
        "source": str(source.resolve()), "output": str(output.resolve()),
        "sourceSha256": sha256(source), "outputSha256": sha256(output),
        "renamedFiles": len(renames), "renames": renames,
        "allMemberPayloadsUnchanged": True, "applicationModified": False,
        "resolveLoadVerified": False,
    }
    output.with_suffix(".report.json").write_text(
        json.dumps(report, ensure_ascii=False, indent=2) + "\n", encoding="utf-8",
    )
    return report


def target_is_sealed_read_only(path: Path) -> bool:
    """Detect macOS sealed-system-volume targets before prompting for auth."""
    try:
        mount_output = subprocess.run(["mount"], capture_output=True, text=True, check=False).stdout
    except OSError:
        return False
    if " on / (apfs, sealed" not in mount_output:
        return False
    # /Applications is normally a firmlink into the sealed root on these hosts.
    return str(path).startswith("/Applications/") and "read-only" in mount_output


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("command", choices=["init", "scan", "pilot", "build", "replace", "correct-names"])
    parser.add_argument("--source", type=Path, default=None, help="input Templates.drfx")
    parser.add_argument("--output", type=Path, default=None, help="output .drfx")
    parser.add_argument("--out-dir", type=Path, default=Path("dist/resolve-template-localization/21.0.4"))
    parser.add_argument("--glossary", type=Path, default=Path("resolve_template_localization/glossary.json"))
    parser.add_argument("--name-overrides", type=Path, default=Path("resolve_template_localization/template_name_overrides.json"))
    parser.add_argument("--app", type=Path, default=APP_PATH)
    parser.add_argument("--expected-version", default=VERSION)
    parser.add_argument("--expected-build", default=BUILD)
    parser.add_argument(
        "--edition", choices=["localized", "custom"], default="localized",
        help="release edition: pure localization or the single custom edition",
    )
    parser.add_argument("--allow-current-hash", action="store_true")
    return parser.parse_args()


def choose_source(args: argparse.Namespace) -> Path:
    if args.source:
        return args.source
    if DEFAULT_ORIGINAL.exists():
        return DEFAULT_ORIGINAL
    return APP_ARCHIVE


def metadata(args: argparse.Namespace, source: Path, original_hash: str, result: dict) -> dict:
    return {
        "resolveVersion": args.expected_version,
        "internalBuild": args.expected_build,
        "packageName": formal_package_name(args.expected_version, args.edition),
        "edition": args.edition,
        "baseline": "official-original-Templates.drfx",
        "source": str(source),
        "sourceSha256": original_hash,
        "generatedAt": datetime.now(timezone.utc).isoformat(),
        "tool": "tools/resolve_template_localize.py",
        **result,
    }


def run(args: argparse.Namespace) -> int:
    if args.command == "init":
        write_default_glossary(args.glossary)
        print(f"wrote {args.glossary}")
        return 0

    name_overrides = load_name_overrides(args.name_overrides)
    if args.command == "correct-names":
        if not args.source or not args.output:
            raise SystemExit("correct-names requires --source and --output; it never modifies the application")
        print(json.dumps(correct_archive_names(args.source, args.output, name_overrides), ensure_ascii=False, indent=2))
        return 0

    source = choose_source(args)
    if not source.exists():
        raise SystemExit(f"source archive not found: {source}")
    actual_version, actual_build = resolve_version(args.app)
    if args.expected_version != actual_version or args.expected_build != actual_build:
        raise SystemExit(f"Resolve version mismatch: expected {args.expected_version}/{args.expected_build}, actual {actual_version}/{actual_build}")
    source_hash = sha256(source)
    glossary = load_glossary(args.glossary)

    with tempfile.TemporaryDirectory(prefix="resolve-template-localize-") as temp:
        root = Path(temp) / "package"
        with zipfile.ZipFile(source) as zf:
            zf.extractall(root)
        before = inventory(root)
        if args.command == "scan":
            visible = collect_visible_strings(root)
            output = args.out_dir
            output.mkdir(parents=True, exist_ok=True)
            (output / "inventory.before.json").write_text(json.dumps(before, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
            (output / "visible-strings.json").write_text(json.dumps(visible, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
            print(json.dumps(before, ensure_ascii=False, indent=2))
            print(f"visible strings: {len(visible)}")
            return 0
        if args.command == "replace":
            current = APP_ARCHIVE
            if target_is_sealed_read_only(current):
                raise SystemExit("refusing replacement: /Applications is on a sealed read-only macOS system volume; install the .drfx in the user Templates directory or use a writable Resolve installation")
            if not args.allow_current_hash and sha256(current) != source_hash:
                raise SystemExit("refusing replacement: installed Templates.drfx hash differs from the requested baseline")
            if not args.output or not args.output.exists():
                raise SystemExit("--output must point to an existing localized .drfx")
            backup = args.out_dir / f"Templates.drfx.original.{actual_version}.{actual_build}"
            backup.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(current, backup)
            subprocess.run(["osascript", "-e", 'tell application "DaVinci Resolve" to quit'], check=False)
            shell_command = f"cp -p {shlex.quote(str(args.output))} {shlex.quote(str(current))}"
            apple_command = "do shell script " + json.dumps(shell_command) + " with administrator privileges"
            cmd = ["osascript", "-e", apple_command]
            subprocess.run(cmd, check=True)
            validate_archive(current)
            print(f"replaced {current}; backup={backup}")
            return 0

        if args.command not in {"pilot", "build"}:
            raise SystemExit(f"unsupported command: {args.command}")
        if args.command == "pilot":
            for path in list(root.rglob("*")):
                if path.is_file() and not path.relative_to(root).as_posix().startswith("Edit/Transitions/"):
                    path.unlink()
                elif path.is_dir() and path != root:
                    # directories are pruned below after files are removed
                    pass
            for directory in sorted(root.rglob("*"), reverse=True):
                if directory.is_dir() and directory != root and not any(directory.iterdir()):
                    directory.rmdir()
        log: list[dict] = []
        unknown = apply_field_translations(root, glossary, log)
        rename_templates(root, glossary, log, unknown, name_overrides)
        comment_count = inject_comments(root, COMMENT_SIGNATURE)
        after = inventory(root)
        output = args.output or (
            args.out_dir / (
                "Templates.drfx.pilot"
                if args.command == "pilot"
                else formal_package_name(args.expected_version, args.edition)
            )
        )
        make_archive(root, output)
        validate_archive(output)
        result = {
            "mode": args.command,
            "inventoryBefore": before,
            "inventoryAfter": after,
            "translatedFields": sum(1 for item in log if "field" in item),
            "renamedFiles": sum(1 for item in log if item.get("kind") == "filename"),
            "unknownCount": len(unknown),
            "commentCount": comment_count,
            "categoryRootsPreserved": sorted(CANONICAL_ROOTS),
            "categoryRenameNote": "Canonical Edit/Fusion roots are preserved because Resolve uses them as type contracts; bilingual category display is recorded in category-map.json.",
        }
        outdir = args.out_dir
        outdir.mkdir(parents=True, exist_ok=True)
        (outdir / "metadata.json").write_text(json.dumps(metadata(args, source, source_hash, result), ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
        (outdir / "translation-log.json").write_text(json.dumps(log, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
        (outdir / "unknown-strings.json").write_text(json.dumps(sorted(unknown), ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
        category_map = {
            "Edit/Titles": "标题丨Titles",
            "Edit/Generators": "生成器丨Generators",
            "Edit/Transitions": "转场丨Transitions",
            "Edit/Effects": "效果丨Effects",
            "Fusion/Particles": "粒子丨Particles",
            "Fusion/Backgrounds": "背景丨Backgrounds",
            "Fusion/Shaders": "着色器丨Shaders",
            "Fusion/Lens Flares": "镜头光晕丨Lens Flares",
            "Fusion/Styled Text": "样式文字丨Styled Text",
        }
        (outdir / "category-map.json").write_text(json.dumps(category_map, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
        print(json.dumps(result, ensure_ascii=False, indent=2))
        print(f"output={output}")
        return 0


if __name__ == "__main__":
    try:
        raise SystemExit(run(parse_args()))
    except (OSError, zipfile.BadZipFile, RuntimeError) as exc:
        print(f"error: {exc}", file=sys.stderr)
        raise SystemExit(1)
