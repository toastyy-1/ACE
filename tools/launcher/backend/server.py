"""Local web server: serves web/ and sends /api/ requests to the modules' ROUTES."""

import json
import math
import re
import sys
import traceback
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import parse_qsl, unquote, urlsplit

from . import analysis, batch, figure, places, runs, setups
from .layout import WEB, ApiError

MODULES = (setups, places, runs, batch, analysis, figure)  # a new module only needs a ROUTES list and a place here
MIME = {".html": "text/html", ".css": "text/css", ".js": "text/javascript", ".svg": "image/svg+xml"}


class Request:
    """What a handler gets: params from the path, query from the url, body from the posted JSON."""

    def __init__(self, params, query, body):
        self.params, self.query, self.body = params, query, body


class Raw:
    """A handler returns this instead of JSON data to send a file."""

    def __init__(self, body, mime, filename=None):
        self.body, self.mime, self.filename = body, mime, filename


def compile_routes():
    # {name} matches one part of the path, {id*} may contain slashes
    routes = []
    for module in MODULES:
        for method, path, handler in module.ROUTES:
            pattern = re.sub(r"\{(\w+)\*\}", r"(?P<\1>.+?)", path)
            pattern = re.sub(r"\{(\w+)\}", r"(?P<\1>[^/]+)", pattern)
            routes.append((method, re.compile(pattern), handler))
    return routes


def clean(value):
    """JSON has no nan or infinity, and numpy types need converting."""
    if hasattr(value, "tolist"):
        value = value.tolist()
    if isinstance(value, float):
        return value if math.isfinite(value) else None
    if isinstance(value, dict):
        return {str(k): clean(v) for k, v in value.items()}
    if isinstance(value, (list, tuple)):
        return [clean(v) for v in value]
    return value


class Handler(BaseHTTPRequestHandler):
    routes = []

    def log_message(self, *args):
        pass

    def reply(self, body, mime="application/json", status=200, filename=None):
        if mime == "application/json":
            body = json.dumps(clean(body), default=str).encode()
        self.send_response(status)
        self.send_header("Content-Type", f"{mime}; charset=utf-8")
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        if filename:
            self.send_header("Content-Disposition", f'attachment; filename="{filename}"')
        self.end_headers()
        try:
            self.wfile.write(body)
        except (BrokenPipeError, ConnectionResetError):
            pass

    def is_local(self):
        # a web page elsewhere can't use a DNS trick to reach the launcher
        return self.headers.get("Host", "").rsplit(":", 1)[0] in ("127.0.0.1", "localhost")

    def call(self, method, body):
        url = urlsplit(self.path)
        path = unquote(url.path)
        for m, pattern, handler in self.routes:
            if m == method and (hit := pattern.fullmatch(path)):
                try:
                    result = handler(Request(hit.groupdict(), dict(parse_qsl(url.query)), body))
                except ApiError as e:
                    return self.reply({"error": str(e)}, status=e.status)
                except Exception as e:
                    traceback.print_exc(file=sys.stderr)
                    return self.reply({"error": f"{type(e).__name__}: {e}"}, status=500)
                if isinstance(result, Raw):
                    return self.reply(result.body, result.mime, filename=result.filename)
                return self.reply(result)
        self.reply({"error": f"nothing at {path}"}, status=404)

    def do_GET(self):
        if not self.is_local():
            return self.reply({"error": "local use only"}, status=403)
        path = unquote(urlsplit(self.path).path)
        if path.startswith("/api/"):
            return self.call("GET", None)
        file = (WEB / (path.lstrip("/") or "index.html")).resolve()
        if file.is_relative_to(WEB) and file.is_file() and file.suffix in MIME:
            return self.reply(file.read_bytes(), MIME[file.suffix])
        self.reply({"error": "not found"}, status=404)

    def do_POST(self):
        # the JSON content type also stops other web pages from posting here
        if not self.is_local() or self.headers.get("Content-Type") != "application/json":
            return self.reply({"error": "local use only"}, status=403)
        try:
            body = json.loads(self.rfile.read(int(self.headers.get("Content-Length", 0))) or b"{}")
        except ValueError:
            return self.reply({"error": "bad request"}, status=400)
        if not isinstance(body, dict):
            return self.reply({"error": "bad request"}, status=400)
        self.call("POST", body)


class Server(ThreadingHTTPServer):
    daemon_threads = True
    request_queue_size = 64  # the default of 5 drops connections when a page loads many plots


def start(port):
    """Starts on the given port, or any free one if it is taken."""
    Handler.routes = compile_routes()
    try:
        return Server(("127.0.0.1", port), Handler)
    except OSError:
        return Server(("127.0.0.1", 0), Handler)
