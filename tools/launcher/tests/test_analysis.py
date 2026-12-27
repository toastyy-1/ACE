import json
import shutil
import tempfile
import unittest
from pathlib import Path
from unittest import mock

import numpy as np

from backend import analysis, layout
from backend.dataset import Dataset, Definitions, Pair
from backend.csvdata import Table
from backend.layout import ApiError
from backend.server import Request, clean

FOLDER = tempfile.TemporaryDirectory()
RUNS = Path(FOLDER.name) / "runs"
BATCH, STUDY, SATS = "test-analysis-mc", "test-analysis-study", "test-analysis-sats"
MASS, LAT = "rocket.rockets.0.nosecone_mass", "rocket.rockets.0.target_lat"
PLOTS = {
    "views": {"One": ["a"]},
    "channels": {"twice": "2*height [m]", "far": "sep*2", "off": "lat_deg - target_lat"},
    "metrics": {"Top": "peak(height)", "Tilt": {"expr": "peak(tilt)", "help": "h"}, "Mass": "nosecone_mass", "Nope": "peak(nope)"},
    "events": {"up": "height > 50", "never": "nope"},
    "display_units": {"rad": "deg"},
    "columns": {"Flight": {"t": "time [s]", "height": "height [m]", "tilt": "[rad]"}, "Separation": {"sep": "[m]"}},
}
CONFIG = "rockets:\n  - {name: r, target_lat: 10.0, target_lon: 20.0, nosecone_mass: 5, fc: x}\n"


def post(handler, **body):
    return clean(handler(Request({}, {}, body)))


def write_run(folder, record, csvs):
    (folder / "data").mkdir(parents=True)
    config = folder / "config" / record["setup"]
    config.mkdir(parents=True)
    (config / "rocket.yaml").write_text(CONFIG)
    (folder / "run.json").write_text(json.dumps({"id": folder.name, "label": "", "started": 1, "state": "done", **record}))
    (folder / "log.txt").write_text("")
    for name, columns in csvs.items():
        rows = np.column_stack(list(columns.values()))
        (folder / "data" / f"{name}.csv").write_text("\n".join([",".join(columns), *(",".join(map(repr, map(float, r))) for r in rows)]) + "\n")


def flight(top, end=10.0, lat=10.0, lon=20.0):
    t = np.arange(0, end + 0.5)
    shape = np.sin(np.pi * t / end)
    return {"t": t, "height": top * shape, "tilt": shape, "lat_deg": np.linspace(0, lat, len(t)), "lon_deg": np.linspace(0, lon, len(t)),
            "on_ground": (t == end) * 1.0}


def satellite(offset, speed):
    """Moves along x, `offset` to the side."""
    t = np.arange(0, 101, 7.0)
    zero = np.zeros(len(t))
    return {"t": t, "rx": 7e6 + speed * t, "ry": zero + offset, "rz": zero, "vx": zero + speed, "vy": zero, "vz": zero, "altitude": zero + 6e5}


def write_batch(name, kind, samples, variations=()):
    folder = RUNS / name
    write_run(folder, {"kind": "batch", "setup": "s", "rockets": ["r"]}, {})
    listed = []
    for n, (values, columns) in enumerate(samples, 1):
        sample = f"{n:04}"
        if columns:
            write_run(folder / sample, {"id": f"{name}/{sample}", "kind": "sample", "setup": "s", "rockets": ["r"]}, {"r": columns})
        listed.append({"id": sample, "values": values, "state": "done" if columns else "failed", "exit_code": 0, "message": ""})
    listed.append({"id": "0099", "values": {}, "state": "running", "exit_code": None, "message": ""})
    (folder / "batch.json").write_text(json.dumps({"definition": {"kind": kind, "variations": [{"path": p} for p in variations]}, "samples": listed}))


class WithData(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        for module, name, path in ((analysis, "PLOTS", RUNS.parent / "plots.json"), (analysis, "DATA", RUNS.parent), (layout, "RUNS", RUNS),
                                   (layout, "OWN_PLOTS", RUNS.parent / "own" / "plots.local.json")):
            cls.enterClassContext(mock.patch.object(module, name, path))
        cls.enterClassContext(mock.patch.object(analysis.setups, "parameters", return_value=[{"path": MASS, "label": "Mass", "unit": "kg"}], create=True))
        cls.addClassCleanup(shutil.rmtree, RUNS, True)
        # heavier flies lower, sample 3 failed, and the target differs in sample 2
        write_batch(BATCH, "monte_carlo", [({MASS: 1.0, LAT: 10.0}, flight(300, lat=10.1)), ({MASS: 2.0, LAT: 11.0}, flight(200, 8, lat=11.0, lon=20.1)),
                                           ({MASS: 9.0, LAT: 10.0}, None), ({MASS: 3.0, LAT: 10.0}, flight(100, lat=9.9))])
        study = [{MASS: 5.0, LAT: 10.0}, {MASS: 4.0, LAT: 10.0}, {MASS: 6.0, LAT: 10.0}, {MASS: 5.0, LAT: 9.0}, {MASS: 5.0, LAT: 11.0}]
        write_batch(STUDY, "sensitivity", [(v, flight(top)) for v, top in zip(study, (200, 210, 190, 150, 250))], (MASS, LAT))
        write_run(RUNS / SATS, {"kind": "run", "setup": "s", "rockets": ["a", "b"]}, {"a": satellite(0, 0), "b": satellite(30, -3)})

    def setUp(self):
        analysis.PLOTS.write_text(json.dumps(PLOTS))
        layout.OWN_PLOTS.unlink(missing_ok=True)
        analysis._definitions.values.clear()


class Plots(WithData):
    source = f"{BATCH}/0001:r"

    def plot(self, spec, **more):
        return post(analysis.post_plot, sources=[self.source], spec=spec, **more)

    def test_units_and_labels(self):
        p = self.plot("Tilt: tilt, twice as b")
        self.assertEqual([(s["label"], s["unit"], s["y_index"], s["source"]) for s in p["series"]], [("tilt", "deg", 0, self.source), ("b", "m", 1, self.source)])
        self.assertAlmostEqual(max(p["series"][0]["y"]), 180 / np.pi)
        self.assertEqual((p["title"], p["x"]["label"], p["x"]["unit"], p["x"]["is_time"]), ("Tilt", "time", "s", True))
        self.assertEqual(self.plot("height vs tilt")["title"], "height vs tilt")

    def test_events(self):
        self.assertEqual(self.plot("height")["events"], [{"t": 1.0, "label": "up", "source": self.source}])
        self.assertEqual(self.plot("height", events=False)["events"], [])

    def test_problems(self):
        p = self.plot("height, nope")
        self.assertEqual((len(p["series"]), p["problems"]), (1, ['no "nope" in r']))
        self.assertEqual(self.plot("sep")["problems"], ["Needs two or more rockets of the same run."])
        self.assertIn("no data for x", post(analysis.post_plot, sources=[f"{SATS}:x"], spec="t")["problems"][0])
        for source in ("files:../../x", "files:.x", "../x:y"):
            self.assertEqual(post(analysis.post_plot, sources=[source], spec="t")["series"], [])

    def test_range(self):
        self.assertEqual(self.plot("height", range=[2.5, 5])["series"][0]["x"], [2, 3, 4, 5, 6])
        self.assertEqual(self.plot("height", range=[2.2, 2.4])["series"][0]["x"], [2, 3])

    def test_range_on_an_axis_that_comes_back(self):
        s = self.plot("t vs height", range=[100, 200])["series"][0]
        gap = s["y"].index(None)
        self.assertEqual((s["y"][:gap], s["y"][gap + 1:]), ([1, 2, 3], [7, 8, 9]))
        self.assertNotIn(None, s["t"] + s["x"])

    def test_channels(self):
        found = {c["name"]: c for c in post(analysis.post_channels, source=self.source)}
        self.assertEqual((found["tilt"]["unit"], found["twice"]["derived"], found["nosecone_mass"]["constant"]), ("deg", True, 5))
        self.assertNotIn("sep", found)
        self.assertNotIn("far", found)
        self.assertIn("sep", {c["name"] for c in post(analysis.post_channels, source=f"{SATS}:a")})

    def test_latest(self):
        found = post(analysis.post_latest, sources=[self.source, "files:none"], channels=["t", "tilt", "nope"])
        self.assertEqual((found[0]["t"], found[0]["rows"], found[0]["values"][0]["value"], found[0]["values"][2]["value"]), (10, 11, 10, None))
        self.assertEqual((found[1]["rows"], found[1]["t"]), (0, None))

    def test_sources(self):
        runs = {r["id"]: r for r in clean(analysis.get_sources(None))["runs"]}
        self.assertEqual(runs[BATCH]["samples"], ["0001", "0002", "0004"])
        self.assertEqual((runs[SATS]["rockets"], runs[SATS]["samples"]), (["a", "b"], None))


class Thinning(unittest.TestCase):
    def test_keeps_peaks_and_ends(self):
        t = np.arange(100_000.0)
        y = np.sin(t / 5000)
        y[40_321], y[70_007] = 9, -9
        s = analysis.make_series(t, y, t, None, 500)
        self.assertLessEqual(len(s["x"]), 510)
        self.assertEqual((s["x"][0], s["x"][-1], s["y"].max(), s["y"].min()), (0, 99_999, 9, -9))

    def test_loop(self):
        a = np.linspace(0, 2 * np.pi, 50_001)
        s = analysis.make_series(np.cos(a), np.sin(a), a, None, 400)
        self.assertLessEqual(len(s["x"]), 410)
        np.testing.assert_allclose((s["x"].min(), s["x"].max(), s["y"].min(), s["y"].max()), (-1, 1, -1, 1), atol=1e-9)
        self.assertTrue((np.diff(s["t"]) > 0).all())

    def test_nan(self):
        t = np.arange(1000.0)
        s = analysis.make_series(t, np.where(t < 500, np.nan, t), t, None, 100)
        self.assertEqual(np.nanmin(s["y"]), 500)
        self.assertTrue(np.isnan(s["y"][:25]).all())


class Saving(WithData):
    def save(self, section, name, value):
        return post(analysis.post_plots, section=section, name=name, value=value)

    def test_saves_and_removes(self):
        self.assertIn("peak", self.save("metrics", " Low ", {"expr": "lowest(height)", "help": "x"})["functions"])
        self.assertIn("Low", json.loads(layout.OWN_PLOTS.read_text())["metrics"])
        self.assertNotIn("Low", self.save("metrics", "Low", None)["metrics"])
        self.assertEqual(self.save("views", "Two", ["a", "b"])["views"]["Two"], ["a", "b"])
        self.assertEqual(self.save("channels", "c", "twice + 1")["channels"]["c"], "twice + 1")
        self.assertEqual(json.loads(analysis.PLOTS.read_text()), PLOTS)  # it is in git

    def test_own_entries_go_over_shared_ones(self):
        self.assertNotIn("twice", self.save("channels", "twice", None)["channels"])
        self.assertEqual(self.save("channels", "twice", "3*height")["channels"]["twice"], "3*height")
        self.assertEqual(self.save("channels", "twice", PLOTS["channels"]["twice"])["channels"]["twice"], PLOTS["channels"]["twice"])
        self.assertEqual(json.loads(layout.OWN_PLOTS.read_text()), {"channels": {}})

    def test_refuses(self):
        for section, name, value in (("channels", "norm", "1"), ("channels", "sep", "1"), ("channels", "height", "1"), ("channels", "a b", "1"),
                                     ("channels", "c", "1 +"), ("channels", "c", "c + 1"), ("channels", "twice", "far + twice"), ("views", "v", "a"),
                                     ("events", "e", "1"), ("metrics", "", "1"), ("metrics", "m", {"help": "x"})):
            with self.subTest(section=section, name=name, value=value), self.assertRaises(ApiError):
                self.save(section, name, value)
        self.assertFalse(layout.OWN_PLOTS.exists())


class Separation(WithData):
    def test_against_geometry(self):
        # b moves away from its closest point at the start, 30 m to the side
        found = post(analysis.post_separation, sources=[f"{SATS}:a", f"{SATS}:b"], keep_out=50)["approaches"]
        self.assertEqual(len(found), 1)
        self.assertEqual((found[0]["pair"], found[0]["t"], found[0]["note"]), ("a – b", 0, "at the start of the data"))
        self.assertAlmostEqual(found[0]["sep"], 30)
        self.assertAlmostEqual(found[0]["inside"], 40 / 3)  # 3-4-5 triangle: 40 m along x

    def pair(self, a, b, hit=None, **columns):
        defs = Definitions(PLOTS)
        return Pair(*(Dataset(n, Table(list(c), np.array(list(c.values())), i), defs) for i, (n, c) in enumerate((("a", {**a, **columns}), ("b", b)))), hit)

    def test_between_rows(self):
        b = satellite(30, -3)
        b["rx"] += 100  # passes at t = 100/3, between two rows
        p = self.pair(satellite(0, 0), b)
        self.assertEqual(len(p.approaches), 1)
        self.assertAlmostEqual(p.approaches[0]["t"], 100 / 3, 6)
        self.assertAlmostEqual(p.approaches[0]["sep"], 30, 6)
        self.assertEqual((len(p.eval("altitude")[0]), p.approaches[0]["note"]), (p.rows, ""))
        self.assertAlmostEqual(p.time_inside(p.approaches, 50)[0], 80 / 3, 6)
        self.assertEqual(p.time_inside(p.approaches, 10)[0], 0)
        self.assertEqual(p.event_list[-1][1], "closest")

    def test_smooth_curve(self):
        # one row every 7 s, but the curve is right in between
        p = self.pair(satellite(0, 0), self.passing(0.5))
        t, sep = p.own["t"], p.own["sep"]
        for side in (-1, 1):
            near = (side * (t - 50) > 0) & (abs(t - 50) < 7)
            self.assertGreater(near.sum(), 15)
        np.testing.assert_allclose(sep, np.hypot(0.5, 3000 * (t - 50)), rtol=1e-6)

    def test_smooth_next_to_a_row(self):
        # the closest point is where a row is, so the curve has to reach over it
        b = satellite(0.5, 3000)
        b["rx"] -= 49 * 3000
        t = self.pair(satellite(0, 0), b).own["t"]
        self.assertGreater(((t > 49) & (t < 50)).sum(), 10)
        self.assertGreater(((t < 49) & (t > 48)).sum(), 10)

    def passing(self, miss, speed=3000):
        b = satellite(miss, speed)
        b["rx"] -= 50 * speed
        return b

    def test_impact(self):
        # the closest point is within the step before the logged time
        p = self.pair(satellite(0, 0), self.passing(0.5), {"t": 50.01, "step": 0.01, "pair": True})
        nearest = p.approaches[0]
        self.assertTrue(nearest["impact"])
        self.assertAlmostEqual(nearest["t"], 50, places=5)
        self.assertAlmostEqual(nearest["sep"], 0.5, places=4)
        self.assertEqual((p.rows - 1, p.own["impact"][-1], p.own["impact"][-2]), (nearest["row"], 1, 0))
        # a slow bump touches long before the centers are closest
        p = self.pair(satellite(0, 0), self.passing(0, 0.5), {"t": 40.0, "step": 0.01, "pair": True})
        self.assertEqual([(a["t"], a["sep"], a["impact"]) for a in p.approaches], [(40, 5, True)])
        # one of them hit something else
        p = self.pair(satellite(0, 0), self.passing(0.5), {"t": 20.0, "step": 0.01, "pair": False})
        self.assertEqual((p.t[-1], p.own["impact"].max(), p.approaches[0]["impact"]), (20, 0, False))

    def test_impact_comes_from_the_log(self):
        log = RUNS / SATS / "log.txt"
        self.addCleanup(log.write_text, "")
        log.write_text("1\tsim\tCOLLISION at t = 14.00 s: b hit a at 3.0 m/s\n")
        sources = [f"{SATS}:a", f"{SATS}:b"]
        nearest = post(analysis.post_separation, sources=sources, keep_out=50)["approaches"][0]
        self.assertEqual((nearest["impact"], nearest["t"]), (True, 14))
        plot = post(analysis.post_plot, sources=sources, spec="sep, impact")
        self.assertIn("impact", [e["label"] for e in plot["events"]])
        self.assertEqual(plot["series"][0]["x"][-1], 14)

    def test_batch_prefers_the_rocket_that_was_hit(self):
        folder = RUNS / "test-analysis-three"
        self.addCleanup(shutil.rmtree, folder)
        # c looks closer than b, but b is the one that was hit
        for name, values in (("", {}), ("0001", {"a": satellite(0, 0), "b": satellite(30, -3), "c": satellite(5, 0)})):
            write_run(folder / name, {"kind": "sample" if name else "batch", "setup": "s", "rockets": ["a", "b", "c"]}, values)
        sample = {"id": "0001", "values": {}, "state": "done"}
        batch = analysis.Batch(folder.name, {"setup": "s", "rockets": ["a", "b", "c"]}, {"samples": [sample]})
        opened = lambda rocket: batch.open(sample, rocket, Definitions(PLOTS), True)
        self.assertEqual((opened("a").b.name, opened("a").own["impact"][-1]), ("c", 0))
        (folder / "0001" / "log.txt").write_text("1\tsim\tCOLLISION at t = 14.00 s: a hit b at 3.0 m/s\n")
        self.assertEqual((opened("a").b.name, opened("a").own["impact"][-1]), ("b", 1))
        self.assertEqual(opened("c").own["impact"][-1], 0)

    def test_share(self):
        none, some = analysis.share_of(np.zeros(300)), analysis.share_of(np.array([1, 0, 0, 0, np.nan, 1, 0, 0, 0, 0, 0]))
        self.assertEqual((none["share"], none["share_low"]), (0, 0))
        self.assertAlmostEqual(none["share_high"], 1.26, places=2)
        self.assertEqual((some["hits"], some["share"]), (2, 20))
        self.assertAlmostEqual(some["share_low"], 5.67, places=2)
        self.assertAlmostEqual(some["share_high"], 50.98, places=2)

    def test_on_the_ground(self):
        a, b = satellite(0, 0), satellite(30, 3)
        a["on_ground"] = b["on_ground"] = np.ones(len(a["t"]))
        self.assertEqual(self.pair(a, b).approaches, [])

    def test_no_common_time(self):
        late = satellite(0, 0)
        late["t"] = late["t"] + 1000
        with self.assertRaisesRegex(ApiError, "no time in common"):
            self.pair(satellite(0, 0), late)

    def test_plot(self):
        p = post(analysis.post_plot, sources=[f"{SATS}:a", f"{SATS}:b"], spec="far, sep")
        self.assertEqual([(s["source"], s["plain"]) for s in p["series"]], [(f"{SATS}:a – {SATS}:b", True)] * 2)


class Batches(WithData):
    def ask(self, handler, **more):
        return post(handler, batch=BATCH, rocket="r", **more)

    def test_table(self):
        table = self.ask(analysis.post_table)
        self.assertEqual([c["name"] for c in table["columns"]], [MASS, LAT, "Top", "Tilt", "Mass", "Nope"])
        self.assertEqual([c["unit"] for c in table["columns"]], ["kg", "", "m", "deg", "", ""])
        self.assertEqual([(r["sample"], r["state"]) for r in table["rows"]], [("0001", "done"), ("0002", "done"), ("0003", "failed"), ("0004", "done")])
        self.assertEqual(table["rows"][2]["values"], [9, 10, None, None, None, None])
        self.assertEqual(table["rows"][3]["values"][2:], [100, table["rows"][3]["values"][3], 3, None])  # Mass is what the sample flew with
        self.assertEqual((table["stats"]["Top"]["n"], table["stats"]["Top"]["mean"], table["stats"]["Top"]["std"]), (3, 200, 100))
        self.assertEqual(table["stats"]["Nope"]["n"], 0)

    def test_new_metric_shows_up(self):
        self.ask(analysis.post_table)
        post(analysis.post_plots, section="metrics", name="End", value="last(t)")
        self.assertEqual(self.ask(analysis.post_table)["rows"][1]["values"][-1], 8)

    def test_csv(self):
        text = analysis.get_table_csv(Request({}, {"batch": BATCH, "rocket": "r"}, None)).body.decode().split("\n")
        self.assertTrue(text[0].startswith("sample,state,Mass [kg]"))
        self.assertEqual(text[3], "0003,failed,9.0,10.0,,,,")

    def test_histogram(self):
        h = self.ask(analysis.post_histogram, column="Top", bins=4)
        self.assertEqual((h["counts"], h["edges"], h["unit"]), ([1, 0, 1, 1], [100, 150, 200, 250, 300], "m"))
        self.assertEqual(sum(self.ask(analysis.post_histogram, column="Top", bins=None)["counts"]), 3)
        self.assertEqual(self.ask(analysis.post_histogram, column="Nope")["counts"], [])
        with self.assertRaises(ApiError):
            self.ask(analysis.post_histogram, column="missing")

    def test_sensitivity(self):
        found = self.ask(analysis.post_sensitivity, column="Top")
        self.assertEqual(found[0]["path"], MASS)
        self.assertAlmostEqual(found[0]["correlation"], -1)
        self.assertAlmostEqual(found[0]["slope"], -100)
        self.assertIsNone(found[0]["low"])

    def test_sensitivity_study(self):
        found = post(analysis.post_sensitivity, batch=STUDY, rocket="r", column="Top")
        self.assertEqual([(f["path"], f["low"], f["high"]) for f in found], [(LAT, 150, 250), (MASS, 210, 190)])
        self.assertAlmostEqual(found[1]["slope"], -10)

    def test_plot_and_bands(self):
        p = self.ask(analysis.post_batch_plot, spec="height", points=11, lines=2)
        self.assertEqual([s["source"] for s in p["series"]], [f"{BATCH}/0001:r", f"{BATCH}/0004:r"])
        band = p["bands"][0]
        self.assertEqual(band["x"], list(range(11)))
        self.assertAlmostEqual(band["p50"][5], 100 + (200 * np.sin(np.pi * 5 / 8) - 100))
        self.assertAlmostEqual(band["mean"][10], 0)  # only the two that flew that long
        self.assertEqual(self.ask(analysis.post_batch_plot, spec="height vs tilt")["bands"], [])

    def test_dispersion(self):
        d = self.ask(analysis.post_dispersion, about="target")
        # 1 and 4 miss by 0.1 deg north and south, 2 by 0.1 deg to the east of its own target
        size = np.radians(0.1) * 6378137
        points = {p["sample"]: (p["x"], p["y"]) for p in d["points"]}
        np.testing.assert_allclose(np.hypot(*points["0001"]), size, rtol=1e-6)
        np.testing.assert_allclose(np.add(points["0001"], points["0004"]), 0, atol=30)
        np.testing.assert_allclose(np.hypot(*points["0002"]), size * np.cos(np.radians(11)), rtol=1e-6)
        self.assertGreater(points["0001"][1], 0)   # further north and further along
        self.assertLess(points["0001"][0], 0)      # but left of the track, which comes from the southwest
        self.assertGreater(points["0002"][0], 0)
        self.assertAlmostEqual(d["cep"], size, delta=1)
        self.assertEqual(len(d["ellipses"]), 3)
        self.assertAlmostEqual(np.hypot(*self.ask(analysis.post_dispersion, about="mean")["mean"]), 0, delta=20)

    def test_too_few(self):
        self.assertEqual(analysis.ellipses(np.zeros(2), np.zeros(2)), [])
        self.assertEqual(analysis.statistics(np.array([np.nan]))["n"], 0)


class Statistics(unittest.TestCase):
    def test_relation_with_ties(self):
        rho, slope = analysis.relation(np.array([1.0, 2, 2, 3, np.nan]), np.array([1.0, 3, 2, 4, 9]))
        self.assertAlmostEqual(rho, 0.9486832980505138)
        self.assertAlmostEqual(slope, 1.5)

    def test_percentiles(self):
        rows = np.array([[1.0, np.nan], [3, np.nan], [2, np.nan], [np.nan, np.nan]])
        p = analysis.percentiles(rows, (0.05, 0.5, 1))
        np.testing.assert_allclose([v[0] for v in p], [1.1, 2, 3])
        self.assertTrue(np.isnan(p[1][1]))

    def test_ellipse(self):
        rng = np.random.default_rng(0)
        u, v = rng.normal(0, 3, 20000), rng.normal(0, 1, 20000)
        x, y = u * np.cos(0.5) - v * np.sin(0.5), u * np.sin(0.5) + v * np.cos(0.5)
        e = analysis.ellipses(x, y)[1]
        np.testing.assert_allclose((e["a"], e["b"], e["angle"]), (6, 2, 0.5), rtol=0.03)


if __name__ == "__main__":
    unittest.main()
