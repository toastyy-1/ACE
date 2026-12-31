"""Uses the pages in a real browser, with a fake sim. Needs `pip install selenium` and Firefox or Chrome, else it is skipped.

BROWSER=firefox or BROWSER=chrome picks one, by default the first that starts.
"""

import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

try:
    from selenium import webdriver
    from selenium.common.exceptions import WebDriverException
    from selenium.webdriver.common.by import By
    from selenium.webdriver.common.keys import Keys
    from selenium.webdriver.support.ui import Select, WebDriverWait
except ImportError:
    raise unittest.SkipTest("selenium is not installed") from None

TOOL = Path(__file__).resolve().parents[1]
MASS = "Dry mass"
os.environ.setdefault("SE_AVOID_STATS", "true")  # selenium reports its use otherwise

# a hop straight up, lower if the first stage is heavier
SIM = f"#!{sys.executable}" + r"""
import re, sys
text = open(f"config/{sys.argv[1]}/rocket.yaml").read()
mass = float(re.search(r"dry_mass: ([\d.]+)", text)[1])
print("ENGINE_CUTOFF", flush=True)
names = re.findall(r"- name: (\S+)", text)
if len(names) > 1:
    print(f"COLLISION at t = 50.00 s: {names[0]} hit {names[1]} at 5.0 m/s", flush=True)
wanted = re.search(r"^ +export_columns: \[(.*)\]", text, re.M)
wanted = wanted and wanted[1].split(", ")
class Csv:  # only writes the export_columns, like the sim
    def __init__(self, file):
        self.file, self.keep = file, None
    def write(self, line):
        cells = line.strip().split(",")
        if self.keep is None:
            self.keep = [not wanted or c in wanted or c[:-1] in wanted for c in cells]
        self.file.write(",".join(c for c, keep in zip(cells, self.keep) if keep) + "\n")
for name, tracked in zip(names, re.findall(r"track_data: (\w+)", text)):
    if tracked == "true":
        with open(f"data/{name}.csv", "w") as file:
            f = Csv(file)
            f.write("t,altitude,airspeed,mach,dyn_pressure,rx,ry,rz,vx,vy,vz,lat_deg,lon_deg,on_ground,stage,exploded\n")
            for t in range(1, 100):
                h, v = 2e5 / mass * t * (100 - t), 2e5 / mass * (100 - 2 * t)
                f.write(f"{t},{h},{abs(v)},{abs(v) / 300},{v * v / 9},{6378137 + h},0,0,{v},0,0,{40 + mass / 1e5},-5,0,0,0\n")
"""


def firefox():
    options = webdriver.FirefoxOptions()
    options.add_argument("-headless")
    options.binary_location = os.environ.get("FIREFOX", "")
    return webdriver.Firefox(options=options)


def chrome():
    options = webdriver.ChromeOptions()
    for flag in ("--headless=new", "--no-sandbox"):
        options.add_argument(flag)
    options.binary_location = os.environ.get("CHROME", "")
    return webdriver.Chrome(options=options)


def start_browser():
    wanted = os.environ.get("BROWSER")
    problem = ""
    for make in (firefox, chrome):
        if wanted in (None, make.__name__):
            try:
                return make()
            except WebDriverException as e:
                problem = str(e).splitlines()[0]
    raise unittest.SkipTest(f"no browser started: {problem}")


class Pages(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.root = Path(tempfile.mkdtemp()).resolve()
        cls.addClassCleanup(shutil.rmtree, cls.root, True)
        shutil.copytree(TOOL.parents[1] / "config/example", cls.root / "config/example")
        for name in ("src", "build"):
            (cls.root / name).mkdir()
        (cls.root / "Makefile").write_text("all headless controllers:\n\t@echo make $@\n")
        for name in ("program", "program-headless"):
            (cls.root / name).write_text(SIM)
            (cls.root / name).chmod(0o755)

        launcher = subprocess.Popen([sys.executable, TOOL / "launcher.py", "--no-window", "--port", "0"], stdout=subprocess.PIPE, text=True,
                                    env={**os.environ, "ACE_ROOT": str(cls.root)})
        cls.addClassCleanup(launcher.stdout.close)
        cls.addClassCleanup(launcher.wait)
        cls.addClassCleanup(launcher.terminate)
        cls.url = re.search(r"http://\S+", launcher.stdout.readline())[0]
        cls.browser = start_browser()
        cls.addClassCleanup(cls.browser.quit)
        cls.browser.set_window_size(1400, 1000)

    def setUp(self):
        self.browser.get(self.url)
        self.browser.execute_script("localStorage.clear()")
        self.open("rockets")

    def tearDown(self):
        self.assertEqual(self.browser.execute_script("return window.pageErrors ?? []"), [])

    # ---- helpers ----

    def open(self, address):
        """Loads a page again and collects the errors of its scripts from then on."""
        self.browser.get("about:blank")
        self.browser.get(f"{self.url}#{address}")
        self.browser.execute_script("window.pageErrors = []; for (const type of ['error', 'unhandledrejection'])"
                                    " addEventListener(type, e => pageErrors.push(String(e.message ?? e.reason)));")
        self.wait(lambda: self.browser.find_element(By.ID, "setup").get_attribute("value"))

    def wait(self, condition, seconds=10):
        return WebDriverWait(self.browser, seconds, 0.05, (WebDriverException, StopIteration)).until(lambda _: condition())

    def find(self, css):
        """The first visible match."""
        return self.wait(lambda: next(e for e in self.browser.find_elements(By.CSS_SELECTOR, css) if e.is_displayed()) if self.visible(css) else None)

    def visible(self, css):
        return sum(e.is_displayed() for e in self.browser.find_elements(By.CSS_SELECTOR, css))

    def click(self, text, inside="body"):
        xpath = f".//*[self::button or self::a][starts-with(normalize-space(), '{text}')]"
        self.wait(lambda: any(e.is_displayed() and e.is_enabled() and (e.click() or True)
                              for e in self.find(inside).find_elements(By.XPATH, xpath)))

    def answer(self, text=None):
        alert = self.wait(lambda: self.browser.switch_to.alert)
        if text is not None:
            alert.send_keys(text)
        alert.accept()

    def field(self, label):
        """The first visible input with this label."""
        return self.wait(lambda: next(self.browser.find_element(By.ID, e.get_attribute("for"))
                                      for e in self.browser.find_elements(By.CSS_SELECTOR, ".key > label") if e.is_displayed() and e.text == label))

    def type(self, element, text):
        element.send_keys(Keys.CONTROL, "a")
        element.send_keys(str(text))

    def duplicate_example(self, name):
        Select(self.browser.find_element(By.ID, "setup")).select_by_value("example")
        self.wait(lambda: self.visible("#setup-copy.primary"))
        self.click("Duplicate", "#setupbar")
        self.answer(name)
        self.wait(lambda: self.browser.find_element(By.ID, "setup").get_attribute("value") == name)

    def yaml(self, name, file="rocket.yaml"):
        return (self.root / "config" / name / file).read_text()

    def newest_run(self):
        folder = max((self.root / "data/runs").iterdir())
        return json.loads((folder / "run.json").read_text())

    def run_headless(self):
        self.open("sim/run")
        Select(self.find(".runbox select")).select_by_value("headless")
        self.find(".runbox input[type=checkbox]").click()  # record all rockets
        self.click("Run", ".runbox")
        self.wait(lambda: "finished" in self.find(".log").text)
        return self.newest_run()

    # ---- tests ----

    def test_example_is_read_only(self):
        Select(self.browser.find_element(By.ID, "setup")).select_by_value("example")
        self.wait(lambda: self.visible("#setup-copy.primary"))
        self.assertFalse(self.field(MASS).is_enabled())
        self.assertEqual(self.visible("#save"), 0)

    def test_edit_and_save(self):
        self.duplicate_example("edited")
        self.type(self.field(MASS), 2300)
        self.click("Save", "#setupbar")
        self.wait(lambda: "dry_mass: 2300.0 # mass of empty stage" in self.yaml("edited"))
        self.wait(lambda: not self.browser.find_element(By.ID, "save").is_enabled())
        self.assertNotIn("2300", self.yaml("example"))

    def test_stage_in_the_picture(self):
        self.duplicate_example("picture")
        stage = self.find(".vehicle .stage[aria-label='Edit stage 2']")
        webdriver.ActionChains(self.browser).move_to_element(stage.find_element(By.CSS_SELECTOR, ".body")).perform()
        self.wait(lambda: self.visible(".vehicle .tag.on"))
        webdriver.ActionChains(self.browser).click().perform()
        self.wait(lambda: self.browser.switch_to.active_element.text.startswith("Stage 2"))

    def test_start_date(self):
        self.duplicate_example("dated")
        self.open("sim/run")
        date = self.field("Start date (UTC)")
        self.assertEqual(date.get_attribute("type"), "datetime-local")
        self.browser.execute_script("arguments[0].value = '2027-03-01T06:30'; arguments[0].dispatchEvent(new Event('input'))", date)
        self.click("Save", "#setupbar")
        self.wait(lambda: '"2027-03-01T06:30:00"' in self.yaml("dated", "sim.yaml"))

    def test_run_and_analyze(self):
        self.duplicate_example("flown")
        run = self.run_headless()
        self.assertEqual((run["state"], run["setup"]), ("done", "flown"))
        self.assertIn("track_data: false", self.yaml("flown"))
        self.wait(lambda: self.visible(".runview canvas"))
        self.click("Open in analysis")
        self.wait(lambda: self.visible("#analysis .flight canvas") >= 4)

        # saved plots are drawn by matplotlib
        self.assertEqual(self.saved("PNG", "#analysis .flight .card"), "image/png")
        self.assertEqual(self.saved("PDF", "#analysis .flight .card"), "application/pdf")

        # drag to zoom, then take it back
        plot = self.find("#analysis .flight .plot")
        webdriver.ActionChains(self.browser).move_to_element(plot).click_and_hold().move_by_offset(80, 0).release().perform()
        self.wait(lambda: self.visible(".unzoom"))
        self.click("Reset zoom")
        self.wait(lambda: not self.visible(".unzoom"))

        # a new channel is the user's own, not in git
        box = self.find("#analysis .toolbar input.spec")
        box.send_keys("half = altitude/2 [m]", Keys.ESCAPE, Keys.ENTER)
        own = self.root / "tools/launcher/definitions/plots.local.json"
        self.wait(lambda: own.exists() and "half" in own.read_text())

    def test_impact(self):
        self.duplicate_example("crash")
        self.click("Duplicate", ".stagehead")
        self.wait(lambda: self.visible(".rocketlist li") == 2)
        self.click("Save", "#setupbar")
        self.wait(lambda: "rocket_2" in self.yaml("crash"))
        run = self.run_headless()
        self.open(f"analysis/flight/{run['id']}")
        Select(self.find("#analysis .toolbar select")).select_by_visible_text("Separation")
        self.wait(lambda: "rocket_1 – rocket_2: impact at t 50.00 s" in self.find("#analysis .flight").text)

    def test_monte_carlo(self):
        self.duplicate_example("varied")
        self.open("sim/batch")
        self.click("Add typical set")
        self.type(self.field("Samples"), 12)
        self.type(self.field("Stop at"), 100)
        self.click("Start 12 runs")
        self.wait(lambda: "12 of 12" in self.find("#sim").text)
        self.click("Export CSVs")
        self.wait(lambda: len(list((self.root / "data/runs").glob("*/csv/*.csv"))) == 12)
        self.click("Open in analysis")
        self.wait(lambda: "12 of 12 samples" in self.find("#analysis").text)
        self.wait(lambda: self.visible("#analysis .batch canvas") >= 6)
        self.assertIn("Max altitude", self.find("#analysis .batch table").text)
        for title in ("Histogram", "All samples", "Scatter", "Landing"):
            card = next(e for e in self.browser.find_elements(By.CSS_SELECTOR, "#analysis .batch .card") if e.text.startswith(title))
            self.assertEqual(self.saved("PNG", card), "image/png", title)

    def saved(self, button, card):
        """Clicks a button that saves a file, and returns the file's type."""
        self.browser.execute_script("window.savedType = null; const make = URL.createObjectURL; URL.createObjectURL = blob => { savedType = blob.type; URL.createObjectURL = make; return make.call(URL, blob); }")
        card = self.find(card) if isinstance(card, str) else card
        self.browser.execute_script("arguments[0].click()", card.find_element(By.XPATH, f".//button[text()='{button}']"))
        return self.wait(lambda: self.browser.execute_script("return window.savedType")).split(";")[0]

    def columns_box(self, name):
        return self.wait(lambda: next(e for e in self.browser.find_elements(By.CSS_SELECTOR, ".columnsdialog label") if e.text == name)
                         .find_element(By.TAG_NAME, "input"))

    def only(self, *names):
        """Turns everything off in the columns dialog but these."""
        self.click("None", ".columnsdialog")
        self.assertIn("1 of ", self.find(".columnsdialog").text)
        for name in names:
            self.columns_box(name).click()

    def test_columns_of_a_rocket(self):
        self.duplicate_example("fewer")
        button = self.field("Columns")
        self.assertEqual(button.text, "all")
        button.click()
        self.only("mach")
        self.assertIn("2 of 94", self.find(".columnsdialog").text)
        self.columns_box("Trajectory").click()
        self.assertTrue(self.columns_box("r").is_selected())
        self.columns_box("Attitude").click()
        self.columns_box("Trajectory").click()  # leaves what Attitude needs
        self.assertEqual([self.columns_box(n).is_selected() for n in ("r", "airspeed", "lat_deg", "t", "Attitude")], [True, True, False, True, True])
        self.click("Done", ".columnsdialog")
        self.assertEqual(button.text, "16 columns")
        self.click("Save", "#setupbar")
        self.wait(lambda: "export_columns: [t, airspeed, aoa, r, v, q, w]" in self.yaml("fewer"))
        button = self.field("Columns")
        button.click()
        self.click("All", ".columnsdialog")
        self.click("Done", ".columnsdialog")
        self.assertEqual(button.text, "all")
        self.click("Save", "#setupbar")
        self.wait(lambda: not re.search(r"^ +export_columns", self.yaml("fewer"), re.M))

    def test_columns_of_a_run(self):
        self.duplicate_example("small")
        self.open("sim/run")
        self.click("as in setup", ".runbox")
        self.only("altitude", "airspeed")
        self.click("Done", ".columnsdialog")
        Select(self.find(".runbox select")).select_by_value("headless")
        self.find(".runbox input[type=checkbox]").click()
        self.assertIn("per minute of flight", self.find(".runbox").text)
        self.click("Run", ".runbox")
        self.wait(lambda: "finished" in self.find(".log").text)
        folder = self.root / "data/runs" / self.newest_run()["id"]
        self.assertEqual((folder / "data/rocket_1.csv").read_text().split("\n")[0], "t,altitude,airspeed")
        self.click("Open in analysis")
        self.wait(lambda: "mach was not exported for rocket_1" in self.find("#analysis .flight").text)

    def test_columns_of_a_batch(self):
        self.duplicate_example("thin")
        self.open("sim/batch")
        self.click("Add typical set")
        self.type(self.field("Samples"), 3)
        self.type(self.field("Stop at"), 100)
        self.field("Columns").click()
        self.only("altitude")
        self.click("Done", ".columnsdialog")
        self.wait(lambda: "these results stay empty: Max speed" in self.find("#sim .single > .runbox").text if self.visible("#sim .single > .runbox") else False)
        self.open("sim/batch")  # the draft keeps them
        self.wait(lambda: self.field("Columns").text == "2 columns")
        self.click("Start 3 runs")
        self.wait(lambda: "3 of 3" in self.find("#sim").text)
        self.click("Open in analysis")
        self.wait(lambda: "mach not exported" in self.find("#analysis .batch table").text)

    def test_batch_that_only_keeps_results(self):
        self.duplicate_example("lean")
        self.open("sim/batch")
        self.click("Add typical set")
        self.type(self.field("Samples"), 4)
        self.type(self.field("Stop at"), 100)
        self.field("Keep only results").click()
        self.assertEqual(self.browser.switch_to.active_element, self.field("Keep only results"))
        button = self.field("Results")
        self.assertEqual(button.text, "all")
        button.click()
        self.click("None", ".resultsdialog")
        for name in ("Max altitude", "Max Mach"):
            next(e for e in self.browser.find_elements(By.CSS_SELECTOR, ".resultsdialog label") if e.text == name).click()
        self.click("Done", ".resultsdialog")
        self.assertEqual(button.text, "2 results")
        self.open("sim/batch")  # the draft keeps them
        self.wait(lambda: self.field("Results").text == "2 results")
        self.click("Start 4 runs")
        self.wait(lambda: "4 of 4" in self.find("#sim").text)
        self.assertEqual(self.visible(".samples"), 1)
        self.assertNotIn("Export CSVs", self.find("#sim").text)
        self.click("Open in analysis")
        self.wait(lambda: "4 of 4 samples" in self.find("#analysis").text)
        self.wait(lambda: self.visible("#analysis .batch canvas") >= 2)
        text = self.find("#analysis .batch").text
        self.assertIn("Max Mach", text)
        for gone in ("Max speed", "All samples", "Landing dispersion"):
            self.assertNotIn(gone, text)
        self.assertFalse(list((self.root / "data/runs" / self.newest_run()["id"]).glob("0*/data/*")))
        self.open("analysis/flight")
        self.assertNotIn("lean", self.find("#analysis .flight").text)

    def test_docking_pairs_fly_together(self):
        self.duplicate_example("dock")
        self.assertFalse(self.visible(".pairs"))
        self.click("Duplicate", ".stagehead")
        self.click("Add", ".pairs")
        chaser, target = self.browser.find_elements(By.CSS_SELECTOR, ".pair select")
        self.assertEqual([Select(e).first_selected_option.text for e in (chaser, target)], ["rocket_1", "rocket_2"])
        self.assertEqual(self.field("Target vehicle").get_attribute("value"), "")  # of rocket_2, which is open
        self.find(".pair button").click()
        self.wait(lambda: not self.visible(".pair"))
        self.click("Add", ".pairs")
        self.click("Save", "#setupbar")
        self.wait(lambda: self.yaml("dock").count("\n    target_vehicle: rocket_2") == 1)

        self.open("sim/batch")
        self.click("Add typical set")
        self.type(self.field("Samples"), 3)
        self.type(self.field("Stop at"), 100)
        self.click("Fly together")
        self.wait(lambda: "Random seed" in self.find("#message").text)
        self.field("Vary the IMU seed").click()
        self.click("Fly together")
        self.wait(lambda: "3 of 3" in self.find("#sim").text and self.visible(".runview tbody tr") == 3)
        run = self.newest_run()
        self.assertEqual((run["kind"], run["program"], run["rockets"]), ("batch", "raylib", ["rocket_1", "rocket_2"]))
        self.assertIn("target_vehicle: rocket_2_0003", (self.root / "data/runs" / run["id"] / "together/config/dock/rocket.yaml").read_text())
        self.click("Open in analysis")
        self.wait(lambda: "3 of 3 samples" in self.find("#analysis").text)
        self.wait(lambda: self.visible("#analysis .batch canvas") >= 2)
        self.open(f"sim/runs/{run['id']}")
        self.click("Run again")
        self.wait(lambda: self.newest_run()["id"] != run["id"] and self.newest_run()["request"]["together"])

    def start_in_the_air(self, name):
        """A copy of the example that starts at a position and velocity."""
        self.duplicate_example(name)
        Select(self.field("Start from")).select_by_visible_text("Position and velocity")
        self.wait(lambda: self.field("Latitude").get_attribute("value") == "0")
        for label, value in (("Latitude", 48.5), ("Longitude", -5), ("Altitude", 3000), ("Speed", 250), ("Heading", 90), ("Climb angle", 5)):
            self.type(self.field(label), value)
        Select(self.field("Nose")).select_by_visible_text("Along the velocity")
        self.click("Save", "#setupbar")
        self.wait(lambda: not self.browser.find_element(By.ID, "save").is_enabled() and "eci_position_m: [4212" in self.yaml(name))

    def test_start_fields(self):
        self.start_in_the_air("air")
        text = self.yaml("air")
        self.assertIn("start_in_eci: true", text)
        x, y, z = map(float, re.search(r"eci_position_m: \[(.*)\]", text)[1].split(", "))
        self.assertAlmostEqual((x * x + y * y + z * z) ** 0.5, 6378137 + 3000, 3)
        self.open("rockets")
        self.wait(lambda: self.field("Speed").get_attribute("value") == "250")
        self.assertEqual([self.field(k).get_attribute("value") for k in ("Latitude", "Longitude", "Altitude", "Heading", "Climb angle", "Nose")], ["48.5", "-5", "3000", "90", "5", "forward"])
        Select(self.field("Relative to")).select_by_visible_text("inertial space")
        self.assertGreater(float(self.field("Speed").get_attribute("value")), 500)  # the ground's own speed on top
        # the vectors show the same state, and edits of them come back
        self.find(".group details summary").click()
        x = self.find(".group details input")
        self.assertEqual(x.get_attribute("value"), re.search(r"eci_position_m: \[([^,]*)", text)[1])
        self.type(x, 9e6)
        self.wait(lambda: float(self.field("Altitude").get_attribute("value")) > 2e6)

    def test_ring_of_starts(self):
        self.start_in_the_air("ring")
        self.open("sim/batch")
        self.field("Vary the IMU seed").click()
        self.type(self.field("Samples"), 8)
        self.type(self.field("Stop at"), 100)
        self.assertFalse(self.visible(".globe"))
        self.click("Ring", ".shapes")
        self.wait(lambda: self.field("Center latitude").get_attribute("placeholder") == "48.5")
        self.type(self.field("Radius"), 500)
        self.type(self.field("Altitude"), 10000)
        Select(self.field("Heading")).select_by_visible_text("To the center")
        self.wait(lambda: self.browser.find_elements(By.XPATH, "//button[.='Start 8 runs' and not(@disabled)]"))

        # click the map to move the center, then drag the handle on the ring
        canvas = self.find(".globe canvas")
        mouse = webdriver.ActionChains(self.browser)
        mouse.move_to_element_with_offset(canvas, 40, -40).click().perform()
        lat = self.wait(lambda: float(self.field("Center latitude").get_attribute("value")))
        self.assertGreater(lat, 48.6)
        self.assertGreater(float(self.field("Center longitude").get_attribute("value")), -5)
        self.click("Fit", ".globe")
        edge = self.browser.execute_script("return Math.min(arguments[0].clientWidth, arguments[0].clientHeight) / 2 * 0.6", canvas)
        webdriver.ActionChains(self.browser).move_to_element_with_offset(canvas, round(edge), 0).click_and_hold().move_by_offset(-round(edge / 2), 0).release().perform()
        radius = self.wait(lambda: (r := float(self.field("Radius").get_attribute("value"))) != 500 and r)
        self.assertAlmostEqual(radius, 250, delta=15)

        self.type(self.find("#sim .parameters input"), "latitude")
        self.assertNotIn("start over ground", self.find(".parameters select").text)  # the ring sets it
        self.open("sim/batch")  # the draft keeps the shape
        self.wait(lambda: float(self.field("Radius").get_attribute("value")) == radius)
        self.click("Start 8 runs")
        self.wait(lambda: "8 of 8" in self.find("#sim").text)
        run = self.newest_run()
        starts = [re.search(r"eci_position_m: \[(.*)\]", f.read_text())[1] for f in (self.root / "data/runs" / run["id"]).glob("0*/config/ring/rocket.yaml")]
        self.assertEqual(len(set(starts)), 8)
        for start in starts:
            self.assertAlmostEqual(sum(float(v) ** 2 for v in start.split(", ")) ** 0.5, 6378137 + 10000, 2)
        self.click("Open in analysis")
        self.wait(lambda: "8 of 8 samples" in self.find("#analysis").text)
        self.assertIn("Start over ground: Latitude", self.find("#analysis .batch table").text)

    def test_ring_of_launch_sites(self):
        self.duplicate_example("pads")
        self.open("sim/batch")
        self.find(".kinds input[value=sweep]").click()
        self.type(self.field("Stop at"), 100)
        self.click("Grid", ".shapes")
        self.type(self.field("Positions"), 6)
        self.assertEqual([e.text for e in self.browser.find_elements(By.CSS_SELECTOR, ".placement .key > label")],
                         ["Positions", "Center latitude", "Center longitude", "Width", "Height", "Turned by", "Columns"])
        self.click("Start 6 runs")
        self.wait(lambda: "6 of 6" in self.find("#sim").text)

    def test_ring_around_another_rocket(self):
        self.start_in_the_air("hunt")
        self.click("Duplicate", ".stagehead")
        self.type(self.field("Latitude"), 49.5)
        self.click("Save", "#setupbar")
        self.wait(lambda: not self.browser.find_element(By.ID, "save").is_enabled())
        self.open("sim/batch")
        self.click("Ring", ".shapes")
        Select(self.field("Rocket")).select_by_visible_text("rocket_1")
        self.wait(lambda: self.field("Center latitude").get_attribute("placeholder") == "48.5")
        # rocket_2 is a degree, 111.3 km, north of the center, which is the farthest thing in view
        canvas = self.find(".globe canvas")
        up = self.browser.execute_script("return Math.min(arguments[0].clientWidth, arguments[0].clientHeight) / 2 * 0.6", canvas)
        def click():
            webdriver.ActionChains(self.browser).move_to_element_with_offset(canvas, 0, -round(up)).click().perform()
            return self.field("Center latitude").get_attribute("value") == "49.5"
        self.wait(click)

    def test_an_orbit_is_not_placed(self):
        self.duplicate_example("orbiter")
        Select(self.field("Start from")).select_by_visible_text("Orbit")
        self.click("Save", "#setupbar")
        self.wait(lambda: "start_in_orbit: true" in self.yaml("orbiter"))
        self.open("sim/batch")
        self.click("Ring", ".shapes")
        self.wait(lambda: self.visible(".placement a") and not self.visible(".placement .key, .globe"))
        self.click("rocket_1 starts in an orbit", ".placement")
        self.wait(lambda: self.visible(".rocketlist"))

    def drag(self, start, by):
        """Drags on the visible map, from pixels off its middle."""
        mouse = webdriver.ActionChains(self.browser).move_to_element_with_offset(self.find(".globe canvas"), *map(round, start)).click_and_hold()
        ways = [[round(d * i / 5) for d in by] for i in range(6)]
        for (x, y), (x2, y2) in zip(ways, ways[1:]):
            mouse.move_by_offset(x2 - x, y2 - y)
        mouse.release().perform()

    def number(self, label):
        return float(self.field(label).get_attribute("value"))

    def test_drag_the_starts_of_a_run(self):
        self.start_in_the_air("dragged")
        self.click("Duplicate", ".stagehead")
        self.type(self.field("Latitude"), 49.5)
        Select(self.field("Start from")).select_by_visible_text("Launch site")
        self.wait(lambda: self.field("Launch latitude"))
        self.type(self.field("Launch latitude"), 49.5)
        self.type(self.field("Launch longitude"), -5)
        self.click("Save", "#setupbar")
        self.wait(lambda: not self.browser.find_element(By.ID, "save").is_enabled())

        # rocket_1 flies east in the south, rocket_2 is a launch site a degree north of it
        self.open("sim/run")
        self.wait(lambda: self.field("Speed").get_attribute("value") == "250")
        far = self.browser.execute_script("return Math.min(arguments[0].clientWidth, arguments[0].clientHeight) / 2 * 0.6", self.find(".globe canvas"))
        arrow = 20 + 1.7 * 250 ** 0.5
        self.drag((arrow, far), (-arrow, -arrow - 50))  # only turns it, however far it is pulled
        self.wait(lambda: self.number("Heading") in (359, 0, 1))
        self.assertEqual([self.number(k) for k in ("Speed", "Latitude", "Longitude", "Altitude", "Climb angle")], [250, 48.5, -5, 3000, 5])
        self.assertEqual(self.field("Nose").get_attribute("value"), "forward")
        self.type(self.field("Speed"), 1500)
        self.click("Save", "#setupbar")
        self.wait(lambda: not self.browser.find_element(By.ID, "save").is_enabled())
        heading, speed = self.number("Heading"), 1500

        self.drag((0, far), (60, 0))
        self.wait(lambda: self.number("Longitude") > -4.8)
        self.assertAlmostEqual(self.number("Latitude"), 48.5, delta=0.02)
        self.assertEqual((self.number("Speed"), self.number("Heading")), (speed, heading))

        self.drag((0, -far), (-60, 0))  # also picks the other rocket
        self.wait(lambda: self.number("Launch longitude") < -5.2)
        west = self.field("Launch longitude").get_attribute("value")
        webdriver.ActionChains(self.browser).move_to_element_with_offset(self.find(".globe canvas"), 100, 0).click().perform()
        self.wait(lambda: self.number("Launch longitude") > -5)
        self.assertAlmostEqual(self.number("Launch latitude"), 49, delta=0.02)
        self.type(self.field("Launch longitude"), west)

        # the run flies what the map shows
        Select(self.find(".runbox select")).select_by_value("headless")
        self.click("Run", ".runbox")
        self.wait(lambda: "finished" in self.find(".log").text)
        flown = (self.root / "data/runs" / self.newest_run()["id"] / "config/dragged/rocket.yaml").read_text()
        self.assertIn(f"origin_lon: {west}", flown)
        self.assertEqual(flown.count("start_in_eci: true"), 1)

        self.open("sim/run")
        self.wait(lambda: self.number("Speed") == speed)
        self.drag((0, 0), (50, 0))  # the bare Earth turns, and Fit turns it back
        self.wait(lambda: self.visible(".globe .unzoom"))
        self.assertFalse(self.browser.find_element(By.ID, "save").is_enabled())
        self.click("Fit", ".globe")
        self.assertFalse(self.visible(".globe .unzoom"))

    def test_starts_that_can_not_be_dragged(self):
        self.open("sim/run")
        Select(self.browser.find_element(By.ID, "setup")).select_by_value("example")
        self.wait(lambda: self.visible("#setup-copy.primary") and not self.field("Launch latitude").is_enabled())
        before = self.number("Launch longitude")
        self.drag((0, 0), (50, 0))
        webdriver.ActionChains(self.browser).move_to_element_with_offset(self.find(".globe canvas"), -50, 50).click().perform()
        self.assertEqual((self.number("Launch longitude"), self.visible("#revert")), (before, 0))

        self.open("rockets")
        self.duplicate_example("circling")
        Select(self.field("Start from")).select_by_visible_text("Orbit")
        self.click("Save", "#setupbar")
        self.wait(lambda: "start_in_orbit: true" in self.yaml("circling"))
        self.open("sim/run")
        self.click("Edit orbit", ".placement")
        self.wait(lambda: self.visible(".rocketlist"))

    def test_no_link_without_data(self):
        self.duplicate_example("silent")
        self.open("sim/run")
        Select(self.find(".runbox select")).select_by_value("headless")
        self.click("Run", ".runbox")
        self.wait(lambda: "finished" in self.find(".log").text)
        self.assertNotIn("Open in analysis", self.find(".runview").find_element(By.XPATH, "..").text)
        self.open("sim/runs")
        row = self.wait(lambda: next(r for r in self.browser.find_elements(By.CSS_SELECTOR, "#sim tbody tr") if r.is_displayed() and "silent" in r.text))
        self.assertNotIn("Analysis", row.text)

    def test_theme(self):
        theme = lambda: self.browser.execute_script("return document.documentElement.dataset.theme")
        before = theme()
        self.browser.find_element(By.ID, "theme").click()
        self.assertNotEqual(theme(), before)
        self.browser.refresh()
        self.assertNotEqual(theme(), before)


if __name__ == "__main__":
    unittest.main()
