import json
import re
import unittest
from pathlib import Path
from unittest import mock

from backend import analysis, batch, columns, layout, runs, setups
from backend.server import Request
from tests.test_batch import FUEL, sweep
from tests.test_runs import TempRoot

SIM = Path(__file__).resolve().parents[3] / "src/sim/src/rocket.cpp"
FINS = {"stage": [{"id": 1}, {"id": 2, "fins": {"count": 4}}]}


class Catalog(unittest.TestCase):
    def test_same_as_the_sim(self):
        """A new column in Rocket::export_state needs an entry under `columns` in plots.json."""
        sim = re.findall(r'd\.add\("(\w+)"', SIM.read_text())
        self.assertGreater(len(sim), 40)
        self.assertEqual({name.removesuffix("_") for name in sim}, {entry["name"] for entry in columns.catalog()})

    def test_vectors_have_a_short_name(self):
        for names, short in (("rx ry rz", "r"), ("gimbal_w gimbal_x gimbal_y gimbal_z", "gimbal"), ("lat_deg lon_deg", None), ("t", None),
                             ("Ixx Iyy Izz Ixy Ixz Iyz", None), ("delta0 delta1 delta2 delta3 delta4 delta5 delta6 delta7", "delta")):
            self.assertEqual(columns.short_name(names.split()), short)

    def test_what_a_rocket_exports(self):
        self.assertEqual(len(columns.exported({})), 94)
        self.assertEqual(len(columns.exported(FINS)), 102)
        self.assertEqual(columns.exported({"export_columns": ["r", "vx", "nope", "delta"]}), {"t", "rx", "ry", "rz", "vx"})
        self.assertEqual(columns.exported({"export_columns": ["r"]}, ["mach"]), {"t", "mach"})
        self.assertEqual(columns.exported({**FINS, "export_columns": ["delta"]}), {"t", "delta0", "delta1", "delta2", "delta3"})
        for every in ([], None, "r", [1]):  # the sim takes these for every column
            self.assertEqual(len(columns.exported({"export_columns": every})), 94)

    def test_for_rocket(self):
        self.assertEqual(columns.for_rocket(["mach", "t", "delta", "mach", "delta_cmd5"], {}), ["t", "mach"])
        self.assertEqual(columns.for_rocket(["delta", "delta_cmd5", "nope"], FINS), ["t", "delta", "nope"])


class Needs(unittest.TestCase):
    def test_through_channels(self):
        defs = analysis.definitions()
        self.assertEqual(defs.needs("peak(static_margin) [m]"), {"z_cm", "z_cp"})
        self.assertEqual(defs.needs("flight_path_angle"), {"rx", "ry", "rz", "vx", "vy", "vz", "airspeed"})
        self.assertEqual(defs.needs("target_lat + nope"), set())
        self.assertLessEqual({"rx", "vz", "on_ground"}, defs.needs("lowest(sep)"))

    def test_uses(self):
        answer = analysis.get_columns(None)
        uses = {u["name"]: set(u["columns"]) for u in answer["uses"]}
        self.assertLessEqual({"Overview", "Event markers", "Batch results"}, set(uses))
        self.assertLessEqual({"lat_deg", "lon_deg", "mach", "t"}, uses["Batch results"])
        for name, found in uses.items():
            for entry in answer["columns"]:
                self.assertIn(len(found.intersection(entry["columns"])), (0, len(entry["columns"])), (name, entry["name"]))


class Runs(TempRoot):
    def rocket(self, run_id):
        return setups.read_config(layout.RUNS / run_id / "config" / "good")["rocket"]["rockets"][0]

    def test_single_run(self):
        self.setup("good")
        value = {"rocket.rockets.0.export_columns": ["mach", "r", "delta"]}
        self.assertEqual(self.rocket(self.wait(runs.start("good", "headless", value)["id"])["id"])["export_columns"], ["t", "mach", "r"])
        self.assertNotIn("export_columns", (layout.CONFIG / "good/rocket.yaml").read_text())
        self.assertNotIn("export_columns", self.rocket(self.wait(runs.start("good", "headless")["id"])["id"]))

    def test_list_in_the_setup(self):
        self.setup("good")
        path = layout.CONFIG / "good/rocket.yaml"
        before = path.read_text()
        for text in ("[mach]", "[mach, v] # some", "\n      - mach\n      - v"):
            path.write_text(before.replace("track_data: true", f"track_data: true\n    export_columns: {text}"))
            config = setups.load_config("good")
            config["rocket"]["rockets"][0]["export_columns"] = ["t", "q", "aoa"]
            setups.save("good", config, setups.load("good").version)
            self.assertEqual(setups.load_config("good"), config)
            self.assertIn("export_columns: [t, q, aoa]", path.read_text())
            del config["rocket"]["rockets"][0]["export_columns"]
            setups.save("good", config, setups.load("good").version)
            self.assertNotIn("columns", path.read_text())

    def test_problems(self):
        self.setup("good")
        config = setups.load_config("good")
        for value, found in ((["r", "t"], []), (["r", "speed"], ["warn"]), ("r", ["error"]), ([1], ["error"])):
            config["rocket"]["rockets"][0]["export_columns"] = value
            problems = [p for p in setups.check("good", config)["problems"] if p["path"].endswith("export_columns")]
            self.assertEqual([p["level"] for p in problems], found, value)

    def test_batch(self):
        self.setup("good")
        definition = sweep({"path": FUEL, "values": [1, 2]}, export_columns=["altitude", "exploded"])
        record = self.wait(batch.start("good", definition)["id"])
        self.assertEqual(self.rocket(record["id"])["export_columns"], ["t", "altitude", "exploded"])
        sample = setups.read_config(layout.RUNS / record["id"] / "0002/config/good")["rocket"]["rockets"][0]
        self.assertEqual(sample["export_columns"], ["t", "altitude", "exploded"])

    def test_batch_warnings(self):
        self.setup("good")
        variation = {"path": FUEL, "values": [1, 2]}
        warnings = lambda **more: batch.plan("good", sweep(variation, **more))["warnings"]
        self.assertEqual(warnings(), [])
        needed = next(u["columns"] for u in analysis.get_columns(None)["uses"] if u["name"] == "Batch results")
        self.assertEqual(warnings(export_columns=needed), [])
        without = [c for c in needed if c != "mach"]
        self.assertEqual(warnings(export_columns=without), ["Without the columns they need, these results stay empty: Max Mach"])
        self.assertIn("more", warnings(export_columns=["t"])[0])
        # fewer columns make a large batch small enough
        long = {"max_time": 1e5, "export_interval": 0.01}
        self.assertTrue(any("GB" in w for w in warnings(**long)))
        self.assertFalse(any("GB" in w for w in warnings(**long, export_columns=["t", "mach"])))
        # results only batches write the CSVs too
        everything = warnings(**long, results_only=True)
        self.assertTrue(len(everything) == 1 and "GB and delete it again" in everything[0], everything)
        self.assertEqual(warnings(**{**long, "max_time": 1e3}, results_only=True), [])
        for wrong, text in ((["speed"], "no column speed"), ("mach", "list"), ([1], "list")):
            self.assertIn(text, batch.plan("good", sweep(variation, export_columns=wrong))["problems"][0])

    def test_analysis_says_what_is_missing(self):
        self.setup("good")
        (self.root / "program-headless").write_text("#!/bin/sh\nprintf 't,altitude\\n1,2\\n2,5\\n' > data/one.csv\n")
        ask = lambda handler, **body: handler(Request({}, {}, body))
        with mock.patch.object(analysis, "DATA", layout.DATA):
            run = self.wait(batch.start("good", sweep({"path": FUEL, "values": [1, 2]}))["id"])["id"]
            table = ask(analysis.post_table, batch=run, rocket="one")
            missing = {c["name"]: c.get("missing") for c in table["columns"]}
            self.assertEqual((missing["Max altitude"], missing["Max Mach"], missing[FUEL]), ([], ["mach"], None))
            plot = ask(analysis.post_plot, sources=[f"{run}/0001:one"], spec="altitude, mach, delta0")
        self.assertEqual((len(plot["series"]), plot["problems"]), (1, ["mach was not exported for one", 'no "delta0" in one']))


if __name__ == "__main__":
    unittest.main()
