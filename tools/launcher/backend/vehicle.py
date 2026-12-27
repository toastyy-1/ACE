"""The drawing and the numbers of a rocket. Mass and lengths follow Stage and Rocket::update_mass in the sim.

x is measured from the nose tip aft, y across. The first stage is the booster, so it is at the end.
"""

import math

from .yamledit import is_number

G0 = 9.80665
OUTLINE = 32  # sides of a sphere's outline


def number(data, key, fallback=0.0):
    """A number of the config. fallback also for a missing or unfinished value."""
    value = data.get(key) if isinstance(data, dict) else None
    return float(value) if is_number(value) and math.isfinite(value) else fallback


class Fins:
    """A stage's fins, named like FinSet in rocket.hpp."""

    def __init__(self, fins, length):
        self.N = int(number(fins, "count"))
        self.c_r, self.c_t, self.s = (number(fins, k) for k in ("root_chord", "tip_chord", "span"))
        self.x_t = number(fins, "sweep", self.c_r - self.c_t)
        self.x_f = number(fins, "distance", length - self.c_r)
        self.m = number(fins, "mass")

    def x_cm(self):
        """Center of mass from the stage's tip, half way along the mean aerodynamic chord."""
        c = self.c_r + self.c_t
        y_bar = self.s / 3 * (self.c_r + 2 * self.c_t) / c
        c_bar = 2 / 3 * (c - self.c_r * self.c_t / c)
        return self.x_f + self.x_t * y_bar / self.s + 0.5 * c_bar


class Stage:
    """Numbers of one stage. Distances are from the stage's tip aft."""

    def __init__(self, stage, points=()):
        geometry = stage.get("geometry") if isinstance(stage, dict) else None
        geometry = geometry if isinstance(geometry, dict) else {}
        self.shape = geometry.get("shape", "cylinder")
        self.R = max(0.0, number(geometry, "radius"))
        self.L = 2 * self.R if self.shape == "sphere" else max(0.0, number(stage, "length"))
        self.m_dry, self.m_fuel = number(stage, "dry_mass"), number(stage, "fuel_mass")
        self.com = number(stage, "com_distance")
        self.fuel_com = number(stage, "fuel_com_distance", self.com)
        self.fuel_length = number(stage, "fuel_length")
        self.engine = number(stage, "engine_distance")
        self.points = points
        fins = stage.get("fins") if isinstance(stage, dict) else None
        self.fins = Fins(fins, self.L) if isinstance(fins, dict) and self.shape == "cylinder" else None
        if self.fins and (not 3 <= self.fins.N <= 8 or self.fins.c_r <= 0 or self.fins.s <= 0 or self.fins.c_t < 0 or self.fins.m < 0):
            self.fins = None  # the sim ignores these too

    def dry_com(self):
        """CoM of the empty structure. com_distance is with full tanks."""
        if self.m_dry <= 0:
            return self.com
        return ((self.m_dry + self.m_fuel) * self.com - self.m_fuel * self.fuel_com) / self.m_dry

    def mass(self, full=True):
        return self.m_dry + (self.fins.m if self.fins else 0) + (self.m_fuel if full else 0)

    def moment(self, full=True):
        """Mass times distance from the stage's tip."""
        fins = self.fins.m * self.fins.x_cm() if self.fins else 0
        return self.m_dry * self.dry_com() + fins + (self.m_fuel * self.fuel_com if full else 0)

    def impulse(self):
        return sum((f0 + f1) / 2 * (t1 - t0) for (t0, f0), (t1, f1) in zip(self.points, self.points[1:]))


def dry_com(stage):
    """CoM of a stage's empty structure from its tip, or None if the stage has no mass or CoM yet."""
    s = Stage(stage)
    return s.dry_com() if s.m_dry > 0 and is_number(stage.get("com_distance")) else None


def stage_length(stage):
    return Stage(stage).L


# the drawing


def body_outline(stage, x, R):
    if stage.shape == "cone":
        return [[x, 0], [x + stage.L, R], [x + stage.L, -R]]
    if stage.shape == "sphere":
        angles = [2 * math.pi * i / OUTLINE for i in range(OUTLINE)]
        return [[x + R * (1 - math.cos(a)), R * math.sin(a)] for a in angles]
    return box(x, x + stage.L, R)


def box(x0, x1, R):
    return [[x0, -R], [x0, R], [x1, R], [x1, -R]]


def body_radius(stage, x):
    """Radius of the body at a distance from the stage's tip."""
    if stage.shape == "cone":
        return stage.R * x / stage.L if stage.L else 0
    if stage.shape == "sphere":
        return math.sqrt(max(0, stage.R**2 - (x - stage.R)**2))
    return stage.R


def fuel_outline(stage, x):
    """The full propellant column, kept inside the body."""
    top = max(0, stage.fuel_com - stage.fuel_length / 2)
    bottom = min(stage.L, stage.fuel_com + stage.fuel_length / 2)
    if stage.m_fuel <= 0 or bottom <= top:
        return None
    if stage.shape == "cylinder":
        return box(x + top, x + bottom, 0.85 * stage.R)
    at = [top + (bottom - top) * i / 12 for i in range(13)]
    side = [[x + a, 0.85 * body_radius(stage, a)] for a in at]
    return side + [[a, -r] for a, r in reversed(side)]


def fin_outlines(stage, x):
    """The fins seen from the side with fin 0 at the right, so the others show with their span foreshortened."""
    f, found = stage.fins, []
    for i in range(f.N):
        side = math.cos(2 * math.pi * i / f.N)
        root, tip = stage.R * side, (stage.R + f.s) * side
        if abs(tip) < 1e-9:  # edge on, towards the viewer
            root, tip = -0.01 * stage.R, 0.01 * stage.R
        le = x + f.x_f
        found.append([[le, root], [le + f.x_t, tip], [le + f.x_t + f.c_t, tip], [le + f.c_r, root]])
    return found


def nozzle(stage, x):
    """A bell from the gimbal point aft. Its size is only a symbol, the config has none."""
    throat, exit_radius, length = 0.2 * stage.R, 0.55 * stage.R, 0.9 * stage.R
    x += stage.engine
    return [[x, -throat], [x, throat], [x + length, exit_radius], [x + length, -exit_radius]]


def shapes_of(stages, tips, nose_length):
    """Polygons in drawing order, aft stages first so an engine is hidden by the stage below it."""
    shapes = []
    def add(part, stage, points):
        if points:
            shapes.append({"part": part, "stage": stage, "points": points})

    for i in reversed(range(len(stages))):
        if stages[i].engine and stages[i].R:
            add("engine", i, nozzle(stages[i], tips[i]))
    for i, (stage, x) in enumerate(zip(stages, tips)):
        if not stage.R or not stage.L:
            continue
        fins = fin_outlines(stage, x) if stage.fins else []
        behind, front = [f for f in fins if abs(f[1][1]) > stage.R], [f for f in fins if abs(f[1][1]) <= stage.R]
        for points in behind:
            add("fin", i, points)
        add("body", i, body_outline(stage, x, stage.R))
        add("fuel", i, fuel_outline(stage, x))
        for points in front:
            add("fin", i, points)
    if stages and nose_length > 0 and stages[-1].R:
        add("nose", len(stages) - 1, [[0, 0], [nose_length, stages[-1].R], [nose_length, -stages[-1].R]])
    return shapes


# the numbers


def stats(*rows):
    """[{label, value, unit}], without the ones that couldn't be computed."""
    return [{"label": l, "value": v, "unit": u} for l, v, u in rows if v is not None and math.isfinite(v)]


def ratio(a, b):
    return a / b if a is not None and b else None


def delta_v(impulse, m0, m1, fuel):
    """Tsiolkovsky with the stage's average exhaust velocity."""
    return impulse / fuel * math.log(m0 / m1) if impulse and fuel > 0 and m0 > m1 > 0 else None


def thrust_at_ignition(points):
    """Peak thrust in the first tenth of the burn, since most curves start at 0."""
    end = points[0][0] + 0.1 * (points[-1][0] - points[0][0]) if points else 0
    return max((f for t, f in points if t <= end), default=None)


def stage_stats(stage, payload):
    impulse, points = stage.impulse(), stage.points
    m0 = payload + stage.mass()
    burn_time = points[-1][0] - points[0][0] if points else None
    thrust = thrust_at_ignition(points)
    dv = delta_v(impulse, m0, m0 - stage.m_fuel, stage.m_fuel)
    return dv, ratio(thrust, m0 * G0), stats(
        ("Mass", stage.mass() or None, "kg"),
        ("Propellant fraction", 100 * stage.m_fuel / stage.mass() if stage.mass() > 0 else None, "%"),
        ("Delta v", dv, "m/s"),
        ("Burn time", burn_time, "s"),
        ("Average thrust", ratio(impulse, burn_time), "N"),
        ("Peak thrust", max((f for _, f in points), default=None), "N"),
        ("Specific impulse", ratio(impulse, stage.m_fuel * G0) if points else None, "s"),
        ("Thrust to weight at ignition", ratio(thrust, m0 * G0), ""),
    )


def describe(rocket, curves, name=""):
    """A Vehicle. curves is {file: [[t, F], ...]}. Leaves out what an unfinished config can't give."""
    rocket = rocket if isinstance(rocket, dict) else {}
    entries = rocket.get("stage")
    entries = [e if isinstance(e, dict) else {} for e in entries] if isinstance(entries, list) else []
    stages = [Stage(e, curves.get(e.get("thrust_curve"), []) if isinstance(e.get("thrust_curve"), str) else []) for e in entries]

    nose_length, nose_mass = max(0.0, number(rocket, "nosecone_length")), number(rocket, "nosecone_mass")
    nose_com = number(rocket, "nosecone_com_distance", 2 / 3 * nose_length)
    length = nose_length + sum(s.L for s in stages)
    tips = [nose_length + sum(s.L for s in stages[i + 1:]) for i in range(len(stages))]

    def cm(first=0, full=True):
        """Mass and CoM from the nose. full is about the first stage only, the ones above it always are."""
        parts = [(s.mass(full or i > 0), s.moment(full or i > 0), tip) for i, (s, tip) in enumerate(zip(stages[first:], tips[first:]))]
        mass = nose_mass + sum(m for m, _, _ in parts)
        return mass, (nose_mass * nose_com + sum(q + m * tip for m, q, tip in parts)) / mass if mass > 0 else None

    mass, x_cm = cm()
    _, x_empty = cm(full=False)
    marks = [{"kind": kind, "stage": 0, "x": x, "label": label}
             for kind, x, label in (("cm", x_cm, "CoM at liftoff"), ("cm_empty", x_empty, "CoM at stage 1 burnout")) if x is not None and stages]
    marks += [{"kind": "gimbal", "stage": i, "x": tip + s.engine, "label": f"Gimbal {i + 1}"}
              for i, (s, tip) in enumerate(zip(stages, tips)) if s.engine]

    each = [stage_stats(s, cm(i + 1)[0]) for i, s in enumerate(stages)]
    known = [dv for dv, _, _ in each if dv is not None]
    return {
        "name": name, "length": length, "radius": max((s.R for s in stages), default=0.0),
        "shapes": shapes_of(stages, tips, nose_length), "marks": marks,
        "stats": stats(("Liftoff mass", mass or None, "kg"), ("Length", length or None, "m"),
                       ("Liftoff thrust to weight", each[0][1] if each else None, ""),
                       ("Total ideal delta v", sum(known) if known else None, "m/s"),
                       ("CoM from the nose", x_cm if stages else None, "m")),
        "stages": [{"id": e.get("id", i + 1), "stats": s} for i, (e, (_, _, s)) in enumerate(zip(entries, each))],
    }
