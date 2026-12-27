import json
import math
import unittest

from backend import vehicle

STAGE = {"geometry": {"shape": "cylinder", "radius": 1.0}, "dry_mass": 100.0, "fuel_mass": 900.0, "length": 10.0, "com_distance": 5.0,
         "fuel_com_distance": 5.0, "fuel_length": 8.0, "engine_distance": 10.0, "thrust_curve": "a"}
CURVES = {"a": [[0, 20000], [100, 20000]]}


def values(stats):
    return {s["label"]: s["value"] for s in stats}


class Vehicle(unittest.TestCase):
    def rocket(self, *stages, **more):
        return {"nosecone_length": 3.0, "nosecone_mass": 50.0, "stage": list(stages), **more}

    def test_one_stage(self):
        v = vehicle.describe(self.rocket(STAGE), CURVES, "a")
        stats, stage = values(v["stats"]), values(v["stages"][0]["stats"])
        self.assertEqual((v["length"], v["radius"], stats["Liftoff mass"]), (13, 1, 1050))
        self.assertAlmostEqual(stats["CoM from the nose"], (50 * 2 + 1000 * 8) / 1050)
        self.assertAlmostEqual(stage["Specific impulse"], 2e6 / 900 / 9.80665)
        self.assertAlmostEqual(stats["Total ideal delta v"], 2e6 / 900 * math.log(1050 / 150))
        self.assertAlmostEqual(stats["Liftoff thrust to weight"], 20000 / 1050 / 9.80665)
        self.assertEqual((stage["Propellant fraction"], stage["Average thrust"], stage["Burn time"]), (90, 20000, 100))
        self.assertEqual({m["kind"]: m["x"] for m in v["marks"]}["gimbal"], 13)

    def test_first_stage_is_the_booster(self):
        upper = {**STAGE, "length": 4.0, "com_distance": 2.0, "fuel_com_distance": 2.0, "engine_distance": 4.0}
        v = vehicle.describe(self.rocket(STAGE, upper), CURVES)
        self.assertEqual([m["x"] for m in v["marks"] if m["kind"] == "gimbal"], [17, 7])
        first, second = (values(s["stats"])["Delta v"] for s in v["stages"])
        self.assertAlmostEqual(first, 2e6 / 900 * math.log(2050 / 1150))  # carries the stage above it
        self.assertAlmostEqual(second, 2e6 / 900 * math.log(1050 / 150))

    def test_dry_com_follows_from_the_full_one(self):
        self.assertAlmostEqual(vehicle.dry_com({**STAGE, "com_distance": 5.0, "fuel_com_distance": 4.9}), 5.9)

    def test_fins(self):
        fins = {"count": 4, "root_chord": 1.0, "tip_chord": 1.0, "span": 0.5, "mass": 10.0}
        v = vehicle.describe(self.rocket({**STAGE, "fins": fins}), CURVES)
        self.assertAlmostEqual(values(v["stats"])["CoM from the nose"], (50 * 2 + 1000 * 8 + 10 * 12.5) / 1060)
        shapes = [s["points"] for s in v["shapes"] if s["part"] == "fin"]
        self.assertEqual(len(shapes), 4)
        self.assertAlmostEqual(max(y for s in shapes for _, y in s), 1.5)
        cone = {**STAGE, "geometry": {"shape": "cone", "radius": 1.0}, "fins": fins}
        self.assertEqual(values(vehicle.describe(self.rocket(cone), CURVES)["stats"])["Liftoff mass"], 1050)

    def test_sphere_length_is_its_diameter(self):
        self.assertEqual(vehicle.describe({"stage": [{**STAGE, "geometry": {"shape": "sphere", "radius": 2.0}}]}, {})["length"], 4)

    def test_unfinished_configs(self):
        odd = [None, "a", [], {}, -1.0, 0, float("nan"), float("inf")]
        rockets = [None, {}, {"stage": None}, {"stage": [None]}, {"stage": [{}]}, self.rocket()]
        rockets += [self.rocket({**STAGE, key: value}) for key in [*STAGE, "fins"] for value in odd]
        rockets += [self.rocket(STAGE, **{key: value}) for key in ("nosecone_length", "nosecone_mass", "nosecone_com_distance") for value in odd]
        rockets += [self.rocket({**STAGE, "fins": {"count": n, "root_chord": 1, "tip_chord": 0, "span": 1}}) for n in (0, 3, 8, 9)]
        for rocket in rockets:
            for curves in ({}, CURVES, {"a": []}, {"a": [[1, 5]]}):
                v = vehicle.describe(rocket, curves)
                json.dumps(v, allow_nan=False)


if __name__ == "__main__":
    unittest.main()
