#!/usr/bin/env python3
"""Interactive plotter for the flight data in data/. Opens in the browser, needs only Python.

  python3 tools/plot/plot.py                             newest file, follows new runs
  python3 tools/plot/plot.py glider int_tvc              these files, overlaid
  python3 tools/plot/plot.py sat_a sat_b --view Separation   how close two rockets of one run came
  python3 tools/plot/plot.py --view Aerodynamics         open on a saved view
  python3 tools/plot/plot.py -p "mach vs altitude"       plot something custom (repeatable)

Views, derived channels, units and event markers live in plots.json, next to this file.
"""

import argparse
import json
import math
import os
import sys
import webbrowser
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from threading import Lock
from urllib.parse import unquote, urlencode, urlsplit

HERE = Path(__file__).resolve().parent
WEB_DIR = HERE / "web"
CONFIG = HERE / "plots.json"
DEFAULT_DATA_DIR = HERE.parent.parent / "data"
MIME = {".html": "text/html", ".css": "text/css", ".js": "text/javascript"}


def list_files(data_dir):
    """Lists the CSVs in data_dir, newest first."""
    files = []
    for f in data_dir.glob("*.csv"):
        s = f.stat()
        if s.st_size > 0:
            files.append({"name": f.stem, "size": s.st_size, "mtime": s.st_mtime_ns / 1e9})
    return sorted(files, key=lambda f: f["mtime"], reverse=True)


def read_csv(path, max_rows):
    """Returns (csv bytes, stride). Files longer than about max_rows only keep every stride-th row."""
    with open(path, "rb") as f:
        header = f.readline()
        start = f.tell()
        sample = f.read(1 << 18)
        row_size = len(sample) / max(sample.count(b"\n"), 1)
        rows = (path.stat().st_size - start) / max(row_size, 1)
        stride = max(1, math.ceil(rows / max_rows))
        f.seek(start)
        if stride == 1:
            return header + f.read(), 1
        return header + b"".join(line for i, line in enumerate(f) if i % stride == 0), stride


def save_entry(section, name, value):
    """Sets (or removes, if value is None) one view or channel in plots.json."""
    config = json.loads(CONFIG.read_text(encoding="utf-8"))
    entries = config.setdefault(section, {})
    if value is None:
        entries.pop(name, None)
    else:
        entries[name] = value
    tmp = CONFIG.with_suffix(".json.tmp")
    tmp.write_text(json.dumps(config, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    os.replace(tmp, CONFIG)


def valid_entry(entry):
    """Checks a save request from the page."""
    if not isinstance(entry, dict) or not isinstance(entry.get("name"), str) or not entry["name"].strip():
        return False
    value = entry.get("value")
    if entry.get("section") == "views":
        return value is None or (isinstance(value, list) and all(isinstance(s, str) for s in value))
    return entry.get("section") == "channels" and (value is None or isinstance(value, str))


class Handler(BaseHTTPRequestHandler):
    data_dir = DEFAULT_DATA_DIR
    max_rows = 50000
    save_lock = Lock()

    def log_message(self, *args):
        pass

    def reply(self, body, mime="application/json", status=200, headers=None):
        if not isinstance(body, bytes):
            body = json.dumps(body).encode()
        self.send_response(status)
        self.send_header("Content-Type", f"{mime}; charset=utf-8")
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        for k, v in (headers or {}).items():
            self.send_header(k, v)
        self.end_headers()
        try:
            self.wfile.write(body)
        except (BrokenPipeError, ConnectionResetError):
            pass

    def is_local(self):
        # a web page elsewhere can't use a DNS trick to read the data
        host = self.headers.get("Host", "").rsplit(":", 1)[0]
        return host in ("127.0.0.1", "localhost")

    def do_GET(self):
        if not self.is_local():
            return self.reply({"error": "local use only"}, status=403)
        path = unquote(urlsplit(self.path).path)

        if path == "/api/status":
            config_time = CONFIG.stat().st_mtime if CONFIG.exists() else 0
            return self.reply({"files": list_files(self.data_dir), "config": config_time})

        if path == "/api/config":
            try:
                return self.reply(json.loads(CONFIG.read_text(encoding="utf-8")))
            except (OSError, ValueError) as e:
                return self.reply({"error": f"plots.json: {e}"}, status=500)

        if path.startswith("/data/"):
            name = path.removeprefix("/data/")
            if name not in [f["name"] for f in list_files(self.data_dir)]:
                return self.reply({"error": f"no {name}.csv"}, status=404)
            body, stride = read_csv(self.data_dir / f"{name}.csv", self.max_rows)
            return self.reply(body, "text/csv", headers={"X-Stride": str(stride)})

        name = "index.html" if path == "/" else path[1:]
        if name in os.listdir(WEB_DIR) and Path(name).suffix in MIME:
            return self.reply((WEB_DIR / name).read_bytes(), MIME[Path(name).suffix])
        self.reply({"error": "not found"}, status=404)

    def do_POST(self):
        # the JSON content type also stops other web pages from posting here
        if not self.is_local() or self.headers.get("Content-Type") != "application/json":
            return self.reply({"error": "local use only"}, status=403)
        if self.path != "/api/save":
            return self.reply({"error": "not found"}, status=404)
        try:
            entry = json.loads(self.rfile.read(int(self.headers.get("Content-Length", 0))))
            if not valid_entry(entry):
                return self.reply({"error": "bad request"}, status=400)
            with self.save_lock:
                save_entry(entry["section"], entry["name"].strip(), entry.get("value"))
        except (OSError, ValueError) as e:
            return self.reply({"error": f"could not save: {e}"}, status=500)
        self.reply({"ok": True})


def start_server(port):
    """Starts on the given port, or any free one if it is taken."""
    try:
        return ThreadingHTTPServer(("127.0.0.1", port), Handler)
    except OSError:
        return ThreadingHTTPServer(("127.0.0.1", 0), Handler)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("files", nargs="*", help="names from the data folder, or a path to a CSV")
    parser.add_argument("-p", "--plot", action="append", default=[], metavar="SPEC",
                        help='custom plot, like "mach, aoa vs altitude"')
    parser.add_argument("--view", help="saved view to open")
    parser.add_argument("--data", type=Path, default=None, help="data folder (default: data/)")
    parser.add_argument("--port", type=int, default=8050)
    parser.add_argument("--max-rows", type=int, default=50000, help="thin out files longer than this")
    parser.add_argument("--no-browser", action="store_true", help="only print the address")
    args = parser.parse_args()

    data_dir = args.data
    names = []
    for f in args.files:
        path = Path(f)
        if path.parent != Path(".") or (data_dir is None and path.is_file()):
            if data_dir not in (None, path.parent):
                parser.error("all files have to be in the same folder")
            data_dir = path.parent
        names.append(path.name.removesuffix(".csv"))
    data_dir = (data_dir or DEFAULT_DATA_DIR).resolve()

    available = [f["name"] for f in list_files(data_dir)] if data_dir.is_dir() else []
    for name in names:
        if name not in available:
            parser.error(f"no {name}.csv in {data_dir} (found: {', '.join(available) or 'nothing'})")
    if not available:
        print(f"no data in {data_dir} yet, waiting for a run (set track_data: true in rocket.yaml)")

    Handler.data_dir = data_dir
    Handler.max_rows = max(args.max_rows, 100)
    server = start_server(args.port)

    query = [("file", n) for n in names] + [("plot", p) for p in args.plot]
    if args.view:
        query.append(("view", args.view))
    url = f"http://127.0.0.1:{server.server_port}/" + (f"?{urlencode(query)}" if query else "")
    print(f"plotting {data_dir}\n{url}\nCtrl+C to stop", flush=True)
    if not args.no_browser:
        webbrowser.open(url)
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        print()


if __name__ == "__main__":
    sys.exit(main())
