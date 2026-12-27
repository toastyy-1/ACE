# ACE launcher

Configure rockets, run simulations and look at the results, in one window.

```sh
python3 tools/launcher/launcher.py
```

Needs Linux or Mac, and Python 3.11 or newer. The first start installs `numpy` and `ruamel.yaml` into
`build/launcher-venv`, nothing else on the computer changes. If Chromium, Chrome, Brave or Edge is installed the page
opens as its own window, otherwise as a browser tab (`--browser` always uses a tab).

The launcher is separate from the sim: it edits the YAML files of a setup, runs `make` and the sim program, and reads
the log and the CSV files. It changes no sim, renderer or config code.

## Sections

**Rockets**: every rocket of the setup, its stages, fins, engine and flight controller, with a drawing to scale, mass,
delta v and thrust to weight. `example` is read only, press *Duplicate…* to start your own setup.

**Simulation**
- *Single run*: sim settings and IMU errors, then run with the raylib window, headless or bgfx. The sim opens its own
  window, the log and live plots stay here.
- *Batch*: Monte Carlo, sweeps over every combination of values, and sensitivity studies that change one value at a time.
- *Runs*: everything that was run. Each run has a folder in `data/runs/` with its config, log and data, so a new run
  never overwrites an old one. Flights of a batch are kept as `.npy` files, a third of the size of their CSVs. *Export
  CSVs* in the batch makes the CSVs again.

*Columns* on a rocket, a single run or a batch chooses what goes into the flight data, by what you want to look at or
column by column. Fewer columns and a longer *Export every* keep the files small, the *Run* box shows how small. A run
or batch can use its own choice without changing the setup.

**Analysis**
- *Flight*: one or several flights over each other, saved views, own plots and channels, separation between rockets,
  with every closest approach and impact.
- *Batch*: statistics, percentile bands, impact probability, histograms, scatter plots, sensitivity and landing dispersion.

Live data and analysis need *Export flight data* on the rocket, or *Record all rockets* when starting a run.

## Plots

A plot is one line of text: `Title: a, b as label [unit] vs x`. Everything but `a` is optional.

```
altitude
Speed: airspeed, climb_rate
mach vs altitude
Fuel used: first(m_fuel) - m_fuel [kg]
```

Angles are shown in degrees, but expressions work in the CSV's own units: write `deg(aoa) > 5` or `aoa > rad(5)`.

`name = expression` makes a new channel (in Flight) or a new metric for every sample (in Batch), such as
`max_q_time = at(t, dyn_pressure == peak(dyn_pressure))`. What you save in the page goes into
`definitions/plots.local.json`, which git ignores.

## Adding to it

| to add | change |
| --- | --- |
| a config key the sim now reads | one line in `definitions/config_keys.json` |
| a view, channel or metric | in the page for yourself, `definitions/plots.json` for everyone |
| a column the sim now writes | `columns` in `definitions/plots.json` |
| an event marker | `definitions/plots.json` |
| a function for plots | `FUNCTIONS` in `backend/expr.py` |
| a server request | a handler and a line in that module's `ROUTES` |
| a section | a `web/<name>.js` with `init(root)`, a line in `web/app.js` and `web/index.html` |

`docs/api.md` describes the parts, files and requests. Tests:

```sh
cd tools/launcher && ../../build/launcher-venv/bin/python -m unittest discover -s tests -t .
```

`tests/test_pages.py` uses the pages in Firefox or Chrome with a fake sim. It is skipped until you install selenium:
`../../build/launcher-venv/bin/python -m pip install selenium`.
