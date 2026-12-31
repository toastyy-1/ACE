import math

import numpy as np

from backend import batch, layout, places, setups
from backend.layout import ApiError
from backend.server import Request
from tests.test_runs import TempRoot

R, W = 6378137.0, 7.292115e-5
ROCKET = "rocket.rockets.0"
GROUND, INERTIAL = f"{ROCKET}.start_over_ground", f"{ROCKET}.start_inertial"


def state(lat, lon, altitude, speed, heading, climb, rate=W):
    """Position and velocity from the textbook formulas, without quaternions."""
    a, b, h, c = np.radians([lat, lon, heading, climb])
    up = np.array([math.cos(a) * math.cos(b), math.cos(a) * math.sin(b), math.sin(a)])
    east, north = np.array([-math.sin(b), math.cos(b), 0]), np.array([-math.sin(a) * math.cos(b), -math.sin(a) * math.sin(b), math.cos(a)])
    r = (R + altitude) * up
    return r, speed * (math.sin(c) * up + math.cos(c) * (math.sin(h) * east + math.cos(h) * north)) + np.cross([0, 0, rate], r)


def nose(q):
    """Body +z in ECI, from the rotation matrix of a w x y z quaternion."""
    w, x, y, z = q
    return np.array([2 * (x * z + w * y), 2 * (y * z - w * x), 1 - 2 * (x * x + y * y)])


def distance(a, b):
    """Meters over the ground between two (lat, lon), like the haversine in plots.json."""
    (lat, lon), (lat2, lon2) = np.radians(a), np.radians(b)
    return 2 * R * math.asin(math.sqrt(math.sin((lat2 - lat) / 2) ** 2 + math.cos(lat) * math.cos(lat2) * math.sin((lon2 - lon) / 2) ** 2))


def eci(*start, name="one", q=True, rate=W):
    r, v = state(*start, rate=rate)
    rocket = {"name": name, "start_in_eci": True, "eci_position_m": r.tolist(), "eci_velocity_m_s": v.tolist()}
    return {**rocket, "initial_attitude_q": places.frame(start[0], start[1], start[4], start[5]).tolist()} if q else rocket


def config(*rockets, **sim):
    return {"sim": sim, "rocket": {"rockets": list(rockets)}, "imu": {}}


class Starts(TempRoot):
    def assertVector(self, a, b, delta=1e-5):
        self.assertLess(np.abs(np.subtract(a, b)).max(), delta, (a, b))

    def test_reads_what_the_formulas_make(self):
        for start in ((48, -5, 3000, 250, 70, 10), (-33.5, 151, 2e4, 900, 271, -40), (0, 180, 0, 5, 0, 0), (89, 12, 4e5, 7600, 135, 0)):
            for relative_to, rate in (("over_ground", W), ("inertial", 0)):
                found = places.read(eci(*start, rate=rate), {}, relative_to)
                self.assertVector([found[k] for k in ("lat", "altitude", "speed", "heading", "climb")], [start[0], *start[2:]])
                self.assertAlmostEqual(math.cos(math.radians(found["lon"] - start[1])), 1)
                self.assertEqual(found["nose"], "forward")

    def test_move_keeps_the_rest_of_the_start(self):
        for relative_to, rate in (("over_ground", W), ("inertial", 0)):
            rocket = eci(48, -5, 3000, 250, 70, 10, rate=rate)
            places.move(rocket, {}, relative_to, {"lat": -20, "lon": 100, "heading": 200})
            r, v = state(-20, 100, 3000, 250, 200, 10, rate=rate)
            self.assertVector(rocket["eci_position_m"], r)
            self.assertVector(rocket["eci_velocity_m_s"], v)
            along = v - np.cross([0, 0, rate], r)
            self.assertVector(nose(rocket["initial_attitude_q"]), along / 250)

    def test_move_keeps_the_angle_of_attack_and_roll(self):
        rocket = eci(10, 20, 3000, 250, 70, 0)
        tilt = places.join(places.turn(places.Y, 4), places.turn(places.Z, 33))
        rocket["initial_attitude_q"] = places.join(places.frame(10, 20, 70, 0), tilt).tolist()
        places.move(rocket, {}, "over_ground", {"lat": 60, "lon": -120, "heading": 10, "climb": 5})
        self.assertVector(places.join(places.back(places.frame(60, -120, 10, 5)), np.array(rocket["initial_attitude_q"])), tilt)

    def test_nose(self):
        rocket, plain = eci(48, -5, 3000, 250, 70, 10, q=False), {**eci(48, -5, 3000, 250, 70, 10), "initial_attitude_q": [1, 0, 0, 0]}
        self.assertEqual(places.read(rocket, {}, "over_ground")["nose"], "own")
        for r in (rocket, plain):
            places.move(r, {}, "over_ground", {"lat": 40})
        self.assertEqual(rocket, plain)  # the sim's default
        places.move(rocket, {}, "over_ground", {"nose": "up"})
        self.assertVector(nose(rocket["initial_attitude_q"]), state(40, -5, 0, 0, 0, 0)[0] / R)
        self.assertEqual(places.read(rocket, {}, "over_ground")["nose"], "up")
        places.move(rocket, {}, "over_ground", {"nose": "forward"})
        self.assertEqual(places.read(rocket, {}, "over_ground")["nose"], "forward")

    def test_at_rest_a_rocket_starts_where_it_points(self):
        rocket = eci(48, -5, 100, 0, 70, 30)
        found = places.read(rocket, {}, "over_ground")
        self.assertVector([found["speed"], found["heading"], found["climb"]], [0, 70, 30])
        places.move(rocket, {}, "over_ground", {"speed": 100})
        self.assertVector(rocket["eci_velocity_m_s"], state(48, -5, 100, 100, 70, 30)[1])

    def test_a_rounded_velocity_is_at_rest(self):
        rocket = {"start_in_eci": True, "eci_position_m": [R, 0.0, 0.0], "eci_velocity_m_s": [0.0, 465.1, 0.0], "initial_attitude_q": [1.0, 0.0, 0.0, 0.0]}
        found = places.read(rocket, {}, "over_ground")  # the example's
        self.assertEqual((found["speed"], found["heading"], found["nose"]), (0, 0, "forward"))

    def test_straight_up(self):
        rocket = eci(48, -5, 100, 50, 0, 90)
        for lat, lon in ((10, 10), (-80, 170), (48, -5)):
            places.move(rocket, {}, "over_ground", {"lat": lat, "lon": lon})
            found = places.read(rocket, {}, "over_ground")
            self.assertVector([found["climb"], found["speed"], found["altitude"]], [90, 50, 100])
            self.assertEqual(found["nose"], "forward")

    def test_planet_settings(self):
        rocket = eci(48, -5, 3000, 250, 70, 10, rate=0)
        self.assertAlmostEqual(places.read(rocket, {"earth_rotation": False}, "over_ground")["speed"], 250, 5)
        self.assertAlmostEqual(places.read(rocket, {"earth_radius": R - 1000}, "over_ground")["altitude"], 4000, 5)

    def test_requests(self):
        rocket, sent = eci(48, -5, 3000, 250, 70, 10), {"relative_to": "over_ground", "rocket": 0}
        answer = places.post_start(Request({}, {}, {"config": config(rocket), "changes": {"lat": 10}, **sent}))
        self.assertVector(answer["eci_position_m"], state(10, -5, 3000, 0, 0, 0)[0])
        for changes in ({"lat": None}, {"lat": "1"}, {"nope": 1}):
            with self.assertRaises(ApiError):
                places.post_start(Request({}, {}, {"config": config(rocket), "changes": changes, **sent}))
        with self.assertRaises(ApiError):
            places.post_start(Request({}, {}, {"config": config(), "changes": {}, **sent}))


class Shapes(TempRoot):
    CENTER = (48.0, -5.0)

    def spots(self, count, rocket=None, **placement):
        """[(lat, lon)] and the headings, if there are any."""
        found = places.generate(placement, config(rocket or eci(*self.CENTER, 3000, 250, 70, 10)), count)
        keys = {path.rpartition(".")[2]: v for path, v in found.items()}
        return list(zip(keys.get("lat", keys.get("origin_lat")), keys.get("lon", keys.get("origin_lon")))), keys

    def test_ring(self):
        spots, keys = self.spots(8, shape="ring", radius_km=500)
        for spot in spots:
            self.assertAlmostEqual(distance(self.CENTER, spot), 5e5, 3)
        gaps = [distance(a, b) for a, b in zip(spots, spots[1:] + spots[:1])]
        self.assertLess(max(gaps) - min(gaps), 0.01)
        self.assertEqual(sorted(keys), ["lat", "lon"])  # altitude, speed and heading stay as they are
        self.assertGreater(spots[0][0], 50)  # the first one is north

    def test_ring_around_a_pole_and_the_date_line(self):
        for center in ((90, 0), (-89.9, 10), (0, 180)):
            spots, _ = self.spots(12, shape="ring", radius_km=300, lat=center[0], lon=center[1])
            for spot in spots:
                self.assertAlmostEqual(distance(center, spot), 3e5, 3)
                self.assertLessEqual(abs(spot[1]), 180)

    def test_headings(self):
        for heading, turn in (("inward", 0), ("outward", 180), ("around", 90)):
            spots, keys = self.spots(6, shape="ring", radius_km=800, heading=heading, lat=10, lon=20)
            for spot, found in zip(spots, keys["heading"]):
                # flying 800 km along the heading, turned back, has to end at the center
                end = places.lat_lon(places.turned(places.join(places.frame(*spot, found + turn), places.turn(places.Y, -math.degrees(8e5 / R))), places.X))
                self.assertLess(distance((10, 20), end), 1)

    def test_filled_shapes(self):
        for shape in ("disc", "random"):
            spots, _ = self.spots(400, shape=shape, radius_km=1000)
            away = [distance(self.CENTER, s) for s in spots]
            self.assertLess(max(away), 1e6)
            self.assertAlmostEqual(sum(d < 5e5 for d in away) / 400, 0.25, delta=0.06)  # by area
        self.assertEqual(spots, self.spots(400, shape="random", radius_km=1000)[0])
        spots, _ = self.spots(400, shape="globe")
        self.assertAlmostEqual(sum(abs(lat) < 30 for lat, _ in spots) / 400, 0.5, delta=0.03)

    def test_grid_and_line(self):
        spots, _ = self.spots(12, shape="grid", width_km=300, height_km=200, lat=0, lon=0)
        lats, lons = ({round(v, 2) for v in side} for side in zip(*spots))
        self.assertEqual((len(lats), len(lons)), (3, 4))
        self.assertAlmostEqual(distance(spots[0], spots[3]), 3e5, delta=200)  # the top edge bends a little on a sphere
        self.assertEqual(places.grid_columns(100, 1), 10)
        self.assertEqual(len(self.spots(7, shape="grid", width_km=1, height_km=1, columns=5)[0]), 7)
        spots, _ = self.spots(5, shape="line", length_km=400, turn=90, lat=0, lon=0)
        self.assertTrue(np.allclose([lat for lat, _ in spots], 0))
        self.assertAlmostEqual(distance(spots[0], spots[-1]), 4e5, 3)
        for shape in ({"shape": "line", "length_km": 5}, {"shape": "grid", "width_km": 5, "height_km": 5}):
            self.assertLess(distance(self.spots(1, **shape)[0][0], self.CENTER), 1e-3)  # one point sits in the middle

    def test_launch_sites(self):
        spots, keys = self.spots(5, {"name": "one", "origin_lat": 10.0}, shape="ring", radius_km=100, altitude=5000, heading="inward")
        self.assertEqual(sorted(keys), ["origin_lat", "origin_lon"])
        self.assertAlmostEqual(distance((10, 0), spots[2]), 1e5, 3)

    def test_formation(self):
        a, b = eci(48, -5, 4e5, 7600, 70, 0, rate=0), eci(48.01, -5.02, 4.01e5, 7601, 71, 0.1, name="two", rate=0)
        apart = np.subtract(b["eci_position_m"], a["eci_position_m"]), np.subtract(b["eci_velocity_m_s"], a["eci_velocity_m_s"])
        both = config(a, b)
        found = places.generate({"shape": "ring", "radius_km": 3000, "heading": "around"}, both, 6)
        self.assertTrue(all(".start_inertial." in path for path in found))  # that high up it is about the inertial speed
        for n in range(6):
            own = config(dict(a), dict(b))
            for path, values in found.items():
                setups.set_value(own, path, float(values[n]))
            for rocket in own["rocket"]["rockets"]:
                places.apply(rocket, {})
            a2, b2 = own["rocket"]["rockets"]
            for key, before in zip(("eci_position_m", "eci_velocity_m_s"), apart):
                now = np.subtract(b2[key], a2[key])
                self.assertAlmostEqual(np.linalg.norm(now), np.linalg.norm(before), 4)
                # and it looks the same from the first rocket
                seen = [places.turned(places.back(np.array(r["initial_attitude_q"])), v) for r, v in ((a, before), (a2, now))]
                self.assertLess(np.abs(seen[0] - seen[1]).max(), 1e-4)

    def test_only_one_rocket_moves(self):
        rockets = config(eci(48, -5, 3000, 250, 70, 10), eci(40, 0, 3000, 250, 70, 10, name="two"))
        found = places.generate({"shape": "ring", "radius_km": 10, "rocket": 1, "altitude": 5000}, rockets, 3)
        self.assertEqual(set(found), {f"rocket.rockets.1.start_over_ground.{k}" for k in ("lat", "lon", "altitude")})
        self.assertTrue(np.allclose(found["rocket.rockets.1.start_over_ground.altitude"], 5000))


    def test_the_map_shows_the_others(self):
        orbit = {"name": "sat", "start_in_orbit": True, "semi_major_axis_km": 7000, "inclination_deg": 60.0, "raan_deg": 20.0, "arg_periapsis_deg": 50.0, "true_anomaly_deg": 40.0}
        rockets = config(eci(48, -5, 3000, 250, 70, 10), {"name": "pad", "origin_lat": 10.0}, eci(40, 1, 3000, 250, 30, 0, name="two"), orbit, {"name": "bad", "start_in_eci": True})
        def ask(**placement):
            return places.post_places(Request({}, {}, {"config": rockets, "placement": {"shape": "ring", **placement}, "count": 4}))["others"]
        self.assertEqual(ask(), [])  # all of them are placed
        pad, two, sat = ask(rocket=0)  # also while the radius is missing
        self.assertEqual((pad["index"], pad["name"], pad["place"]), (1, "pad", [10, 0, None]))
        self.assertTrue(np.allclose(two["place"], [40, 1, 30]))
        self.assertTrue(np.allclose(sat["place"], [60, 110, 90]))  # a quarter turn past the node is its highest point
        self.assertEqual([o["index"] for o in ask(rocket=2, radius_km=5)], [0, 1, 3])

        everyone = places.post_starts(Request({}, {}, {"config": rockets}))
        self.assertEqual([(e["index"], e["start"], e["starts"] is None) for e in everyone], [(0, "eci", False), (1, "ground", True), (2, "eci", False), (3, "orbit", True)])
        self.assertAlmostEqual(everyone[0]["starts"]["over_ground"]["speed"], 250, 6)
        self.assertEqual(places.post_starts(Request({}, {}, {})), [])


class Placed(TempRoot):
    """Batches with start positions."""

    def setUp(self):
        super().setUp()
        self.setup("sky")
        rocket = eci(48, -5, 3000, 250, 70, 10)
        lines = "".join(f"    {k}: {v}\n" for k, v in rocket.items() if k != "name").replace("True", "true")
        path = self.root / "config/sky/rocket.yaml"
        path.write_text(path.read_text().replace("    track_data", lines + "    track_data"))

    def definition(self, kind="monte_carlo", **changes):
        own = {"samples": 8, "seed": 1, "vary_imu_seed": False} if kind == "monte_carlo" else {}
        return {"kind": kind, **own, "max_time": 60, "export_interval": 1.0, "variations": [], "placement": {"shape": "ring", "radius_km": 500}, **changes}

    def test_every_sample_gets_its_own_point(self):
        speed = {"path": f"{GROUND}.speed", "spread": 10, "distribution": "uniform"}
        record = self.wait(batch.start("sky", self.definition(variations=[speed]))["id"])
        self.assertEqual(record["state"], "done")
        samples = batch.get_samples(Request({"id": record["id"]}, {}, None))
        self.assertEqual(len({(s["values"][f"{GROUND}.lat"], s["values"][f"{GROUND}.lon"]) for s in samples}), 8)
        for sample in samples:
            flown = setups.read_config(layout.RUNS / record["id"] / sample["id"] / "config/sky")
            self.assertNotIn("start_over_ground", flown["rocket"]["rockets"][0])
            start = places.read(flown["rocket"]["rockets"][0], {}, "over_ground")
            self.assertAlmostEqual(distance((48, -5), (start["lat"], start["lon"])), 5e5, 2)
            self.assertAlmostEqual(start["altitude"], 3000, 4)
            self.assertAlmostEqual(start["speed"], sample["values"][f"{GROUND}.speed"], 6)
            self.assertAlmostEqual(start["heading"], 70, 6)
            self.assertEqual(start["nose"], "forward")

    def test_fly_together(self):
        samples = batch.plan("sky", self.definition())["samples"]
        merged = setups.snapshot("sky", self.root / "merged", {}, samples=samples)["rocket"]["rockets"]
        spots = [places.read(r, {}, "over_ground") for r in merged]
        self.assertEqual(len({round(s["lat"], 6) for s in spots}), 5)  # a ring is the same left and right
        self.assertTrue(all(abs(s["altitude"] - 3000) < 1e-3 for s in spots))

    def test_sweep_and_plain_parameters(self):
        climb = {"path": f"{INERTIAL}.climb", "values": [0, 45]}
        planned = batch.plan("sky", self.definition("sweep", variations=[climb], placement={"shape": "ring", "radius_km": 5, "count": 3}))
        self.assertEqual((planned["problems"], planned["warnings"], len(planned["samples"])), ([], [], 6))
        self.assertEqual([s[f"{INERTIAL}.climb"] for s in planned["samples"]], [0, 45] * 3)
        self.assertEqual([c["label"] for c in planned["columns"]], ["one, start over ground: Latitude", "one, start over ground: Longitude", "one, start inertial: Climb angle"])
        planned = batch.plan("sky", self.definition("sweep", placement={"shape": "globe", "count": 20}))
        self.assertEqual(len(planned["samples"]), 20)
        found = {p["path"]: p["value"] for p in setups.parameters("sky")}
        self.assertAlmostEqual(found[f"{GROUND}.speed"], 250, 6)

    def test_problems(self):
        lat = {"path": f"{INERTIAL}.lat", "spread": 1}
        for changes, text in (({"placement": {"shape": "blob"}}, "shape"), ({"placement": {"shape": "ring"}}, "radius"),
                              ({"placement": {"shape": "ring", "radius_km": 5, "lat": 95}}, "latitude"),
                              ({"placement": {"shape": "ring", "radius_km": 5, "rocket": 3}}, "choose a rocket"),
                              ({"variations": [lat]}, "set by the start positions"),
                              ({"kind": "sweep"}, "number of start positions"), ({"kind": "sensitivity"}, "sensitivity"),
                              ({"kind": "sweep", "placement": {"shape": "globe", "count": 5000}, "variations": [{"path": f"{GROUND}.climb", "values": [1, 2]}]}, "too many")):
            problems = batch.plan("sky", self.definition(**changes))["problems"]
            self.assertTrue(any(text in p for p in problems), (text, problems))
        path = self.root / "config/sky/rocket.yaml"
        path.write_text(path.read_text().replace("start_in_eci", "start_in_orbit"))
        self.assertIn("starts in an orbit", batch.plan("sky", self.definition())["problems"][0])

    def test_map(self):
        def ask(**placement):
            return places.post_places(Request({}, {}, {"config": setups.load_config("sky"), "placement": placement, "count": 4}))
        answer = ask(shape="ring")
        self.assertEqual((len(answer["problems"]), answer["rockets"], answer["relative_to"]), (1, [], "over_ground"))
        self.assertAlmostEqual(answer["start"]["lat"], 48)
        answer = ask(shape="ring", radius_km=10, altitude=2e5)
        self.assertEqual((answer["problems"], answer["relative_to"]), ([], "inertial"))
        self.assertEqual(np.shape(answer["rockets"][0]["places"]), (4, 3))
        self.assertIn(f"{GROUND}.lat", answer["taken"])
        self.assertIn(f"{INERTIAL}.lat", answer["taken"])
