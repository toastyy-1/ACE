"""Batches of headless runs: Monte Carlo, sweeps and sensitivity studies."""

import itertools
import json
import math
import re
import shutil
import statistics
import time
import zlib
from concurrent.futures import ThreadPoolExecutor, wait
from functools import partial

import numpy as np

from . import analysis, columns, csvdata, layout, places, runs, setups
from .layout import ApiError, check_name, read_json, run_dir, write_json, write_text

KINDS = {"monte_carlo": "Monte Carlo", "sweep": "Sweep", "sensitivity": "Sensitivity study"}
MAX_SAMPLES = 5000
PREVIEW_ROWS = 50
SAMPLE_LOG_LINES = 2000
VALUE_BYTES = 8        # in the .npy file, the CSV isn't kept
CSV_VALUE_BYTES = 20   # about, in a CSV
LARGE_BATCH = 5e9      # bytes, more than this gets a warning
LOG_EVERY = 10.0       # seconds between progress lines
NAMED = 4              # results listed in a warning
IMU_SEED = "imu.seed"
SAMPLE_HIT = re.compile(r"_(\d{4}) hit ")  # in a line of the sim that flew all samples

# ---------------------------------------------------------------------------
# parameters
# ---------------------------------------------------------------------------


def key_pattern(path):
    """A path with * for its list positions, so it can be looked up in LIMITS."""
    return re.sub(r"\.\d+(?=\.|$)", ".*", path)


def read_limits():
    """{key pattern: its entry in config_keys.json}, for types and limits."""
    schema = read_json(layout.DEFINITIONS / "config_keys.json", {})
    prefixes = {"sim": "sim.", "imu": "imu.", "rocket": "rocket.rockets.*.", "stage": "rocket.rockets.*.stage.*."}
    limits = {}
    sections = [*prefixes.items(), *(("place", f"{prefixes['rocket']}start_{relative_to}.") for relative_to in places.FRAMES)]
    for section, prefix in sections:
        for key in (key for group in schema.get(section, []) for key in group["keys"]):
            limits[prefix + key["key"] + (".*" if key["type"] == "vector" else "")] = key
    for scale in ("thrust_scale", "burn_time_scale"):
        limits[prefixes["stage"] + scale] = {"key": scale, "above": 0}
    return limits


LIMITS = read_limits()


def is_number(value):
    return isinstance(value, (int, float)) and not isinstance(value, bool) and math.isfinite(value)


def tidy(path, value):
    """A value as it goes into the YAML: whole for integer keys, else without float noise."""
    if LIMITS.get(key_pattern(path), {}).get("type") == "integer":
        return round(value)
    return float(f"{value:.12g}")


def out_of_limits(path, value):
    """What is wrong with a value, or None."""
    limit = LIMITS.get(key_pattern(path), {})
    if "above" in limit and value <= limit["above"]:
        return f"at or below {limit['above']}"
    if "min" in limit and value < limit["min"]:
        return f"below {limit['min']}"
    if "max" in limit and value > limit["max"]:
        return f"above {limit['max']}"
    return None


# ---------------------------------------------------------------------------
# samples
# ---------------------------------------------------------------------------
def spread_of(variation, nominal):
    """The spread in the parameter's own unit."""
    spread = abs(variation["spread"])
    return abs(nominal) * spread / 100 if variation.get("relative") else spread


def monte_carlo(definition, variations, nominals):
    count, seed = definition["samples"], definition["seed"]
    columns = {}
    for variation in variations:
        path = variation["path"]
        # each path has its own generator, so adding one leaves the values of the others alone
        rng = np.random.default_rng([seed, zlib.crc32(path.encode())])
        unit = rng.random(count)
        if definition.get("sampling") == "latin_hypercube":
            unit = (rng.permutation(count) + unit) / count
        spread = spread_of(variation, nominals[path])
        if variation.get("distribution", "normal") == "uniform":
            offsets = 2 * unit - 1
        else:
            normal = statistics.NormalDist()
            offsets = [normal.inv_cdf(u) for u in np.clip(unit, 1e-12, 1 - 1e-12)]
        columns[path] = [tidy(path, nominals[path] + spread * float(o)) for o in offsets]
    if definition.get("vary_imu_seed"):
        rng = np.random.default_rng([seed, zlib.crc32(IMU_SEED.encode())])
        columns[IMU_SEED] = [int(n) for n in rng.integers(1, 2**31 - 1, count)]
    return [dict(zip(columns, row)) for row in zip(*columns.values())] if columns else [{} for _ in range(count)]


def sweep_values(variation):
    if "values" in variation:
        values = variation["values"]
    else:
        values = np.linspace(variation["from"], variation["to"], variation["count"]).tolist()
    return list(dict.fromkeys(tidy(variation["path"], v) for v in values))


def sweep(definition, variations, nominals):
    paths = [v["path"] for v in variations]
    return [dict(zip(paths, combination)) for combination in itertools.product(*map(sweep_values, variations))]


def sensitivity(definition, variations, nominals):
    nominal = {v["path"]: tidy(v["path"], nominals[v["path"]]) for v in variations}
    samples = [nominal]
    for variation in variations:
        path = variation["path"]
        spread = spread_of(variation, nominals[path])
        samples += [{**nominal, path: tidy(path, nominals[path] + sign * spread)} for sign in (-1, 1)]
    return samples


GENERATORS = {"monte_carlo": monte_carlo, "sweep": sweep, "sensitivity": sensitivity}


def place_samples(definition, config, samples):
    """Puts every sample of a Monte Carlo on its own point of the shape. A sweep flies all of its samples from every point."""
    placement, alone = definition["placement"], definition["kind"] == "monte_carlo"
    found = places.generate(placement, config, len(samples) if alone else placement["count"], definition.get("seed", 1))
    points = [{path: tidy(path, float(v)) for path, v in zip(found, row)} for row in zip(*found.values())]
    return [{**point, **sample} for point, sample in zip(points, samples)] if alone else [{**p, **s} for p in points for s in samples]


# ---------------------------------------------------------------------------
# checks
# ---------------------------------------------------------------------------
def check_variation(kind, variation, name):
    """What is missing in one variation, as a list of texts."""
    if kind != "sweep":
        if not is_number(variation.get("spread")):
            return [f"{name}: enter a spread"]
        if variation.get("distribution", "normal") not in ("normal", "uniform"):
            return [f"{name}: the distribution has to be normal or uniform"]
        return []
    if "values" in variation:
        values = variation["values"]
        if not isinstance(values, list) or not values or not all(map(is_number, values)):
            return [f"{name}: enter a list of numbers"]
        return []
    if not is_number(variation.get("from")) or not is_number(variation.get("to")):
        return [f"{name}: enter the range to sweep"]
    if not isinstance(variation.get("count"), int) or not 1 <= variation["count"] <= MAX_SAMPLES:
        return [f"{name}: the number of steps has to be from 1 to {MAX_SAMPLES}"]
    return []


def check_placement(definition, config):
    """What is wrong with the start positions, as texts."""
    placement = definition.get("placement")
    if placement is None:
        return []
    if definition["kind"] == "sensitivity":
        return ["A sensitivity study can't spread the start positions"]
    problems = places.check(placement, config)
    if definition["kind"] == "sweep" and not problems and (type(placement.get("count")) is not int or not 1 <= placement["count"] <= MAX_SAMPLES):
        problems.append(f"The number of start positions has to be from 1 to {MAX_SAMPLES}")
    return problems


def sample_count(definition, variations):
    if definition["kind"] == "monte_carlo":
        return definition["samples"]
    if definition["kind"] == "sweep":
        return math.prod(len(sweep_values(v)) for v in variations) * (definition.get("placement") or {}).get("count", 1)
    return 1 + 2 * len(variations)


def check_results(names):
    """What is wrong with the results to keep. None keeps them all."""
    if names is None:
        return []
    if not columns.is_list(names):
        return ["The results have to be a list of names"]
    if not names:
        return ["Choose at least one result to keep"]
    wrong = [n for n in names if n != analysis.LANDING and n not in analysis.definitions().metrics]
    return [f"There is no result called {', '.join(wrong)}"] if wrong else []


def kept_results(definition, config, defs):
    """What the batch keeps of its flights, as analysis.choose_results gives it. None if it keeps the flights."""
    if not definition.get("results_only"):
        return None
    return analysis.choose_results(defs, definition.get("results"), len(config["rocket"].get("rockets") or []) < 2)


def result_columns(kept, defs):
    """The CSV columns the kept results need."""
    return sorted({"t"}.union(*map(defs.needs, analysis.result_texts(kept))))


def check(definition, known, config):
    """What keeps a batch from starting, as texts. `known` is {path: parameter}."""
    kind = definition.get("kind")
    if kind not in KINDS:
        return [f"the kind has to be one of {', '.join(KINDS)}"]
    problems = []
    max_time, interval = definition.get("max_time"), definition.get("export_interval", 1.0)
    if not is_number(max_time) or max_time <= 0:
        problems.append("Set a stop time above 0, otherwise the samples never end")
    if not is_number(interval) or interval < 0:
        problems.append("The export interval can't be negative")
    names = definition.get("export_columns")
    if names is not None and not columns.is_list(names):
        problems.append("The columns have to be a list of names")
    elif names and (wrong := columns.unknown(names)):
        problems.append(f"The sim has no column {', '.join(wrong)}")
    if definition.get("results_only"):
        problems += check_results(definition.get("results"))
    if kind == "monte_carlo":
        if not isinstance(definition.get("samples"), int) or definition["samples"] < 1:
            problems.append("Set the number of samples")
        if not isinstance(definition.get("seed"), int) or definition["seed"] < 0:
            problems.append("The seed has to be a whole number from 0")
        if definition.get("sampling", "random") not in ("random", "latin_hypercube"):
            problems.append("The sampling has to be random or latin_hypercube")
    if not isinstance(definition.get("workers", 1), int) or definition.get("workers", 1) < 1:
        problems.append("At least 1 sample has to run at a time")

    placement, wrong_places = definition.get("placement"), check_placement(definition, config)
    problems += wrong_places
    placed = places.taken(places.generate(placement, config, 1)) if placement and not wrong_places else ()
    variations = definition.get("variations")
    if not isinstance(variations, list) or not all(isinstance(v, dict) for v in variations):
        return [*problems, "The variations have to be a list"]
    if not variations and not placement and not (kind == "monte_carlo" and definition.get("vary_imu_seed")):
        problems.append("Add at least one parameter to vary")
    seen = {IMU_SEED: "the IMU seed option"} if kind == "monte_carlo" and definition.get("vary_imu_seed") else {}
    for variation in variations:
        path = variation.get("path")
        if path not in known:
            problems.append(f"{path} is not a number in this setup" if path else "Choose a parameter for every variation")
            continue
        name = known[path]["label"]
        if path in placed:
            problems.append(f"{name} is set by the start positions")
        if path in seen:
            problems.append(f"{name} is varied by {seen[path]}" if path == IMU_SEED and seen[path] else f"{name} is in the list twice")
        seen[path] = None
        problems += check_variation(kind, variation, name)
    if not problems and (count := sample_count(definition, variations)) > MAX_SAMPLES:
        problems.append(f"{count} samples are too many, {MAX_SAMPLES} is the limit")
    return problems


def find_warnings(definition, samples, config, known):
    """What looks wrong but can still run, as texts."""
    warnings = []
    for variation in definition["variations"]:
        path = variation["path"]
        name, values = known[path]["label"], [s[path] for s in samples]
        if len(samples) > 1 and min(values) == max(values):
            zero = variation.get("relative") and known[path]["value"] == 0
            warnings.append(f"{name} is 0, so a spread in percent does nothing" if zero else f"{name} is the same in every sample")
        bad = [reason for v in values if (reason := out_of_limits(path, v))]
        if bad:
            warnings.append(f"{name} is {bad[0]} in {len(bad)} of {len(samples)} samples")
    defs = analysis.definitions()
    kept = kept_results(definition, config, defs)
    names = result_columns(kept, defs) if kept else definition.get("export_columns")
    rockets = [r for r in config["rocket"].get("rockets") or [] if isinstance(r, dict)]
    step = max(definition.get("export_interval", 1.0), config["sim"].get("time_step") or 0.01)
    exported = [columns.exported(r, names) for r in rockets]
    size = definition["max_time"] / step * (CSV_VALUE_BYTES if kept else VALUE_BYTES) * sum(map(len, exported)) * len(samples)
    if kept:
        if size > LARGE_BATCH:
            warnings.append(f"This can write up to {size / 1e9:.0f} GB and delete it again. A longer export interval or fewer results make it smaller")
        return warnings
    if size > LARGE_BATCH:
        warnings.append(f"This can write up to {size / 1e9:.0f} GB. A longer export interval or fewer columns make it smaller")
    if empty := empty_results(rockets, exported):
        more = f" and {len(empty) - NAMED} more" if len(empty) > NAMED else ""
        warnings.append(f"Without the columns they need, these results stay empty: {', '.join(empty[:NAMED])}{more}")
    return warnings


def empty_results(rockets, exported):
    """Names of the metrics that can't be computed for some rocket, because it doesn't export a column they need."""
    defs = analysis.definitions()
    needs = {name: defs.needs(m["expr"]) for name, m in defs.metrics.items() if len(rockets) > 1 or not defs.uses_pairs(m["expr"])}
    return [name for name, need in needs.items() if any(need & columns.available(r) - have for r, have in zip(rockets, exported))]


def plan(setup, definition):
    """Everything about a batch before it runs. Preview and start both use this, so they agree."""
    if not isinstance(definition, dict):
        raise ApiError("the definition has to be an object")
    config = setups.load_config(check_name(setup))
    known = {p["path"]: p for p in setups.parameters(setup)}
    known.setdefault(IMU_SEED, {"path": IMU_SEED, "label": "IMU random seed", "unit": "", "value": 94058})
    problems = check(definition, known, config)
    if not problems and (kept := kept_results(definition, config, analysis.definitions())) and not analysis.result_texts(kept):
        problems.append("These results need two rockets")
    samples, warnings, columns = [], [], []
    if not problems:
        nominals = {v["path"]: known[v["path"]]["value"] for v in definition["variations"]}
        samples = GENERATORS[definition["kind"]](definition, definition["variations"], nominals)
        if definition.get("placement"):
            samples = place_samples(definition, config, samples)
        warnings = find_warnings(definition, samples, config, known)
        columns = [{"path": p, "label": known[p]["label"], "unit": known[p].get("unit") or ""} for p in samples[0]]
    return {"config": config, "columns": columns, "samples": samples, "problems": problems, "warnings": warnings}


# ---------------------------------------------------------------------------
# running
# ---------------------------------------------------------------------------
def fixed_values(definition, config, export_columns):
    """What every sample has in common, on top of the setup."""
    values = {"sim.step_delay": 0, "sim.max_time": definition["max_time"]}
    for i in range(len(config["rocket"].get("rockets") or [])):
        values[f"rocket.rockets.{i}.track_data"] = True
        values[f"rocket.rockets.{i}.export_interval"] = definition.get("export_interval", 1.0)
        if export_columns:
            values[f"rocket.rockets.{i}.export_columns"] = export_columns
    return values


def start(setup, definition, label="", together=False):
    """Starts a batch in the background and returns its record. With together all samples fly in one sim with a window."""
    planned = plan(setup, definition)
    problems = planned["problems"]
    if together and (shared := [c["label"] for c in planned["columns"] if not c["path"].startswith("rocket.")]):
        problems = [f"Rockets that fly together share these, so they can't vary: {', '.join(shared)}"]
    if problems:
        raise ApiError(". ".join(problems))
    defs, export_columns = analysis.definitions(), definition.get("export_columns")
    kept = kept_results(definition, planned["config"], defs)
    if kept:  # the sim only writes what they need, which saves most of the time
        export_columns = result_columns(kept, defs)
    fixed = fixed_values(definition, planned["config"], export_columns)
    if together:
        del fixed["sim.step_delay"]  # it sets how fast the window plays
    run, config = runs.create("batch", setup, "raylib" if together else "headless", fixed, label or definition.get("name") or "")
    run.update(request={"setup": setup, "definition": definition, "together": together})
    samples = [{"id": f"{n:04}", "values": values, "state": "queued", "exit_code": None, "message": ""}
               for n, values in enumerate(planned["samples"], 1)]
    run.update(progress={"done": 0, "total": len(samples)})
    batch = Batch(run, definition, samples, config, kept, defs)
    batch.save()
    runs.in_background(run, batch.work)
    return dict(run.record)


class Batch:
    """A batch that is running."""

    def __init__(self, run, definition, samples, config, kept, defs):
        self.run, self.definition, self.samples, self.config = run, definition, samples, config
        self.kept, self.defs = kept, defs
        self.texts = analysis.result_texts(kept) if kept else []
        self.reader = analysis.Batch(run.id, run.record, {"definition": definition, "kept": kept})
        self.done = 0
        self.changed = False  # batch.json is behind

    def save(self):
        self.changed = False
        write_text(self.run.folder / "batch.json", json.dumps({"definition": self.definition, "kept": self.kept, "samples": self.samples}, ensure_ascii=False))

    def count(self, *states):
        return sum(s["state"] in states for s in self.samples)

    def copy_programs(self):
        """Gives the batch its own program and controllers, so a build in the meantime can't change them halfway."""
        program = self.run.folder / runs.PROGRAMS[self.run.record["program"]]
        shutil.copy2(layout.ROOT / program.name, program)
        libraries = self.run.folder / "build"
        libraries.unlink()  # the link to the repo's build/
        for setup in setups.controllers_needed(self.config, self.run.record["setup"]):
            target = libraries / "controllers" / setup
            target.mkdir(parents=True)
            for library in (layout.BUILD / "controllers" / setup).glob("*.so"):
                shutil.copy2(library, target)
        libraries.mkdir(exist_ok=True)
        return program

    def new_flight(self, sample):
        """The folder and Run of one sample."""
        run = self.run
        folder = run.folder / sample["id"]
        folder.mkdir()
        # from the batch's own copy, so later edits of the setup don't reach it
        setup = run.record["setup"]
        setups.snapshot(setup, folder / "config" / setup, sample["values"], source_dir=run.folder / "config" / setup)
        runs.link_repo(folder, run.folder / "build")
        record = {**run.record, "id": f"{run.id}/{sample['id']}", "kind": "sample", "label": "", "state": "queued", "started": time.time()}
        record.pop("progress")
        return runs.Run(folder, record, SAMPLE_LOG_LINES)

    def fly_sample(self, program, sample):
        """Runs one sample from start to end."""
        run = self.run
        if run.stopping.is_set():
            return
        flight = self.new_flight(sample)
        if run.stopping.is_set():
            flight.stopping.set()  # stopped between the first check and now
        sample["state"] = "running"
        self.changed = True
        runs.fly(flight, program, flight.folder)
        self.land(sample, flight)

    def fly_together(self, program):
        """Flies all samples in one sim. Returns what sorts one sample's part of it into its own folder."""
        run, setup = self.run, self.run.record["setup"]
        folder = run.folder / "together"
        setups.snapshot(setup, folder / "config" / setup, {}, source_dir=run.folder / "config" / setup, samples=[s["values"] for s in self.samples])
        runs.link_repo(folder, run.folder / "build", window=True)
        for sample in self.samples:
            sample["state"] = "running"
        self.save()
        code = run.execute([program, setup], folder, "sim", terminal=True)
        events = {}
        for text in run.log.find("sim", "event"):
            if found := SAMPLE_HIT.search(text):
                events.setdefault(found[1], []).append(text.replace(f"_{found[1]} ", " "))
        return partial(self.sort_sample, folder / "data", code, events)

    def sort_sample(self, data, code, events, sample):
        """Gives a sample its files and events, as if it had flown alone."""
        if code is None:
            return  # stopped before the sim started
        flight, end = self.new_flight(sample), f"_{sample['id']}.csv"
        for file in data.glob(f"*{end}"):
            file.rename(flight.folder / "data" / f"{file.name.removesuffix(end)}.csv")
        flight.log.add("sim", *events.get(sample["id"], []))
        # what flew before a stop is as good as with the window closed
        ok = code == 0 or self.run.stopping.is_set()
        flight.finish("done" if ok else "failed", runs.exit_message(flight.log if ok else self.run.log, 0 if ok else code), code)
        self.land(sample, flight)

    def land(self, sample, flight):
        """Takes over how a flight ended, and keeps what the batch wants of it."""
        ended = {key: flight.record[key] for key in ("state", "exit_code", "message")}
        if ended["state"] == "done":
            try:
                self.store(sample, flight.folder / "data")
            except csvdata.Stopped:
                ended["state"] = "stopped"
        sample.update(ended)

    def check(self):
        """Lets a stop interrupt the work on a finished flight."""
        if self.run.stopping.is_set():
            raise csvdata.Stopped

    def store(self, sample, folder):
        """Keeps the results or the whole flight. If the results can't be computed the flight stays. Raises Stopped without results."""
        if self.kept:
            try:
                return analysis.keep_results(self.reader, sample, self.defs, self.texts, self.run.record["rockets"], self.check)
            except csvdata.Stopped:
                raise
            except Exception as e:
                self.run.log.add("launcher", f"kept the flight data of sample {sample['id']}: {e}")
        self.pack(folder)

    def pack(self, folder):
        """The .npy files hold the same numbers as the CSVs in a third of the space."""
        for file in folder.glob("*.csv"):
            try:
                csvdata.pack(file, self.check)
            except csvdata.Stopped:
                return  # the CSVs hold the same flight
            except OSError as e:
                self.run.log.add("launcher", f"kept {file.relative_to(self.run.folder)}: {e.strerror}")

    def try_sample(self, fly, sample):
        try:
            fly(sample)
        except Exception as e:
            sample.update(state="failed", message=f"{type(e).__name__}: {e}")
        if sample["state"] == "failed":
            self.run.log.add("launcher", f"sample {sample['id']} failed: {sample['message']}")
        if sample["state"] in ("done", "failed"):
            with self.run.lock:
                self.done += 1
                self.run.update(save=False, progress={"done": self.done, "total": len(self.samples)})
        self.changed = True

    def watch(self, flights, started):
        """Saves the progress once a second until every sample is over."""
        next_line = started + LOG_EVERY
        while wait(flights, timeout=1.0).not_done:
            if self.changed:
                self.save()
                self.run.update()
            if time.monotonic() > next_line and not self.run.stopping.is_set():
                rate = self.done / (time.monotonic() - started)
                left = f", about {(len(self.samples) - self.done) / rate:.0f} s left" if rate else ""
                self.run.log.add("launcher", f"{self.done} of {len(self.samples)} done, {self.count('failed')} failed{left}")
                next_line = time.monotonic() + LOG_EVERY

    def fly_all(self):
        """Builds once, then flies the samples `workers` at a time. Returns the batch's (state, message)."""
        run, total, workers = self.run, len(self.samples), self.definition.get("workers", 1)
        if failure := runs.prepare(run, run.record["program"], self.config):
            return failure
        program = self.copy_programs()
        run.update(state="running")
        together = run.record["request"]["together"]
        run.log.add("launcher", f"flying {total} samples, {'together' if together else f'{workers} at a time'}")
        started = time.monotonic()
        fly = self.fly_together(program) if together else partial(self.fly_sample, program)
        with ThreadPoolExecutor(workers) as pool:
            self.watch([pool.submit(self.try_sample, fly, sample) for sample in self.samples], started)
        failed = self.count("failed")
        message = f"{failed} of {total} samples failed" if failed else ""
        if run.stopping.is_set():
            run.log.add("launcher", f"stopped after {self.done} of {total} samples")
            return "stopped", message
        run.log.add("launcher", f"finished {total} samples in {time.monotonic() - started:.1f} s, {failed} failed")
        return "failed" if failed == total else "done", message

    def work(self, run):
        state, message = "failed", ""
        try:
            state, message = self.fly_all()
        except Exception as e:
            message = f"{type(e).__name__}: {e}"
            run.log.add("launcher", f"failed: {message}")
        for sample in self.samples:
            if sample["state"] in runs.ACTIVE_STATES:
                sample["state"] = "stopped"
        self.save()
        run.finish(state, message)


# ---------------------------------------------------------------------------
# requests
# ---------------------------------------------------------------------------
def definitions_file(setup):
    folder = layout.CONFIG / check_name(setup)
    if not (folder / "rocket.yaml").exists():
        raise ApiError(f"no setup {setup}", 404)
    return folder / "batches.json"


def get_definitions(request):
    return read_json(definitions_file(request.params["name"]), [])


def post_definitions(request):
    setup, definitions = request.params["name"], request.body.get("definitions")
    path = definitions_file(setup)
    if setup in layout.READONLY_SETUPS:
        raise ApiError(f"{setup} is read only, make a copy to save batches", 403)
    if not isinstance(definitions, list) or not all(isinstance(d, dict) for d in definitions):
        raise ApiError("definitions has to be a list")
    write_json(path, definitions)
    return definitions


def post_preview(request):
    planned = plan(request.body.get("setup"), request.body.get("definition"))
    return {"count": len(planned["samples"]), "samples": planned["samples"][:PREVIEW_ROWS],
            **{key: planned[key] for key in ("columns", "problems", "warnings")}}


def post_batch(request):
    body = request.body
    return start(body.get("setup"), body.get("definition"), body.get("label") or "", bool(body.get("together")))


def get_samples(request):
    batch = read_json(run_dir(request.params["id"]) / "batch.json")
    if batch is None:
        raise ApiError(f"{request.params['id']} is not a batch", 404)
    return batch["samples"]


ROUTES = [
    ("GET", "/api/setups/{name}/batches", get_definitions),
    ("POST", "/api/setups/{name}/batches", post_definitions),
    ("POST", "/api/batches/preview", post_preview),
    ("POST", "/api/batches", post_batch),
    ("GET", "/api/batches/{id}/samples", get_samples),
]
