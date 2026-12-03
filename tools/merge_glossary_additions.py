#!/usr/bin/env python3
"""Merge manual glossary additions into the canonical Resolve-localization glossary.

Reads the existing ``glossary.json`` (which holds the baseline 337 approved
terms written by ``resolve_template_localize.py init``), merges the hand-curated
additions from ``glossary_additions_21.0.4.py``, and writes the combined
glossary back out. Existing entries are preserved verbatim; new entries are
appended in a stable order (keep-English first, then translations, both sorted).

Run::

    python3 merge_glossary_additions.py \
        --glossary resolve_template_localization/glossary.json \
        --additions resolve_template_localization/glossary_additions_21.0.4.py \
        --output resolve_template_localization/glossary.json
"""

from __future__ import annotations

import argparse
import importlib.util
import json
from pathlib import Path


def load_module(path: Path):
    spec = importlib.util.spec_from_file_location("glossary_additions", path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def entry(english: str, chinese: str, status: str) -> dict:
    return {
        "english": english,
        "chinese": chinese,
        "context": "Inspector property",
        "source": "人工审核",
        "confidence": "high" if status == "approved" else "medium",
        "status": status,
        "notes": "",
    }


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--glossary", required=True, type=Path)
    parser.add_argument("--additions", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args()

    raw = json.loads(args.glossary.read_text(encoding="utf-8"))
    existing = raw.get("entries", raw) if isinstance(raw, dict) else raw
    by_english = {item["english"]: item for item in existing if item.get("english")}

    module = load_module(args.additions)
    translate = module.TRANSLATE
    keep = module.KEEP

    for english in keep:
        by_english[english] = entry(english, "", "keep_english")
    for english, chinese in translate.items():
        by_english[english] = entry(english, chinese, "approved")

    # Stable order: keep the baseline order, then append new entries sorted.
    original_order = [item["english"] for item in existing if item.get("english")]
    new_keys = sorted(k for k in by_english if k not in original_order)
    ordered = original_order + new_keys
    entries = [by_english[k] for k in ordered]

    out = {"entries": entries}
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(out, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")

    approved = sum(1 for e in entries if e["status"] == "approved" and e["chinese"])
    keep_english = sum(1 for e in entries if e["status"] == "keep_english")
    print(f"baseline entries: {len(existing)}")
    print(f"total entries:    {len(entries)}")
    print(f"  approved:       {approved}")
    print(f"  keep_english:   {keep_english}")
    print(f"additions: translate={len(translate)} keep={len(keep)}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
