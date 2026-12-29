"""Plots, metrics and batch statistics from the sim's CSVs."""

import csv
import io
import json
import re
from collections import OrderedDict
from functools import cached_property
from pathlib import Path
from threading import Lock

import numpy as np
from ruamel.yaml import YAML
from ruamel.yaml.error import YAMLError

from . import columns, csvdata, layout, runs, setups
from .dataset import SEPARATION, Dataset, Definitions, Pair
from .expr import FUNCTIONS, NAME, ExprError, compile_expr, names_in, parse_item, parse_spec
from .layout import DATA, DEFINITIONS, ApiError, read_json, run_dir, write_json, write_text

PLOTS = DEFINITIONS / "plots.json"
SECTIONS = ("views", "channels", "metrics")  # what the page can save
EARTH_RADIUS = 6378137.0
SAME_RUN_S = 60          # files in data/ written further apart than this may be from different runs
MAX_APPROACHES = 200
MAX_BINS = 50
LANDING = "Landing dispersion"  # a result like the metrics, but made of several values
LANDING_VALUES = ["last(lat_deg)", "last(lon_deg)", "first(lat_deg)", "first(lon_deg)", "target_lat", "target_lon", "last(on_ground)"]


class Recent:
    """Keeps the values used last."""

    def __init__(self, limit):
        self.limit, self.values, self.lock = limit, OrderedDict(), Lock()

    def get(self, key, stamp, make):
        """Returns the value kept for key if its stamp is the same, else makes a new one."""
        with self.lock:
            kept = self.values.get(key)
            if kept and kept[0] == stamp:
                self.values.move_to_end(key)
                return kept[1]
        value = make()
        with self.lock:
            self.values[key] = stamp, value
            self.values.move_to_end(key)
            while len(self.values) > self.limit:
                self.values.popitem(last=False)
        return value


def modified(path):
    try:
        return Path(path).stat().st_mtime_ns
    except OSError:
        return 0


# ---- plots.json ----

_definitions = Recent(2)
_save_lock = Lock()


def definitions():
    """plots.json with the user's own entries over it, read again when one of them changes."""
    def load():
        config, own = read_plots(PLOTS), read_plots(layout.OWN_PLOTS)
        merged = {s: {k: v for k, v in {**config.get(s, {}), **own.get(s, {})}.items() if v is not None} for s in SECTIONS}
        return Definitions({**config, **merged})
    return _definitions.get(PLOTS, (modified(PLOTS), modified(layout.OWN_PLOTS)), load)


def read_plots(path):
    if not path.exists():
        return {}
    config = read_json(path)
    if not isinstance(config, dict):
        raise ApiError(f"can't read {path}, check its JSON", 500)
    return config


def get_plots(request):
    return {**definitions().config, "functions": {name: f[3] for name, f in FUNCTIONS.items()}}


def get_columns(request):
    """What the sim can export, and which of it every view and the batch results need."""
    defs = definitions()

    def need(texts):
        found = {"t"}.union(*map(defs.needs, texts))
        return [c for entry in columns.catalog() if found.intersection(entry["columns"]) for c in entry["columns"]]  # whole vectors

    uses = {}
    for name, specs in defs.views.items():
        try:
            parsed = [parse_spec(spec) for spec in specs]
        except ExprError:
            continue
        uses[name] = need(item.expr for spec in parsed for item in (*spec.ys, spec.x))
    uses["Event markers"] = need(defs.events.values())
    uses["Batch results"] = need([*(m["expr"] for m in defs.metrics.values()), "lat_deg + lon_deg + on_ground"])  # and the landing dispersion
    results = [{"name": name, "help": m.get("help", ""), "paired": defs.uses_pairs(m["expr"])} for name, m in defs.metrics.items()]
    results.append({"name": LANDING, "help": "First and last position of every sample", "paired": False})
    return {"columns": columns.catalog(), "uses": [{"name": name, "columns": found} for name, found in uses.items()], "results": results}


def check_entry(defs, section, name, value):
    """Raises ApiError if an entry can't go into plots.json."""
    if section == "views":
        if not isinstance(value, list) or not all(isinstance(s, str) for s in value):
            raise ApiError("a view is a list of plots")
        return
    expr = value.get("expr") if section == "metrics" and isinstance(value, dict) else value
    if not isinstance(expr, str):
        raise ApiError("the expression is missing")
    compile_expr(parse_item(expr).expr)
    if section == "channels":
        taken = {n for group in defs.config.get("columns", {}).values() for names in group for n in names.split()}
        if not NAME.fullmatch(name):
            raise ApiError(f'"{name}" can\'t be a channel name, use letters, digits and _')
        if name in FUNCTIONS or name in SEPARATION or name in taken or name == "pi":
            raise ApiError(f'"{name}" is already a column or function, pick another name')
        check_loops({**defs.channels, name: expr}, name)


def check_loops(channels, name, above=()):
    if name in above:
        raise ApiError(f'channel "{name}" uses itself')
    for other in names_in(channels[name]):
        if other in channels:
            check_loops(channels, other, (*above, name))


def post_plots(request):
    section, name, value = (request.body.get(k) for k in ("section", "name", "value"))
    if section not in SECTIONS or not isinstance(name, str) or not name.strip():
        raise ApiError("needs a section (views, channels or metrics) and a name")
    name = name.strip()
    with _save_lock:
        if value is not None:
            check_entry(definitions(), section, name, value)
        shared, own = read_plots(PLOTS).get(section, {}), read_plots(layout.OWN_PLOTS)
        entries = own.setdefault(section, {})
        if shared.get(name) == value:
            entries.pop(name, None)  # the same as in plots.json, or gone from both
        else:
            entries[name] = value    # null hides an entry of plots.json
        layout.OWN_PLOTS.parent.mkdir(parents=True, exist_ok=True)
        write_json(layout.OWN_PLOTS, own)
    return get_plots(request)


# ---- sources ----

_configs, _datasets, _pairs, _batches, _hits = Recent(50), Recent(12), Recent(24), Recent(20), Recent(50)


def rocket_constants(run_folder, setup, rocket):
    """Returns (index of the rocket, {name: number}) from the config a run was made with."""
    path = run_folder / "config" / setup / "rocket.yaml"

    def load():
        try:
            entries = YAML(typ="safe").load(path.read_text(encoding="utf-8"))["rockets"]
            return {entry.get("name", f"rocket_{i}"): (i, {k: float(v) for k, v in entry.items() if type(v) in (int, float)})
                    for i, entry in enumerate(entries)}
        except (OSError, YAMLError, KeyError, TypeError, AttributeError):
            return {}
    return _configs.get(path, modified(path), load).get(rocket, (0, {}))


def config_labels():
    """{key: (label, unit)} of the rocket's own keys."""
    groups = read_json(DEFINITIONS / "config_keys.json", {}).get("rocket", [])
    return {k["key"]: (k["label"], k.get("unit", "")) for group in groups for k in group["keys"]}


def csv_path(folder, rocket):
    if not rocket or "/" in rocket or "\\" in rocket or rocket.startswith("."):
        raise ApiError(f'"{rocket}" is not a rocket')
    return folder / f"{rocket}.csv"


def read_table(path, rocket, finished=False):
    try:
        table = csvdata.read(path, finished)
    except OSError:
        table = None
    if table is None or not table.rows:
        raise ApiError(f"There is no data for {rocket} yet.", 404)
    return table


def open_source(source):
    """Returns the Dataset of "<run id>:<rocket>" or "files:<name>"."""
    if not isinstance(source, str) or ":" not in source:
        raise ApiError(f"{source} is not a source")
    run, rocket = source.split(":", 1)
    if run == "files":
        path, finished, constants = csv_path(DATA, rocket), False, dict
    else:
        folder, record = run_dir(run), runs.get_record(run)
        path, finished = csv_path(folder / "data", rocket), record["state"] not in runs.ACTIVE_STATES

        def constants():
            return rocket_constants(folder, record["setup"], rocket)[1]
    table, defs = read_table(path, rocket, finished), definitions()
    return _datasets.get(source, (table.version, defs), lambda: Dataset(rocket, table, defs, constants))


def open_sources(sources, problems):
    """Returns {source: Dataset} of those that have data."""
    if not isinstance(sources, list) or not sources:
        raise ApiError("pick a flight first")
    found = {}
    for source in sources:
        try:
            found[source] = open_source(source)
        except ApiError as e:
            problems.append(str(e))
    return found


HIT = re.compile(r"COLLISION at t = ([\d.]+) s: (.+) at [\d.]+ m/s")


def find_hit(folder, setup, a, b):
    """The first collision of rocket a or b in a run's log, as Pair wants it. None without one."""
    log = folder / "log.txt"

    def load():
        try:
            text = log.read_text(encoding="utf-8", errors="replace")
        except OSError:
            return []
        if "COLLISION" not in text:
            return []
        try:
            step = re.search(r"^time_step:\s*([\d.eE+-]+)", (folder / "config" / setup / "sim.yaml").read_text(encoding="utf-8"), re.M)
            step = float(step[1]) if step else 0.01
        except (OSError, ValueError):
            step = 0.01
        return [(float(t), step, who) for t, who in HIT.findall(text)]
    for t, step, who in _hits.get(log, modified(log), load):
        rockets = who.split(" hit ")
        if a in rockets or b in rockets:
            return {"t": t, "step": step, "pair": a in rockets and b in rockets}
    return None


def open_pairs(flights, problems):
    """Returns {"<source a> – <source b>": Pair} of every two rockets of the same run."""
    pairs, by_run = {}, {}
    for source, d in flights.items():
        by_run.setdefault(source.split(":", 1)[0], []).append((source, d))
    if all(len(group) < 2 for group in by_run.values()):
        problems.append("Needs two or more rockets of the same run.")
    for run, group in by_run.items():
        for i, (source_a, a) in enumerate(group):
            for source_b, b in group[i + 1:]:
                key = f"{source_a} – {source_b}"
                try:
                    hit = None if run == "files" else find_hit(run_dir(run), runs.get_record(run)["setup"], a.name, b.name)
                    pairs[key] = _pairs.get(key, (a, b, hit), lambda: Pair(a, b, hit))
                except ExprError as e:
                    problems.append(str(e))
    return pairs


def flight_channels(d, others):
    """Every name a plot of this flight can use: columns, derived channels, separation and config numbers."""
    defs, found, keys = d.defs, [], config_labels()

    def add(name, group, unit, text, derived, constant):
        unit, factor = defs.display(unit)
        found.append({"name": name, "group": group, "unit": unit, "help": text, "derived": derived,
                      "constant": None if constant is None else constant * factor})

    def constant(v):
        return v[0] if (v == v[0]).all() else None

    for name in d.table.names:
        group, unit, text = defs.column_info(name)
        add(name, group, unit, text, False, constant(d.column(name)))
    for name, text in defs.channels.items():
        if name in d.index:
            continue
        try:
            v, unit = d.eval(name)
            add(name, "Derived", unit, f"= {text}", True, constant(v))
        except ExprError as e:
            if others or not defs.uses_pairs(text):
                add(name, "Derived", "", f"= {text} ({e})", True, None)
    for name in SEPARATION if others else ():
        group, unit, text = defs.column_info(name)
        add(name, group, unit, text, False, None)
    for name, value in d.constants.items():
        if name not in d.index and name not in defs.channels:
            label, unit = keys.get(name, (name, ""))
            add(name, "Rocket config", unit, f"{label}, from the config", False, value)
    order = ["Derived", *defs.config.get("columns", {}), "Other", "Rocket config"]
    return sorted(found, key=lambda c: order.index(c["group"]))


def post_channels(request):
    source = request.body.get("source")
    d = open_source(source)
    run = source.split(":", 1)[0]
    folder = DATA if run == "files" else run_dir(run) / "data"
    return flight_channels(d, len(csvdata.list_rockets(folder)) > 1)


def get_sources(request):
    found = []
    for record in runs.list_runs():
        folder, names, samples, kept = run_dir(record["id"]), record.get("rockets") or [], None, None
        if record["kind"] == "batch":
            batch = load_batch(record["id"])
            samples, kept = [sample["id"] for sample in batch.done], batch.kept
            if not samples:
                continue
            folder = folder / samples[0]
        rockets = [name for name in names if kept or csvdata.has_data(folder / "data" / f"{name}.csv")]
        if rockets:
            found.append({**{k: record.get(k) for k in ("id", "kind", "label", "setup", "state", "started")},
                          "rockets": rockets, "samples": samples, "flights": not kept})
    files = [{"name": f.stem, "modified": f.stat().st_mtime, "size": f.stat().st_size} for f in DATA.glob("*.csv") if csvdata.has_data(f)]
    return {"runs": found, "files": sorted(files, key=lambda f: -f["modified"])}


def get_csv(request):
    """The CSV of one flight as a file."""
    source = request.query.get("source", "")
    run, _, rocket = source.partition(":")
    path = csv_path(DATA if run == "files" else run_dir(run) / "data", rocket)
    if not csvdata.has_data(path):
        raise ApiError(f"There is no data for {rocket} yet.", 404)
    return csv_file(csvdata.csv_bytes(path), f"{rocket if run == 'files' else f'{run}_{rocket}'}.csv")


def csv_file(content, name):
    from .server import Raw  # server.py imports this module
    return Raw(content, "text/csv", re.sub(r"[^\w.-]+", "_", name))


# ---- plots ----

def pick_rows(x, wanted):
    """Rows inside the wanted x range plus one outside each end, and which of them don't continue the row before."""
    inside = (x >= wanted[0]) & (x <= wanted[1])
    # a line between two rows can also cross the range without a row in it
    crosses = (np.minimum(x[1:], x[:-1]) < wanted[0]) & (np.maximum(x[1:], x[:-1]) > wanted[1])
    near = inside.copy()
    near[1:] |= inside[:-1] | crosses
    near[:-1] |= inside[1:] | crosses
    rows = np.flatnonzero(near)
    return rows, np.flatnonzero(np.diff(rows) > 1) + 1


def extremes(v, size):
    """Positions of the lowest and highest value in every bucket of `size` values."""
    buckets = -(-len(v) // size)
    padded = np.full(buckets * size, np.nan)
    padded[:len(v)] = v
    padded = padded.reshape(buckets, size)
    start = np.arange(buckets) * size
    low = start + np.where(np.isfinite(padded), padded, np.inf).argmin(1)
    high = start + np.where(np.isfinite(padded), padded, -np.inf).argmax(1)
    return low, high


def thin(x, y, points):
    """Rows to keep so that about `points` are left, with the first, the last and every peak."""
    n = len(y)
    if n <= points:
        return np.arange(n)
    if (np.diff(x) >= 0).all():
        kept = extremes(y, -(-2 * n // points))
    else:  # peaks count along both axes
        size = -(-4 * n // points)
        kept = (*extremes(y, size), *extremes(x, size))
    return np.unique(np.concatenate([[0, n - 1], *kept]))


def make_series(x, y, t, wanted, points):
    """The x, y and t to draw one line."""
    rows, breaks = np.arange(len(x)), []
    if wanted:
        rows, breaks = pick_rows(x, wanted)
    x, y, t = x[rows], y[rows], t[rows]
    kept = thin(x, y, points)
    if len(breaks):  # x came back into the range later: a gap, not a line to there
        kept = np.unique(np.concatenate([kept, breaks - 1, breaks]))
        gaps = np.searchsorted(kept, breaks)
        x, t = np.insert(x[kept], gaps, x[breaks]), np.insert(t[kept], gaps, t[breaks])
        return {"x": x, "y": np.insert(y[kept], gaps, np.nan), "t": t}
    return {"x": x[kept], "y": y[kept], "t": t[kept]}


def number_in(body, key, default, low, high):
    value = body.get(key, default)
    if value is None:
        value = default
    if type(value) not in (int, float) or not low <= value <= high:
        raise ApiError(f"{key} has to be a number from {low} to {high}")
    return value


def range_in(body):
    wanted = body.get("range")
    if wanted is None:
        return None
    if not isinstance(wanted, list) or len(wanted) != 2 or not all(type(v) in (int, float) for v in wanted):
        raise ApiError("range has to be [from, to]")
    return sorted(wanted)


class Plot:
    """A plot being put together from one spec and several flights."""

    def __init__(self, text, defs):
        self.defs, self.problems, self.series = defs, [], []
        try:
            self.spec = parse_spec(text if isinstance(text, str) else "")
        except ExprError as e:
            self.spec = parse_spec("")
            self.problems.append(str(e))
        if not self.spec.ys and not self.problems:
            self.problems.append("Nothing to plot yet, type a channel.")
        self.is_time = self.spec.x.expr == "t"
        self.paired = any(defs.uses_pairs(item.expr) for item in (*self.spec.ys, self.spec.x))
        self.x_unit = ""

    def values(self, d):
        """Yields (index of y, item, x, y, unit) in display units, for one flight."""
        try:
            x, self.x_unit = d.shown(self.spec.x)
        except ExprError as e:
            return self.problems.append(str(e))
        for i, item in enumerate(self.spec.ys):
            try:
                yield i, item, x, *d.shown(item)
            except ExprError as e:
                self.problems.append(str(e))

    def add(self, source, d, wanted, points):
        for i, item, x, y, unit in self.values(d):
            self.series.append({"label": item.label, "unit": unit, "source": source, "y_index": i,
                                **self.plain(item), **make_series(x, y, d.t, wanted, points)})

    def plain(self, item):
        """Distances between rockets stay in meters."""
        return {"plain": True} if self.defs.uses_pairs(item.expr) else {}

    def answer(self, events=(), **more):
        x = self.spec.x
        title = self.spec.title or ", ".join(y.label for y in self.spec.ys) + ("" if self.is_time else f" vs {x.label}")
        return {"title": title, "x": {"label": "time" if self.is_time else x.label, "unit": self.x_unit, "is_time": self.is_time, **self.plain(x)},
                "series": self.series, "events": list(events), "problems": list(dict.fromkeys(self.problems)), **more}


def find_events(plot, flights):
    """Markers of the first flight. With pairs also the closest approach of each, or of the first if x isn't time."""
    source, d = next(iter(flights.items()))
    if not plot.paired:
        return [{"t": t, "label": label, "source": source} for t, label in d.event_list]
    events = [{"t": t, "label": label, "source": source} for t, label in d.a.event_list]
    for key, pair in list(flights.items())[:None if plot.is_time else 1]:
        if pair.approaches:
            nearest = pair.approaches[0]
            label = "impact" if nearest["impact"] else "closest"
            events.append({"t": nearest["t"], "label": f"{label} {pair.name}" if len(flights) > 1 else label, "source": key})
    return sorted(events, key=lambda e: e["t"])


def post_plot(request):
    body = request.body
    points, wanted = int(number_in(body, "points", 1500, 10, 1e6)), range_in(body)
    plot = Plot(body.get("spec"), definitions())
    flights = open_sources(body.get("sources"), plot.problems)
    if plot.paired and flights:
        flights = open_pairs(flights, plot.problems)
    for source, d in flights.items():
        plot.add(source, d, wanted, points)
    return plot.answer(find_events(plot, flights) if plot.series and body.get("events", True) else ())


def post_latest(request):
    names, found = request.body.get("channels"), []
    if not isinstance(names, list) or not all(isinstance(n, str) for n in names):
        raise ApiError("channels has to be a list of names")
    for source in request.body.get("sources") or []:
        try:
            d = open_source(source)
        except ApiError:
            found.append({"source": source, "t": None, "rows": 0, "values": [{"name": n, "value": None, "unit": ""} for n in names]})
            continue
        found.append({"source": source, "t": d.t[-1], "rows": d.rows,
                      "values": [dict(zip(("name", "value", "unit"), (n, *last_value(d, n)))) for n in names]})
    return found


def last_value(d, text):
    """Returns (value, unit) of an expression at the last row, nan if it can't be computed."""
    item = parse_item(text)
    try:
        v, unit = d.shown(item)
        return float(v[-1]), unit
    except ExprError:
        return np.nan, d.defs.display(item.unit or "")[0]


# ---- closest approaches ----

def post_separation(request):
    limit, problems = number_in(request.body, "keep_out", definitions().config.get("keep_out", 1000), 0, 1e12), []
    flights = open_sources(request.body.get("sources"), problems)
    pairs = open_pairs(flights, problems) if flights else {}
    files = [modified(DATA / f"{d.name}.csv") / 1e9 for source, d in flights.items() if source.startswith("files:")]
    if files and max(files) - min(files) > SAME_RUN_S:
        problems.append("These files were written at different times. If they are from different runs, the distances mean nothing.")

    found, several = [], len({source.split(":", 1)[0] for source in flights}) > 1
    for key, pair in pairs.items():
        name = f"{key.split(':', 1)[0]} {pair.name}" if several else pair.name
        found += [(pair, {**a, "pair": name}) for a in pair.approaches]
    found.sort(key=lambda f: (not f[1]["impact"], f[1]["sep"]))
    # the nearest of every pair always stays, so one close formation can't hide the others
    nearest = {id(pair): i for i, (pair, _) in reversed(list(enumerate(found)))}
    found = [f for i, f in enumerate(found) if i < MAX_APPROACHES or nearest[id(f[0])] == i]
    for pair in pairs.values():
        own = [a for p, a in found if p is pair]
        for a, inside in zip(own, pair.time_inside(own, limit)):
            a["inside"] = inside
    return {"approaches": [{k: v for k, v in a.items() if k != "row"} for _, a in found], "problems": problems}


# ---- batches ----

class Batch:
    """A batch's samples, as far as they are finished."""

    def __init__(self, batch_id, record, data):
        self.id, self.setup, self.folder = batch_id, record["setup"], run_dir(batch_id)
        self.definition = data.get("definition") or {}
        self.kept = data.get("kept")  # {"metrics", "landing"} if only these results are there, not the flights
        self.alone = len(record.get("rockets") or []) == 1
        self.over = [s for s in data.get("samples") or [] if s.get("state") not in runs.ACTIVE_STATES]
        self.done = [s for s in self.over if s["state"] == "done"]
        varied = [v["path"] for v in self.definition.get("variations") or []]
        self.paths = list(dict.fromkeys([*varied, *(path for s in data.get("samples") or [] for path in s.get("values") or {})]))

    def constants(self, sample, rocket):
        """The rocket's config numbers with what this sample changed. Faster than reading every sample's YAML."""
        index, numbers = rocket_constants(self.folder, self.setup, rocket)
        prefix, numbers = f"rocket.rockets.{index}.", dict(numbers)
        for path, value in sample["values"].items():
            name = path.removeprefix(prefix)
            if name != path and "." not in name:
                numbers.pop(name, None)
                if type(value) in (int, float):
                    numbers[name] = float(value)
        return numbers

    def file(self, sample, rocket):
        return csv_path(self.folder / sample["id"] / "data", rocket)

    def open(self, sample, rocket, defs, paired=False, flights=None):
        """Returns the Dataset of a finished sample, or its Pair with the rocket it hit, else the one that came closest.

        flights are the Datasets of all its rockets, if they are open already.
        """
        d = flights[rocket] if flights else self.dataset(sample, rocket, defs, read_table(self.file(sample, rocket), rocket, True))
        if not paired:
            return d
        others = [name for name in flights or csvdata.list_rockets(self.file(sample, rocket).parent) if name != rocket]
        pairs = [Pair(d, self.open(sample, other, defs, False, flights), find_hit(self.folder / sample["id"], self.setup, rocket, other)) for other in others]
        if not pairs:
            raise ExprError("Needs a setup with two or more rockets.")
        return min(pairs, key=lambda p: (p.impact is None, p.own["sep"].min()))

    def dataset(self, sample, rocket, defs, table):
        return Dataset(rocket, table, defs, lambda: self.constants(sample, rocket))

    @cached_property
    def parameters(self):
        """[{name, label, unit}] of what the batch varies. The setup may be gone by now, then the path is the label."""
        try:
            known = {p["path"]: p for p in setups.parameters(self.setup)}
        except (ApiError, OSError):
            known = {}
        return [{"name": path, "label": known.get(path, {}).get("label") or path, "unit": known.get(path, {}).get("unit") or ""}
                for path in self.paths]


def load_batch(batch_id):
    if not isinstance(batch_id, str) or "/" in batch_id:
        raise ApiError(f"no batch {batch_id}", 404)
    record, path = runs.get_record(batch_id), run_dir(batch_id) / "batch.json"

    def load():
        return Batch(batch_id, record, read_json(path, {}))
    return _batches.get(batch_id, modified(path), load)


def batch_in(request):
    """Returns (Batch, rocket) from a request."""
    values = request.body or request.query
    batch, rocket = load_batch(values.get("batch")), values.get("rocket")
    if not isinstance(rocket, str):
        raise ApiError("pick a rocket first")
    return batch, rocket


_values = {}            # (file, Definitions.basis): (file time, {expression: (value, unit)})
_values_lock = Lock()  # the page asks for table, histogram and dispersion at once, that should not triple the work


def sample_values(batch, rocket, texts):
    """The last value of every expression for every finished sample. Returns (samples x expressions, units)."""
    defs = definitions()
    values, units = np.full((len(batch.done), len(texts)), np.nan), [""] * len(texts)
    with _values_lock:
        if len(_values) > 20000:
            _values.clear()
        for row, sample in enumerate(batch.done):
            path, kept = batch.file(sample, rocket), batch.folder / sample["id"] / RESULTS
            stamp = batch.kept and modified(kept) or modified(path)
            time, known = _values.get((path, defs.basis), (None, {}))
            if time != stamp:
                known = read_results(kept, rocket) if batch.kept else {}
                _values[path, defs.basis] = stamp, known
            known.update(compute(batch, sample, rocket, defs, [text for text in texts if text not in known]))
            for column, text in enumerate(texts):
                values[row, column], unit = known[text]
                units[column] = units[column] or unit
    return values, units


def compute(batch, sample, rocket, defs, texts, flights=None):
    """{expression: (its last value, unit)} for one finished sample."""
    found = {}
    for paired in (False, True):
        wanted = [text for text in texts if defs.uses_pairs(text) == paired]
        if not wanted:
            continue
        try:
            d = batch.open(sample, rocket, defs, paired, flights)
        except ApiError:
            found |= {text: (np.nan, defs.display(parse_item(text).unit or "")[0]) for text in wanted}
        else:
            found |= {text: last_value(d, text) for text in wanted}
    return found


# ---- results without the flights ----

RESULTS = "results.json"  # in a sample's folder: {rocket: {expression: [value, unit]}}


def choose_results(defs, names, alone):
    """What a batch keeps when it deletes its flights: {"metrics": {name: metric}, "landing": bool}. names is None for everything."""
    metrics = {name: m for name, m in defs.metrics.items() if (names is None or name in names) and not (alone and defs.uses_pairs(m["expr"]))}
    return {"metrics": metrics, "landing": names is None or LANDING in names}


def result_texts(kept):
    """The expressions behind chosen results."""
    return [*dict.fromkeys(m["expr"] for m in kept["metrics"].values()), *(LANDING_VALUES if kept["landing"] else ())]


def keep_results(batch, sample, defs, texts, rockets, check=csvdata.no_check):
    """Computes the results of a finished sample, saves them and deletes its CSVs. Raises an error before it deletes any."""
    folder, flights = batch.folder / sample["id"], {}
    files = {rocket: csv_path(folder / "data", rocket) for rocket in rockets}
    for rocket, path in files.items():
        table = csvdata.read_once(path, check)
        if table is None or not table.rows:
            raise ApiError(f"{path.name} is empty or incomplete")
        flights[rocket] = batch.dataset(sample, rocket, defs, table)
    found = {}
    for rocket in flights:
        check()
        values = compute(batch, sample, rocket, defs, texts, flights)
        found[rocket] = {text: [v if np.isfinite(v) else None, unit] for text, (v, unit) in values.items()}
    write_text(folder / RESULTS, json.dumps(found, ensure_ascii=False))
    for path in files.values():
        path.unlink()
        path.with_name(path.name + csvdata.CACHE_SUFFIX).unlink(missing_ok=True)  # there if the page watched this flight


def read_results(path, rocket):
    return {text: (np.nan if v is None else v, unit) for text, (v, unit) in (read_json(path) or {}).get(rocket, {}).items()}


def statistics(v):
    """Summary of the finite values."""
    v = v[np.isfinite(v)]
    if not len(v):
        return {"n": 0, **dict.fromkeys(("mean", "std", "min", "p05", "p50", "p95", "max"))}
    low, p05, p50, p95, high = np.percentile(v, (0, 5, 50, 95, 100))
    return {"n": len(v), "mean": v.mean(), "std": v.std(ddof=1) if len(v) > 1 else None,
            "min": low, "p05": p05, "p50": p50, "p95": p95, "max": high}


def number_or_nan(value):
    return float(value) if type(value) in (int, float) else np.nan


def not_exported(batch, rocket):
    """CSV columns the sim could have written for this batch, but wasn't asked to."""
    try:
        names = read_table(batch.file(batch.done[0], rocket), rocket, True).names if batch.done else columns.every_column()
    except ApiError:
        return set()
    return {c for c in columns.every_column().difference(names) if not columns.is_fin(c)}


def batch_columns(batch, rocket, names=None):
    """Columns of the table with their values, one per finished sample. All of them, or only those named."""
    defs = definitions()
    found = [{**p, "kind": "parameter", "help": "", "data": np.array([number_or_nan(s["values"].get(p["name"])) for s in batch.done])}
             for p in batch.parameters if names is None or p["name"] in names]
    if batch.kept:
        metrics = {name: m for name, m in batch.kept["metrics"].items() if names is None or name in names}
    else:
        metrics = choose_results(defs, names, batch.alone)["metrics"]
    values, units = sample_values(batch, rocket, [m["expr"] for m in metrics.values()])
    left_out = not_exported(batch, rocket)
    for i, (name, m) in enumerate(metrics.items()):
        plain = {"plain": True} if defs.uses_pairs(m["expr"]) else {}
        found.append({"name": name, "label": name, "unit": units[i], "kind": "metric", "help": m.get("help", ""),
                      "missing": sorted(defs.needs(m["expr"]) & left_out), "share": bool(m.get("share")), **plain, "data": values[:, i]})
    return found


def one_column(request):
    batch, rocket = batch_in(request)
    name = request.body.get("column")
    for column in batch_columns(batch, rocket, [name]):
        return batch, rocket, column
    raise ApiError(f"no column called {name}", 404)


def make_table(batch, rocket):
    columns = batch_columns(batch, rocket)
    done = {sample["id"]: row for row, sample in enumerate(batch.done)}
    rows = []
    for sample in batch.over:
        row = done.get(sample["id"])
        values = [c["data"][row] if row is not None else sample["values"].get(c["name"]) if c["kind"] == "parameter" else None for c in columns]
        rows.append({"sample": sample["id"], "id": f"{batch.id}/{sample['id']}", "state": sample["state"], "values": values})
    return {"columns": [{k: v for k, v in c.items() if k != "data"} for c in columns], "rows": rows,
            "flights": not batch.kept, "landing": not batch.kept or batch.kept["landing"],
            "stats": {c["name"]: {**statistics(c["data"]), **(share_of(c["data"]) if c.get("share") else {})} for c in columns}}


def share_of(v):
    """How many of the values are above 0, and the 95 % confidence range of that share (Wilson), in percent."""
    v = v[np.isfinite(v)]
    n, hits, z = len(v), int((v > 0).sum()), 1.96
    if not n:
        return {}
    share = hits / n
    middle, reach = share + z * z / (2 * n), z * np.sqrt(share * (1 - share) / n + z * z / (4 * n * n))
    low, high = ((middle + side * reach) / (1 + z * z / n) for side in (-1, 1))
    return {"hits": hits, "share": 100 * share, "share_low": 100 * max(low, 0) if hits else 0.0, "share_high": 100 * min(high, 1) if hits < n else 100.0}


def post_table(request):
    return make_table(*batch_in(request))


def get_table_csv(request):
    batch, rocket = batch_in(request)
    table, out = make_table(batch, rocket), io.StringIO()
    writer = csv.writer(out, lineterminator="\n")
    writer.writerow(["sample", "state", *(f"{c['label']} [{c['unit']}]" if c["unit"] else c["label"] for c in table["columns"])])
    for row in table["rows"]:
        writer.writerow([row["sample"], row["state"], *("" if v is None or v != v else repr(float(v)) for v in row["values"])])
    return csv_file(out.getvalue().encode(), f"{batch.id}_{rocket}.csv")


def post_export(request):
    """Writes the CSVs of every sample into one folder of the batch, <sample>_<rocket>.csv."""
    batch = load_batch(request.params["id"])
    if runs.get_record(batch.id)["state"] in runs.ACTIVE_STATES:
        raise ApiError("wait until the batch is over", 409)
    folder, files = batch.folder / "csv", 0
    folder.mkdir(exist_ok=True)
    for sample in batch.over:
        data = batch.folder / sample["id"] / "data"
        for rocket in csvdata.list_rockets(data) if data.is_dir() else ():
            path = csv_path(data, rocket)
            if csvdata.has_data(path):
                (folder / f"{sample['id']}_{rocket}.csv").write_bytes(csvdata.csv_bytes(path))
                files += 1
    return {"folder": str(folder), "files": files}


def post_histogram(request):
    bins = request.body.get("bins")
    if bins is not None:
        bins = int(number_in(request.body, "bins", 10, 1, 1000))
    _, _, column = one_column(request)
    v = column["data"][np.isfinite(column["data"])]
    counts, edges = np.histogram(v, bins or good_bins(v), range=spread(v)) if len(v) else ([], [])
    return {"edges": edges, "counts": counts, "stats": statistics(v), "unit": column["unit"]}


def spread(v):
    """Lowest and highest value, further apart if they are too close to tell bins apart."""
    low, high, size = v.min(), v.max(), np.abs(v).max()
    if high - low > 1e-9 * size:
        return low, high
    return low - (0.01 * size or 0.5), high + (0.01 * size or 0.5)


def good_bins(v):
    """Freedman and Diaconis' number of bins, within reason."""
    q1, q3 = np.percentile(v, (25, 75))
    width = 2 * (q3 - q1) / len(v) ** (1 / 3)
    wanted = np.ptp(v) / width if width > 0 else np.log2(len(v)) + 1
    return int(np.clip(np.ceil(wanted), 5, MAX_BINS))


def ranks(v):
    """Ranks from 0, ties share their average."""
    _, position, counts = np.unique(v, return_inverse=True, return_counts=True)
    return (np.cumsum(counts) - (counts + 1) / 2)[position]


def relation(x, y):
    """Returns (Spearman's rank correlation, least squares slope) of y over x."""
    both = np.isfinite(x) & np.isfinite(y)
    x, y = x[both], y[both]
    if len(x) < 2 or np.ptp(x) == 0:
        return np.nan, np.nan
    dx = x - x.mean()
    slope = (dx * (y - y.mean())).sum() / (dx * dx).sum()
    if np.ptp(y) == 0:
        return 0.0, 0.0
    a, b = ranks(x), ranks(y)
    a, b = a - a.mean(), b - b.mean()
    return (a * b).sum() / np.sqrt((a * a).sum() * (b * b).sum()), slope


def post_sensitivity(request):
    batch, rocket, column = one_column(request)
    y = dict(zip((s["id"] for s in batch.done), column["data"]))
    study, found = batch.definition.get("kind") == "sensitivity", []
    for p in batch.parameters:
        if p["name"] in (column["name"], "imu.seed"):
            continue
        low = high = None
        if study:
            nominal, below, above = around_nominal(batch, p["name"])
            rows = [s for s in (below, nominal, above) if s]
            low, high = (y.get(s["id"], np.nan) if s else None for s in (below, above))
        else:
            rows = batch.done
        x = np.array([number_or_nan(s["values"].get(p["name"])) for s in rows])
        correlation, slope = relation(x, np.array([y.get(s["id"], np.nan) for s in rows]))
        found.append({"path": p["name"], "label": p["label"], "unit": p["unit"], "correlation": correlation, "slope": slope, "low": low, "high": high})

    def strength(entry):
        size = abs(entry["high"] - entry["low"]) if study and None not in (entry["high"], entry["low"]) else abs(entry["correlation"])
        return size if np.isfinite(size) else -1
    return sorted(found, key=strength, reverse=True)


def around_nominal(batch, path):
    """The samples of a sensitivity study that belong to one path: (nominal, minus, plus), None if one isn't over.

    Sample 1 is the nominal, then every path has its minus and plus sample.
    """
    samples = {int(s["id"]): s for s in batch.over}
    first = 2 + 2 * batch.paths.index(path)
    return samples.get(1), samples.get(first), samples.get(first + 1)


def percentiles(rows, shares):
    """Percentiles down the columns, ignoring nan. nan where a column has nothing."""
    rows = np.sort(rows, axis=0)  # nan goes last
    n = np.isfinite(rows).sum(0)
    out = []
    for share in shares:
        at = share * np.maximum(n - 1, 0)
        low = np.floor(at).astype(int)
        a, b = (np.take_along_axis(rows, i[None], 0)[0] for i in (low, np.minimum(low + 1, np.maximum(n - 1, 0))))
        out.append(np.where(n > 0, a + (at - low) * (b - a), np.nan))
    return out


def make_band(plot, i, lines, points):
    """Percentiles of one y over time. lines are (t, y, unit) of every sample."""
    item = plot.spec.ys[i]
    x = np.linspace(min(t[0] for t, _, _ in lines), max(t[-1] for t, _, _ in lines), points)
    rows = np.array([np.interp(x, t, np.where(np.isfinite(y), y, np.nan), left=np.nan, right=np.nan) for t, y, _ in lines])
    p05, p50, p95 = percentiles(rows, (0.05, 0.5, 0.95))
    n = np.isfinite(rows).sum(0)
    mean = np.where(n > 0, np.nansum(rows, 0) / np.maximum(n, 1), np.nan)
    return {"label": item.label, "unit": lines[0][2], "y_index": i, **plot.plain(item), "x": x, "p05": p05, "p50": p50, "p95": p95, "mean": mean}


def post_batch_plot(request):
    body, (batch, rocket) = request.body, batch_in(request)
    points, wanted = int(number_in(body, "points", 300, 10, 1e5)), range_in(body)
    lines = int(number_in(body, "lines", 100, 0, 10000))
    plot = Plot(body.get("spec"), definitions())
    count = len(batch.done)
    if not count:
        plot.problems.append("No sample has finished yet.")
    drawn = set(np.linspace(0, count - 1, min(lines, count)).round().astype(int).tolist())
    resampled = {}  # index of y: [(t, y, unit)]
    for n, sample in enumerate(batch.done):
        if n not in drawn and not plot.is_time:
            continue
        try:
            d = batch.open(sample, rocket, plot.defs, plot.paired)
        except ApiError as e:
            plot.problems.append(str(e))
            continue
        if n in drawn:
            plot.add(f"{batch.id}/{sample['id']}:{rocket}", d, wanted, points)
        if plot.is_time:
            for i, _, _, y, unit in plot.values(d):
                resampled.setdefault(i, []).append((d.t, y, unit))
    bands = [make_band(plot, i, found, points) for i, found in sorted(resampled.items())]
    return plot.answer(bands=bands, total=count)


# ---- dispersion ----

def to_vector(lat, lon):
    lat, lon = np.radians(lat), np.radians(lon)
    return np.array([np.cos(lat) * np.cos(lon), np.cos(lat) * np.sin(lon), np.sin(lat)])


def middle(lat, lon):
    """Mean position, also across the 180 degree meridian."""
    x, y, z = to_vector(lat, lon).mean(-1)
    return np.degrees(np.arctan2(z, np.hypot(x, y))), np.degrees(np.arctan2(y, x))


def offset(lat0, lon0, lat, lon):
    """East and north offsets in meters of a position from (lat0, lon0). Their length is the great circle distance."""
    dlat, dlon, lat0, lat = np.radians(lat - lat0), np.radians(lon - lon0), np.radians(lat0), np.radians(lat)
    half = np.sin(dlat / 2) ** 2 + np.cos(lat0) * np.cos(lat) * np.sin(dlon / 2) ** 2
    distance = 2 * EARTH_RADIUS * np.arcsin(np.sqrt(np.minimum(half, 1)))
    # sin(lat - lat0) plus a small rest, so it stays exact for short distances
    bearing = np.arctan2(np.sin(dlon) * np.cos(lat), np.sin(dlat) + 2 * np.sin(lat0) * np.cos(lat) * np.sin(dlon / 2) ** 2)
    return distance * np.sin(bearing), distance * np.cos(bearing)


def ellipses(x, y):
    """Covariance ellipses. In two dimensions 1, 2 and 3 sigma hold 39.3, 86.5 and 98.9 % of a normal distribution."""
    if len(x) < 3:
        return []
    size, axes = np.linalg.eigh(np.cov(x, y))
    b, a = np.sqrt(np.maximum(size, 0))
    angle = (np.arctan2(axes[1, 1], axes[0, 1]) + np.pi / 2) % np.pi - np.pi / 2  # from x, counterclockwise
    return [{"sigma": s, "x": x.mean(), "y": y.mean(), "a": s * a, "b": s * b, "angle": angle} for s in (1, 2, 3)]


def post_dispersion(request):
    """Last positions around the target or their mean. x is cross-range, right is positive, and y is downrange."""
    batch, rocket = batch_in(request)
    about = request.body.get("about") or "target"
    if about not in ("target", "mean"):
        raise ApiError("about has to be target or mean")
    values, _ = sample_values(batch, rocket, LANDING_VALUES)
    keep = np.isfinite(values[:, :4]).all(1)
    ids = [s["id"] for s, k in zip(batch.done, keep) if k]
    lat, lon, start_lat, start_lon, target_lat, target_lon, on_ground = values[keep].T
    if not len(ids):
        return {"points": [], "mean": None, "cep": None, "ellipses": [], "unit": "m", "airborne": 0}
    if about == "mean":
        target_lat, target_lon = middle(lat, lon)
    elif not np.isfinite([target_lat, target_lon]).all():
        raise ApiError("This rocket has no target_lat and target_lon in its config. Show the spread about the mean instead.")

    east, north = offset(target_lat, target_lon, lat, lon)
    # downrange is where a flight arriving on the great circle from the launch site is heading
    back = offset(*middle(np.atleast_1d(target_lat), np.atleast_1d(target_lon)), *middle(start_lat, start_lon))
    length = np.hypot(*back)
    down_east, down_north = (-back[0] / length, -back[1] / length) if length > 1 else (0.0, 1.0)
    x, y = east * down_north - north * down_east, east * down_east + north * down_north
    return {"points": [{"sample": i, "x": a, "y": b} for i, a, b in zip(ids, x, y)], "mean": [x.mean(), y.mean()],
            "cep": np.median(np.hypot(x, y)), "ellipses": ellipses(x, y), "unit": "m", "airborne": int((on_ground == 0).sum())}


ROUTES = [
    ("GET", "/api/plots", get_plots),
    ("POST", "/api/plots", post_plots),
    ("GET", "/api/columns", get_columns),
    ("GET", "/api/sources", get_sources),
    ("POST", "/api/channels", post_channels),
    ("POST", "/api/latest", post_latest),
    ("POST", "/api/plot", post_plot),
    ("POST", "/api/separation", post_separation),
    ("POST", "/api/batch/plot", post_batch_plot),
    ("POST", "/api/batch/table", post_table),
    ("GET", "/api/batch/table.csv", get_table_csv),
    ("GET", "/api/csv", get_csv),
    ("POST", "/api/batches/{id}/csv", post_export),
    ("POST", "/api/batch/histogram", post_histogram),
    ("POST", "/api/batch/sensitivity", post_sensitivity),
    ("POST", "/api/batch/dispersion", post_dispersion),
]
