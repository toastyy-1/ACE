"""Builds and starts the sim, one folder per run in data/runs/, and keeps their logs."""

import fcntl
import functools
import os
import pty
import re
import shutil
import signal
import subprocess
import threading
import time

from . import layout, setups
from .layout import ApiError, check_name, read_json, run_dir, write_json

PROGRAMS = {"raylib": "program", "bgfx": "program-bgfx", "headless": "program-headless"}
TARGETS = {"raylib": ["all"], "bgfx": ["bgfx", "controllers"], "headless": ["headless", "controllers"]}
ACTIVE_STATES = {"queued", "building", "running"}

LOG_LINES = 20000    # per run, a controller may print every step
EXTRA_LINES = 1000   # events and errors that are still kept after that
LINE_LENGTH = 4000
KILL_AFTER = 3.0     # seconds between SIGTERM and SIGKILL
SIZE_AGE = 30.0      # seconds before a folder is measured again

ACTIVE = {}                     # id -> Run, every run and sample this launcher is busy with
BUILD_LOCK = threading.Lock()   # one make at a time
SIZE_LOCK = threading.Lock()    # one folder measured at a time
RECORD_LOCK = threading.Lock()  # changes of run.json files nobody is running
closing = threading.Event()

# ---------------------------------------------------------------------------
# logs
# ---------------------------------------------------------------------------
ESCAPES = re.compile(r"\x1b(?:\[[0-?]*[ -/]*[@-~]|\][^\x07\x1b]*(?:\x07|\x1b\\)|[@-_])|[\x00-\x08\x0b-\x1f\x7f]")
EVENT = re.compile(r"COLLISION|CRASH")
SIM_FALLBACK = re.compile(r"config error:.*(?:\bignoring|, using )")
SIM_ERROR = re.compile(r"(?:config|fc) error:|error:|fatal|terminate called|\s*what\(\):", re.I)
BUILD_ERROR = re.compile(r"error:|\*\*\* |undefined reference|undefined symbol|cannot find -l|curl: \(\d")
LAUNCHER_ERROR = re.compile(r"failed|sample \S+ failed")


def classify(source, text):
    """Level of a log line: info, event, warn or error."""
    if source == "sim":
        if EVENT.search(text):
            return "event"
        if SIM_FALLBACK.match(text):
            return "warn"
        if SIM_ERROR.match(text):
            return "error"
    elif (BUILD_ERROR.search if source == "build" else LAUNCHER_ERROR.match)(text):
        return "error"
    return "warn" if "warning:" in text.lower() else "info"


def clean_line(raw):
    """One line of program output without terminal codes. A \\r restarts the line, like on a terminal."""
    text = raw.decode("utf-8", "replace").rstrip("\r").rsplit("\r", 1)[-1]
    return ESCAPES.sub("", text)[:LINE_LENGTH]


class Log:
    """The log of an active run, in memory and in log.txt. Its file lock shows that a launcher still works on the run."""

    def __init__(self, path, limit):
        self.lines = []  # (time, source, level, text)
        self.limit, self.extra = limit, EXTRA_LINES
        self.lock = threading.Lock()
        self.file = open(path, "a", encoding="utf-8")
        fcntl.flock(self.file, fcntl.LOCK_EX)

    def add(self, source, *texts):
        now, new = round(time.time(), 3), []
        with self.lock:
            if self.file.closed:
                return
            for text in texts:
                text = text.replace("\n", " ")
                level = classify(source, text)
                if source != "launcher" and len(self.lines) + len(new) >= self.limit:
                    if self.extra == EXTRA_LINES:
                        note = f"warning: more than {self.limit} lines, only collisions, crashes and errors are kept from here"
                        new.append((now, "launcher", "warn", note))
                        self.extra -= 1
                    if level not in ("event", "error") or self.extra <= 0:
                        continue
                    self.extra -= 1
                new.append((now, source, level, text))
            if new:
                self.lines += new
                self.file.write("".join(f"{t}\t{s}\t{text}\n" for t, s, _, text in new))
                self.file.flush()

    def find(self, source, level):
        return [text for _, s, l, text in self.lines if s == source and l == level]

    def close(self):
        with self.lock:
            self.file.close()


@functools.lru_cache(maxsize=4)
def read_log(path, _modified):
    """The lines of a finished run's log.txt, in the form Log.lines has."""
    lines = []
    for line in path.read_text(encoding="utf-8", errors="replace").split("\n")[:-1]:
        stamp, source, text = (line.split("\t", 2) + ["", ""])[:3]
        try:
            lines.append((float(stamp), source, classify(source, text), text))
        except ValueError:
            continue
    return lines


# ---------------------------------------------------------------------------
# active runs
# ---------------------------------------------------------------------------
class Run:
    """A run, batch or sample that this launcher is working on."""

    def __init__(self, folder, record, log_limit=LOG_LINES):
        self.folder, self.record = folder, record
        self.id = record["id"]
        self.lock = threading.RLock()
        self.process = None
        self.stopping = threading.Event()
        self.finished = threading.Event()
        self.log = Log(folder / "log.txt", log_limit)
        ACTIVE[self.id] = self
        if closing.is_set():
            self.stopping.set()
        self.update()

    def update(self, save=True, **changes):
        with self.lock:
            self.record.update(changes)
            if save:
                write_json(self.folder / "run.json", self.record)

    def finish(self, state, message="", exit_code=None):
        """Writes how it ended and lets go of the run."""
        try:
            self.update(state=state, message=message, exit_code=exit_code, ended=time.time())
        finally:
            self.log.close()
            ACTIVE.pop(self.id, None)
            sizes.pop(self.id, None)
            self.finished.set()

    def execute(self, command, cwd, source, terminal):
        """Runs a command into the log until it ends. Returns its exit code, or None if the run was stopped before."""
        # on a pipe the C library holds back printf output until the end, on a terminal it doesn't
        reader, writer = pty.openpty() if terminal else os.pipe()
        try:
            with self.lock:
                if self.stopping.is_set():
                    return None
                process = self.process = subprocess.Popen(
                    [str(part) for part in command], cwd=cwd, stdin=subprocess.DEVNULL, stdout=writer, stderr=writer, start_new_session=True)
        finally:
            os.close(writer)
            if self.process is None:
                os.close(reader)
        try:
            self.read_output(reader, source)
        except BaseException:
            self.signal(signal.SIGKILL)
            raise
        finally:
            os.close(reader)
            while self.process:  # wait() without the lock could let signal() hit a reused pid
                with self.lock:
                    if process.poll() is not None:
                        self.process = None
                if self.process:
                    time.sleep(0.002)
        return process.returncode

    def read_output(self, reader, source):
        rest = b""
        while True:
            try:
                chunk = os.read(reader, 65536)
            except OSError:  # how a terminal reports its end on Linux
                chunk = b""
            *lines, rest = (rest + chunk).split(b"\n")
            if rest and (not chunk or len(rest) > LINE_LENGTH):
                lines, rest = [*lines, rest], b""
            if lines:
                self.log.add(source, *map(clean_line, lines))
            if not chunk:
                return

    def signal(self, number):
        with self.lock:
            if self.process:
                try:
                    os.killpg(self.process.pid, number)
                except (ProcessLookupError, PermissionError):  # macOS refuses for a process that just ended
                    pass


def build(run, program, needed):
    """Runs make for a program and the controllers of the needed setups. Returns False if that failed or was stopped."""
    setup = run.record["setup"]
    commands = [["make", *TARGETS[program], f"SETUP={setup}"]]
    commands += [["make", "controllers", f"SETUP={other}"] for other in sorted(set(needed) - {setup})]
    while not BUILD_LOCK.acquire(timeout=0.2):
        if run.stopping.is_set():
            return False
    try:
        run.update(state="building")
        for command in commands:
            run.log.add("launcher", " ".join(command))
            if run.execute(command, layout.ROOT, "build", terminal=False) != 0:
                return False
        return not run.stopping.is_set()
    finally:
        BUILD_LOCK.release()


def build_message(log):
    """Why a build failed: the first compiler error says more than make's own at the end."""
    errors = log.find("build", "error")
    compiler = [e for e in errors if "*** " not in e and "ld returned" not in e]
    return "build failed: " + ((compiler or errors or ["see the log"])[0]).strip()


def exit_message(log, code):
    """How a sim ended in one line. For a good end this is its first collision or crash, if there was one."""
    if code == 0:
        events = log.find("sim", "event")
        more = f" (and {len(events) - 1} more)" if len(events) > 1 else ""
        return events[0].strip() + more if events else ""
    error = (log.find("sim", "error") or [""])[-1].strip()
    if code > 0:
        return error or f"ended with exit code {code}"
    if -code in (signal.SIGKILL, signal.SIGTERM, signal.SIGINT, signal.SIGHUP):
        how = "was ended from outside"
    else:
        how = f"crashed ({(signal.strsignal(-code) or f'signal {-code}').split(':')[0].lower()})"
    return f"{how}: {error}" if error else how


# ---------------------------------------------------------------------------
# starting
# ---------------------------------------------------------------------------
def new_run_dir(setup):
    layout.RUNS.mkdir(parents=True, exist_ok=True)
    name = f"{time.strftime('%Y%m%d-%H%M%S')}-{setup}"
    for n in range(1, 1000):
        folder = layout.RUNS / (name if n == 1 else f"{name}-{n}")
        try:
            folder.mkdir()
            return folder
        except FileExistsError:
            continue
    raise ApiError("too many runs started at once")


def link_repo(folder, build_dir=None, window=False):
    """Links what the sim opens by relative path into a run folder. Only the window needs src/, and editors index every copy."""
    (folder / "data").mkdir()
    links = {"config/de440s.bsp": layout.ROOT / "config/de440s.bsp", "build": build_dir or layout.ROOT / "build"}
    if window:
        links["src"] = layout.ROOT / "src"
    for name, target in links.items():
        (folder / name).symlink_to(target)


def new_record(run_id, kind, setup, label, program, config):
    rockets = [r for r in config["rocket"].get("rockets") or [] if isinstance(r, dict)]
    return {"id": run_id, "kind": kind, "setup": setup, "label": label, "program": program, "state": "queued",
            "started": time.time(), "ended": None, "exit_code": None, "message": "",
            "rockets": [str(r.get("name", "")) for r in rockets],
            "tracked": [str(r.get("name", "")) for r in rockets if r.get("track_data")]}


def check_label(label):
    if not isinstance(label, str):
        raise ApiError("the label has to be text")
    return " ".join(label.split())[:200]


def create(kind, setup, program, values, label):
    """Makes the folder of a run or batch with its config snapshot. Returns (Run, config)."""
    if closing.is_set():
        raise ApiError("the launcher is closing", 409)
    check_name(setup)
    label = check_label(label)
    if not isinstance(values, dict):
        raise ApiError("values has to be {path: value}")
    folder = new_run_dir(setup)
    try:
        config = setups.snapshot(setup, folder / "config" / setup, values)
        link_repo(folder, window=kind == "run" and program != "headless")
        return Run(folder, new_record(folder.name, kind, setup, label, program, config)), config
    except BaseException:
        shutil.rmtree(folder, ignore_errors=True)
        raise


def in_background(run, work, *args):
    """Runs work(run, *args) on a thread and makes sure the run ends whatever happens."""
    def body():
        try:
            work(run, *args)
        except Exception as e:
            run.log.add("launcher", f"failed: {type(e).__name__}: {e}")
            if not run.finished.is_set():
                run.finish("failed", f"{type(e).__name__}: {e}")
    threading.Thread(target=body, daemon=True).start()


def fly(run, program, cwd):
    """Runs the sim for a run or sample whose folder is ready, and finishes it."""
    run.update(state="running")
    try:
        code = run.execute([program, run.record["setup"]], cwd, "sim", terminal=True)
    except OSError as e:
        run.log.add("launcher", f"failed to start {program}: {e.strerror}")
        return run.finish("failed", f"could not start {program}: {e.strerror}")
    if run.stopping.is_set():
        run.log.add("launcher", "stopped")
        return run.finish("stopped", exit_message(run.log, 0), code)
    message = exit_message(run.log, code)
    run.log.add("launcher", "finished" if code == 0 else f"failed: {message}")
    run.finish("done" if code == 0 else "failed", message, code)


def prepare(run, program, config):
    """Builds what a run or batch needs. Returns None, or (state, message) to end the run with if that didn't work."""
    if build(run, program, setups.controllers_needed(config, run.record["setup"])):
        return None
    if run.stopping.is_set():
        run.log.add("launcher", "stopped")
        return "stopped", ""
    message = build_message(run.log)
    run.log.add("launcher", message.replace("build failed", "failed to build", 1))
    return "failed", message


def build_and_fly(run, program, config):
    if failure := prepare(run, program, config):
        return run.finish(*failure)
    if not config["sim"].get("max_time"):
        run.log.add("launcher", "warning: no stop time is set, this runs until you stop it")
    fly(run, layout.ROOT / PROGRAMS[program], run.folder)


def start(setup, program, values=None, label=""):
    """Starts a run in the background and returns its record."""
    if program not in PROGRAMS:
        raise ApiError(f"program has to be one of {', '.join(PROGRAMS)}")
    run, config = create("run", setup, program, values or {}, label)
    run.update(request={"setup": setup, "program": program, "values": values or {}})
    in_background(run, build_and_fly, program, config)
    return dict(run.record)


# ---------------------------------------------------------------------------
# stopping
# ---------------------------------------------------------------------------
def stop_runs(runs, wait):
    """Ends runs with SIGTERM, then SIGKILL, and waits until they are finished."""
    for run in runs:
        run.stopping.set()
    for run in runs:
        run.signal(signal.SIGTERM)

    def kill():
        for run in runs:
            run.signal(signal.SIGKILL)
    timer = threading.Timer(KILL_AFTER, kill)
    timer.daemon = True
    timer.start()
    deadline = time.monotonic() + wait
    for run in runs:
        run.finished.wait(max(0, deadline - time.monotonic()))
    if all(run.finished.is_set() for run in runs):
        timer.cancel()


def stop(run_id):
    """Stops a run, or a batch with its samples."""
    record = get_record(run_id)
    if record["state"] not in ACTIVE_STATES:
        return record
    if run := ACTIVE.get(run_id):
        run.stopping.set()  # before looking for samples, so a batch can't start another one unseen
    stop_runs(sorted((r for r in list(ACTIVE.values()) if f"{r.id}/".startswith(f"{run_id}/")), key=lambda r: r.id), KILL_AFTER + 1)
    return get_record(run_id)


def stop_all():
    """Stops everything, for when the launcher closes."""
    closing.set()
    stop_runs(sorted(ACTIVE.values(), key=lambda r: r.id), KILL_AFTER + 1)


# ---------------------------------------------------------------------------
# records
# ---------------------------------------------------------------------------
records = {}  # id -> (modified, record) of runs that aren't active, so a listing doesn't read every file again


def mark_stale(folder):
    """Marks a run stopped if the launcher that started it is gone, which its log's file lock shows."""
    path = folder / "run.json"
    with RECORD_LOCK:
        try:
            with open(folder / "log.txt", "a") as log:
                fcntl.flock(log, fcntl.LOCK_EX | fcntl.LOCK_NB)
                record = read_json(path)  # again, it may have finished just now
                if record["state"] in ACTIVE_STATES:
                    record.update(state="stopped", message="the launcher was closed while this ran")
                    if (batch := read_json(folder / "batch.json")):
                        for sample in batch["samples"]:
                            if sample["state"] in ACTIVE_STATES:
                                sample["state"] = "stopped"
                        write_json(folder / "batch.json", batch)
                    write_json(path, record)
        except BlockingIOError:
            record = read_json(path)  # another launcher is running it
    return record


def get_record(run_id):
    """run.json of a run, batch or sample, live if it is active."""
    if run := ACTIVE.get(run_id):
        return dict(run.record)
    folder = run_dir(run_id)
    try:
        modified = (folder / "run.json").stat().st_mtime_ns
    except OSError:
        raise ApiError(f"no run {run_id}", 404) from None
    known = records.get(run_id)
    if known and known[0] == modified:
        return dict(known[1])
    record = read_json(folder / "run.json")
    if record and record["state"] in ACTIVE_STATES:
        record = mark_stale(folder)
    if not record:
        raise ApiError(f"can't read run.json of {run_id}", 404)
    if record["state"] not in ACTIVE_STATES and "/" not in run_id:
        records[run_id] = ((folder / "run.json").stat().st_mtime_ns, record)
    return dict(record)


def list_runs():
    """Every run and batch, newest first."""
    found = []
    for entry in os.scandir(layout.RUNS) if layout.RUNS.is_dir() else ():
        try:
            if entry.is_dir(follow_symlinks=False):
                found.append(get_record(entry.name))
        except ApiError:
            continue  # being made or deleted right now
    return sorted(found, key=lambda r: r["started"], reverse=True)


def set_label(run_id, label):
    label = check_label(label)
    if run := ACTIVE.get(run_id):
        run.update(label=label)
        return dict(run.record)
    record = get_record(run_id)
    with RECORD_LOCK:
        record["label"] = label
        write_json(run_dir(run_id) / "run.json", record)
    return record


def delete(run_id):
    """Removes a run's folder. The links in it are removed, not what they point to."""
    folder = run_dir(run_id)
    if "/" in run_id:
        raise ApiError("samples can't be deleted, delete the batch")
    if folder.is_symlink() or folder.resolve().parent != layout.RUNS.resolve():
        raise ApiError(f"{run_id} is a link, remove it yourself")
    if (folder / "run.json").exists() and get_record(run_id)["state"] in ACTIVE_STATES:
        raise ApiError("stop it before deleting it", 409)
    folder.rename(layout.RUNS / f".deleted-{run_id}")
    records.pop(run_id, None)
    sizes.pop(run_id, None)
    for leftover in layout.RUNS.glob(".deleted-*"):
        shutil.rmtree(leftover, ignore_errors=True)


# ---------------------------------------------------------------------------
# sizes
# ---------------------------------------------------------------------------
sizes = {}  # id -> (time measured, bytes)


def folder_size(folder):
    total = 0
    for entry in os.scandir(folder):
        try:
            total += folder_size(entry) if entry.is_dir(follow_symlinks=False) else entry.stat(follow_symlinks=False).st_size
        except OSError:
            continue
    return total


def measure(ids, wait=0.3):
    """Bytes of the runs together. None if measuring them takes longer than `wait`, it goes on in the background."""
    now = time.monotonic()
    old = [i for i in ids if i not in sizes or now - sizes[i][0] > SIZE_AGE]

    def work():
        for run_id in old:
            with SIZE_LOCK:
                if run_id in sizes and sizes[run_id][0] > now:
                    continue  # another request just did it
                try:
                    sizes[run_id] = (time.monotonic(), folder_size(layout.RUNS / run_id))
                except OSError:
                    sizes.pop(run_id, None)
    if old:
        thread = threading.Thread(target=work, daemon=True)
        thread.start()
        thread.join(wait)
    known = [sizes[i][1] for i in ids if i in sizes]
    return sum(known) if len(known) == len(ids) else None


# ---------------------------------------------------------------------------
# requests
# ---------------------------------------------------------------------------
def get_system(request):
    ids = [r["id"] for r in list_runs()]
    return {"cpus": os.cpu_count(), "runs_size": measure(ids),
            "programs": {name: {"built": (layout.ROOT / file).exists()} for name, file in PROGRAMS.items()}}


def get_run(request):
    record = get_record(request.params["id"])
    folder = run_dir(record["id"])
    return {**record, "config": setups.read_config(folder / "config" / record["setup"]), "size": measure([record["id"]])}


def get_log(request):
    run_id = request.params["id"]
    try:
        first = max(0, int(request.query.get("from", 0)))
    except ValueError:
        raise ApiError("from has to be a number") from None
    if run := ACTIVE.get(run_id):
        lines = run.log.lines
    else:
        path = run_dir(run_id) / "log.txt"
        lines = read_log(path, path.stat().st_mtime_ns) if path.exists() else []
    new = lines[first:]
    return {"lines": [{"n": n, "time": t, "source": source, "level": level, "text": text}
                      for n, (t, source, level, text) in enumerate(new, first)],
            "next": first + len(new)}


def post_run(request):
    body = request.body
    return start(body.get("setup"), body.get("program"), body.get("values"), body.get("label") or "")


def post_delete(request):
    delete(request.params["id"])
    return {}


ROUTES = [
    ("GET", "/api/system", get_system),
    ("GET", "/api/runs", lambda request: list_runs()),
    ("POST", "/api/runs", post_run),
    ("GET", "/api/runs/{id*}/log", get_log),
    ("GET", "/api/runs/{id*}", get_run),
    ("POST", "/api/runs/{id*}/stop", lambda request: stop(request.params["id"])),
    ("POST", "/api/runs/{id*}/label", lambda request: set_label(request.params["id"], request.body.get("label"))),
    ("POST", "/api/runs/{id*}/delete", post_delete),
]
