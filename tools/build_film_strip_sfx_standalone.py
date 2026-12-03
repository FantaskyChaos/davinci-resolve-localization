#!/usr/bin/env python3
"""Build a self-contained single-template Film Strip SFX .drfx for review."""

from __future__ import annotations

import json
import shutil
import zipfile
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
SOURCE_DIR = ROOT / "resolve_template_localization/custom/FilmStripSFX/V001"
BASE_PACKAGE = ROOT / "dist/resolve-template-localization/21.0.4/Templates汉化版_21.1.1.drfx"
OUT_DIR = ROOT / "dist/resolve-template-localization/21.0.4/FilmStrip_SFX_V001"
PACKAGE_DIR = SOURCE_DIR / "Packages"
PACKAGE_PATH = PACKAGE_DIR / "FilmStrip_SFX_V001.drfx"
DIST_PACKAGE = OUT_DIR / "FilmStrip_SFX_V001.drfx"
SETTING_SOURCE = SOURCE_DIR / "胶片条丨Film Strip.setting"
SETTING_OUT = OUT_DIR / "胶片条丨Film Strip.setting"
ENGINE_SOURCE = SOURCE_DIR / "Resources/Scripts/FSC_FilmStrip_SoundLink.lua"
START_AUDIO = SOURCE_DIR / "Resources/Audio/ProjectorReel_Start.wav"
END_AUDIO = SOURCE_DIR / "Resources/Audio/ProjectorReel_End.wav"
PACKAGE_ROOT = "Edit/Transitions/FSC_FilmStrip_SFX"
SETTING_MEMBER = f"{PACKAGE_ROOT}/胶片条丨Film Strip.setting"
ENGINE_MEMBER = f"{PACKAGE_ROOT}/Resources/Scripts/{ENGINE_SOURCE.name}"
START_MEMBER = f"{PACKAGE_ROOT}/Resources/Audio/{START_AUDIO.name}"
END_MEMBER = f"{PACKAGE_ROOT}/Resources/Audio/{END_AUDIO.name}"


def standalone_setting(text: str) -> str:
    old = "Templates:/Edit/Transitions/Resources/FSC_FilmStrip_SFX/"
    new = "Templates:/Edit/Transitions/FSC_FilmStrip_SFX/Resources/"
    if text.count(old) != 9:
        raise RuntimeError(f"expected nine embedded resource paths, found {text.count(old)}")
    return text.replace(old, new)


def build() -> None:
    for path in (BASE_PACKAGE, SETTING_SOURCE, ENGINE_SOURCE, START_AUDIO, END_AUDIO):
        if not path.is_file():
            raise SystemExit(f"required input is missing: {path}")
    with zipfile.ZipFile(BASE_PACKAGE) as base:
        thumbnails = {
            name: base.read(name)
            for name in base.namelist()
            if name.startswith("Edit/Transitions/胶片条丨Film Strip.")
            and not name.endswith(".setting")
        }
    setting = standalone_setting(SETTING_SOURCE.read_text(encoding="utf-8"))
    OUT_DIR.mkdir(parents=True, exist_ok=True)
    PACKAGE_DIR.mkdir(parents=True, exist_ok=True)
    SETTING_OUT.write_text(setting, encoding="utf-8")
    # Keep the manual-install folder identical to the review archive. Leaving
    # old Resources here previously let users install a stale Lua engine.
    shutil.copytree(SOURCE_DIR / "Resources", OUT_DIR / "Resources", dirs_exist_ok=True)
    with zipfile.ZipFile(PACKAGE_PATH, "w", zipfile.ZIP_DEFLATED) as archive:
        archive.writestr(SETTING_MEMBER, setting.encode("utf-8"))
        for name, payload in thumbnails.items():
            archive.writestr(f"{PACKAGE_ROOT}/{name.rsplit('/', 1)[1]}", payload)
        archive.write(ENGINE_SOURCE, ENGINE_MEMBER)
        archive.write(START_AUDIO, START_MEMBER)
        archive.write(END_AUDIO, END_MEMBER)
    shutil.copy2(PACKAGE_PATH, DIST_PACKAGE)
    shutil.copy2(PACKAGE_PATH, OUT_DIR / "FilmStrip_SFX_V001_pathfix.drfx")
    report = {
        "package": str(DIST_PACKAGE),
        "template": "胶片条丨Film Strip",
        "selfContained": True,
        "packageRoot": PACKAGE_ROOT,
        "members": [SETTING_MEMBER, ENGINE_MEMBER, START_MEMBER, END_MEMBER],
        "resourcePath": "Templates:/Edit/Transitions/FSC_FilmStrip_SFX/Resources/",
        "note": "This is a single-template review package; it is not the full localized custom edition.",
    }
    (OUT_DIR / "standalone-report.json").write_text(
        json.dumps(report, ensure_ascii=False, indent=2) + "\n", encoding="utf-8"
    )
    print(DIST_PACKAGE)
    print(OUT_DIR / "standalone-report.json")


if __name__ == "__main__":
    build()
