import shutil
import tempfile
import time
import unittest
from pathlib import Path
from unittest import mock

from backend import layout, runs
from backend.layout import ApiError
from backend.server import Request

ROCKET = """rockets:
  - name: one
    track_data: true
    nosecone_mass: 0.0
    stage:
      - id: 1
        geometry: {shape: cylinder, radius: 0.5}
        dry_mass: 100.0 # kept
        fuel_mass: 500.0
        length: 5.0
        thrust_curve: thrust_curves/a.csv
"""

# the setup's name says how the fake sim behaves
PROGRAM = r"""#!/bin/sh
[ -t 1 ] || echo "not a terminal"
case $1 in
  fails) echo "fc error: can't load 'x.so'"; echo "build it"; exit 1;;
  segfault) kill -SEGV $$;;
  slow) echo "t,alt" > data/one.csv; echo started; exec sleep 30;;
  stubborn) trap "" TERM; echo started; while true; do sleep 0.05; done;;
  chatty) i=0; while [ $i -lt 300 ]; do echo "step $i"; i=$((i+1)); done; echo "CRASH at t = 3.00 s: one hit the ground at 9.0 m/s";;
  flown) cat build/controllers/flown/fc.so;;
  picky) grep -q "fuel_mass: 500" config/picky/rocket.yaml || { echo "config error: bad fuel"; exit 1; };;
esac
printf '\033[31mred\033[0m\r\n'
echo "t,alt" > data/one.csv
"""

MAKEFILE = """all headless controllers:
	@echo make $@ $(SETUP)
ifeq ($(SETUP),nobuild)
	@echo "fc.cpp:1:1: error: boom"; exit 1
endif
"""


class TempRoot(unittest.TestCase):
    """Points the launcher at a small fake repo."""

    def setUp(self):
        self.root = Path(tempfile.mkdtemp()).resolve()
        self.addCleanup(shutil.rmtree, self.root, ignore_errors=True)
        root = self.root
        places = mock.patch.multiple(layout, ROOT=root, CONFIG=root / "config", BUILD=root / "build", DATA=root / "data",
                                     RUNS=root / "data/runs", TRASH=root / "data/trash")
        places.start()
        self.addCleanup(places.stop)
        self.addCleanup(self.stop_everything)
        for folder in ("src", "build"):
            (root / folder).mkdir()
            (root / folder / "keep").write_text("keep")
        (root / "Makefile").write_text(MAKEFILE)
        (root / "program-headless").write_text(PROGRAM)
        (root / "program-headless").chmod(0o755)

    def stop_everything(self):
        for run_id in [i for i in runs.ACTIVE if "/" not in i]:
            runs.stop(run_id)
        runs.records.clear()
        runs.sizes.clear()

    def setup(self, name):
        folder = self.root / "config" / name
        (folder / "thrust_curves").mkdir(parents=True)
        (folder / "rocket.yaml").write_text(ROCKET)
        (folder / "sim.yaml").write_text("time_step: 0.01\nmax_time: 10\n")
        (folder / "thrust_curves/a.csv").write_text("0,1000\n5,1000\n")
        return name

    def wait(self, run_id, seconds=10):
        if run := runs.ACTIVE.get(run_id):
            self.assertTrue(run.finished.wait(seconds), "the run did not end")
        return runs.get_record(run_id)

    def wait_for(self, condition, seconds=10):
        end = time.monotonic() + seconds
        while not condition():
            self.assertLess(time.monotonic(), end, "waited too long")
            time.sleep(0.01)

    def fly(self, name):
        return self.wait(runs.start(self.setup(name), "headless")["id"])

    def log(self, run_id, first=0):
        return runs.get_log(Request({"id": run_id}, {"from": str(first)}, None))

    def texts(self, run_id):
        return [line["text"] for line in self.log(run_id)["lines"]]


class Runs(TempRoot):
    def test_run(self):
        record = runs.start(self.setup("good"), "headless", {"sim.max_time": 5}, "  my   run ")
        self.assertEqual((record["label"], record["rockets"], record["tracked"]), ("my run", ["one"], ["one"]))
        done = self.wait(record["id"])
        self.assertEqual((done["state"], done["exit_code"], done["message"]), ("done", 0, ""))
        folder = layout.RUNS / record["id"]
        self.assertTrue((folder / "data/one.csv").exists())
        self.assertFalse((folder / "src").is_symlink())  # only for a window
        self.assertIn("max_time: 5", (folder / "config/good/sim.yaml").read_text())
        self.assertIn("max_time: 10", (self.root / "config/good/sim.yaml").read_text())
        self.assertIn("red", self.texts(record["id"]))
        self.assertNotIn("not a terminal", self.texts(record["id"]))
        self.assertEqual(runs.get_run(Request({"id": record["id"]}, {}, None))["config"]["sim"]["max_time"], 5)

    def test_reasons(self):
        for name, message in (("fails", "fc error: can't load 'x.so'"), ("segfault", "crashed (segmentation fault)"),
                              ("nobuild", "build failed: fc.cpp:1:1: error: boom")):
            record = self.fly(name)
            self.assertEqual((record["state"], record["message"]), ("failed", message))
            self.assertEqual(self.log(record["id"])["lines"][-1]["level"], "error")

    def test_missing_program(self):
        (self.root / "program-headless").unlink()
        self.assertIn("could not start", self.fly("good")["message"])

    def test_log_limit(self):
        with mock.patch.object(runs, "LOG_LINES", 50), mock.patch.object(runs.Run.__init__, "__defaults__", (50,)):
            record = self.fly("chatty")
        lines = self.log(record["id"])["lines"]
        self.assertEqual(len(lines), 53)
        self.assertEqual([line["level"] for line in lines[-3:]], ["warn", "event", "info"])
        self.assertIn("CRASH", record["message"])
        tail = self.log(record["id"], 51)
        self.assertEqual(([line["n"] for line in tail["lines"]], tail["next"]), ([51, 52], 53))

    def test_log_is_the_same_live_and_from_disk(self):
        record = runs.start(self.setup("slow"), "headless")
        self.wait_for(lambda: "started" in self.texts(record["id"]))
        live = self.log(record["id"])["lines"]
        runs.stop(record["id"])
        self.assertEqual(self.log(record["id"])["lines"][:len(live)], live)

    def test_stop(self):
        record = runs.start(self.setup("slow"), "headless")
        self.wait_for(lambda: "started" in self.texts(record["id"]))
        with self.assertRaises(ApiError):
            runs.delete(record["id"])
        began = time.monotonic()
        self.assertEqual(runs.stop(record["id"])["state"], "stopped")
        self.assertLess(time.monotonic() - began, 1)
        self.assertTrue((layout.RUNS / record["id"] / "data/one.csv").exists())

    def test_stop_kills_what_ignores_it(self):
        record = runs.start(self.setup("stubborn"), "headless")
        self.wait_for(lambda: "started" in self.texts(record["id"]))
        with mock.patch.object(runs, "KILL_AFTER", 0.2):
            stopped = runs.stop(record["id"])
        self.assertEqual((stopped["state"], stopped["exit_code"]), ("stopped", -9))

    def test_stop_while_waiting_for_a_build(self):
        with runs.BUILD_LOCK:
            record = runs.start(self.setup("good"), "headless")
            self.assertEqual(runs.get_record(record["id"])["state"], "queued")
            self.assertEqual(runs.stop(record["id"])["state"], "stopped")

    def test_same_second(self):
        name = self.setup("good")
        ids = {runs.start(name, "headless")["id"] for _ in range(4)}
        self.assertEqual(len(ids), 4)
        for run_id in ids:
            self.assertEqual(self.wait(run_id)["state"], "done")
        self.assertEqual({r["id"] for r in runs.list_runs()}, ids)

    def test_bad_requests_leave_nothing(self):
        self.setup("good")
        for arguments in (("nope", "headless"), ("good", "other"), ("../good", "headless"), ("good", "headless", {"sim.a.b.c": 1, "rocket.rockets.7.x": 1})):
            with self.assertRaises(ApiError):
                runs.start(*arguments)
        self.assertEqual(runs.list_runs(), [])
        self.assertEqual(list(layout.RUNS.iterdir()) if layout.RUNS.exists() else [], [])

    def test_delete_keeps_what_links_point_to(self):
        record = self.fly("good")
        runs.delete(record["id"])
        self.assertEqual(list(layout.RUNS.iterdir()), [])
        self.assertTrue((self.root / "src/keep").exists() and (self.root / "build/keep").exists())

    def test_delete_stays_in_runs(self):
        layout.RUNS.mkdir(parents=True)
        (layout.RUNS / "link").symlink_to(self.root / "src")
        for run_id in ("link", "..", "../..", "a/../..", ""):
            with self.assertRaises(ApiError):
                runs.delete(run_id)
        self.assertTrue((self.root / "src/keep").exists())

    def test_left_over_from_another_launcher(self):
        record = self.fly("good")
        path = layout.RUNS / record["id"] / "run.json"
        layout.write_json(path, {**record, "state": "running"})
        with open(path.with_name("log.txt")) as log:  # as if another launcher still ran it
            runs.fcntl.flock(log, runs.fcntl.LOCK_EX)
            self.assertEqual(runs.get_record(record["id"])["state"], "running")
        self.assertEqual(runs.get_record(record["id"])["state"], "stopped")
        self.assertEqual(layout.read_json(path)["state"], "stopped")

    def test_label(self):
        record = self.fly("good")
        runs.set_label(record["id"], "new")
        self.assertEqual(runs.list_runs()[0]["label"], "new")

    def test_listing_many_is_fast(self):
        record = self.fly("good")
        for i in range(500):
            folder = layout.RUNS / f"r{i}"
            folder.mkdir()
            layout.write_json(folder / "run.json", {**record, "id": folder.name})
        runs.list_runs()
        began = time.monotonic()
        self.assertEqual(len(runs.list_runs()), 501)
        self.assertLess(time.monotonic() - began, 0.2)


class Text(unittest.TestCase):
    def test_levels(self):
        for source, level, text in (
                ("sim", "event", "COLLISION at t = 1.00 s: a hit b at 3.0 m/s"),
                ("sim", "error", "config error: 'x' rocket 0 must define at least one stage entry"),
                ("sim", "warn", "config error: 'x' gravity must be j2 or inverse_square, using j2"),
                ("sim", "warn", "config error: rocket 0 fins only work on a cylinder stage, ignoring"),
                ("sim", "warn", "WARNING: GLFW: something"),
                ("sim", "info", "pitch error: 0.2"),
                ("build", "error", "make: *** [Makefile:3: x] Error 1"),
                ("build", "warn", "a.cpp:1:2: warning: unused variable"),
                ("launcher", "info", "10 of 20 done, 1 failed")):
            self.assertEqual(runs.classify(source, text), level, text)

    def test_clean_line(self):
        self.assertEqual(runs.clean_line(b"\x1b[1;31mred\x1b[0m\ttab\r"), "red\ttab")
        self.assertEqual(runs.clean_line(b" 10%\r 90%\r100%"), "100%")


if __name__ == "__main__":
    unittest.main()
