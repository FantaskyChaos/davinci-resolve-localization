#!/usr/bin/env python3
"""Read-only previewer for the Resolve template localization work.

Unlike the review workbench (``resolve_template_review.py``) which is editing
oriented, this server is a pure viewer: it combines the scanned visible strings
with the merged glossary so the user can compare every English template display
name and Inspector property label against its Chinese rendering, either as a
flat term table or grouped per ``.setting`` file.

Run::

    python3 tools/resolve_template_preview.py
    # open http://127.0.0.1:8766/
"""

from __future__ import annotations

import argparse
import json
from collections import defaultdict
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import urlparse, unquote
import threading
import zipfile

ROOT = Path(__file__).resolve().parents[1]
DIST = ROOT / "dist/resolve-template-localization/21.0.4"
GLOSSARY = ROOT / "resolve_template_localization/glossary.json"
HTML = ROOT / "tools/resolve_template_preview.html"

STATUS_ORDER = {"needs_review": 0, "untracked": 1, "approved": 2, "keep_english": 3}
STATUS_LABEL = {
    "approved": "已确认",
    "needs_review": "待审核",
    "keep_english": "保留英文",
    "untracked": "未收录",
}


def load_json(path: Path, fallback):
    try:
        return json.loads(path.read_text(encoding="utf-8"))
    except (FileNotFoundError, json.JSONDecodeError):
        return fallback


_archive = None
_archive_lock = threading.Lock()


def thumb_bytes(rel: str):
    global _archive
    with _archive_lock:
        if _archive is None:
            meta = load_json(DIST / "metadata.json", {})
            src = meta.get("source")
            if not src or not Path(src).exists():
                return None
            _archive = zipfile.ZipFile(src)
        try:
            return _archive.read(rel)
        except KeyError:
            return None


def category_of(file: str) -> str:
    parts = file.split("/")
    return "/".join(parts[:2]) if len(parts) >= 2 else "Other"


def status_of(english: str, entries: dict, unknown: set) -> str:
    entry = entries.get(english)
    if entry:
        return entry.get("status", "needs_review")
    return "needs_review" if english in unknown else "untracked"


def chinese_of(english: str, entries: dict) -> str:
    entry = entries.get(english)
    return (entry or {}).get("chinese", "") if entry else ""


def build_data() -> dict:
    visible = load_json(DIST / "visible-strings.json", [])
    raw = load_json(GLOSSARY, {"entries": []})
    glossary = raw.get("entries", raw) if isinstance(raw, dict) else raw
    entries = {e.get("english", ""): e for e in glossary if e.get("english")}
    unknown = set(load_json(DIST / "unknown-strings.json", []))
    category_map = load_json(ROOT / "resolve_template_localization/category-map.json", {})
    effect_notes = load_json(ROOT / "resolve_template_localization/effect_notes.json", {"groups": []})

    terms_map: dict[str, dict] = {}
    settings_map: dict[str, dict] = defaultdict(list)

    for row in visible:
        english = row.get("english", "")
        if not english:  # skip empty Name/LINKS_Name values (data noise)
            continue
        file = row.get("file", "")
        field = row.get("field", "")
        line = row.get("line", 0)
        status = status_of(english, entries, unknown)
        chinese = chinese_of(english, entries)
        term = terms_map.setdefault(
            english,
            {
                "english": english,
                "chinese": chinese,
                "status": status,
                "count": 0,
                "fields": set(),
                "categories": set(),
                "files": set(),
            },
        )
        term["count"] += 1
        term["fields"].add(field)
        term["categories"].add(category_of(file))
        term["files"].add(file)
        settings_map[file].append(
            {"field": field, "english": english, "chinese": chinese, "status": status, "line": line}
        )

    terms = []
    for t in terms_map.values():
        terms.append(
            {
                "english": t["english"],
                "chinese": t["chinese"],
                "status": t["status"],
                "count": t["count"],
                "fields": sorted(t["fields"]),
                "categories": sorted(t["categories"]),
                "files": sorted(t["files"]),
            }
        )
    terms.sort(key=lambda t: (STATUS_ORDER.get(t["status"], 9), t["english"].lower()))

    def stem_of(file: str) -> str:
        name = file.split("/")[-1]
        return name[:-8] if name.endswith(".setting") else name

    settings = []
    for file, rows in settings_map.items():
        statuses = [r["status"] for r in rows]
        stem = stem_of(file)
        display_entry = entries.get(stem)
        display_status = status_of(stem, entries, unknown)
        display_chinese = chinese_of(stem, entries)
        renamed = f"{display_chinese}丨{stem}.setting" if display_status == "approved" and display_chinese else None
        settings.append(
            {
                "file": file,
                "name": stem,
                "display": {
                    "english": stem,
                    "chinese": display_chinese,
                    "status": display_status,
                    "renamed": renamed,
                },
                "thumb": file[:-8] + ".small.png",
                "category": category_of(file),
                "categoryLabel": category_map.get(category_of(file), category_of(file)),
                "count": len(rows),
                "approved": statuses.count("approved"),
                "keep_english": statuses.count("keep_english"),
                "pending": statuses.count("needs_review") + statuses.count("untracked"),
                "rows": rows,
            }
        )
    settings.sort(key=lambda s: (s["category"], s["name"].lower()))

    def count(status):
        return sum(1 for t in terms if t["status"] == status)

    return {
        "version": "21.0.4",
        "build": "21.0.40005",
        "terms": terms,
        "settings": settings,
        "categoryMap": category_map,
        "effects": effect_notes.get("groups", effect_notes),
        "categories": sorted({s["category"] for s in settings}),
        "counts": {
            "terms": len(terms),
            "fields": len(visible),
            "settings": len(settings),
            "approved": count("approved"),
            "keep_english": count("keep_english"),
            "needs_review": count("needs_review"),
            "untracked": count("untracked"),
        },
    }


class Handler(BaseHTTPRequestHandler):
    def _send(self, status: int, body: bytes, content_type: str):
        self.send_response(status)
        self.send_header("Content-Type", content_type)
        self.send_header("Cache-Control", "no-store")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):  # noqa: N802
        path = urlparse(self.path).path
        if path == "/api/data":
            self._send(200, json.dumps(build_data(), ensure_ascii=False).encode(), "application/json; charset=utf-8")
        elif path.startswith("/thumb/"):
            rel = unquote(path[len("/thumb/"):])
            data = thumb_bytes(rel)
            if data is None:
                self._send(404, b"Not found", "text/plain; charset=utf-8")
            else:
                self._send(200, data, "image/png")
        elif path in {"/", "/index.html"}:
            self._send(200, HTML.read_bytes(), "text/html; charset=utf-8")
        else:
            self._send(404, b"Not found", "text/plain; charset=utf-8")

    def log_message(self, *_args):
        return


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", type=int, default=8766)
    parser.add_argument("--root", type=Path, default=None, help="project root (default: repo root)")
    parser.add_argument("--html", type=Path, default=None, help="HTML file path override")
    args = parser.parse_args()

    global ROOT, DIST, GLOSSARY, HTML  # noqa: PLW0603
    if args.root:
        ROOT = args.root
        DIST = ROOT / "dist/resolve-template-localization/21.0.4"
        GLOSSARY = ROOT / "resolve_template_localization/glossary.json"
        HTML = ROOT / "tools/resolve_template_preview.html"
    if args.html:
        HTML = args.html

    if not HTML.exists():
        raise SystemExit(f"missing preview UI: {HTML}")
    server = ThreadingHTTPServer(("127.0.0.1", args.port), Handler)
    print(f"Resolve localization previewer: http://127.0.0.1:{args.port}/", flush=True)
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
