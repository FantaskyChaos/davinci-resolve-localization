#!/usr/bin/env python3
"""Local browser review workbench for Resolve template localization."""

from __future__ import annotations

import argparse
import json
import subprocess
import sys
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import urlparse


ROOT = Path(__file__).resolve().parents[1]
DIST = ROOT / "dist/resolve-template-localization/21.0.4"
GLOSSARY = ROOT / "resolve_template_localization/glossary.json"
HTML = ROOT / "tools/resolve_template_review.html"


def load_json(path: Path, fallback):
    try:
        return json.loads(path.read_text(encoding="utf-8"))
    except (FileNotFoundError, json.JSONDecodeError):
        return fallback


def api_data() -> dict:
    visible = load_json(DIST / "visible-strings.json", [])
    unknown = set(load_json(DIST / "unknown-strings.json", []))
    raw = load_json(GLOSSARY, {"entries": []})
    entries = raw.get("entries", raw) if isinstance(raw, dict) else raw
    glossary = {item.get("english", ""): item for item in entries if item.get("english")}
    rows = []
    for item in visible:
        english = item.get("english", "")
        entry = glossary.get(english)
        status = entry.get("status", "needs_review") if entry else ("needs_review" if english in unknown else "untracked")
        rows.append({**item, "status": status, "chinese": (entry or {}).get("chinese", ""), "notes": (entry or {}).get("notes", "")})
    categories = sorted({item.get("file", "").split("/", 2)[0:2][1] if "/" in item.get("file", "") else "Other" for item in rows})
    settings = sorted({item.get("file", "") for item in rows})
    return {
        "version": "21.0.4",
        "build": "21.0.40005",
        "rows": rows,
        "glossary": list(glossary.values()),
        "categories": categories,
        "settings": settings,
        "counts": {"rows": len(rows), "unknown": len(unknown), "glossary": len(glossary)},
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
            self._send(200, json.dumps(api_data(), ensure_ascii=False).encode(), "application/json; charset=utf-8")
        elif path in {"/", "/index.html"}:
            self._send(200, HTML.read_bytes(), "text/html; charset=utf-8")
        else:
            self._send(404, b"Not found", "text/plain; charset=utf-8")

    def do_POST(self):  # noqa: N802
        path = urlparse(self.path).path
        length = int(self.headers.get("Content-Length", "0"))
        try:
            payload = json.loads(self.rfile.read(length) or b"{}")
            if path == "/api/save":
                entries = payload.get("entries", [])
                if not isinstance(entries, list):
                    raise ValueError("entries must be a list")
                GLOSSARY.write_text(json.dumps({"entries": entries}, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
                self._send(200, json.dumps({"ok": True, "entries": len(entries)}).encode(), "application/json")
                return
            if path == "/api/build":
                result = subprocess.run([sys.executable, str(ROOT / "tools/resolve_template_localize.py"), "build"], cwd=ROOT, capture_output=True, text=True, check=False)
                body = {"ok": result.returncode == 0, "output": result.stdout[-6000:], "error": result.stderr[-4000:]}
                self._send(200 if body["ok"] else 500, json.dumps(body, ensure_ascii=False).encode(), "application/json; charset=utf-8")
                return
            self._send(404, b"Not found", "text/plain; charset=utf-8")
        except Exception as exc:  # keep the browser connected with a readable error
            self._send(400, json.dumps({"ok": False, "error": str(exc)}, ensure_ascii=False).encode(), "application/json; charset=utf-8")

    def log_message(self, *_args):
        return


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", type=int, default=8765)
    args = parser.parse_args()
    if not HTML.exists():
        raise SystemExit(f"missing review UI: {HTML}")
    server = ThreadingHTTPServer(("127.0.0.1", args.port), Handler)
    print(f"Resolve localization review: http://127.0.0.1:{args.port}/", flush=True)
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
