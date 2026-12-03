#!/usr/bin/env python3
"""Cross-version macOS (Universal arm64 + x86_64) installer for DaVinci Resolve Fairlight localization."""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import plistlib
import shutil
import subprocess
import sys
import tempfile
import uuid
from datetime import datetime
from pathlib import Path

SCRIPT_DIR = Path(__file__).resolve().parent
if str(SCRIPT_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPT_DIR))

from macho_load import add_load_all_arches, slices

BUNDLE_ID = "com.blackmagic-design.DaVinciResolve"
SUPPORTED_MAJOR_PREFIXES = ("19.", "20.", "21.", "22.")
LOAD_PATH = "@rpath/FairlightCompleteLocalizer.dylib"
LIBRARY = Path("Contents/Libraries/libBMDAudioPlugins.dylib")
COMPANION = Path("Contents/Libraries/FairlightCompleteLocalizer.dylib")
DEFAULT_APP = Path("/Applications/DaVinci Resolve/DaVinci Resolve.app")
DEFAULT_BACKUP_ROOT = Path("/Library/Application Support/Blackmagic Design/DaVinci Resolve/FairlightLocalization")

PAYLOAD = SCRIPT_DIR.parent / "payload/FairlightCompleteLocalizer.dylib"


def sha(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as f:
        for block in iter(lambda: f.read(1024 * 1024), b""):
            digest.update(block)
    return digest.hexdigest()


def run(*args: str) -> subprocess.CompletedProcess:
    return subprocess.run(args, check=True, capture_output=True, text=True)


def clear_quarantine(path: Path) -> None:
    subprocess.run(["xattr", "-d", "com.apple.quarantine", str(path)], capture_output=True)


def verified(path: Path) -> bool:
    return subprocess.run(
        ["codesign", "--verify", "--strict", str(path)],
        capture_output=True,
    ).returncode == 0


def host_signing_check(app: Path) -> dict:
    exe = app / "Contents/MacOS/Resolve"
    if not exe.is_file():
        return {"present": False, "disable_library_validation": False, "hardened_runtime": False}
    ent = subprocess.run(["codesign", "-d", "--entitlements", "-", "--xml", str(exe)], capture_output=True)
    if ent.returncode != 0 or not ent.stdout.lstrip().startswith(b"<"):
        ent = subprocess.run(["codesign", "-d", "--entitlements", ":-", str(exe)], capture_output=True)
    detail = subprocess.run(["codesign", "-dvv", str(exe)], capture_output=True, text=True)
    disable_lv = False
    if ent.returncode == 0 and ent.stdout:
        try:
            entitlements = plistlib.loads(ent.stdout)
            disable_lv = bool(entitlements.get("com.apple.security.cs.disable-library-validation", False))
        except Exception:
            text_ent = ent.stdout.decode("utf-8", errors="ignore")
            disable_lv = (
                "com.apple.security.cs.disable-library-validation" in text_ent
                and ("true" in text_ent.lower())
            )
    runtime = any("flags=" in line and "runtime" in line for line in detail.stderr.splitlines())
    return {
        "present": True,
        "hardened_runtime": runtime,
        "disable_library_validation": disable_lv,
        "compatible_with_adhoc_dylib": (not runtime) or disable_lv,
    }


def resolve_running(app: Path) -> bool:
    res = subprocess.run(["pgrep", "-fl", "/Contents/MacOS/Resolve"], capture_output=True, text=True)
    target = str(app.resolve() / "Contents/MacOS/Resolve")
    if any(target in line for line in res.stdout.splitlines()):
        return True
    if app.resolve() == DEFAULT_APP.resolve():
        exact = subprocess.run(["pgrep", "-x", "Resolve"], capture_output=True, text=True)
        return exact.returncode == 0 and bool(exact.stdout.strip())
    return False


def inspect(app: Path, backup_root: Path = DEFAULT_BACKUP_ROOT) -> dict:
    app = app.resolve()
    reasons: list[str] = []
    out: dict = {
        "app": str(app),
        "backup_root": str(backup_root),
        "reasons": reasons,
        "needs_admin": os.geteuid() != 0,
    }
    if sys.platform != "darwin":
        reasons.append("仅支持 macOS 系统")
    if not app.is_dir() or not (app / LIBRARY).is_file():
        reasons.append(f"未找到 DaVinci Resolve 或 {LIBRARY}: {app}")
        out["ready"] = False
        return out
    if (app / "Contents/_MASReceipt/receipt").is_file():
        reasons.append("检测到 Mac App Store 商店版，因沙盒与商店签名限制不支持修改，请使用 Blackmagic 官网版")
        out["ready"] = False
        return out

    try:
        with (app / "Contents/Info.plist").open("rb") as f:
            info = plistlib.load(f)
        ver = str(info.get("CFBundleShortVersionString", ""))
        out["version"] = ver
        out["build"] = str(info.get("CFBundleVersion", ""))
        if info.get("CFBundleIdentifier") != BUNDLE_ID:
            reasons.append("目标应用 Bundle Identifier 不是 DaVinci Resolve")
        if ver and not ver.startswith(SUPPORTED_MAJOR_PREFIXES):
            out["version_warning"] = f"未经此主版本 ({ver}) 显式测试，将尝试通用兼容安装"
    except (OSError, ValueError) as exc:
        reasons.append(f"无法读取 Info.plist: {exc}")

    try:
        lib_info = slices((app / LIBRARY).read_bytes())
        out["audio_arches"] = [v["arch"] for v in lib_info.values()]
        out["already_loaded"] = all(LOAD_PATH in v["paths"] for v in lib_info.values())
        out["partial_loaded"] = any(LOAD_PATH in v["paths"] for v in lib_info.values()) and not out["already_loaded"]
    except (OSError, ValueError) as exc:
        reasons.append(f"无法解析 libBMDAudioPlugins.dylib Mach-O 结构: {exc}")
        out["already_loaded"] = False
        out["partial_loaded"] = False

    host_sig = host_signing_check(app)
    out["host_signing"] = host_sig
    if host_sig.get("present") and not host_sig.get("compatible_with_adhoc_dylib", True):
        reasons.append("宿主 Resolve 开启了 Hardened Runtime 且缺少 disable-library-validation 权限，无法加载重签动态库")

    out["companion_exists"] = (app / COMPANION).is_file()
    out["coexistence"] = {
        "color_cn_present": (app / "Contents/Libraries/ColorPageLocalizer.dylib").is_file(),
        "fusion_zh_drfx_present": any((app / "Contents/Resources/Fusion/Templates").glob("*zh_CN*.drfx")),
    }
    if not PAYLOAD.is_file() or not verified(PAYLOAD):
        reasons.append("安装包内 FairlightCompleteLocalizer.dylib 缺失或签名校验失败")
    else:
        out["payload_sha256"] = sha(PAYLOAD)

    if resolve_running(app):
        reasons.append("检测到 DaVinci Resolve 正在运行，请先完全退出后再安装")

    out["ready"] = not reasons
    return out


def _atomic_install_file(src: Path, dst: Path, mode: int = 0o755) -> None:
    tmp = dst.with_name(f".{dst.name}.tmp.{os.getpid()}.{uuid.uuid4().hex[:6]}")
    try:
        shutil.copyfile(src, tmp)
        clear_quarantine(tmp)
        os.chmod(tmp, mode)
        os.replace(tmp, dst)
    finally:
        if tmp.exists():
            tmp.unlink(missing_ok=True)


def install(
    app: Path,
    apply: bool,
    backup_root: Path = DEFAULT_BACKUP_ROOT,
    allow_non_root: bool = False,
) -> dict:
    state = inspect(app, backup_root=backup_root)
    if not state["ready"] or not apply:
        return state
    if os.geteuid() != 0 and not allow_non_root:
        raise PermissionError("需要管理员权限写入 /Applications/DaVinci Resolve，请使用管理员授权或 sudo 运行。")

    app = app.resolve()
    target_lib = app / LIBRARY
    target_companion = app / COMPANION
    ver = state.get("version", "unknown")
    build = state.get("build", "unknown")

    backups_dir = backup_root / "backups"
    latest_file = backup_root / "latest-backup.txt"
    backup_root.mkdir(parents=True, exist_ok=True)
    backups_dir.mkdir(parents=True, exist_ok=True)
    os.chmod(backup_root, 0o755)
    os.chmod(backups_dir, 0o755)

    # Case 1: already patched -> idempotent upgrade of FairlightCompleteLocalizer.dylib (preserving original backup untouched!)
    if state.get("already_loaded") and not state.get("partial_loaded"):
        with tempfile.TemporaryDirectory(prefix="fairlight-stage-") as td:
            staged_companion = Path(td) / "FairlightCompleteLocalizer.dylib"
            shutil.copyfile(PAYLOAD, staged_companion)
            os.chmod(staged_companion, 0o755)
            clear_quarantine(staged_companion)
            run("codesign", "--force", "--sign", "-", "--timestamp=none", str(staged_companion))
            if not verified(staged_companion):
                raise RuntimeError("staged FairlightCompleteLocalizer.dylib signature verification failed")
            _atomic_install_file(staged_companion, target_companion, mode=0o755)
        existing_backup = ""
        if latest_file.is_file():
            existing_backup = latest_file.read_text(encoding="utf-8").strip()
        return {
            "state": "updated",
            "installed_at": datetime.now().isoformat(timespec="seconds"),
            "app": str(app),
            "backup": existing_backup or "(preserved)",
            "version": ver,
            "build": build,
            "arches": state.get("audio_arches"),
            "coexistence": state["coexistence"],
            "signature_verified": verified(target_companion) and verified(target_lib),
            "companion_sha256": sha(target_companion),
        }

    # Case 2: fresh patch (or repair partial_loaded) -> back up untouched libBMDAudioPlugins.dylib and patch all arch slices
    orig_lib_sha = sha(target_lib)
    backup_id = f"{ver}_{build}_{orig_lib_sha[:8]}"
    backup_dir = backups_dir / backup_id
    backup_dir.mkdir(parents=True, exist_ok=True)
    os.chmod(backup_dir, 0o755)
    backup_lib = backup_dir / "libBMDAudioPlugins.dylib"
    if not backup_lib.is_file():
        tmp_bak = backup_dir / f".libBMDAudioPlugins.dylib.tmp.{os.getpid()}"
        try:
            shutil.copy2(target_lib, tmp_bak)
            clear_quarantine(tmp_bak)
            os.replace(tmp_bak, backup_lib)
        finally:
            if tmp_bak.exists():
                tmp_bak.unlink(missing_ok=True)
    if sha(backup_lib) != orig_lib_sha and not state.get("partial_loaded"):
        raise RuntimeError(f"backup checksum verification failed: {backup_lib}")

    with tempfile.TemporaryDirectory(prefix="fairlight-stage-") as td:
        td_path = Path(td)
        staged_companion = td_path / "FairlightCompleteLocalizer.dylib"
        staged_lib = td_path / "libBMDAudioPlugins.dylib"

        shutil.copyfile(PAYLOAD, staged_companion)
        os.chmod(staged_companion, 0o755)
        clear_quarantine(staged_companion)
        run("codesign", "--force", "--sign", "-", "--timestamp=none", str(staged_companion))
        if not verified(staged_companion):
            raise RuntimeError("staged FairlightCompleteLocalizer.dylib failed codesign")

        patched_bytes = add_load_all_arches(target_lib.read_bytes(), LOAD_PATH)
        staged_lib.write_bytes(patched_bytes)
        os.chmod(staged_lib, 0o644)
        clear_quarantine(staged_lib)
        run("codesign", "--force", "--sign", "-", "--timestamp=none", str(staged_lib))
        if not verified(staged_lib):
            raise RuntimeError("staged libBMDAudioPlugins.dylib failed codesign")

        if resolve_running(app):
            raise RuntimeError("DaVinci Resolve started during staging; aborted without modifying app")

        # Install companion dylib first so libBMDAudioPlugins always finds @rpath/FairlightCompleteLocalizer.dylib
        _atomic_install_file(staged_companion, target_companion, mode=0o755)
        _atomic_install_file(staged_lib, target_lib, mode=0o644)

    patched_lib_sha = sha(target_lib)
    meta = {
        "state": "installed",
        "mode": "single_dylib_atomic_patch",
        "installed_at": datetime.now().isoformat(timespec="seconds"),
        "app": str(app),
        "backup": str(backup_dir),
        "backup_lib": str(backup_lib),
        "version": ver,
        "build": build,
        "arches": state.get("audio_arches"),
        "orig_lib_sha256": orig_lib_sha,
        "patched_lib_sha256": patched_lib_sha,
        "companion_sha256": sha(target_companion),
        "coexistence": state["coexistence"],
        "signature_verified": verified(target_companion) and verified(target_lib),
    }
    meta_path = backup_dir / "backup-meta.json"
    meta_path.write_text(json.dumps(meta, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    os.chmod(meta_path, 0o644)
    latest_file.write_text(str(backup_dir) + "\n", encoding="utf-8")
    os.chmod(latest_file, 0o644)
    return meta


def _is_clean_lib(path: Path) -> bool:
    if not path.is_file():
        return False
    try:
        lib_slices = slices(path.read_bytes())
        return not any(LOAD_PATH in info["paths"] for info in lib_slices.values())
    except Exception:
        return False


def _find_backup_for_rollback(app: Path, current_lib_sha: str, backup_root: Path) -> tuple[Path | None, dict | None]:
    backups_dir = backup_root / "backups"
    if backups_dir.is_dir():
        for meta_path in sorted(backups_dir.glob("*/backup-meta.json"), reverse=True):
            try:
                meta = json.loads(meta_path.read_text(encoding="utf-8"))
            except Exception:
                continue
            cand_lib = meta_path.parent / "libBMDAudioPlugins.dylib"
            if meta.get("patched_lib_sha256") == current_lib_sha and cand_lib.is_file():
                return cand_lib, meta
        latest_file = backup_root / "latest-backup.txt"
        if latest_file.is_file():
            latest_dir = Path(latest_file.read_text(encoding="utf-8").strip())
            cand_lib = latest_dir / "libBMDAudioPlugins.dylib"
            meta_path = latest_dir / "backup-meta.json"
            if cand_lib.is_file():
                meta = json.loads(meta_path.read_text(encoding="utf-8")) if meta_path.is_file() else {}
                return cand_lib, meta
    # Fallback: legacy full-app backup generated by early v1/v2 installers or v2-alpha
    legacy_reports = sorted(
        list(app.parent.glob("FairlightCN-install-*.json")) + list(app.parent.glob("FairlightCN-v2alpha-*.json")),
        reverse=True,
    )
    for rep in legacy_reports:
        try:
            rec = json.loads(rep.read_text(encoding="utf-8"))
        except Exception:
            continue
        if rec.get("state") == "installed":
            for key in ("original_backup", "backup"):
                bak_app = rec.get(key)
                if not bak_app:
                    continue
                legacy_lib = Path(bak_app) / LIBRARY
                if _is_clean_lib(legacy_lib):
                    return legacy_lib, {"legacy_report": str(rep), "legacy_backup_app": bak_app}
    return None, None


def rollback_latest(
    app: Path,
    apply: bool,
    backup_root: Path = DEFAULT_BACKUP_ROOT,
    allow_non_root: bool = False,
) -> dict:
    app = app.resolve()
    target_lib = app / LIBRARY
    target_companion = app / COMPANION
    if not target_lib.is_file():
        return {"ready": False, "reasons": [f"未找到目标文件: {target_lib}"]}

    current_sha = sha(target_lib)
    backup_lib, meta = _find_backup_for_rollback(app, current_sha, backup_root)
    reasons = []
    if backup_lib is None or not backup_lib.is_file():
        reasons.append(f"未找到原版 libBMDAudioPlugins.dylib 备份（{backup_root}）")
    if resolve_running(app):
        reasons.append("检测到 DaVinci Resolve 正在运行，请先完全退出后再还原")
    if reasons or not apply:
        return {
            "ready": not reasons,
            "reasons": reasons,
            "backup": str(backup_lib) if backup_lib else "",
        }
    if os.geteuid() != 0 and not allow_non_root:
        raise PermissionError("需要管理员权限恢复 /Applications/DaVinci Resolve，请使用管理员授权或 sudo 运行。")

    expected_orig = (meta or {}).get("orig_lib_sha256")
    actual_bak_sha = sha(backup_lib)
    if expected_orig and actual_bak_sha != expected_orig:
        raise RuntimeError(f"原版备份哈希校验不匹配: 期望 {expected_orig}, 实际 {actual_bak_sha}")

    bak_slices = slices(backup_lib.read_bytes())
    if any(LOAD_PATH in info["paths"] for info in bak_slices.values()):
        raise RuntimeError(f"备份文件自身已包含注入记录，拒绝还原: {backup_lib}")

    _atomic_install_file(backup_lib, target_lib, mode=0o644)
    if sha(target_lib) != actual_bak_sha:
        raise RuntimeError("还原后 libBMDAudioPlugins.dylib 哈希校验不一致")
    if not verified(target_lib):
        raise RuntimeError("还原后 libBMDAudioPlugins.dylib 签名校验失败")

    if target_companion.is_file():
        target_companion.unlink()

    latest_file = backup_root / "latest-backup.txt"
    if latest_file.is_file():
        latest_file.unlink()

    if meta and meta.get("legacy_report"):
        rep_path = Path(meta["legacy_report"])
        if rep_path.is_file():
            try:
                rec = json.loads(rep_path.read_text(encoding="utf-8"))
                rec["state"] = "rolled_back"
                rec["rolled_back_at"] = datetime.now().isoformat(timespec="seconds")
                rep_path.write_text(json.dumps(rec, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
            except Exception:
                pass

    return {
        "state": "rolled_back",
        "rolled_back_at": datetime.now().isoformat(timespec="seconds"),
        "app": str(app),
        "restored_lib_sha256": actual_bak_sha,
        "signature_verified": verified(target_lib),
    }


def main() -> None:
    parser = argparse.ArgumentParser()
    sub = parser.add_subparsers(dest="cmd", required=True)
    for name in ("inspect", "install", "rollback"):
        p = sub.add_parser(name)
        p.add_argument("--app", type=Path, default=DEFAULT_APP)
        p.add_argument("--backup-root", type=Path, default=DEFAULT_BACKUP_ROOT)
        p.add_argument("--allow-non-root-for-test", action="store_true")
        if name in ("install", "rollback"):
            p.add_argument("--apply", action="store_true")
    args = parser.parse_args()
    if args.cmd == "inspect":
        res = inspect(args.app, backup_root=args.backup_root)
    elif args.cmd == "install":
        res = install(
            args.app,
            args.apply,
            backup_root=args.backup_root,
            allow_non_root=args.allow_non_root_for_test,
        )
    else:
        res = rollback_latest(
            args.app,
            args.apply,
            backup_root=args.backup_root,
            allow_non_root=args.allow_non_root_for_test,
        )
    print(json.dumps(res, ensure_ascii=False, indent=2))
    if args.cmd in ("install", "rollback") and getattr(args, "apply", False):
        if res.get("state") not in ("installed", "updated", "rolled_back"):
            sys.exit(1)


if __name__ == "__main__":
    main()
