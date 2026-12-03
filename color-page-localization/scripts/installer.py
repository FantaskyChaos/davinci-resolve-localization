#!/usr/bin/env python3
"""Guarded macOS arm64 installer for DaVinci Resolve 21.2.0 Color Page localization."""

import argparse
import hashlib
import json
import os
import platform
import plistlib
import shutil
import subprocess
import sys
import uuid
from datetime import datetime
from pathlib import Path

from macho_load import add_load, slices, x86_code_unchanged

VERSION = "21.2.0"
BUNDLE_ID = "com.blackmagic-design.DaVinciResolve"
BASELINE_DAVUI_SHA256 = "c041b948644c49682b9b0931e3bb91f84d265c337108d6b196936b58f67b5422"
LOAD_PATH = "@rpath/ColorPageLocalizer.dylib"
LIBRARY = Path("Contents/Libraries/libBMDDavUI.dylib")
COMPANION = Path("Contents/Libraries/ColorPageLocalizer.dylib")
DEFAULT_APP = Path("/Applications/DaVinci Resolve/DaVinci Resolve.app")

ROOT = Path(__file__).resolve().parents[1]
PAYLOAD = ROOT / "build/ColorPageLocalizer.arm64.dylib"
DICT_JSON = ROOT / "data/color_zh_cn_dict.json"
MIN_FREE_BYTES = 10 * 1024**3
REQUIRED_ENTITLEMENTS = {
    "com.apple.security.cs.allow-jit",
    "com.apple.security.cs.allow-unsigned-executable-memory",
    "com.apple.security.cs.disable-library-validation",
    "com.apple.security.device.audio-input",
    "com.apple.security.device.camera",
    "com.apple.security.personal-information.photos-library",
}


def sha(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as source:
        for block in iter(lambda: source.read(1024 * 1024), b""):
            digest.update(block)
    return digest.hexdigest()


def run(*args: str) -> None:
    subprocess.run(args, check=True)


def verified(path: Path) -> bool:
    return subprocess.run(
        ["codesign", "--verify", "--deep", "--strict", str(path)],
        capture_output=True,
    ).returncode == 0


def baseline_signature_state(app: Path) -> str:
    result = subprocess.run(
        ["codesign", "--verify", "--deep", "--strict", "--verbose=4", str(app)],
        capture_output=True,
        text=True,
    )
    if result.returncode == 0:
        return "valid"
    expected_changes = {
        f"file added: {app / 'Contents/Resources/Fusion/Templates/Resolve-Fusion-Templates-V2.26.zh_CN.drfx'}",
        f"file missing: {app / 'Contents/Resources/Fusion/Templates/Templates.drfx'}",
    }
    changes = result.stdout.splitlines()
    diagnostics = [
        line for line in result.stderr.splitlines()
        if not line.startswith(("--prepared:", "--validated:"))
    ]
    if (
        set(changes) == expected_changes
        and len(changes) == 2
        and diagnostics == [f"{app}: a sealed resource is missing or invalid"]
        and verified(app / LIBRARY)
    ):
        return "known_fusion_template_change"
    return "invalid"


def signing_metadata(path: Path) -> dict:
    ent = subprocess.run(
        ["codesign", "-d", "--entitlements", ":-", str(path)],
        capture_output=True,
    )
    detail = subprocess.run(
        ["codesign", "-dv", "--verbose=2", str(path)],
        capture_output=True,
        text=True,
    )
    if ent.returncode or detail.returncode:
        raise ValueError("cannot read application signing metadata")
    entitlements = plistlib.loads(ent.stdout) if ent.stdout else {}
    flags = next(
        (line for line in detail.stderr.splitlines() if line.startswith("CodeDirectory ")),
        "",
    )
    return {"entitlements": entitlements, "hardened_runtime": "runtime" in flags}


def resolve_running(app: Path) -> bool:
    result = subprocess.run(["pgrep", "-fl", "/Contents/MacOS/Resolve"], capture_output=True, text=True)
    target = str(app / "Contents/MacOS/Resolve")
    return any(target in line for line in result.stdout.splitlines())


def inspect(app: Path) -> dict:
    app = app.resolve()
    reasons: list[str] = []
    result: dict = {
        "app": str(app),
        "supported_version": VERSION,
        "required_arch": "arm64",
        "host_arch": platform.machine(),
        "reasons": reasons,
    }
    if sys.platform != "darwin" or platform.machine() != "arm64":
        reasons.append("requires native arm64 macOS")
    if not app.is_dir() or not (app / LIBRARY).is_file():
        reasons.append("Resolve application or libBMDDavUI.dylib is missing")
        result["ready"] = False
        return result
    try:
        with (app / "Contents/Info.plist").open("rb") as f:
            info = plistlib.load(f)
        result["version"] = info.get("CFBundleShortVersionString")
        result["build"] = info.get("CFBundleVersion")
        if result["version"] != VERSION:
            reasons.append(f"Resolve version is {result['version']}, expected {VERSION}")
        if info.get("CFBundleIdentifier") != BUNDLE_ID:
            reasons.append("bundle identifier mismatch")
    except (OSError, ValueError) as exc:
        reasons.append(f"cannot read Info.plist: {exc}")

    result["davui_sha256"] = sha(app / LIBRARY)
    if result["davui_sha256"] != BASELINE_DAVUI_SHA256:
        reasons.append("libBMDDavUI.dylib differs from clean 21.2.0 baseline")
    if (app / COMPANION).exists():
        reasons.append("ColorPageLocalizer.dylib is already present")
    try:
        if any(LOAD_PATH in item["paths"] for item in slices((app / LIBRARY).read_bytes()).values()):
            reasons.append("ColorPageLocalizer load command already present in libBMDDavUI.dylib")
    except (OSError, ValueError) as exc:
        reasons.append(f"Mach-O validation failed: {exc}")

    # Coexistence detection
    result["coexistence"] = {
        "fairlight_cn_present": (app / "Contents/Libraries/FairlightCompleteLocalizer.dylib").is_file(),
        "fusion_zh_drfx_present": any(
            (app / "Contents/Resources/Fusion/Templates").glob("*zh_CN*.drfx")
        ),
    }

    result["signature_state"] = baseline_signature_state(app)
    if result["signature_state"] == "invalid":
        reasons.append("application signature invalid")
    else:
        try:
            signing = signing_metadata(app)
            result["hardened_runtime"] = signing["hardened_runtime"]
            result["required_entitlements_present"] = all(
                signing["entitlements"].get(k) is True for k in REQUIRED_ENTITLEMENTS
            )
            if not result["hardened_runtime"] or not result["required_entitlements_present"]:
                reasons.append("runtime flags or entitlements missing")
        except (ValueError, plistlib.InvalidFileException):
            reasons.append("cannot inspect signing metadata")

    if not PAYLOAD.is_file() or not verified(PAYLOAD):
        reasons.append("signed ColorPageLocalizer.arm64.dylib missing or invalid")
    else:
        result["payload_sha256"] = sha(PAYLOAD)

    if not DICT_JSON.is_file():
        reasons.append("color_zh_cn_dict.json missing")
    else:
        result["dict_sha256"] = sha(DICT_JSON)

    result["free_bytes"] = shutil.disk_usage(app.parent).free
    if result["free_bytes"] < MIN_FREE_BYTES:
        reasons.append("at least 10 GiB free disk space required")
    if not os.access(app.parent, os.W_OK):
        reasons.append("application parent directory is not writable")
    if resolve_running(app):
        reasons.append("DaVinci Resolve is currently running; quit it before installing")

    result["ready"] = not reasons
    return result


def install(app: Path, apply: bool) -> dict:
    state = inspect(app)
    if not state["ready"] or not apply:
        return state
    app = app.resolve()
    stamp = datetime.now().strftime("%Y%m%d-%H%M%S")
    token = uuid.uuid4().hex[:8]
    stage = app.with_name(f".{app.stem}.colorpage-cn-stage-{token}.app")
    backup = app.with_name(f"{app.stem}.pre-ColorPageCN-{stamp}-{token}.app")
    report = app.with_name(f"ColorPageCN-install-{stamp}-{token}.json")
    if any(p.exists() for p in (stage, backup, report)):
        raise RuntimeError("staging, backup, or report path already exists")

    original_signing = signing_metadata(app)
    run("ditto", "--clone", str(app), str(stage))
    if sha(stage / LIBRARY) != BASELINE_DAVUI_SHA256:
        raise RuntimeError(f"staged libBMDDavUI.dylib hash mismatch; kept at {stage}")
    shutil.copy2(PAYLOAD, stage / COMPANION)
    (stage / LIBRARY).write_bytes(add_load((stage / LIBRARY).read_bytes(), LOAD_PATH))
    run("codesign", "--force", "--sign", "-", str(stage / COMPANION))
    run("codesign", "--force", "--sign", "-", str(stage / LIBRARY))
    run(
        "codesign", "--force", "--deep", "--sign", "-",
        "--preserve-metadata=identifier,entitlements,flags,runtime",
        str(stage),
    )
    if not verified(stage):
        raise RuntimeError(f"staged signature invalid; kept at {stage}")
    if signing_metadata(stage) != original_signing:
        raise RuntimeError(f"staged signing metadata changed; kept at {stage}")
    if not x86_code_unchanged((app / LIBRARY).read_bytes(), (stage / LIBRARY).read_bytes()):
        raise RuntimeError(f"x86_64 slice changed; kept at {stage}")
    if resolve_running(app):
        raise RuntimeError(f"Resolve started during staging; kept at {stage}")

    patched_sha = sha(stage / LIBRARY)
    companion_sha = sha(stage / COMPANION)
    os.rename(app, backup)
    try:
        os.rename(stage, app)
        record = {
            "state": "installed",
            "installed_at": datetime.now().isoformat(timespec="seconds"),
            "app": str(app),
            "backup": str(backup),
            "report": str(report),
            "version": VERSION,
            "architecture": "arm64",
            "coexistence": state["coexistence"],
            "baseline_davui_sha256": BASELINE_DAVUI_SHA256,
            "installed_davui_sha256": patched_sha,
            "installed_companion_sha256": companion_sha,
            "signature_verified": verified(app),
            "signing_metadata_preserved": signing_metadata(app) == original_signing,
            "x86_64_code_unchanged": x86_code_unchanged(
                (backup / LIBRARY).read_bytes(), (app / LIBRARY).read_bytes()
            ),
        }
        report.write_text(json.dumps(record, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
        return record
    except Exception:
        if app.exists():
            os.rename(app, stage)
        os.rename(backup, app)
        raise


def rollback(record_path: Path, apply: bool) -> dict:
    record = json.loads(record_path.read_text(encoding="utf-8"))
    app = Path(record["app"])
    backup = Path(record["backup"])
    reasons = []
    if not backup.is_dir():
        reasons.append("backup application missing")
    if resolve_running(app):
        reasons.append("DaVinci Resolve is currently running")
    if reasons or not apply:
        return {"ready": not reasons, "reasons": reasons, "app": str(app), "backup": str(backup)}
    trash = app.with_name(f".{app.stem}.colorpage-cn-rollback-{uuid.uuid4().hex[:8]}.app")
    os.rename(app, trash)
    try:
        os.rename(backup, app)
    except Exception:
        os.rename(trash, app)
        raise
    shutil.rmtree(trash)
    record["state"] = "rolled_back"
    record["rolled_back_at"] = datetime.now().isoformat(timespec="seconds")
    record_path.write_text(json.dumps(record, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    return record


def main() -> None:
    parser = argparse.ArgumentParser(description="Color Page localization PoC installer")
    sub = parser.add_subparsers(dest="cmd", required=True)
    p_ins = sub.add_parser("inspect")
    p_ins.add_argument("--app", type=Path, default=DEFAULT_APP)
    p_inst = sub.add_parser("install")
    p_inst.add_argument("--app", type=Path, default=DEFAULT_APP)
    p_inst.add_argument("--apply", action="store_true")
    p_rb = sub.add_parser("rollback")
    p_rb.add_argument("--record", type=Path, required=True)
    p_rb.add_argument("--apply", action="store_true")
    args = parser.parse_args()

    if args.cmd == "inspect":
        out = inspect(args.app)
    elif args.cmd == "install":
        out = install(args.app, args.apply)
    else:
        out = rollback(args.record, args.apply)
    print(json.dumps(out, ensure_ascii=False, indent=2))


if __name__ == "__main__":
    main()
