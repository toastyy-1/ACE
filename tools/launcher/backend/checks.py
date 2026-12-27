"""Checks a config the way the sim reads it: config_keys.json for single values, functions here for the rest."""

import functools
import math
import os
import re

from . import layout, vehicle
from .layout import read_json
from .yamledit import is_number

STARTS = {"ground": None, "orbit": "start_in_orbit", "eci": "start_in_eci"}
NUMBER = r"[-+]?(?:\d+\.?\d*|\.\d+)(?:[eE][-+]?\d+)?"
CURVE_ROW = re.compile(rf"\s*({NUMBER})\s*,\s*({NUMBER})\s*")
MAX_INT = 2**31 - 1     # the sim reads whole numbers as int
MAX_NAME = 64           # FC_MAX_NAME in fc_api.h


# keys and parts of a config


@functools.cache
def schema():
    return read_json(layout.DEFINITIONS / "config_keys.json")


def get(data, key, fallback=None):
    """Value of a dotted key like geometry.radius."""
    for part in key.split("."):
        if not isinstance(data, dict) or part not in data:
            return fallback
        data = data[part]
    return data


def section_keys(section, facts):
    """(key, applies) for all keys of a section of config_keys.json."""
    def applies(item):
        return all(facts.get(k) in (want if isinstance(want, list) else [want]) for k, want in item.get("when", {}).items())
    for group in schema()[section]:
        for key in group["keys"]:
            yield key, applies(group) and applies(key), group


def facts_of(item):
    """What the `when` conditions of config_keys.json compare with."""
    start = next((s for s, flag in STARTS.items() if flag and item.get(flag)), "ground")
    return {"start": start, "shape": get(item, "geometry.shape", "cylinder")}


def sections(config):
    """(section of config_keys.json, path, who, mapping) for every part of a config."""
    yield "sim", "sim", "", config.get("sim", {})
    yield "imu", "imu", "", config.get("imu", {})
    for i, rocket in enumerate(rockets_of(config)):
        if not isinstance(rocket, dict):
            continue
        path, who = f"rocket.rockets.{i}", rocket_name(rocket, i)
        yield "rocket", path, who, rocket
        for j, stage in enumerate(stage_list(rocket)):
            if isinstance(stage, dict):
                yield "stage", f"{path}.stage.{j}", f"{who}, stage {j + 1}", stage


def rocket_name(rocket, i):
    name = rocket.get("name")
    return name if isinstance(name, str) else f"rocket_{i}"  # like the sim


def stage_list(rocket):
    stages = rocket.get("stage") if isinstance(rocket, dict) else None
    return stages if isinstance(stages, list) else []


def curve_files(config):
    """Every curve file the rockets use."""
    files = [s.get("thrust_curve") for r in rockets_of(config) for s in stage_list(r) if isinstance(s, dict)]
    return dict.fromkeys(f for f in files if isinstance(f, str) and f)


def rockets_of(config):
    rockets = config.get("rocket", {}).get("rockets")
    return rockets if isinstance(rockets, list) else []


# thrust curves


def read_text(path):
    """A file's text with its own line breaks, None if there is no such file."""
    try:
        with open(path, encoding="utf-8", newline=None if os.name == "nt" else "") as f:
            return f.read()
    except OSError:
        return None
    except UnicodeDecodeError:
        raise ValueError("is not a UTF-8 text file") from None


def parse_curve(text):
    """Points and problem of a thrust curve, with the rules of the sim's load_thrust_curve."""
    points, header_allowed = [], True
    for number, line in enumerate(text.split("\n"), 1):
        if not line.strip(" \t\r"):
            continue
        row = CURVE_ROW.fullmatch(line)
        if not row and header_allowed:
            header_allowed = False
            continue
        header_allowed = False
        if not row:
            return points, f"line {number} has to be `time, thrust`"
        t, thrust = map(float, row.groups())
        if t < 0 or thrust < 0:
            return points, f"line {number}: time and thrust can't be negative"
        if points and t <= points[-1][0]:
            return points, f"line {number}: time has to increase"
        if not math.isfinite(t + thrust):
            return points, f"line {number}: the number is too large"
        points.append([t, thrust])
    return points, "" if points else "has no data"


def read_curve(path):
    try:
        text = read_text(path)
    except ValueError as e:
        return [], str(e)
    return ([], "can't be opened") if text is None else parse_curve(text)


def curve_of(folder, file, curves):
    """Points and problem of a stage's thrust_curve value."""
    if not isinstance(file, str) or not file:
        return [], "needed"
    return curves[file] if file in curves else read_curve(folder / file)


# checking


def key_problem(key, value):
    """What is wrong with a value, or None. The same limits as problemWith in forms.js."""
    kind = key["type"]
    if kind == "vector":
        ok = isinstance(value, list) and len(value) == key["size"] and all(map(is_number, value))
        return None if ok else f"needs {key['size']} numbers"
    if kind == "bool":
        return None if isinstance(value, bool) else "has to be true or false"
    if kind in ("number", "integer"):
        if not is_number(value):
            return "needs a number"
        if kind == "integer" and (value != value // 1 or abs(value) > MAX_INT):
            return "needs a whole number" if abs(value) <= MAX_INT else "is too large"
        for limit, wrong, text in (("min", value < key.get("min", value), "can't be below"), ("max", value > key.get("max", value), "can't be above"),
                                   ("above", "above" in key and value <= key["above"], "has to be above"),
                                   ("below", "below" in key and value >= key["below"], "has to be below")):
            if wrong:
                return f"{text} {key[limit]}"
        return None
    if not isinstance(value, str):
        return f"has to be text, put quotes around {value}" if is_number(value) or isinstance(value, bool) else "has to be text"
    if kind == "choice" and value not in key["options"]:
        return "has to be " + " or ".join(key["options"])
    if "pattern" in key and not re.fullmatch(key["pattern"], value):
        return "can only have letters, digits, - _ and ." if key["key"] == "name" else f"has the wrong format. {key.get('help', '')}".strip()
    return None


def check_keys(section, path, item, add):
    """Values the sim rejects or can't read, and keys it doesn't know."""
    known = {k["key"] for k, _, _ in section_keys(section, {})}
    known |= {"stage", *filter(None, STARTS.values())} if section == "rocket" else set()
    parents = {k.split(".")[0] for k in known if "." in k}
    for name, value in item.items():
        if name in parents and isinstance(value, dict):
            for sub in value:
                if f"{name}.{sub}" not in known:
                    add("warn", f"{path}.{name}.{sub}", f"{name}.{sub} is not a key the sim knows, so it is ignored")
        elif name in parents:
            add("error", f"{path}.{name}", f"{name} has to be a group of keys")
        elif name not in known and not name.startswith("_"):
            add("warn", f"{path}.{name}", f"{name} is not a key the sim knows, so it is ignored")
    for flag in filter(None, STARTS.values()):
        if section == "rocket" and not isinstance(item.get(flag, False), bool):
            add("error", f"{path}.{flag}", f"{flag} has to be true or false")

    for key, applies, group in section_keys(section, facts_of(item)):
        if key["key"].startswith("_") or not applies or group.get("optional") and group["optional"] not in item:
            continue
        value = get(item, key["key"], key.get("default"))
        if value is None and get(item, key["key"], "missing") == "missing":
            problem = "needed" if key.get("required") else None
        else:
            problem = "needed" if key.get("required") and value == "" else key_problem(key, value)
        if problem:
            add("error", f"{path}.{key['key']}", f"{key['label']}: {problem}")


def check_start(path, rocket, add):
    start = facts_of(rocket)["start"]
    if rocket.get("start_in_orbit") and rocket.get("start_in_eci"):
        add("error", f"{path}.start_in_eci", "Start from: start_in_orbit and start_in_eci can't both be true")
    unused = [k for k in ("initial_attitude_q", "initial_body_rates_rad_s") if k in rocket]
    if start == "ground" and unused:
        add("warn", f"{path}.{unused[0]}", f"{' and '.join(unused)} only work when starting in orbit or at an ECI state. "
                                           "The sim prints an error and ignores them")
    if rocket.get("start_in_eci"):
        for key, label in (("eci_position_m", "Position (ECI)"), ("eci_velocity_m_s", "Velocity (ECI)")):
            if key not in rocket:
                add("error", f"{path}.{key}", f"{label}: needed to start at an ECI state")
    for key, label, applies in (("eci_position_m", "Position (ECI)", rocket.get("start_in_eci")), ("initial_attitude_q", "Attitude", start != "ground")):
        value = rocket.get(key)
        if applies and isinstance(value, list) and value and all(v == 0 for v in value):
            add("error", f"{path}.{key}", f"{label}: can't be all zeros")


def controller_names(name):
    try:
        return sorted(p.name for p in (layout.CONFIG / name / "controllers").iterdir() if p.is_dir() and not p.name.startswith("."))
    except OSError:
        return []


def check_controller(path, fc, name, add):
    if not isinstance(fc, str) or not fc:
        return
    built = re.fullmatch(r"(?:\./)?build/controllers/([^/]+)/([^/]+)\.so", fc)
    if built:
        ok = built[2] in controller_names(built[1]) or (layout.ROOT / fc).exists()
        text = f"there is no controller {built[2]} in config/{built[1]}/controllers"
    elif "/" in fc:
        ok, text = (layout.ROOT / fc).exists(), f"there is no file {fc}"
    else:
        ok, text = fc in controller_names(name), f"there is no folder {fc} in config/{name}/controllers"
    if not ok:
        add("error", f"{path}.fc", f"Flight controller: {text}")


def check_rocket(path, rocket, names, name, add):
    check_start(path, rocket, add)
    check_controller(path, rocket.get("fc"), name, add)
    inertia = rocket.get("inertia_kg_m2")
    if isinstance(inertia, list) and len(inertia) == 6 and all(map(is_number, inertia)) and min(inertia[:3]) <= 0:
        add("error", f"{path}.inertia_kg_m2", "Fixed inertia: Ixx, Iyy and Izz have to be above 0")
    target = rocket.get("target_vehicle")
    if isinstance(target, str) and target:
        i = int(path.rsplit(".", 1)[1])
        if target == names[i] or target not in names or len(target.encode()) >= MAX_NAME:
            add("error", f"{path}.target_vehicle", f"Target vehicle: {target} has to be the name of another rocket, under {MAX_NAME} characters")

    stages = stage_list(rocket)
    if not stages:
        add("error", f"{path}.stage", "needs at least one stage")
    elif all(isinstance(s, dict) for s in stages):
        left = [rocket.get("nosecone_mass", 0), stages[-1].get("dry_mass", 0), get(stages[-1], "fins.mass", 0)]
        if all(map(is_number, left)) and sum(left) <= 0:
            add("error", f"{path}.stage.{len(stages) - 1}.dry_mass", "Dry mass: nothing is left once the last stage is empty, so the sim divides by 0")


def check_stage(path, stage, curves, folder, add):
    if stage.get("fins") and facts_of(stage)["shape"] != "cylinder":
        add("warn", f"{path}.fins", "Fins only work on a cylinder. The sim prints an error and ignores them")
    file = stage.get("thrust_curve")
    if isinstance(file, str) and file:
        problem = curve_of(folder, file, curves)[1]
        if problem:
            add("error", f"{path}.thrust_curve", f"Thrust curve: {file} {problem}")
    distance, length = vehicle.dry_com(stage), vehicle.stage_length(stage)
    if distance is not None and length and not -1e-9 <= distance <= length + 1e-9:
        add("warn", f"{path}.com_distance", f"CoM, full: with this fuel CoM the empty stage's CoM is {distance:.2f} m from its tip, outside the stage")


def find_problems(config, name, curves):
    """What the sim will complain about, ignore or trip over, as [{level, path, text}]."""
    problems, folder = [], layout.CONFIG / name

    for section, path, who, item in sections(config):
        def add(level, where, text):
            problems.append({"level": level, "path": where, "text": f"{who}: {text}" if who else text})
        if not isinstance(item, dict):
            add("error", path, f"{path}.yaml has to be keys and values")
            continue
        check_keys(section, path, item, add)
        if section == "rocket":
            names = [rocket_name(r, i) if isinstance(r, dict) else None for i, r in enumerate(rockets_of(config))]
            check_rocket(path, item, names, name, add)
        elif section == "stage":
            check_stage(path, item, curves, folder, add)
    problems += check_together(config)
    return problems


def check_together(config):
    """Problems between rockets, and files the sim settings need."""
    problems, names, pads = [], {}, {}
    def add(level, where, text):
        problems.append({"level": level, "path": where, "text": text})

    rockets = rockets_of(config)
    if not rockets:
        add("error", "rocket.rockets", "Add a rocket, the sim needs at least one")
    for key in config.get("rocket", {}):
        if key != "rockets":
            add("warn", f"rocket.{key}", f"{key} is not a key the sim knows, so it is ignored")
    for i, rocket in enumerate(rockets):
        path = f"rocket.rockets.{i}"
        if not isinstance(rocket, dict):
            add("error", path, f"Rocket {i + 1} has to be keys and values")
            continue
        name = rocket_name(rocket, i)
        if name in names:
            add("error", f"{path}.name", f"Rocket {i + 1}: {name} is already rocket {names[name] + 1}, and both would write data/{name}.csv")
        names.setdefault(name, i)
        pad = (rocket.get("origin_lat", 0), rocket.get("origin_lon", 0))
        if facts_of(rocket)["start"] == "ground" and all(map(is_number, pad)):
            if pad in pads:
                add("warn", f"{path}.origin_lat", f"{name} starts on the same spot as {pads[pad]}, so they collide right away")
            pads.setdefault(pad, name)

    sim = config.get("sim", {})
    file = sim.get("ephemeris")
    if isinstance(file, str) and (sim.get("moon_gravity", True) or sim.get("sun_gravity", True)):
        if file != default_ephemeris() and not (layout.ROOT / file).is_file():  # make downloads the default one
            add("error", "sim.ephemeris", f"Ephemeris file: there is no file {file}, so the sim turns sun and moon gravity off")
    return problems


def default_ephemeris():
    return next(k["default"] for k, _, _ in section_keys("sim", {}) if k["key"] == "ephemeris")
