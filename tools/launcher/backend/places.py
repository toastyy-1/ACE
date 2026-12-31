"""Where rockets start: latitude, longitude, altitude, speed, heading and climb angle to and from the ECI state the
sim reads, and shapes that spread the starts of a batch over the Earth.

The sim's ground is a sphere, and ECI and ECEF line up at t = 0. Angles are in degrees, headings clockwise from north.
A frame is a quaternion (w first) that turns x to up and z to forward, like a rocket's attitude with its nose forward.
"""

import math

import numpy as np

from .checks import facts_of, rocket_name, rockets_of, section_keys
from .layout import ApiError
from .yamledit import is_number

EARTH_RADIUS = 6378137.0    # m
EARTH_RATE = 7.292115e-5    # rad/s
SPACE = 100e3               # m, from here up a start keeps its inertial speed unless told otherwise
STILL = 0.1                 # m/s, slower is at rest. A velocity typed in with one decimal is off by this much
GOLDEN = 180 * (3 - math.sqrt(5))  # deg, spreads points evenly over a disc
FRAMES = {"over_ground": "over ground", "inertial": "inertial"}  # what speed and heading are relative to
SIZES = {"ring": ["radius_km"], "disc": ["radius_km"], "random": ["radius_km"], "grid": ["width_km", "height_km"],
         "line": ["length_km"], "globe": []}
SIZE_NAMES = {"radius_km": "radius", "width_km": "width", "height_km": "height", "length_km": "length"}
HEADINGS = {"same": 0, "inward": 180, "outward": 0, "around": 90}  # all but the first are from the way out of the center
X, Y, Z = np.eye(3)

# ---- turning ----


def turn(axis, angle):
    """Quaternions that turn about an axis by these degrees."""
    half = np.radians(np.asarray(angle, float))[..., None] / 2
    return np.concatenate([np.cos(half), np.sin(half) * axis], -1)


def join(*turns):
    """The product of quaternions, the last turns first."""
    a, *rest = turns
    for b in rest:
        w, v, w2, v2 = a[..., :1], a[..., 1:], b[..., :1], b[..., 1:]
        a = np.concatenate([w * w2 - (v * v2).sum(-1, keepdims=True), w * v2 + w2 * v + np.cross(v, v2)], -1)
    return a


def back(q):
    return q * [1, -1, -1, -1]


def turned(q, v):
    w, u = q[..., :1], q[..., 1:]
    return v + 2 * np.cross(u, np.cross(u, v) + w * v)


def frame(lat, lon, heading=0.0, climb=0.0):
    return join(turn(Z, lon), turn(Y, np.negative(lat)), turn(X, np.negative(heading)), turn(Y, climb))


def direction_of(v, lat, lon):
    """(heading, climb angle) of vectors at a place. Straight up or down has a heading of 0."""
    up, east, north = (turned(frame(lat, lon), axis) for axis in (X, Y, Z))
    e, n, u = ((v * axis).sum(-1) for axis in (east, north, up))
    level = np.hypot(e, n)
    return np.where(level > 1e-9 * np.linalg.norm(v, axis=-1), np.degrees(np.arctan2(e, n)) % 360, 0.0), np.degrees(np.arctan2(u, level))


def lat_lon(v):
    x, y, z = np.moveaxis(v, -1, 0)
    return np.degrees(np.arctan2(z, np.hypot(x, y))), np.degrees(np.arctan2(y, x))


# ---- one rocket ----


def vector(rocket, key, size=3):
    value = rocket.get(key)
    return np.array(value, float) if isinstance(value, list) and len(value) == size and all(map(is_number, value)) else None


def attitude(rocket):
    """Body to ECI. Without one the sim starts with no turn at all."""
    q = vector(rocket, "initial_attitude_q", 4)
    return q / np.linalg.norm(q) if q is not None and q.any() else np.array([1.0, 0.0, 0.0, 0.0])


def earth(sim):
    """(radius, how fast the ground turns) of the Earth in these sim settings."""
    radius = sim.get("earth_radius")
    return radius if is_number(radius) and radius > 0 else EARTH_RADIUS, 0.0 if sim.get("earth_rotation") is False else EARTH_RATE


def read(rocket, sim, relative_to):
    """The start of a rocket with an ECI state, None if its vectors are incomplete.

    `nose` is where it points: "forward" along the velocity, "up", or "own" for anything else.
    A rocket at rest moves where its nose points as soon as it gets a speed.
    """
    r, v, q = vector(rocket, "eci_position_m"), vector(rocket, "eci_velocity_m_s"), attitude(rocket)
    if r is None or v is None or not r.any():
        return None
    radius, rate = earth(sim)
    if relative_to == "over_ground":
        v = v - np.cross(rate * Z, r)
    (lat, lon), speed = lat_lon(r), float(np.linalg.norm(v))
    nose = turned(q, Z)
    if speed < STILL:
        speed, v = 0.0, nose
    heading, climb = direction_of(v, lat, lon)
    ways = {"forward": turned(frame(lat, lon, heading, climb), Z), "up": turned(frame(lat, lon), X)}
    points = next((name for name, way in ways.items() if nose @ way > 1 - 1e-7), "own")
    return {"lat": float(lat), "lon": float(lon), "altitude": float(np.linalg.norm(r)) - radius, "speed": speed,
            "heading": float(heading), "climb": float(climb), "nose": points}


def move(rocket, sim, relative_to, changes):
    """Writes a new ECI state with these parts of the start changed. The attitude keeps its angle to the velocity."""
    old = read(rocket, sim, relative_to)
    if old is None:
        raise ApiError(f"{rocket.get('name', 'the rocket')} needs a position and velocity to be placed")
    if wrong := [k for k in changes if k not in old]:
        raise ApiError(f"a start has no {wrong[0]}")
    new = {**old, **changes}
    if not all(is_number(v) and math.isfinite(v) for k, v in new.items() if k != "nose"):
        raise ApiError("the start needs numbers")
    level, way = (frame(new["lat"], new["lon"], *angles) for angles in ((new["heading"],), (new["heading"], new["climb"])))
    radius, rate = earth(sim)
    r = (radius + new["altitude"]) * turned(level, X)
    v = new["speed"] * turned(way, Z)
    if relative_to == "over_ground":
        v = v + np.cross(rate * Z, r)
    if changes.get("nose") == "forward":
        q = way
    elif changes.get("nose") == "up":
        q = frame(new["lat"], new["lon"], new["heading"], 90.0)
    else:
        q = join(way, back(frame(old["lat"], old["lon"], old["heading"], old["climb"])), attitude(rocket))
    for key, value, digits in (("eci_position_m", r, 6), ("eci_velocity_m_s", v, 9), ("initial_attitude_q", q, 12)):
        rocket[key] = [round(float(x), digits) + 0.0 for x in value]


def apply(rocket, sim):
    """Turns the pseudo keys start_over_ground and start_inertial of a rocket into its ECI state."""
    for relative_to in FRAMES:
        if changes := rocket.pop(f"start_{relative_to}", None):
            if facts_of(rocket)["start"] != "eci":
                raise ApiError(f"{rocket.get('name', 'the rocket')} doesn't start at a position and velocity")
            move(rocket, sim, relative_to, changes)


def describe(rocket, sim):
    """The start relative to both frames for the page, None if there is no ECI state."""
    if not isinstance(rocket, dict) or facts_of(rocket)["start"] != "eci":
        return None
    starts = {relative_to: read(rocket, sim, relative_to) for relative_to in FRAMES}
    return starts if starts["inertial"] else None


def parameters(path, who, rocket, sim):
    """What a batch can vary about the start, like setups.parameters."""
    starts = describe(rocket, sim) or {}
    return [{"path": f"{path}.start_{relative_to}.{key['key']}", "label": f"{who}, start {FRAMES[relative_to]}: {key['label']}",
             "group": f"{who}, start {FRAMES[relative_to]}", "unit": key["unit"], "value": start[key["key"]]}
            for relative_to, start in starts.items() for key, _, _ in section_keys("place", {})]


# ---- shapes ----


def grid_columns(count, ratio):
    """How many columns give the most square cells with few empty ones. ratio is width to height."""
    columns = np.arange(1, count + 1)
    rows = np.ceil(count / columns)
    return int(columns[np.argmin(2 * (rows * columns / count - 1) + np.abs(np.log(columns / rows / ratio)))])


def spread(placement, count, seed, radius):
    """(bearing, angle from the center) of every point, in degrees."""
    shape, i = placement["shape"], np.arange(count)
    size = [placement[key] * 1e3 / radius for key in SIZES[shape]]
    tilt = placement.get("turn") or 0
    if shape == "ring":
        return tilt + 360 * i / count, np.full(count, np.degrees(size[0]))
    if shape in ("disc", "globe", "random"):
        rng = np.random.default_rng([seed, 1])
        share, bearing = (rng.random(count), 360 * rng.random(count)) if shape == "random" else ((i + 0.5) / count, GOLDEN * i)
        edge = min(size[0], math.pi) if size else math.pi
        return bearing, 2 * np.degrees(np.arcsin(np.sqrt(share) * math.sin(edge / 2)))  # the same area for every point
    if shape == "line":
        x, y = np.zeros(count), (i / max(count - 1, 1) - 0.5 * (count > 1)) * size[0]
    else:
        columns = min(placement.get("columns") or grid_columns(count, size[0] / size[1]), count)
        rows = math.ceil(count / columns)
        x = (i % columns / max(columns - 1, 1) - 0.5 * (columns > 1)) * size[0]
        y = (0.5 * (rows > 1) - i // columns / max(rows - 1, 1)) * size[1]
    return tilt + np.degrees(np.arctan2(x, y)), np.degrees(np.hypot(x, y))


def chosen(placement, config):
    """Indices of the rockets that are placed, the first one goes to the points."""
    rocket = placement.get("rocket")
    return range(len(rockets_of(config))) if rocket is None else [rocket]


def start_of(rocket, sim, relative_to="over_ground"):
    """A rocket's place, None if it has none. A launch site has no altitude."""
    start = facts_of(rocket)["start"] if isinstance(rocket, dict) else None
    if start == "ground":
        place = {"lat": rocket.get("origin_lat", 0.0), "lon": rocket.get("origin_lon", 0.0), "altitude": None, "heading": 0.0}
        return place if is_number(place["lat"]) and is_number(place["lon"]) else None
    return read(rocket, sim, relative_to) if start == "eci" else None


def orbit_place(rocket):
    """[lat, lon, heading] of a rocket on its orbit, None if the elements are wrong."""
    e, i, raan, periapsis, anomaly = (rocket.get(k, 0.0) for k in ("eccentricity", "inclination_deg", "raan_deg", "arg_periapsis_deg", "true_anomaly_deg"))
    if not all(map(is_number, (e, i, raan, periapsis, anomaly))):
        return None
    plane, nu = join(turn(Z, raan), turn(X, i), turn(Z, periapsis)), math.radians(anomaly)
    r, v = turned(plane, np.array([math.cos(nu), math.sin(nu), 0.0])), turned(plane, np.array([-math.sin(nu), e + math.cos(nu), 0.0]))
    lat, lon = lat_lon(r)
    return [lat, lon, direction_of(v, lat, lon)[0]]


def on_map(config, relative_to="over_ground"):
    """[{index, name, place: [lat, lon, heading]}] of the rockets. One without a readable start isn't in it."""
    found = []
    for i, rocket in enumerate(rockets_of(config)):
        if not isinstance(rocket, dict):
            continue
        if facts_of(rocket)["start"] == "orbit":
            place = orbit_place(rocket)
        else:
            start = start_of(rocket, config["sim"], relative_to)
            place = start and [start["lat"], start["lon"], None if start["altitude"] is None else start["heading"]]
        if place:
            found.append({"index": i, "name": rocket_name(rocket, i), "place": place})
    return found


def others(placement, config, relative_to):
    """The rockets a placement leaves where they are, for the map."""
    placed = chosen(placement, config)
    return [entry for entry in on_map(config, relative_to) if entry["index"] not in placed]


def check(placement, config):
    """What is wrong with a placement, as texts."""
    if not isinstance(placement, dict) or placement.get("shape") not in SIZES:
        return ["The start positions need a shape"]
    problems, rockets, rocket = [], rockets_of(config), placement.get("rocket")
    for key in SIZES[placement["shape"]]:
        if not is_number(placement.get(key)) or not 0 < placement[key] < math.inf:
            problems.append(f"Start positions: enter a {SIZE_NAMES[key]} above 0")
    for key, name, low, high in (("lat", "latitude", -90, 90), ("lon", "longitude", -180, 180), ("altitude", "altitude", 0, math.inf), ("turn", "direction", -360, 360)):
        if (value := placement.get(key)) is not None and not (is_number(value) and low <= value <= high and math.isfinite(value)):
            problems.append(f"Start positions: the {name} has to be {'0 or more' if high == math.inf else f'from {low} to {high}'}")
    if (columns := placement.get("columns")) is not None and (type(columns) is not int or columns < 1):
        problems.append("Start positions: the number of columns has to be 1 or more")
    if placement.get("heading", "same") not in HEADINGS or placement.get("frame", "inertial") not in FRAMES:
        problems.append("Start positions: unknown heading or speed")
    if rocket is not None and (type(rocket) is not int or not 0 <= rocket < len(rockets)):
        return [*problems, "Start positions: choose a rocket"]
    for i in chosen(placement, config):
        if start_of(rockets[i], config["sim"]) is None:
            rocket = rockets[i] if isinstance(rockets[i], dict) else {}
            orbit = facts_of(rocket)["start"] == "orbit"
            problems.append(f"{rocket_name(rocket, i)} {'starts in an orbit' if orbit else 'has no complete start'}. Give it a position and velocity to place it")
    return problems


def frame_of(placement, config):
    """What the speed is relative to: as chosen, else over ground in the air and inertial in space."""
    first = next(iter(chosen(placement, config)), None)
    start = start_of(rockets_of(config)[first], config["sim"]) if first is not None else None
    altitude = placement.get("altitude") if is_number(placement.get("altitude")) else (start or {}).get("altitude")
    return placement.get("frame") or ("inertial" if (altitude or 0) >= SPACE else "over_ground")


def generate(placement, config, count, seed=1):
    """{path: a value per sample} that puts the rockets on the shape. Several rockets move as one formation."""
    rockets, sim, relative_to = rockets_of(config), config["sim"], frame_of(placement, config)
    starts = {i: start_of(rockets[i], sim, relative_to) for i in chosen(placement, config)}
    first = next(iter(starts.values()))
    center = [first[key] if placement.get(key) is None else placement[key] for key in ("lat", "lon")]
    flies, mode = first["altitude"] is not None, placement.get("heading", "same")

    bearing, angle = spread(placement, count, seed, earth(sim)[0])
    points = join(frame(*center, bearing), turn(Y, -angle))
    lat, lon = lat_lon(turned(points, X))
    heading = np.full(count, first["heading"])
    if flies and mode != "same":
        out = direction_of(turned(points, Z), lat, lon)[0]
        heading = np.where(angle > 1e-9, (out + HEADINGS[mode]) % 360, heading)
    shift = join(frame(lat, lon, heading), back(frame(first["lat"], first["lon"], first["heading"])))

    found = {}
    for i, start in starts.items():
        moved = join(shift, frame(start["lat"], start["lon"], start["heading"]))
        lat, lon = lat_lon(turned(moved, X))
        path = f"rocket.rockets.{i}"
        if start["altitude"] is None:
            found |= {f"{path}.origin_lat": lat, f"{path}.origin_lon": lon}
            continue
        path = f"{path}.start_{relative_to}"
        found |= {f"{path}.lat": lat, f"{path}.lon": lon}
        if flies and placement.get("altitude") is not None:
            found[f"{path}.altitude"] = np.full(count, start["altitude"] + placement["altitude"] - first["altitude"])
        if len(starts) > 1 or mode != "same":
            found[f"{path}.heading"] = direction_of(turned(moved, Z), lat, lon)[0]
    return found


def taken(paths):
    """Every parameter that would fight with these placed ones."""
    out = set(paths)
    for path in paths:
        rocket, _, key = path.rpartition(".")
        if ".start_" in path:
            rocket = rocket.rpartition(".")[0]
            out |= {f"{rocket}.start_{relative_to}.{key}" for relative_to in FRAMES} | {f"{rocket}.eci_position_m.{i}" for i in range(3)}
    return out


# ---- requests ----


def post_start(request):
    """The ECI state of a rocket after a change to its start."""
    body = request.body
    try:
        rocket, sim = rockets_of(body["config"])[body["rocket"]], body["config"].get("sim", {})
        relative_to, changes = body["relative_to"], dict(body["changes"])
    except (KeyError, IndexError, TypeError, ValueError):
        raise ApiError("there is no such rocket") from None
    if relative_to not in FRAMES:
        raise ApiError(f"nothing is relative to {relative_to}")
    move(rocket, sim, relative_to, changes)
    return {key: rocket[key] for key in ("eci_position_m", "eci_velocity_m_s", "initial_attitude_q")}


def post_starts(request):
    """Where every rocket starts, for the map of a single run."""
    config = {"sim": {}, **(request.body.get("config") or {})}
    rockets = rockets_of(config)
    return [{**entry, "start": facts_of(rockets[entry["index"]])["start"], "starts": describe(rockets[entry["index"]], config["sim"])} for entry in on_map(config)]


def post_places(request):
    """Where a placement puts the rockets, for the map."""
    placement, config = request.body.get("placement"), {"sim": {}, **(request.body.get("config") or {})}
    count, seed = request.body.get("count"), request.body.get("seed")
    problems = check(placement, config)
    rockets, answer = rockets_of(config), {"problems": problems, "start": None, "relative_to": None, "rockets": [], "others": [], "taken": []}
    if isinstance(placement, dict) and (placement.get("rocket") is None or placement["rocket"] in range(len(rockets))) and rockets:
        first, relative_to = next(iter(chosen(placement, config))), frame_of(placement, config)
        answer |= {"start": start_of(rockets[first], config["sim"]), "relative_to": relative_to, "others": others(placement, config, relative_to)}
    if problems or type(count) is not int or not 1 <= count <= 5000 or not rockets:
        return answer
    found = generate(placement, config, count, seed if type(seed) is int and seed >= 0 else 1)
    for i in chosen(placement, config):
        own = {path.rpartition(".")[2]: values for path, values in found.items() if path.startswith(f"rocket.rockets.{i}.")}
        start = start_of(rockets[i], config["sim"], answer["relative_to"])
        heading = own.get("heading", np.full(count, start["heading"])) if start["altitude"] is not None else np.full(count, np.nan)
        places = np.column_stack([own.get("lat", own.get("origin_lat")), own.get("lon", own.get("origin_lon")), heading])
        answer["rockets"].append({"index": i, "name": rocket_name(rockets[i], i), "places": places.round(9)})
    return {**answer, "taken": sorted(taken(found))}


ROUTES = [
    ("POST", "/api/start", post_start),
    ("POST", "/api/starts", post_starts),
    ("POST", "/api/places", post_places),
]
