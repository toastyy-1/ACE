"""Setups: the folders in config/. Reads, checks, writes and copies them."""

import copy
import hashlib
import math
import re
import shutil
import threading
import time
from pathlib import Path

from . import columns, layout, places, vehicle
from .checks import (controller_names, curve_files, curve_of, default_ephemeris, facts_of, find_problems, get, parse_curve, read_curve,
                     read_text, rocket_name, rockets_of, schema, section_keys, sections, stage_list)
from .layout import ApiError, check_name, write_text
from .yamledit import Document, dump, is_number, same

FILES = ("sim", "rocket", "imu")
CURVES = "thrust_curves"
SCALES = ("thrust_scale", "burn_time_scale")
MAX_SOURCES = 32  # every batch has a frozen folder of its own
NOT_VARIED = {"id", "collision_group", "step_delay", "max_time", "export_interval"}

_lock = threading.RLock()
_sources = {}  # {folder: (file times, Source)}


# reading


class Source:
    """The files of a setup as they are on disk. Shared between threads, so never change one."""

    def __init__(self, folder):
        self.folder = folder
        self.docs, self.errors, self.data = {}, {}, {}
        texts = []
        for name in FILES:
            self.data[name] = {}
            try:
                text = read_text(folder / f"{name}.yaml")
                texts.append(text)
                if text is None:
                    continue
                self.docs[name] = doc = Document(text)
                if isinstance(doc.data, dict):
                    self.data[name] = doc.data
                elif doc.data is not None:
                    raise ValueError("has to be a list of keys and values")
            except ValueError as e:
                self.errors[name] = f"{name}.yaml, {e}"
        if not isinstance(self.data["rocket"].get("rockets"), list):
            self.data["rocket"] = {**self.data["rocket"], "rockets": []}
        self.version = hashlib.sha1(repr(texts).encode()).hexdigest()
        self.curves = {f"{CURVES}/{p.name}": read_curve(p) for p in sorted((folder / CURVES).glob("*.csv"))}


def setup_dir(name):
    folder = layout.CONFIG / check_name(name)
    if not (folder / "rocket.yaml").is_file():
        raise ApiError(f"no setup {name}, it needs a rocket.yaml in config/{name}", 404)
    return folder


def load(name):
    """The setup's Source."""
    return load_folder(setup_dir(name))


def load_folder(folder):
    """The Source of any folder with a config, read again only when a file changed."""
    files = [folder / f"{f}.yaml" for f in FILES] + sorted((folder / CURVES).glob("*.csv"))
    stamp = [(str(p), s.st_mtime_ns, s.st_size) for p in files if p.exists() and (s := p.stat())]
    with _lock:
        if folder not in _sources or _sources[folder][0] != stamp:
            _sources[folder] = stamp, Source(folder)
        _sources[folder] = _sources.pop(folder)  # the last used one goes to the end
        while len(_sources) > MAX_SOURCES:
            del _sources[next(iter(_sources))]
        return _sources[folder][1]


def valid(source):
    if source.errors:
        raise ApiError(f"config/{source.folder.name}/" + "; ".join(source.errors.values()))
    return source


def load_config(name):
    """The setup's config, {"sim", "rocket", "imu"}."""
    return copy.deepcopy(valid(load(name)).data)


def read_config(folder):
    """The config in any folder, such as the one a run was started with."""
    return load_folder(Path(folder)).data


def writable_dir(name):
    folder = setup_dir(name)
    if name in layout.READONLY_SETUPS:
        raise ApiError(f"{name} is read only, copy it to make changes", 403)
    return folder


def setup_names():
    """Own setups first, then the read only ones."""
    names = [p.name for p in layout.CONFIG.iterdir() if (p / "rocket.yaml").is_file() and layout.NAME.fullmatch(p.name)]
    return sorted(names, key=lambda n: (n in layout.READONLY_SETUPS, n.lower()))


def curve_entry(file, curve):
    return {"file": file, "points": curve[0], "problem": curve[1]}


# changing


def clean_config(config, source):
    """The config the page sent, without pseudo keys. A file it left out stays as it is."""
    if not isinstance(config, dict) or not all(isinstance(config.get(f, {}), dict) for f in FILES):
        raise ApiError("the config needs sim, rocket and imu")
    return {f: without_pseudo(config[f]) if f in config else source.data[f] for f in FILES}


def without_pseudo(value):
    if isinstance(value, dict):
        return {k: without_pseudo(v) for k, v in value.items() if not k.startswith("_")}
    return [without_pseudo(v) for v in value] if isinstance(value, list) else value


def empty_paths(value, path):
    """Paths of every null. The page sends one for a box that doesn't hold a number."""
    if isinstance(value, float) and not math.isfinite(value):
        return [path]  # reaches the page as null too
    items = value.items() if isinstance(value, dict) else enumerate(value) if isinstance(value, list) else ()
    return [path] * (value is None) + [p for k, v in items for p in empty_paths(v, f"{path}.{k}")]


def save(name, config, version):
    folder = writable_dir(name)
    with _lock:
        source = load(name)
        if version != source.version:
            raise ApiError(f"the files of {name} were changed by something else, open it again first", 409)
        config = clean_config(config, source)
        before = empty_paths(source.data, "")
        if empty := [p for p in empty_paths(config, "") if p not in before]:
            raise ApiError(f"{empty[0].strip('.')} needs a number")
        texts = {}
        for file in FILES:
            if same(config[file], source.data[file]):
                continue
            if file in source.errors:
                raise ApiError(f"fix {source.errors[file]} in a text editor first")
            try:
                texts[file] = source.docs[file].edit(config[file]) if file in source.docs else dump(config[file])
            except ValueError as e:
                raise ApiError(f"{file}.yaml: {e}") from None
        for file, text in texts.items():
            write_text(folder / f"{file}.yaml", text)
        _sources.pop(folder, None)


def copy_setup(name, to, copy_controllers=False):
    """Copies a setup. Its controllers are shared with the original unless they are copied too."""
    folder, target = setup_dir(name), layout.CONFIG / check_name(to)
    source = valid(load(name))
    config = copy.deepcopy(source.data)
    if target.exists() or target.is_symlink():
        raise ApiError(f"config/{to} already exists", 409)
    if not copy_controllers:
        for rocket in rockets_of(config):
            if isinstance(rocket, dict) and isinstance(rocket.get("fc"), str) and rocket["fc"] and "/" not in rocket["fc"]:
                rocket["fc"] = f"build/controllers/{name}/{rocket['fc']}.so"
    (target / CURVES).mkdir(parents=True)
    try:
        for file, doc in source.docs.items():
            write_text(target / f"{file}.yaml", doc.edit(config[file]))
        for file in [*source.curves, *curve_files(config)]:
            if inside(file) and (folder / file).is_file():
                (target / file).parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(folder / file, target / file)
        if (folder / "batches.json").is_file():
            shutil.copyfile(folder / "batches.json", target / "batches.json")
        if copy_controllers and (folder / "controllers").is_dir():
            shutil.copytree(folder / "controllers", target / "controllers")
    except (OSError, ValueError) as e:
        shutil.rmtree(target, ignore_errors=True)
        raise ApiError(f"could not copy {name}: {e}") from None


def inside(file):
    """True for a path that stays in the setup's folder."""
    return not Path(file).is_absolute() and ".." not in Path(file).parts


def delete_setup(name):
    folder = writable_dir(name)
    if folder.is_symlink():
        raise ApiError(f"config/{name} is a link to another folder, remove it by hand", 403)
    layout.TRASH.mkdir(parents=True, exist_ok=True)
    target = layout.TRASH / f"{name}-{time.strftime('%Y%m%d-%H%M%S')}"
    while target.exists():
        target = target.with_name(target.name + "-1")
    shutil.move(folder, target)
    _sources.pop(folder, None)


def save_curve(name, file, text):
    folder = writable_dir(name)
    file = check_name(str(file or "").removeprefix(f"{CURVES}/").removesuffix(".csv"))
    if not isinstance(text, str):
        raise ApiError("the curve needs text")
    curve = parse_curve(text)
    if curve[1]:
        raise ApiError(f"the curve {curve[1]}" if curve[1].startswith("has") else curve[1])
    path = folder / CURVES / f"{file}.csv"
    path.parent.mkdir(exist_ok=True)
    write_text(path, text if text.endswith("\n") else text + "\n")
    return curve_entry(f"{CURVES}/{file}.csv", curve)


# batches and runs


def parameters(name):
    """Every number a batch can vary."""
    config, found = valid(load(name)).data, []
    for section, path, who, item in sections(config):
        if not isinstance(item, dict):
            continue
        for key, applies, group in section_keys(section, facts_of(item)):
            if not applies or key["key"] in NOT_VARIED or key["type"] not in ("number", "integer", "vector"):
                continue
            if group.get("optional") and group["optional"] not in item:
                continue
            value = get(item, key["key"], key.get("default"))
            owner = who or (f"IMU, {group['group'].lower()}" if section == "imu" else "")
            entry = {"group": owner or "Simulation", "unit": key.get("unit", "")}
            label = f"{owner}: {key['label']}" if owner else key["label"]
            if is_number(value):
                found.append({"path": f"{path}.{key['key']}", "label": label, **entry, "value": value})
            elif isinstance(value, list) and len(value) == key.get("size"):
                found += [{"path": f"{path}.{key['key']}.{i}", "label": f"{label} {part}", **entry, "value": v}
                          for i, (part, v) in enumerate(zip(key["parts"], value)) if is_number(v)]
        if section == "stage" and item.get("thrust_curve"):
            for scale, label in zip(SCALES, ("Thrust scale", "Burn time scale")):
                found.append({"path": f"{path}.{scale}", "label": f"{who}: {label}", "group": who, "unit": "", "value": 1.0})
        if section == "rocket":
            found += places.parameters(path, who, item, config["sim"])
    return found


def set_value(config, path, value):
    """Changes the value at a path of the config, None removes it."""
    value = value.item() if hasattr(value, "item") else value
    *parents, last = path.split(".")
    node = config
    try:
        for i, part in enumerate(parents):
            if isinstance(node, dict) and node.get(part) is None:
                if value is None:
                    return
                node[part] = default_list(".".join(parents[:i + 1])) if last.isdigit() and i == len(parents) - 1 else {}
            node = node[int(part)] if isinstance(node, list) else node[part]
        if isinstance(node, list):
            if value is None:
                del node[int(last)]
            else:
                node[int(last)] = value
        elif value is None:
            node.pop(last, None)
        else:
            node[last] = value
    except (KeyError, IndexError, ValueError, TypeError, AttributeError):
        raise ApiError(f"there is no {path} in this setup") from None


def default_list(path):
    """Default of a vector key, for changing one part of it."""
    section = path.split(".")[0] if not path.startswith("rocket.") else "stage" if ".stage." in path else "rocket"
    key = next((k for k, _, _ in section_keys(section, {}) if path.endswith(f".{k['key']}")), {})
    return list(key.get("default", [0.0] * key.get("size", 0)))


def merge_samples(config, samples):
    """The rockets of every sample in one list. Only rockets of the same sample can hit each other."""
    rockets, groups = [], {}
    for n, values in enumerate(samples, 1):
        own = copy.deepcopy(config)
        for path, value in values.items():
            set_value(own, path, value)
        for i, rocket in enumerate(rockets_of(own)):
            rocket["name"] = f"{rocket_name(rocket, i)}_{n:04}"
            if rocket.get("target_vehicle"):
                rocket["target_vehicle"] = f"{rocket['target_vehicle']}_{n:04}"
            rocket["collision_group"] = groups.setdefault((n, rocket.get("collision_group", 0)), len(groups))
            rockets.append(rocket)
    return rockets


def snapshot(name, dest_dir, values, source_dir=None, samples=None):
    """Writes the setup to dest_dir with {path: value} applied and returns that config.

    source_dir is a folder to read instead of config/<name>, such as a batch's frozen copy.
    samples is a list of more {path: value}, whose rockets then all fly in this one config.
    """
    source = valid(load_folder(Path(source_dir)) if source_dir else load(name))
    config = copy.deepcopy(source.data)
    dest = Path(dest_dir)
    (dest / CURVES).mkdir(parents=True, exist_ok=True)
    for path, value in values.items():
        set_value(config, path, value)
    if samples:
        config["rocket"]["rockets"] = merge_samples(config, samples)

    used, copied = curve_files(config), set()
    for i, rocket in enumerate(rockets_of(config)):
        if isinstance(rocket, dict):
            places.apply(rocket, config["sim"])
        if isinstance(rocket, dict) and isinstance(rocket.get("fc"), str) and "/" in rocket["fc"]:
            rocket["fc"] = from_run_folder(rocket["fc"])
        if isinstance(rocket, dict) and rocket.get("export_columns") and columns.is_list(rocket["export_columns"]):
            rocket["export_columns"] = columns.for_rocket(rocket["export_columns"], rocket)
        for j, stage in enumerate(stage_list(rocket)):
            if not isinstance(stage, dict):
                continue
            thrust, burn_time = (stage.pop(s, 1) for s in SCALES)
            file = stage.get("thrust_curve")
            if not isinstance(file, str) or not file:
                continue
            points, problem = curve_of(source.folder, file, source.curves)
            if thrust == 1 and burn_time == 1 and inside(file):
                if file not in copied and (source.folder / file).is_file():
                    (dest / file).parent.mkdir(parents=True, exist_ok=True)
                    shutil.copyfile(source.folder / file, dest / file)
                copied.add(file)
                continue
            if problem:
                raise ApiError(f"{rocket_name(rocket, i)}, stage {j + 1}: thrust curve {file} {problem}")
            if not (thrust >= 0 and burn_time > 0):
                raise ApiError(f"{rocket_name(rocket, i)}, stage {j + 1}: the thrust scale can't be negative and the burn time scale has to be above 0")
            rows = [f"{t * burn_time!r},{f * thrust!r}\n" for t, f in points]
            own = f"{CURVES}/rocket{i + 1}_stage{j + 1}.csv"
            while own in used:
                own = own.replace(".csv", "_scaled.csv")
            stage["thrust_curve"] = own
            (dest / own).write_text("time_s,thrust_N\n" + "".join(rows), encoding="utf-8")

    ephemeris = config["sim"].get("ephemeris")
    if isinstance(ephemeris, str) and ephemeris != default_ephemeris():
        config["sim"]["ephemeris"] = from_run_folder(ephemeris)
    for file in FILES:
        if file in source.docs or config[file]:
            try:
                text = source.docs[file].edit(config[file]) if file in source.docs else dump(config[file])
            except ValueError:
                text = dump(config[file])
            with open(dest / f"{file}.yaml", "w", encoding="utf-8", newline="") as f:
                f.write(text)
    return config


def from_run_folder(file):
    """A run folder only links to build/ and src/, so the sim needs the full path of other files."""
    return file if Path(file).is_absolute() or Path(file).parts[:1] in (("build",), ("src",)) else str(layout.ROOT / file)


def controllers_needed(config, name):
    """Names of the setups whose controllers this config flies with."""
    needed = set()
    for rocket in rockets_of(config):
        fc = rocket.get("fc") if isinstance(rocket, dict) else None
        if not isinstance(fc, str) or not fc:
            continue
        built = re.match(r"(?:\./)?build/controllers/([^/]+)/", fc)
        if built or "/" not in fc:
            needed.add(built[1] if built else name)
    return needed


# requests


def describe(name):
    """A Setup for the page."""
    source = load(name)
    problems = [{"level": "error", "path": f, "text": f"{text}. The sim can't read this file"} for f, text in source.errors.items()]
    extra = [f for f in curve_files(source.data) if f not in source.curves]
    curves = {**source.curves, **{f: read_curve(source.folder / f) for f in extra}}
    own = [{"value": c, "label": c, "setup": name} for c in controller_names(name)]
    others = [{"value": f"build/controllers/{s}/{c}.so", "label": f"{c} (from {s})", "setup": s}
              for s in setup_names() if s != name for c in controller_names(s)]
    return {
        "name": name, "readonly": name in layout.READONLY_SETUPS, "version": source.version, "config": source.data,
        "problems": problems + [p for p in find_problems(source.data, name, source.curves) if p["path"].split(".")[0] not in source.errors],
        "curves": [curve_entry(f, c) for f, c in curves.items()], "controllers": own + others,
    }


def list_setups():
    found = []
    for name in setup_names():
        source, folder = load(name), layout.CONFIG / name
        times = [p.stat().st_mtime for p in (folder / f"{f}.yaml" for f in FILES) if p.exists()]
        rockets = [rocket_name(r, i) for i, r in enumerate(rockets_of(source.data)) if isinstance(r, dict)]
        found.append({"name": name, "readonly": name in layout.READONLY_SETUPS, "rockets": rockets, "modified": max(times)})
    return found


def check(name, config):
    """Problems and vehicles of unsaved edits."""
    source = load(name)
    config = clean_config(config, source)
    curves = {f: curve_of(source.folder, f, source.curves) for f in curve_files(config)}
    points = {f: found for f, (found, problem) in curves.items() if not problem}  # the sim drops a bad curve too
    return {"problems": find_problems(config, name, source.curves),
            "starts": [places.describe(r, config["sim"]) for r in rockets_of(config)],
            "vehicles": [vehicle.describe(r, points, rocket_name(r, i) if isinstance(r, dict) else "") for i, r in enumerate(rockets_of(config))]}


def _save(request):
    save(request.params["name"], request.body.get("config"), request.body.get("version"))
    return describe(request.params["name"])


def _copy(request):
    to = request.body.get("to")
    copy_setup(request.params["name"], to, bool(request.body.get("copy_controllers")))
    return describe(to)


def _delete(request):
    delete_setup(request.params["name"])
    return {}


ROUTES = [
    ("GET", "/api/schema", lambda r: schema()),
    ("GET", "/api/setups", lambda r: list_setups()),
    ("GET", "/api/setups/{name}", lambda r: describe(r.params["name"])),
    ("POST", "/api/setups/{name}", _save),
    ("POST", "/api/setups/{name}/copy", _copy),
    ("POST", "/api/setups/{name}/delete", _delete),
    ("POST", "/api/setups/{name}/curve", lambda r: save_curve(r.params["name"], r.body.get("file"), r.body.get("text"))),
    ("POST", "/api/check", lambda r: check(r.body.get("setup"), r.body.get("config"))),
    ("GET", "/api/setups/{name}/parameters", lambda r: parameters(r.params["name"])),
]
