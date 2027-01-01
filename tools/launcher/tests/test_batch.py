import shutil
import statistics
import time
from unittest import mock

from backend import analysis, batch, csvdata, layout, runs, setups
from backend.layout import ApiError
from backend.server import Request, clean
from tests.test_runs import TempRoot

FUEL = "rocket.rockets.0.stage.0.fuel_mass"
DRY = "rocket.rockets.0.stage.0.dry_mass"
SCALE = "rocket.rockets.0.stage.0.thrust_scale"
NOSE = "rocket.rockets.0.nosecone_mass"


def monte_carlo(**changes):
    return {"name": "mc", "kind": "monte_carlo", "samples": 200, "seed": 1, "sampling": "random", "vary_imu_seed": False,
            "max_time": 60, "export_interval": 1.0, "workers": 3,
            "variations": [{"path": FUEL, "distribution": "normal", "spread": 2, "relative": True},
                           {"path": DRY, "distribution": "uniform", "spread": 5}], **changes}


def sweep(*variations, **changes):
    return {"kind": "sweep", "max_time": 60, "export_interval": 1.0, "workers": 3, "variations": list(variations), **changes}


class Samples(TempRoot):
    def setUp(self):
        super().setUp()
        self.setup("good")

    def plan(self, definition):
        planned = batch.plan("good", definition)
        self.assertEqual(planned["problems"], [])
        return planned

    def test_monte_carlo(self):
        for sampling in ("random", "latin_hypercube"):
            samples = self.plan(monte_carlo(sampling=sampling))["samples"]
            fuel, dry = [s[FUEL] for s in samples], [s[DRY] for s in samples]
            self.assertAlmostEqual(statistics.mean(fuel), 500, delta=3)
            self.assertAlmostEqual(statistics.stdev(fuel), 10, delta=1.5)
            self.assertTrue(95 <= min(dry) < 96 and 104 < max(dry) <= 105)
            self.assertEqual(samples, self.plan(monte_carlo(sampling=sampling))["samples"])
        # one value in each of the 200 slices
        self.assertEqual(sorted(int((d - 95) / 10 * 200) for d in dry), list(range(200)))

    def test_adding_a_variation_keeps_the_other_values(self):
        definition = monte_carlo()
        one = self.plan({**definition, "variations": definition["variations"][:1]})["samples"]
        self.assertEqual([s[FUEL] for s in one], [s[FUEL] for s in self.plan(definition)["samples"]])

    def test_imu_seed(self):
        # the setup has no imu.yaml
        planned = self.plan(monte_carlo(vary_imu_seed=True, variations=[], samples=20))
        seeds = [s["imu.seed"] for s in planned["samples"]]
        self.assertEqual(len(set(seeds)), 20)
        self.assertTrue(all(type(s) is int for s in seeds))
        self.assertEqual([c["path"] for c in planned["columns"]], ["imu.seed"])

    def test_sweep(self):
        samples = self.plan(sweep({"path": FUEL, "from": 400, "to": 600, "count": 3}, {"path": DRY, "values": [90, 110]}))["samples"]
        self.assertEqual([(s[FUEL], s[DRY]) for s in samples], [(400, 90), (400, 110), (500, 90), (500, 110), (600, 90), (600, 110)])

    def test_integer_keys(self):
        samples = self.plan(sweep({"path": "imu.seed", "from": 1, "to": 2, "count": 5}))["samples"]
        self.assertEqual([repr(s["imu.seed"]) for s in samples], ["1", "2"])

    def test_sensitivity(self):
        samples = self.plan({**sweep({"path": FUEL, "spread": 10, "relative": True}, {"path": DRY, "spread": 5}), "kind": "sensitivity"})["samples"]
        self.assertEqual([(s[FUEL], s[DRY]) for s in samples], [(500, 100), (450, 100), (550, 100), (500, 95), (500, 105)])

    def test_problems(self):
        fuel = {"path": FUEL, "spread": 1}
        for definition, text in (
                (monte_carlo(variations=[]), "at least one"),
                (monte_carlo(variations=[{"path": "rocket.nope", "spread": 1}]), "not a number"),
                (monte_carlo(variations=[{}]), "Choose a parameter"),
                (monte_carlo(variations=[fuel, fuel]), "twice"),
                (monte_carlo(variations=[{"path": "imu.seed", "spread": 1}], vary_imu_seed=True), "IMU seed option"),
                (monte_carlo(variations=[{"path": FUEL}]), "spread"),
                (monte_carlo(max_time=0), "stop time"),
                (monte_carlo(max_time=None), "stop time"),
                (monte_carlo(samples=5001), "too many"),
                (monte_carlo(samples="10"), "number of samples"),
                (monte_carlo(seed=-1), "seed"),
                (monte_carlo(variations=None), "list"),
                (sweep({"path": FUEL, "values": []}), "list of numbers"),
                (sweep({"path": FUEL, "values": ["1"]}), "list of numbers"),
                (sweep({"path": FUEL, "from": 1, "to": 2, "count": 100}, {"path": DRY, "from": 1, "to": 2, "count": 100}), "too many"),
                (monte_carlo(results_only=True, results=[]), "at least one result"),
                (monte_carlo(results_only=True, results="Max speed"), "list of names"),
                (monte_carlo(results_only=True, results=["Nope"]), "no result called Nope"),
                (monte_carlo(results_only=True, results=["Closest approach"]), "two rockets"),
                ({"kind": "other"}, "kind")):
            planned = batch.plan("good", definition)
            self.assertTrue(any(text in p for p in planned["problems"]), (text, planned["problems"]))
            with self.assertRaises(ApiError):
                batch.start("good", definition)
        self.assertEqual(runs.list_runs(), [])

    def test_warnings(self):
        for definition, text in (
                (monte_carlo(variations=[{"path": NOSE, "spread": 5, "relative": True}]), "does nothing"),
                (monte_carlo(variations=[{"path": DRY, "distribution": "uniform", "spread": 200}]), "below 0"),
                (monte_carlo(max_time=1e5, export_interval=0), "GB")):
            warnings = self.plan(definition)["warnings"]
            self.assertTrue(any(text in w for w in warnings), (text, warnings))
        self.assertEqual(self.plan(monte_carlo())["warnings"], [])

    def test_saved_definitions(self):
        definitions = [monte_carlo()]
        batch.post_definitions(Request({"name": "good"}, {}, {"definitions": definitions}))
        self.assertEqual(batch.get_definitions(Request({"name": "good"}, {}, None)), definitions)
        self.setup("example")
        with self.assertRaises(ApiError) as caught:
            batch.post_definitions(Request({"name": "example"}, {}, {"definitions": definitions}))
        self.assertEqual(caught.exception.status, 403)


class Batches(TempRoot):
    def samples(self, run_id):
        return batch.get_samples(Request({"id": run_id}, {}, None))

    def states(self, run_id):
        return [s["state"] for s in self.samples(run_id)]

    def config(self, run_id, sample, setup, file="rocket.yaml"):
        return (layout.RUNS / run_id / sample / "config" / setup / file).read_text()

    def test_runs_what_the_preview_shows(self):
        definition = monte_carlo(samples=8, vary_imu_seed=True)
        setup = self.setup("good")
        preview = batch.post_preview(Request({}, {}, {"setup": setup, "definition": definition}))
        record = self.wait(batch.start(setup, definition, "label")["id"])
        self.assertEqual((record["kind"], record["state"], record["progress"]), ("batch", "done", {"done": 8, "total": 8}))
        samples = self.samples(record["id"])
        self.assertEqual([s["values"] for s in samples], preview["samples"])
        self.assertIn(f"fuel_mass: {samples[3]['values'][FUEL]}", self.config(record["id"], "0004", setup))
        self.assertIn(f"seed: {samples[3]['values']['imu.seed']}", self.config(record["id"], "0004", setup, "imu.yaml"))
        self.assertIn("max_time: 60", self.config(record["id"], "0004", setup, "sim.yaml"))
        sample = runs.get_record(f"{record['id']}/0004")
        self.assertEqual((sample["kind"], sample["state"]), ("sample", "done"))
        self.assertIn("red", self.texts(f"{record['id']}/0004"))
        self.assertEqual([r["id"] for r in runs.list_runs()], [record["id"]])
        with self.assertRaises(ApiError):
            runs.delete(f"{record['id']}/0004")

    def fly_together(self, end="", **changes):
        """Flies four samples of a docking pair in one fake sim, which ends with `end`. Returns the batch's record."""
        rocket = self.root / "config" / self.setup("pair") / "rocket.yaml"
        chaser = rocket.read_text().replace("rockets:\n", "").replace("name: one", "name: two\n    target_vehicle: one")
        rocket.write_text(rocket.read_text() + chaser)
        (self.root / "program").write_text("""#!/bin/sh
for name in $(sed -n 's/.*- name: //p' config/pair/rocket.yaml); do printf 't,altitude\\n0,1\\n1,%s\\n' "1${name##*_}" > data/$name.csv; done
echo "COLLISION at t = 0.50 s: two_0003 hit one_0003 at 5.0 m/s"
echo "CRASH at t = 0.70 s: two_0004 hit the ground at 9.0 m/s"
""" + end)
        (self.root / "program").chmod(0o755)
        definition = sweep({"path": FUEL, "values": [400, 500]}, {"path": SCALE, "values": [1, 2]}, **changes)
        post = {"setup": "pair", "definition": definition, "together": True}
        record = batch.post_batch(Request({}, {}, post))
        self.assertEqual(record["request"], post)
        if end.startswith("sleep"):
            self.wait_for(lambda: any("CRASH" in text for text in self.texts(record["id"])))
            runs.stop(record["id"])
        return self.wait(record["id"])

    def test_fly_together(self):
        record = self.fly_together()
        self.assertEqual((record["kind"], record["program"], record["state"], record["rockets"]), ("batch", "raylib", "done", ["one", "two"]))
        folder = layout.RUNS / record["id"]
        self.assertEqual([(folder / n / "src").is_symlink() for n in ("together", "0001")], [True, False])
        merged = setups.read_config(folder / "together/config/pair")
        self.assertNotIn("step_delay", merged["sim"])
        rockets = merged["rocket"]["rockets"]
        self.assertEqual([(r["name"], r.get("target_vehicle"), r["collision_group"], r["stage"][0]["fuel_mass"]) for r in rockets], [
            ("one_0001", None, 0, 400), ("two_0001", "one_0001", 0, 500), ("one_0002", None, 1, 400), ("two_0002", "one_0002", 1, 500),
            ("one_0003", None, 2, 500), ("two_0003", "one_0003", 2, 500), ("one_0004", None, 3, 500), ("two_0004", "one_0004", 3, 500)])
        thrust = [(folder / "together/config/pair" / r["stage"][0]["thrust_curve"]).read_text().split(",")[-1].strip() for r in rockets[::2]]
        self.assertEqual([float(t) for t in thrust], [1000, 2000, 1000, 2000])

        # from here on it is like any other batch
        self.assertEqual([(s["state"], s["message"]) for s in self.samples(record["id"])], [
            ("done", ""), ("done", ""), ("done", "COLLISION at t = 0.50 s: two hit one at 5.0 m/s"), ("done", "CRASH at t = 0.70 s: two hit the ground at 9.0 m/s")])
        table = analysis.make_table(analysis.load_batch(record["id"]), "two")
        self.assertEqual((table["stats"]["Max altitude"]["min"], table["stats"]["Max altitude"]["max"]), (10001, 10004))
        self.assertEqual(analysis.find_hit(folder / "0003", "pair", "one", "two")["t"], 0.5)
        self.assertIsNone(analysis.find_hit(folder / "0004", "pair", "one", "two"))
        self.assertIn("name: two\n", self.config(record["id"], "0004", "pair"))
        with self.assertRaisesRegex(ApiError, "can't vary"):
            batch.start("pair", monte_carlo(vary_imu_seed=True), together=True)

    def test_fly_together_can_end_early(self):
        for end, state, samples, message in (("sleep 30", "stopped", "done", ""), ("exit 3", "failed", "failed", "exit code 3")):
            record = self.fly_together(end)
            self.assertEqual((record["state"], self.states(record["id"])), (state, [samples] * 4))
            self.assertIn(message, self.samples(record["id"])[0]["message"])
            self.assertEqual(record["progress"]["done"], 4)
            shutil.rmtree(self.root / "config/pair")

    def test_fly_together_can_keep_only_results(self):
        record = self.fly_together(results_only=True, results=["Max altitude"])
        self.assertEqual(self.states(record["id"]), ["done"] * 4)
        self.assertEqual(analysis.make_table(analysis.load_batch(record["id"]), "one")["stats"]["Max altitude"]["max"], 10004)
        self.assertEqual(list((layout.RUNS / record["id"]).glob("*/data/*")), [])

    def test_csvs_are_packed_and_exported(self):
        self.setup("good")
        # the second sample leaves half a row, so its CSV has to stay
        (self.root / "program-headless").write_text("#!/bin/sh\nprintf 't,a\\n1,2\\n' > data/one.csv\n"
                                                    "case $PWD in */0002) printf 3, >> data/one.csv;; esac\n")
        run = batch.start("good", monte_carlo(samples=3))
        runs.ACTIVE[run["id"]].finished.wait(10)
        folder = self.root / "data/runs" / run["id"]
        files = {n: sorted(f.name for f in (folder / n / "data").iterdir()) for n in ("0001", "0002")}
        self.assertEqual(files["0001"], ["one.csv.header", "one.csv.npy"])
        self.assertIn("one.csv", files["0002"])
        self.assertEqual(analysis.post_export(Request({"id": run["id"]}, {}, {}))["files"], 3)
        self.assertEqual((folder / "csv/0001_one.csv").read_text(), "t,a\n1.0,2.0\n")
        self.assertEqual((folder / "csv/0002_one.csv").read_text(), "t,a\n1,2\n3,")

    def fly_results(self, script, **changes):
        """Flies three samples with a sim made of this shell script. Returns (the batch's folder, its table)."""
        (self.root / "program-headless").write_text(f"#!/bin/sh\n{script}")
        record = self.wait(batch.start("good", monte_carlo(samples=3, **changes))["id"])
        self.assertEqual(record["state"], "done")
        return layout.RUNS / record["id"], analysis.make_table(analysis.load_batch(record["id"]), "one")

    def test_only_results_are_kept(self):
        self.setup("good")
        # every sample flies another height, and one never moves
        script = ("n=${PWD##*/000}\n"
                  "printf 't,altitude,mach,lat_deg,lon_deg,on_ground\\n0,0,0,1,2,1\\n1,%s00,0.%s,1,2,0\\n2,5,0,1.%s,2,1\\n' $n $n $n > data/one.csv\n"
                  "echo note > data/note.txt\n")
        _, full = self.fly_results(script)
        for names in (None, ["Max altitude", "Max Mach"]):
            folder, table = self.fly_results(script, results_only=True, results=names)
            self.assertEqual((table["flights"], table["landing"]), (False, names is None))
            shown = [c["name"] for c in table["columns"] if c["kind"] == "metric"]
            self.assertEqual(shown, names or [c["name"] for c in full["columns"] if c["kind"] == "metric"])
            for name in shown:
                self.assertEqual(clean(table["stats"][name]), clean(full["stats"][name]), name)
            self.assertEqual(table["stats"]["Max altitude"]["max"], 300)
            self.assertEqual([f.name for f in (folder / "0001/data").iterdir()], ["note.txt"])  # not from the sim, so it stays
            self.assertTrue((folder / "0001/results.json").exists())
            source = next(s for s in analysis.get_sources(None)["runs"] if s["id"] == folder.name)
            self.assertEqual((source["rockets"], source["flights"]), (["one"], False))
        # the sim was only asked for what these two need
        self.assertIn("export_columns: [t, altitude, mach]", self.config(folder.name, "0001", "good"))
        self.assertNotIn("export_columns", (self.root / "config/good/rocket.yaml").read_text())

    def test_a_flight_stays_if_it_can_not_be_read(self):
        self.setup("good")
        folder, table = self.fly_results("printf 't,altitude\\n1,7\\n' > data/one.csv\n"
                                         "case $PWD in */0002) printf 2, >> data/one.csv;; esac\n", results_only=True, results=["Max altitude"])
        self.assertEqual([(folder / n / "data/one.csv").exists() for n in ("0001", "0002")], [False, True])
        self.assertEqual(table["stats"]["Max altitude"]["n"], 3)
        self.assertIn("kept the flight data of sample 0002: one.csv is empty or incomplete", self.texts(folder.name))

    def test_a_failed_sample_does_not_stop_the_batch(self):
        record = self.wait(batch.start(self.setup("picky"), sweep({"path": FUEL, "values": [400, 500]}))["id"])
        self.assertEqual((record["state"], record["message"]), ("done", "1 of 2 samples failed"))
        self.assertEqual(self.states(record["id"]), ["failed", "done"])
        self.assertIn("sample 0001 failed: config error: bad fuel", self.texts(record["id"]))

    def test_crash_line_is_the_message(self):
        record = self.wait(batch.start(self.setup("chatty"), sweep({"path": FUEL, "values": [1]}))["id"])
        self.assertIn("CRASH at t = 3.00 s", self.samples(record["id"])[0]["message"])
        self.assertEqual(self.states(record["id"]), ["done"])

    def test_failed_build(self):
        record = self.wait(batch.start(self.setup("nobuild"), monte_carlo(samples=3))["id"])
        self.assertEqual((record["state"], self.states(record["id"])), ("failed", ["stopped"] * 3))
        self.assertIn("boom", record["message"])

    def test_stop(self):
        record = batch.start(self.setup("slow"), monte_carlo(samples=30, workers=2))
        self.wait_for(lambda: sum(i.startswith(f"{record['id']}/") for i in runs.ACTIVE) == 2)
        began = time.monotonic()
        self.assertEqual(runs.stop(record["id"])["state"], "stopped")
        self.assertLess(time.monotonic() - began, 1)
        self.assertEqual(self.states(record["id"]), ["stopped"] * 30)
        self.assertEqual(runs.ACTIVE, {})

    def test_stop_interrupts_the_work_on_finished_flights(self):
        self.setup("good")
        (self.root / "program-headless").write_text("#!/bin/sh\n{ echo t,altitude; seq -f '%g,1' 2000; } > data/one.csv\n")
        parse = csvdata.parse_rows

        def slow_parse(*arguments):
            time.sleep(0.05)
            return parse(*arguments)
        for results_only, state in ((True, "stopped"), (False, "done")):
            with mock.patch.object(csvdata, "BLOCK", 50), mock.patch.object(csvdata, "parse_rows", side_effect=slow_parse) as parsing:
                record = batch.start("good", monte_carlo(samples=2, workers=2, results_only=results_only))
                self.wait_for(lambda: parsing.call_count > 4)
                began = time.monotonic()
                self.assertEqual(runs.stop(record["id"])["state"], "stopped")
                self.assertLess(time.monotonic() - began, 1)
            self.assertEqual(self.states(record["id"]), [state] * 2)
            for sample in ("0001", "0002"):
                self.assertEqual((layout.RUNS / record["id"] / sample / "data/one.csv").read_text().count("\n"), 2001)

    def test_editing_the_setup_does_not_reach_a_running_batch(self):
        setup = self.setup("good")
        rocket, curve = self.root / "config/good/rocket.yaml", self.root / "config/good/thrust_curves/a.csv"
        fly, edited = runs.fly, []

        def edit_after_first(*arguments):
            fly(*arguments)
            if not edited:
                edited.append(rocket.write_text(rocket.read_text().replace("dry_mass: 100.0", "dry_mass: 777.0")))
                curve.write_text("0,7777\n5,7777\n")
                (self.root / "program-headless").write_text("#!/bin/sh\nexit 1\n")
        with mock.patch.object(runs, "fly", edit_after_first):
            record = self.wait(batch.start(setup, sweep({"path": FUEL, "from": 1, "to": 5, "count": 5}, workers=1))["id"])
        self.assertIn("777.0", rocket.read_text())
        self.assertEqual(self.states(record["id"]), ["done"] * 5)
        for sample in ("0001", "0002", "0005"):
            self.assertIn("dry_mass: 100.0", self.config(record["id"], sample, setup))
            self.assertIn("1000", self.config(record["id"], sample, setup, "thrust_curves/a.csv"))

    def test_a_build_does_not_reach_a_running_batch(self):
        setup = self.setup("flown")
        rocket, library = self.root / "config/flown/rocket.yaml", self.root / "build/controllers/flown/fc.so"
        rocket.write_text(rocket.read_text().replace("name: one", "name: one\n    fc: fc"))
        library.parent.mkdir(parents=True)
        library.write_text("old\n")
        fly = runs.fly

        def rebuild_after(*arguments):
            fly(*arguments)
            library.write_text("new\n")
        with mock.patch.object(runs, "fly", rebuild_after):
            record = self.wait(batch.start(setup, sweep({"path": FUEL, "values": [1, 2, 3]}, workers=1))["id"])
        for sample in ("0001", "0003"):
            self.assertIn("old", self.texts(f"{record['id']}/{sample}"))
        self.assertEqual(library.read_text(), "new\n")

    def test_thrust_scale(self):
        setup = self.setup("good")
        record = self.wait(batch.start(setup, sweep({"path": SCALE, "values": [1, 2]}))["id"])
        self.assertEqual(self.states(record["id"]), ["done", "done"])
        for sample, thrust in (("0001", 1000), ("0002", 2000)):
            curves = layout.RUNS / record["id"] / sample / "config/good/thrust_curves"
            rows = [line.split(",") for file in curves.iterdir() for line in file.read_text().split() if line[0].isdigit()]
            self.assertEqual([float(row[1]) for row in rows], [thrust, thrust])
            self.assertNotIn("thrust_scale", self.config(record["id"], sample, setup))

    def test_left_over_batch(self):
        record = self.wait(batch.start(self.setup("good"), monte_carlo(samples=2))["id"])
        folder = layout.RUNS / record["id"]
        saved = layout.read_json(folder / "batch.json")
        saved["samples"][1]["state"] = "running"
        layout.write_json(folder / "batch.json", saved)
        layout.write_json(folder / "run.json", {**record, "state": "running"})
        self.assertEqual(runs.get_record(record["id"])["state"], "stopped")
        self.assertEqual(self.states(record["id"]), ["done", "stopped"])
