"""Where everything is on disk, and helpers every module uses."""

import json
import os
import re
from pathlib import Path

TOOL = Path(__file__).resolve().parents[1]
ROOT = Path(os.environ.get("ACE_ROOT", TOOL.parents[1])).resolve()  # ACE_ROOT lets tests use a scratch copy
WEB = TOOL / "web"
DEFINITIONS = TOOL / "definitions"
OWN_PLOTS = ROOT / "tools/launcher/definitions/plots.local.json"  # what the user saved in the page, not in git
CONFIG = ROOT / "config"
BUILD = ROOT / "build"
DATA = ROOT / "data"        # CSVs of runs started with `make run`
RUNS = DATA / "runs"        # one folder per run or batch started here
TRASH = DATA / "trash"

READONLY_SETUPS = {"example"}  # in git, so it is only ever copied
NAME = re.compile(r"[A-Za-z0-9][\w.-]*")


class ApiError(Exception):
    """An error to show in the page."""

    def __init__(self, text, status=400):
        super().__init__(text)
        self.status = status


def check_name(name):
    """Returns a setup or file name, if it is safe to use as one."""
    if not isinstance(name, str) or not NAME.fullmatch(name):
        raise ApiError(f'"{name}" is not a valid name, use letters, digits, - _ and .')
    return name


def run_dir(run_id):
    """Folder of a run, a batch, or one sample of a batch ("<batch>/0001")."""
    parts = str(run_id).split("/")
    if len(parts) not in (1, 2):
        raise ApiError(f"no run {run_id}", 404)
    folder = RUNS.joinpath(*(check_name(p) for p in parts))
    if not folder.is_dir():
        raise ApiError(f"no run {run_id}", 404)
    return folder


def read_json(path, fallback=None):
    try:
        return json.loads(Path(path).read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return fallback


def write_text(path, text):
    """Replaces a file in one step, so nothing ever reads half of it. Follows symlinks."""
    path = Path(path).resolve()
    tmp = path.with_name(f".{path.name}.tmp")
    tmp.write_text(text, encoding="utf-8")
    if path.exists():
        tmp.chmod(path.stat().st_mode & 0o777)
    os.replace(tmp, path)


def write_json(path, value):
    write_text(path, json.dumps(value, indent=2, ensure_ascii=False) + "\n")
