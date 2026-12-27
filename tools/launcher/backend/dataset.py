"""One flight, or two rockets of one run as a pair, to evaluate expressions on."""

import json
from functools import cached_property, lru_cache
from threading import RLock

import numpy as np

from .expr import ExprError, compile_expr, names_in, parse_item

SEPARATION = ("sep", "sep_rate", "v_rel")  # channels that need two rockets
FACTORS = {("rad", "deg"): 180 / np.pi, ("deg", "rad"): np.pi / 180,
           ("rad/s", "deg/s"): 180 / np.pi, ("deg/s", "rad/s"): np.pi / 180}


class Definitions:
    """plots.json, with lookups. Never changes, a changed file makes a new one."""

    def __init__(self, config):
        self.config = config
        self.views = config.get("views", {})
        self.channels = config.get("channels", {})
        self.events = config.get("events", {})
        self.metrics = {name: m if isinstance(m, dict) else {"expr": m, "help": ""}
                        for name, m in config.get("metrics", {}).items()}
        self.basis = json.dumps([config.get(k) for k in ("channels", "columns", "display_units")])  # what values depend on
        self.column_info = lru_cache(maxsize=None)(self.find_column)
        self.uses_pairs = lru_cache(maxsize=2000)(self.find_pairs)

    def find_column(self, name):
        """Returns (group, unit, help) of a CSV column."""
        for group, entries in self.config.get("columns", {}).items():
            for names, text in entries.items():
                if any(name.startswith(n[:-1]) if n.endswith("*") else n == name for n in names.split()):
                    item = parse_item(text)
                    return group, item.unit or "", item.expr
        return "Other", "", ""

    def find_pairs(self, text, seen=frozenset()):
        """True if an expression needs two rockets, directly or through a channel."""
        for name in names_in(text):
            if name in SEPARATION:
                return True
            if name in self.channels and name not in seen and self.find_pairs(self.channels[name], seen | {name}):
                return True
        return False

    def display(self, unit):
        """Returns the unit to show and the factor to get there."""
        shown = self.config.get("display_units", {}).get(unit)
        factor = FACTORS.get((unit, shown))
        return (shown, factor) if factor else (unit, 1.0)


class Dataset:
    """Evaluates expressions over the columns of a CSV, derived channels and numbers from the rocket's config."""

    def __init__(self, name, table, defs, constants=dict):
        self.name, self.defs = name, defs
        self.load_constants = constants     # only called when an expression needs one
        self.table = table
        self.index = {n: i for i, n in enumerate(table.names)}
        self.rows = table.rows
        self.cache, self.busy, self.lock = {}, set(), RLock()

    @cached_property
    def constants(self):
        return self.load_constants()

    @cached_property
    def t(self):
        t = self.column("t")
        return np.arange(self.rows, dtype=float) if t is None else t

    def column(self, name):
        """Values of a CSV column, or None."""
        i = self.index.get(name)
        return None if i is None else self.table.data[i]

    def get(self, name):
        """Value of a name in an expression."""
        v = self.column(name)
        if v is not None:
            return v, self.defs.column_info(name)[1]
        if name in self.defs.channels:
            if name in self.busy:
                raise ExprError(f'channel "{name}" uses itself')
            self.busy.add(name)
            try:
                return self.eval(self.defs.channels[name])
            finally:
                self.busy.discard(name)
        if name in self.constants:
            return np.float64(self.constants[name]), None
        raise ExprError(f'no "{name}" in {self.name}')

    def eval(self, text):
        """Evaluates "expr [unit]". Returns (one value per row, unit)."""
        with self.lock:
            if text not in self.cache:
                item = parse_item(text)
                v, unit = compile_expr(item.expr)(self)
                if not np.ndim(v):
                    v = np.full(self.rows, v)
                self.cache[text] = v, (unit or "") if item.unit is None else item.unit
            return self.cache[text]

    def shown(self, item):
        """Evaluates an Item in display units."""
        v, unit = self.eval(item.expr)
        unit, factor = self.defs.display(unit if item.unit is None else item.unit)
        return (v if factor == 1 else v * factor), unit

    @cached_property
    def event_list(self):
        """Markers [(t, label)]: each time an event's expression goes up."""
        found = []
        for label, text in self.defs.events.items():
            try:
                v, _ = self.eval(text)
            except ExprError:
                continue  # the file doesn't have that column
            times = self.t[1:][v[1:] > v[:-1]]
            if len(times) <= 10:
                found += [(float(t), label) for t in times]
        # events too close to tell apart share a marker
        merged, gap = [], 0.004 * (self.t[-1] - self.t[0]) if self.rows else 0
        for t, label in sorted(found, key=lambda e: e[0]):
            if merged and t - merged[-1][0] < gap:
                merged[-1] = (merged[-1][0], f"{merged[-1][1]}, {label}")
            else:
                merged.append((t, label))
        return merged


# ---- two rockets ----

STATE = ("t", "rx", "ry", "rz", "vx", "vy", "vz")


class Trajectory:
    """Position and velocity between rows. Cubic, so it stays accurate even if they are seconds apart."""

    def __init__(self, d):
        self.t = d.t
        self.r = np.array([d.column(n) for n in STATE[1:4]])
        self.v = np.array([d.column(n) for n in STATE[4:]])

    def at(self, t):
        i = np.clip(np.searchsorted(self.t, t, side="right") - 1, 0, len(self.t) - 2)
        h = self.t[i + 1] - self.t[i]
        s = (t - self.t[i]) / h
        r0, v0, v1 = self.r[:, i], self.v[:, i], self.v[:, i + 1]
        dr = self.r[:, i + 1] - r0
        r = r0 + dr * s * s * (3 - 2 * s) + h * s * (1 - s) * (v0 * (1 - s) - v1 * s)
        v = 6 * s * (1 - s) * dr / h + v0 * (1 - s) * (1 - 3 * s) + v1 * s * (3 * s - 2)
        return r, v


def find_root(fn, lo, hi):
    """Finds where fn changes sign between lo and hi, for many intervals at once."""
    lo, hi = np.array(lo, dtype=float), np.array(hi, dtype=float)
    if not len(lo):
        return hi
    sign = fn(lo) < 0
    for _ in range(60):
        mid = (lo + hi) / 2
        same = (fn(mid) < 0) == sign
        lo, hi = np.where(same, mid, lo), np.where(same, hi, mid)
    return hi


class Pair(Dataset):
    """Two flights as one: the columns of a, plus its distance and speed relative to b.

    Rows are those of a, with one added at every closest approach.
    """

    def __init__(self, a, b):
        super().__init__(f"{a.name} – {b.name}", a.table, a.defs, lambda: a.constants)
        self.a, self.b = a, b
        for d in (a, b):
            if missing := [n for n in STATE if d.column(n) is None]:
                raise ExprError(f"{d.name} has no {', '.join(missing)}")
        no_overlap = ExprError(f"{a.name} and {b.name} have no time in common")
        if min(a.rows, b.rows) < 2:
            raise no_overlap
        self.paths = Trajectory(a), Trajectory(b)

        inside = np.flatnonzero((a.t >= max(a.t[0], b.t[0]) - 1e-6) & (a.t <= min(a.t[-1], b.t[-1]) + 1e-6))
        if len(inside) < 2:
            raise no_overlap
        t = a.t[inside]
        with np.errstate(all="ignore"):
            closing = self.relative(t)[2]
            crossed = np.flatnonzero((closing[:-1] < 0) & (closing[1:] >= 0))
            closest = find_root(lambda x: self.relative(x)[2], t[crossed], t[crossed + 1])
            # no extra row if there already is one at that moment
            new = t[crossed + 1] - closest > 1e-6
            place = crossed[new] + 1
            share = (closest[new] - t[crossed[new]]) / (t[place] - t[crossed[new]])

            self.row = np.insert(inside, place, inside[crossed[new]])   # row of a, or the one before
            self.share = np.insert(np.zeros(len(t)), place, share)      # of the way to a's next row
            self.minima = crossed + 1 + np.cumsum(new) - new
            times = np.insert(t, place, closest[new])
            self.rows = len(times)

            dr, dv, closing = self.relative(times)
            sep, v_rel = np.sqrt((dr * dr).sum(0)), np.sqrt((dv * dv).sum(0))
            sep_rate = np.where(sep > 0, closing / np.where(sep > 0, sep, 1), v_rel)
        self.own = {"t": times, "sep": sep, "sep_rate": sep_rate, "v_rel": v_rel}
        # standing next to each other on the ground doesn't count
        self.flying = ~(self.grounded(a, times) & self.grounded(b, times))
        self.approaches = self.find_approaches(closing)

    def relative(self, t):
        """Position and velocity of b relative to a, and their dot product: negative while they approach."""
        (ra, va), (rb, vb) = (path.at(t) for path in self.paths)
        dr, dv = rb - ra, vb - va
        return dr, dv, (dr * dv).sum(0)

    @staticmethod
    def grounded(d, t):
        on = d.column("on_ground")
        if on is None:
            return np.zeros(len(t), dtype=bool)
        return on[np.maximum(np.searchsorted(d.t, t + 1e-6, side="right") - 1, 0)] == 1

    def column(self, name):
        if name in self.own:
            return self.own[name]
        v = self.a.column(name)
        if v is None:
            return None
        out, between = v[self.row], self.share > 0
        i = self.row[between]
        out[between] += self.share[between] * (v[i + 1] - v[i])
        return out

    def find_approaches(self, closing):
        """Every closest approach, nearest first. Includes the ends of the data if they were closest there."""
        t, sep, v_rel, flying = self.own["t"], self.own["sep"], self.own["v_rel"], self.flying
        altitude = self.column("altitude")
        minimum = np.zeros(self.rows, dtype=bool)
        minimum[self.minima] = True
        starts = flying & ~np.append(False, flying[:-1]) & (closing >= 0)
        ends = flying & ~np.append(flying[1:], False) & (closing < 0)
        distance = np.where(flying, sep, 0)

        found, top, seen = [], 0.0, 0  # top: largest separation since the last one found
        for k in np.flatnonzero(flying & (minimum | starts | ends)):
            top, seen = max(top, distance[seen:k + 1].max()), k + 1
            note = ""
            if ends[k]:
                note = "still closing when the data ends" if k == self.rows - 1 else "both on the ground after this"
            elif starts[k] and not minimum[k]:
                note = "at the start of the data" if k == 0 else "at liftoff"
            # tiny wobbles in the distance are one approach, not many
            if found and top - max(found[-1]["sep"], sep[k]) < max(1, 0.01 * top):
                if sep[k] >= found[-1]["sep"]:
                    continue
                found.pop()
            found.append({"pair": self.name, "row": int(k), "note": note, "t": float(t[k]), "sep": float(sep[k]),
                          "v_rel": float(v_rel[k]), "altitude": float(altitude[k]) if altitude is not None else np.nan})
            top = float(sep[k])
        return sorted(found, key=lambda p: p["sep"])

    def time_inside(self, approaches, limit):
        """Seconds spent closer than limit around each of these approaches."""
        t, sep = self.own["t"], self.own["sep"]
        close = self.flying & (sep < limit)
        rows = np.array([p["row"] for p in approaches], dtype=int)
        times = np.zeros(len(rows))
        near = np.flatnonzero(sep[rows] < limit) if len(rows) else rows
        outside = np.flatnonzero(~close)

        def edge(step):
            # last row inside, going from the approach in one direction
            at = np.searchsorted(outside, rows[near])
            if step > 0:
                j = np.append(outside, self.rows)[at] - 1
            else:
                j = np.append(-1, outside)[at] + 1
            result, other = t[j], j + step
            crosses = (other >= 0) & (other < self.rows)
            crosses[crosses] = self.flying[other[crosses]]

            def beyond(x):
                dr = self.relative(x)[0]
                return np.sqrt((dr * dr).sum(0)) - limit
            result[crosses] = find_root(beyond, t[j[crosses]], t[other[crosses]])
            return result

        times[near] = edge(1) - edge(-1)
        return times

    @cached_property
    def event_list(self):
        """The usual markers of a, plus the closest approach."""
        closest = [(self.approaches[0]["t"], "closest")] if self.approaches else []
        return sorted(self.a.event_list + closest, key=lambda e: e[0])
