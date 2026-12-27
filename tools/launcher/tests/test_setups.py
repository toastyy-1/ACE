import json
import shutil
import tempfile
import unittest
from pathlib import Path
from unittest import mock

from backend import layout, setups
from backend.layout import ApiError
from backend.yamledit import Document, read_scalar, write_scalar

SIM = """# settings
time_step: 0.01   # seconds
max_time: 400
moon_gravity: false
sun_gravity: false
epoch: "2026-10-10T12:00:00"
"""
ROCKET = """rockets:
  - name: alpha # the first one
    track_data: true
    origin_lat: 48.0
    target_lon: -5.346
    # a note about the target

    nosecone_length: 3.0
    nosecone_mass: 100.0
    fc: guide

    stage:
      # the booster
      - id: 1
        geometry:
          shape: cylinder
          radius: 0.8 # base radius
        dry_mass: 2292.0
        fuel_mass: 20938
        length:   7.50
        com_distance: 3.75
        thrust_curve: thrust_curves/a.csv # curve

      - id: 2
        geometry: {shape: cylinder, radius: 0.8}
        dry_mass: 1.0e3
        fuel_mass: 500.0
        length: 4.0
        com_distance: 2.0
        rcs_max_moment: [100.0, 100.0, 100.0]
        thrust_curve: thrust_curves/a.csv

  # the second rocket
  - name: beta
    origin_lat: 10.0
    stage:
      - {id: 1, geometry: {shape: sphere, radius: 1.0}, dry_mass: 10.0, com_distance: 1.0, thrust_curve: thrust_curves/a.csv}"""
CURVE = "time_s,thrust_N\n0,0\n1,1000\n9,1000\n10,0\n"


class TempRoot(unittest.TestCase):
    """Points layout at a folder with the setups `mine` and `example`."""

    def setUp(self):
        self.root = Path(tempfile.mkdtemp())
        self.addCleanup(shutil.rmtree, self.root)
        patch = mock.patch.multiple(layout, ROOT=self.root, CONFIG=self.root / "config", TRASH=self.root / "data/trash")
        patch.start()
        self.addCleanup(patch.stop)
        setups._sources.clear()
        for name in ("mine", "example"):
            folder = layout.CONFIG / name
            (folder / "thrust_curves").mkdir(parents=True)
            (folder / "controllers/guide").mkdir(parents=True)
            (folder / "sim.yaml").write_text(SIM)
            (folder / "rocket.yaml").write_text(ROCKET)
            (folder / "thrust_curves/a.csv").write_text(CURVE)

    def text(self, file="rocket", name="mine"):
        return (layout.CONFIG / name / f"{file}.yaml").read_text()

    def save(self, change):
        """Saves like the page does: through JSON, where 1.0 becomes 1."""
        setup = setups.describe("mine")
        config = json.loads(json.dumps(setup["config"]), parse_float=lambda s: int(float(s)) if float(s).is_integer() else float(s))
        change(config)
        setups.save("mine", config, setup["version"])
        return setups.load_config("mine")

    def changed_lines(self, before, after):
        before, after = before.splitlines(), after.splitlines()
        return [l for l in before if l not in after], [l for l in after if l not in before]

    def problems(self, **values):
        config = setups.load_config("mine")
        for path, value in values.items():
            setups.set_value(config, path.replace("__", "."), value)
        return {(p["level"], p["path"]) for p in setups.check("mine", config)["problems"]}


class Saving(TempRoot):
    def test_unchanged_config_changes_nothing(self):
        self.save(lambda c: None)
        self.assertEqual((self.text("sim"), self.text()), (SIM, ROCKET))

    def test_edit_of_unchanged_data_is_the_same_text(self):
        for text in (SIM, ROCKET, SIM.replace("\n", "\r\n")):
            doc = Document(text)
            self.assertEqual(doc.edit(json.loads(json.dumps(doc.data))), text)

    def test_only_changed_lines_change(self):
        def change(c):
            c["rocket"]["rockets"][0]["stage"][0]["geometry"]["radius"] = 1
            c["rocket"]["rockets"][0]["stage"][1]["rcs_max_moment"][1] = 50
        self.save(change)
        self.assertEqual(self.changed_lines(ROCKET, self.text()), (
            ["          radius: 0.8 # base radius", "        rcs_max_moment: [100.0, 100.0, 100.0]"],
            ["          radius: 1.0 # base radius", "        rcs_max_moment: [100.0, 50.0, 100.0]"]))
        self.assertEqual(self.text("sim"), SIM)

    def test_removed_key_keeps_the_comments_below(self):
        self.save(lambda c: c["rocket"]["rockets"][0].pop("target_lon"))
        self.assertEqual(self.text(), ROCKET.replace("    target_lon: -5.346\n", ""))

    def test_new_key_goes_before_the_stages(self):
        self.save(lambda c: c["rocket"]["rockets"][0].update(target_vehicle="beta", _start="ground"))
        self.assertEqual(self.text(), ROCKET.replace("    fc: guide\n", "    fc: guide\n    target_vehicle: beta\n"))

    def test_removed_and_reordered_items_keep_their_comments(self):
        self.save(lambda c: c["rocket"]["rockets"].reverse())
        text = self.text()
        self.assertEqual(self.changed_lines(ROCKET, text), ([], []))
        self.assertLess(text.index("# the second rocket"), text.index("- name: beta"))
        self.assertLess(text.index("- name: beta"), text.index("- name: alpha # the first one"))
        config = self.save(lambda c: c["rocket"]["rockets"].pop(1))
        self.assertEqual([r["name"] for r in config["rocket"]["rockets"]], ["beta"])
        self.assertIn("# the second rocket", self.text())
        self.assertNotIn("the first one", self.text())

    def test_added_removed_and_swapped_stages(self):
        new = setups.schema()["new"]["stage"]
        for change in (lambda s: s.append({**new, "id": 3}), lambda s: s.insert(0, {**new, "id": 0}), lambda s: s.reverse(), lambda s: s.pop(0),
                       lambda s: s.clear(), lambda s: s[0].update(fins=setups.schema()["new"]["fins"]), lambda s: s[1].pop("id")):
            (layout.CONFIG / "mine/rocket.yaml").write_text(ROCKET)
            wanted = []
            def apply(c):
                change(c["rocket"]["rockets"][0]["stage"])
                wanted.append(json.loads(json.dumps(c)))
            self.assertEqual(self.save(apply), wanted[0])

    def test_other_layouts_stay(self):
        text = "rockets:\n- name: a   # x\n  stage:\n  - id: 1\n    q: [ 1.0,2 ]\n    e: +5\n    h: 1E5\n\n\n# end\n"
        doc = Document(text)
        new = json.loads(json.dumps(doc.data))
        new["rockets"][0]["stage"][0]["e"] = 6
        new["rockets"].append({"name": "b"})
        self.assertEqual(doc.edit(new), text.replace("+5", "6").replace("1E5\n", "1E5\n- name: b\n"))

    def test_refusals(self):
        setup = setups.describe("mine")
        with self.assertRaises(ApiError) as e:
            setups.save("example", setup["config"], setups.describe("example")["version"])
        self.assertEqual(e.exception.status, 403)
        (layout.CONFIG / "mine/sim.yaml").write_text(SIM + "drag: false\n")
        with self.assertRaises(ApiError) as e:
            setups.save("mine", setup["config"], setup["version"])
        self.assertEqual(e.exception.status, 409)
        with self.assertRaises(ApiError):  # a box that doesn't hold a number arrives as null
            self.save(lambda c: c["sim"].update(time_step=None))

    def test_broken_file(self):
        (layout.CONFIG / "mine/sim.yaml").write_text("a: [1\n")
        self.assertIn(("error", "sim"), {(p["level"], p["path"]) for p in setups.describe("mine")["problems"]})
        self.assertEqual(len(setups.list_setups()), 2)
        with self.assertRaises(ApiError):
            setups.load_config("mine")
        with self.assertRaises(ApiError):
            self.save(lambda c: c["sim"].update(time_step=1))

    def test_scalars_are_read_like_the_sim_does(self):
        for text, value in (("1e-05", 1e-05), ("+5", 5), ("0x10", 16), ("017", "017"), ("1_000", "1_000"), ("yes", "yes"), ("True", True),
                            ("9223372036854775808", "9223372036854775808"), ("1e999", "1e999"), ("~", None)):
            self.assertEqual(read_scalar(text), value)
        for value, text in ((1e-05, "1e-05"), (10**20, "1e+20"), (2.0, "2.0"), ("007", '"007"'), ("a: b", '"a: b"'), ("true", '"true"'), ("a b", "a b")):
            self.assertEqual(write_scalar(value), text)


class Folders(TempRoot):
    def test_list(self):
        self.assertEqual([(s["name"], s["readonly"], s["rockets"]) for s in setups.list_setups()],
                         [("mine", False, ["alpha", "beta"]), ("example", True, ["alpha", "beta"])])

    def test_copy_shares_controllers(self):
        setups.copy_setup("example", "new")
        config = setups.load_config("new")
        self.assertEqual(config["rocket"]["rockets"][0]["fc"], "build/controllers/example/guide.so")
        self.assertEqual(setups.controllers_needed(config, "new"), {"example"})
        self.assertFalse(setups.describe("new")["readonly"])
        self.assertEqual(self.text(name="new"), ROCKET.replace("fc: guide", "fc: build/controllers/example/guide.so"))
        self.assertFalse((layout.CONFIG / "new/controllers").exists())
        with self.assertRaises(ApiError):
            setups.copy_setup("mine", "new")
        with self.assertRaises(ApiError):
            setups.copy_setup("mine", "../new")

    def test_copy_with_controllers(self):
        setups.copy_setup("mine", "new", copy_controllers=True)
        config = setups.load_config("new")
        self.assertEqual((config["rocket"]["rockets"][0]["fc"], setups.controllers_needed(config, "new")), ("guide", {"new"}))
        self.assertTrue((layout.CONFIG / "new/controllers/guide").is_dir())

    def test_delete_moves_to_trash(self):
        (layout.CONFIG / "link").symlink_to(layout.CONFIG / "mine")
        for name in ("example", "link"):
            with self.assertRaises(ApiError):
                setups.delete_setup(name)
        setups.delete_setup("mine")
        self.assertFalse((layout.CONFIG / "mine").exists())
        self.assertEqual(len(list(layout.TRASH.glob("mine-*/rocket.yaml"))), 1)

    def test_linked_files_stay_links(self):
        target = self.root / "elsewhere.yaml"
        shutil.move(layout.CONFIG / "mine/rocket.yaml", target)
        (layout.CONFIG / "mine/rocket.yaml").symlink_to(target)
        self.save(lambda c: c["rocket"]["rockets"][0].update(origin_lat=1))
        self.assertTrue((layout.CONFIG / "mine/rocket.yaml").is_symlink())
        self.assertIn("origin_lat: 1.0", target.read_text())

    def test_curve(self):
        entry = setups.save_curve("mine", "b", "0,0\n1,5")
        self.assertEqual(entry, {"file": "thrust_curves/b.csv", "points": [[0, 0], [1, 5]], "problem": ""})
        for name, file, text in (("example", "b", "0,1"), ("mine", "../b", "0,1"), ("mine", "b", "0,1\n0,2"), ("mine", "b", "")):
            with self.assertRaises(ApiError):
                setups.save_curve(name, file, text)

    def test_curve_rules(self):
        for text, count, good in ((CURVE, 4, True), ("0,1\r\n\r\n 1 , 2 \r\n", 2, True), ("a\nb\n", 0, False), ("t\n1,2,3\n", 0, False),
                                  ("0,1\n0,1\n", 1, False), ("t\n-1,2\n", 0, False), ("t\n1,2,\n", 0, False), ("t\n1e1,.5\n", 1, True)):
            points, problem = setups.parse_curve(text)
            self.assertEqual((len(points), problem == ""), (count, good), text)


class Checking(TempRoot):
    def test_good_config(self):
        self.assertEqual(self.problems(), set())

    def test_limits_come_from_the_schema(self):
        r, s = "rocket__rockets__0__", "rocket__rockets__0__stage__0__"
        for path, value, level in (
                ("sim__time_step", 0, "error"), ("sim__integrator", "rk5", "error"), ("sim__typo", 1, "warn"), ("imu__gyroscope", {"noise_std": -1}, "error"),
                (f"{r}name", "beta", "error"), (f"{r}name", 5, "error"), (f"{r}fc", "nope", "error"), (f"{r}fc", "build/controllers/example/nope.so", "error"),
                (f"{r}target_vehicle", "alpha", "error"), (f"{r}origin_lat", 10, "warn"), (f"{r}inertia_kg_m2", [0, 1, 1, 0, 0, 0], "error"), (f"{r}stage", [], "error"),
                (f"{s}thrust_curve", "thrust_curves/none.csv", "error"), (f"{s}thrust_curve", None, "error"), (f"{s}dry_mass", "2", "error"),
                (f"{s}geometry__radius", None, "error"), (f"{s}fins", {"count": 2, "root_chord": 1, "span": 1}, "error"), (f"{s}wing", 1, "warn")):
            self.assertIn(level, {l for l, _ in self.problems(**{path: value})}, (path, value))

    def test_start_modes(self):
        r = "rocket__rockets__0__"
        q = "rocket.rockets.0.initial_attitude_q"
        self.assertEqual(self.problems(**{f"{r}initial_attitude_q": [1, 0, 0, 0]}), {("warn", q)})
        self.assertEqual(self.problems(**{f"{r}start_in_orbit": True, f"{r}semi_major_axis_km": 7000, f"{r}initial_attitude_q": [0, 0, 0, 0]}), {("error", q)})
        self.assertEqual(self.problems(**{f"{r}semi_major_axis_km": 0}), set())  # hidden while starting on the ground
        self.assertEqual(self.problems(**{f"{r}start_in_eci": True}),
                         {("error", "rocket.rockets.0.eci_position_m"), ("error", "rocket.rockets.0.eci_velocity_m_s")})

    def test_unfinished_configs_never_raise(self):
        for rockets in (None, [], [None], [{}], [{"stage": None}], [{"stage": [None, {}]}], [{"stage": [{"geometry": 3, "fins": 1, "thrust_curve": 4}]}],
                        [{"name": ["x"], "origin_lat": "a", "nosecone_mass": None, "inertia_kg_m2": [None] * 6, "eci_position_m": [None]}]):
            answer = setups.check("mine", {"sim": {"ephemeris": 3, "epoch": None}, "rocket": {"rockets": rockets}, "imu": {"gyroscope": None}})
            self.assertTrue(answer["problems"])
            self.assertEqual(len(answer["vehicles"]), len(rockets or []))


class Snapshots(TempRoot):
    def snapshot(self, values, **options):
        dest = Path(tempfile.mkdtemp(dir=self.root))
        return dest, setups.snapshot("mine", dest, values, **options)

    def test_without_values_is_a_copy(self):
        dest, config = self.snapshot({})
        self.assertEqual((dest / "rocket.yaml").read_text(), ROCKET)
        self.assertEqual((dest / "thrust_curves/a.csv").read_text(), CURVE)
        self.assertEqual(setups.read_config(dest), config)

    def test_values(self):
        s = "rocket.rockets.0.stage"
        dest, config = self.snapshot({f"{s}.0.dry_mass": 5.5, f"{s}.1.rcs_max_moment": None, f"{s}.1.geometry.radius": 1e-05, "imu.gyroscope.bias.2": 0.1,
                                      f"{s}.0.thrust_scale": 1.1, f"{s}.1.burn_time_scale": 2.0})
        first, second = config["rocket"]["rockets"][0]["stage"]
        self.assertEqual((first["dry_mass"], second["geometry"]["radius"], config["imu"]), (5.5, 1e-05, {"gyroscope": {"bias": [0, 0, 0.1]}}))
        self.assertNotIn("rcs_max_moment", second)
        self.assertNotIn("thrust_scale", first)
        self.assertEqual(setups.read_config(dest), config)
        self.assertEqual(setups.read_curve(dest / first["thrust_curve"])[0][1], [1, 1100])
        self.assertEqual(setups.read_curve(dest / second["thrust_curve"])[0][-1], [20, 0])
        self.assertEqual(self.text(), ROCKET)
        with self.assertRaises(ApiError):
            self.snapshot({"rocket.rockets.7.name": "x"})

    def test_frozen_source(self):
        frozen, _ = self.snapshot({"rocket.rockets.0.nosecone_mass": 7})
        self.save(lambda c: c["rocket"]["rockets"][0].update(nosecone_mass=9))
        dest, config = self.snapshot({"rocket.rockets.0.stage.0.thrust_scale": 2}, source_dir=frozen)
        rocket = config["rocket"]["rockets"][0]
        self.assertEqual(rocket["nosecone_mass"], 7)
        self.assertEqual(setups.read_curve(dest / rocket["stage"][0]["thrust_curve"])[0][1], [1, 2000])

    def test_cache_is_bounded_and_not_shared(self):
        setups.load_config("mine")["sim"]["time_step"] = 5
        self.assertEqual(setups.load_config("mine")["sim"]["time_step"], 0.01)
        for _ in range(setups.MAX_SOURCES + 3):
            setups.read_config(self.snapshot({})[0])
        self.assertEqual(len(setups._sources), setups.MAX_SOURCES)

    def test_parameters(self):
        found = {p["path"]: p for p in setups.parameters("mine")}
        self.assertEqual(found["rocket.rockets.0.stage.0.dry_mass"],
                         {"path": "rocket.rockets.0.stage.0.dry_mass", "label": "alpha, stage 1: Dry mass", "group": "alpha, stage 1", "unit": "kg", "value": 2292.0})
        self.assertEqual(found["rocket.rockets.0.stage.1.burn_time_scale"]["value"], 1)
        self.assertEqual(found["imu.gyroscope.bias.2"]["value"], 0)
        self.assertFalse({p.rsplit(".", 1)[1] for p in found} & {"id", "max_time", "step_delay", "export_interval"})
        self.snapshot({p: v["value"] for p, v in found.items()})  # every path can be set


if __name__ == "__main__":
    unittest.main()
