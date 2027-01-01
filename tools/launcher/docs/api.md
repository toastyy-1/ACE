# How the launcher is put together

`launcher.py` starts a local web server (`backend/`) that serves plain HTML and JavaScript (`web/`). The page only
draws and collects input. Physics, statistics and file access are in Python.

The launcher never changes sim, renderer or config code. It edits YAML files, runs `make` and the sim program, and
reads what they write.

| where | what |
| --- | --- |
| `definitions/config_keys.json` | every config key the forms know. A new key in the sim needs one line here |
| `definitions/plots.json` | views, derived channels, metrics, event markers, every column of the sim with its unit |
| `definitions/plots.local.json` | what the user saved in the page, goes over `plots.json`. `null` hides an entry of it. Not in git |
| `backend/layout.py` | folders, names, `ApiError` |
| `backend/server.py` | http, collects the `ROUTES` of the other modules |
| `backend/setups.py` | reads, checks, writes and copies setups |
| `backend/checks.py` | what is wrong with a config, and the rules behind it |
| `backend/yamledit.py` | changes values in YAML text and leaves everything else as it is |
| `backend/places.py` | start positions: latitude, longitude and so on to ECI and back, shapes for a batch |
| `backend/vehicle.py` | drawing and numbers of a rocket (mass, delta v, thrust to weight) |
| `backend/runs.py` | builds and starts the sim, run folders, logs |
| `backend/batch.py` | Monte Carlo, sweeps, sensitivity studies |
| `backend/columns.py` | the columns the sim can export, and which of them a rocket does |
| `backend/csvdata.py` | reads the sim's CSVs, also while they are being written |
| `backend/expr.py` | the expression language of plots, channels and metrics |
| `backend/dataset.py` | one flight or a pair of rockets, with derived channels and units |
| `backend/analysis.py` | plots, metrics and statistics |
| `backend/figure.py` | draws a plot with matplotlib, for the PNG and PDF buttons |
| `web/app.js` | tabs and setup bar |
| `web/theme.js` | light and dark, the colours are at the top of `web/style.css` |
| `web/store.js` | the open setup and its unsaved edits |
| `web/columns.js` | the button and dialog that choose the exported columns |
| `web/results.js` | the button and dialog that choose the results a batch keeps |
| `web/ui.js`, `web/forms.js`, `web/chart.js` | helpers, inputs from `config_keys.json`, canvas plots |
| `web/placement.js`, `web/globe.js`, `web/coast.js` | start positions of a batch, their map and its outlines |
| `web/starts_panel.js`, `web/start_map.js` | start positions of a single run, and the map to drag and turn its rockets on |
| `web/starts.js` | the inputs for an ECI start, shared by Rockets and the single run |
| `web/vehicle_view.js`, `web/curve_editor.js` | picture of a rocket, thrust curve plot and editor |
| `web/rockets.js`, `web/sim.js`, `web/analysis.js` | the three sections |

A backend module has `ROUTES = [(method, path, handler)]`. A handler gets a `Request` (`params`, `query`, `body`) and
returns data for JSON, or raises `ApiError(text, status)`. `{name}` matches one path part, `{id*}` may contain slashes.
nan and infinity become `null`.

## Files on disk

```
config/<setup>/sim.yaml rocket.yaml imu.yaml thrust_curves/ controllers/
config/<setup>/batches.json         saved batch definitions
data/<rocket>.csv                   runs started with `make run`
data/runs/<id>/                     one run, id is YYYYMMDD-HHMMSS-<setup>
  run.json                          its record, see below
  log.txt                           one line per log line: <unix time> TAB <source> TAB <text>
  config/<setup>/                   the config it ran with: yaml files and thrust_curves/, not controllers/
  config/de440s.bsp, build, src     links into the repo, so the sim finds its files. src only for a window
  data/<rocket>.csv                 written by the sim
  data/<rocket>.csv.npy             cache made by csvdata.py once the run is over
  data/<rocket>.csv.header          column names, for a batch's samples in place of the CSV
data/runs/<id>/<0001...>/           for a batch: every sample is a run folder like the above
data/runs/<id>/<0001...>/results.json   in place of the CSVs with results_only: {rocket: {expression: [value, unit]}}
data/runs/<id>/build, program*          for a batch: copies, so a rebuild can't change a running batch
data/runs/<id>/together/            for a batch flown together: the run folder of its one sim
data/runs/<id>/csv/                 for a batch: exported CSVs, <sample>_<rocket>.csv
data/runs/<id>/batch.json           for a batch: {"definition", "kept": null or {"metrics", "landing"}, "samples": [{"id", "values", "state", "exit_code", "message"}]}
data/trash/                         deleted setups
```

The sim is started with the run folder as its working directory and the setup name as its argument, so every run has
its own `data/` and keeps its own config.

`run.json`: `{id, kind: "run"|"batch"|"sample", setup, label, program: "raylib"|"bgfx"|"headless", state, started,
ended, exit_code, message, rockets: [names], tracked: [names with track_data], progress: {done, total} for batches,
request: what was posted to start it, for "Run again"}`.
`state` is `queued`, `building`, `running`, `done`, `failed` or `stopped`. Times are unix seconds.
After a restart of the launcher, a run left in an active state is reported as `stopped`.

## Config as JSON

`config = {"sim": {...}, "rocket": {"rockets": [...]}, "imu": {...}}`, exactly the structure of the YAML files. A key
that isn't in the file isn't in the JSON. Saving merges into the YAML, so comments and order stay.

A value's *path* is `<file>.<path in it>`, with list items by index: `sim.time_step`,
`rocket.rockets.0.stage.1.dry_mass`, `rocket.rockets.0.eci_velocity_m_s.2`, `imu.accelerometer.bias.0`.
Two paths per stage aren't YAML keys: `...stage.N.thrust_scale` multiplies the thrust curve and
`...stage.N.burn_time_scale` stretches its time axis. Both only work on a snapshot, by writing a scaled curve into it.
A rocket that starts at an ECI state has two more groups: `...start_over_ground.` and `...start_inertial.` with `lat`,
`lon`, `altitude`, `speed`, `heading` and `climb`, see Start positions. A snapshot turns them into the ECI vectors.

## Setups (`setups.py`, `vehicle.py`)

| request | answer |
| --- | --- |
| `GET /api/schema` | `config_keys.json` |
| `GET /api/setups` | `[{name, readonly, rockets: [names], modified}]`, own setups first |
| `GET /api/setups/{name}` | a Setup |
| `POST /api/setups/{name}` `{config, version}` | saves, answers the new Setup. 409 if the files changed since `version`, 403 if read only |
| `POST /api/setups/{name}/copy` `{to, copy_controllers=false}` | a Setup. Without `copy_controllers`, `fc: x` becomes `build/controllers/<from>/x.so` so both share the code |
| `POST /api/setups/{name}/delete` | `{}`, moves it to `data/trash`. Refuses links and read only setups |
| `POST /api/setups/{name}/curve` `{file, text}` | saves `thrust_curves/<file>.csv`, answers its curve entry |
| `POST /api/check` `{setup, config}` | `{problems, vehicles: [Vehicle], starts}` for unsaved edits. `starts` has `{over_ground, inertial}` per rocket, null without an ECI state |
| `GET /api/setups/{name}/parameters` | `[{path, label, group, unit, value}]`, every number a batch can vary |

Setup: `{name, readonly, version, config, problems, curves: [{file: "thrust_curves/x.csv", points: [[t, F]], problem}],
controllers: [{value, label, setup}]}`. `controllers` lists the setup's own folders by name first, then those of other
setups as `build/controllers/<setup>/<name>.so`.

Problem: `{level: "error"|"warn", path, text}`. Unknown keys are a warning, because the sim ignores them silently.

Vehicle, in meters from the nose tip (x aft, y across):
`{name, length, radius, shapes: [{part: "nose"|"body"|"fuel"|"engine"|"fin", stage, points: [[x, y]]}],
marks: [{kind: "cm"|"cm_empty"|"gimbal", stage, x, label}], stats: [{label, value, unit}],
stages: [{id, stats: [{label, value, unit}]}]}`.

Python functions for the other modules:
`setups.load_config(name) -> config`, `setups.snapshot(name, dest_dir, values, source_dir=None, samples=None) -> config` (writes the setup's YAML
files and curves to `dest_dir` with `{path: value}` applied, a value of `None` removes the key;
`source_dir` reads a frozen copy instead of the setup, for batches),
`setups.controllers_needed(config, name) -> set of setup names whose controllers have to be built`.

## Runs (`runs.py`)

| request | answer |
| --- | --- |
| `GET /api/system` | `{cpus, programs: {raylib\|bgfx\|headless: {built: bool}}, runs_size}` |
| `GET /api/runs` | `[run.json]`, newest first, runs and batches |
| `POST /api/runs` `{setup, program, values: {path: value}, label}` | the run.json. Builds first, then starts |
| `GET /api/runs/{id*}` | run.json plus `{config, size}` |
| `GET /api/runs/{id*}/log?from=N` | `{lines: [{n, time, source: "launcher"\|"build"\|"sim", level, text}], next}`. `level` is `info`, `event`, `warn` or `error` |
| `POST /api/runs/{id*}/stop` | run.json |
| `POST /api/runs/{id*}/label` `{label}` | run.json |
| `POST /api/runs/{id*}/delete` | `{}`, refuses active runs |

Python: `runs.stop_all()`, `runs.build(run, program, setups)`, and `runs.Run` with `runs.fly` for the samples of a batch.

## Batches (`batch.py`)

| request | answer |
| --- | --- |
| `GET /api/setups/{name}/batches` | `[definition]` |
| `POST /api/setups/{name}/batches` `{definitions}` | saves the list, 403 if the setup is read only |
| `POST /api/batches/preview` `{setup, definition}` | `{count, columns: [{path, label, unit}], samples: [{path: value}] (first 50), problems: [text], warnings: [text]}` |
| `POST /api/batches` `{setup, definition, label, together=false}` | the batch's run.json. It shows up in `/api/runs` with `kind: "batch"`. With `together` all samples fly in one window, see below |
| `GET /api/batches/{id}/samples` | `batch.json`'s samples |

Stop, label, delete and log use the `/api/runs/{id}` requests.

Definition:

```
{
  "name": "winds", "kind": "monte_carlo" | "sweep" | "sensitivity",
  "samples": 200, "seed": 1, "sampling": "random" | "latin_hypercube",   monte_carlo only
  "vary_imu_seed": true,                                                 monte_carlo only: another noise seed per sample
  "max_time": 600, "export_interval": 1.0, "workers": 3,
  "export_columns": ["t", "altitude", "r"],                              optional, for all rockets. Without it as in the setup
  "results_only": true, "results": ["Max q in ascent"],                  optional, see below. Without results it keeps all of them
  "variations": [...],
  "placement": {"shape": "ring", "radius_km": 500, ...}                  optional, monte_carlo and sweep, see Start positions
}
```

| kind | variation | samples |
| --- | --- | --- |
| `monte_carlo` | `{path, distribution: "normal"\|"uniform", spread, relative}` | normal: std = spread. uniform: plus or minus spread. Around the config's value; `relative` means spread is in percent of it |
| `sweep` | `{path, values: [..]}` or `{path, from, to, count}` | every combination |
| `sensitivity` | `{path, spread, relative}` | the nominal, then every path at minus and plus spread with the rest nominal |

Every sample runs headless with `step_delay: 0` and `track_data: true` on all rockets.

### Start positions

`placement` puts the samples on a shape over the Earth. In a Monte Carlo sample n gets point n, a sweep flies all its
combinations from each of `count` points.

| key | |
| --- | --- |
| `shape` | `ring`, `disc`, `random` (`radius_km`), `grid` (`width_km`, `height_km`, `columns`, `turn`), `line` (`length_km`, `turn`) or `globe` |
| `lat`, `lon`, `altitude` | the center in degrees and the altitude in m. Without them the rocket's own |
| `heading` | `same`, `inward`, `outward` or `around` |
| `frame` | `over_ground` or `inertial`: which speed and heading stay the same at another place. Without it inertial from 100 km up |
| `rocket` | index of the only rocket to place. Without it all move as one formation around the first |
| `count` | points of a sweep |

It only makes values for the parameters above (`origin_lat` and `origin_lon` for a launch site), so samples, tables and
flying together treat them like any other. Speed, climb angle and the attitude's angle to the velocity stay the same. A
rocket without `initial_attitude_q` has the sim's default, `[1, 0, 0, 0]`. An orbit can't be placed.

| request | answer |
| --- | --- |
| `POST /api/places` `{config, placement, count, seed}` | for the map: `{problems, start, relative_to, rockets: [{index, name, places: [[lat, lon, heading]]}], others: [{index, name, place}] for the rockets that stay, taken: [paths a variation can't have]}` |
| `POST /api/start` `{config, rocket, relative_to, changes}` | the rocket's ECI vectors after changing part of its start. `changes` can have `nose`: `forward` or `up` |
| `POST /api/starts` `{config}` | for the map of a single run: `[{index, name, place, start: "ground"\|"orbit"\|"eci", starts}]` of every rocket with a readable start. `starts` is as in `/api/check` |

A drag on that map edits the open config like the inputs do. Pulling an arrow only turns it. It is 20 px plus 1.7 px per root of m/s long, at
every zoom.

`web/coast.js` has the outlines of the map, from Natural Earth (public domain).

### Flying together

With `together` all samples fly in one sim with a window, in the batch's `together/`: `setups.merge_samples` puts the
rockets of every sample into one `rocket.yaml`, as `<name>_<sample>` with `target_vehicle` renamed to match and a
`collision_group` per sample. When it ends, by itself, by closing the window or by a stop, every sample gets its CSVs
and its `COLLISION` and `CRASH` lines in its own folder, under the original names, so all else treats it like any other
batch. `sim.*` and `imu.*` can't vary, the rockets share them.

### Keeping only results

With `results_only` a batch keeps the numbers of `results`, not the flights. `results` are names of metrics, or
`Landing dispersion`. It replaces `export_columns`: the sim only writes the columns these results need, which saves
most of the time. As soon as a sample ends, its worker reads the CSVs once in memory, writes `results.json` and deletes
them (`analysis.keep_results`). A CSV that can't be read completely stays, and so does one of a failed sample.

`kept` in `batch.json` has the metrics as they were at the start, so editing a metric later doesn't change what such a
batch shows. A new one can't be computed for it.

## Exported columns (`columns.py`)

The sim writes the columns in a rocket's `export_columns`, any combination, and all of them without that key. Making
sure the list is useful is the launcher's job:

- `columns` in `plots.json` lists every column, one entry per vector. A vector's short name (`r` for `rx ry rz`) comes
  from its entry. `tests/test_columns.py` compares the list with the sim's source.
- `setups.snapshot` puts the list for a run in order: `t` is always in it, and fin columns are left out for a rocket
  without fins. The setup's own file only changes when the user saves it.
- `Definitions.needs(expression)` finds the columns behind an expression, through channels and separation.
- A batch gets a warning for results that stay empty because a column they need is left out.

`GET /api/columns` answers `{columns: [{name, group, help, columns}], uses: [{name, columns}], results: [{name, help, paired}]}`.
`results` is what a batch can keep, `paired` ones need two rockets. `uses` has every view,
the event markers and the batch results, with the CSV columns they need. The dialog ticks one when all of its columns
are chosen, so nothing but the list itself is saved.

## Analysis (`csvdata.py`, `expr.py`, `analysis.py`)

A finished sample of a batch has no CSV: `csvdata.pack` deletes it once the `.npy` file is checked to hold the same
numbers. A CSV that ends in half a row, or of a sample that failed or was stopped, stays.

A *source* is one CSV: `<run id>:<rocket>`, `<batch id>/<sample>:<rocket>`, or `files:<name>` for `data/<name>.csv`.
`samples` in `/api/sources` is the list of finished sample ids, or null for a single run.

A plot is one line of text, `Title: a, b as label [unit] vs x`. Everything but `a` is optional, and x is time by
default. Expressions use CSV columns, derived channels, numbers from the rocket's config (`target_lat`, `target_lon`,
`origin_lat`, `origin_lon`, `nosecone_mass`), `+ - * / ^`, comparisons and functions.

| request | answer |
| --- | --- |
| `GET /api/plots` | `plots.json` with `plots.local.json` over it, plus `functions: {name: help}` |
| `POST /api/plots` `{section: "views"\|"channels"\|"metrics", name, value}` | saves an entry, `null` removes it. Answers like `GET` |
| `GET /api/sources` | `{runs: [{id, kind, label, setup, state, started, rockets, samples, flights}], files: [{name, modified, size}]}`, only what has data. `flights` is false for a batch that only kept results |
| `POST /api/channels` `{source}` | `[{name, group, unit, help, derived, constant}]`, `constant` is the value if it never changes, else null |
| `POST /api/latest` `{sources, channels}` | `[{source, t, rows, values: [{name, value, unit}]}]` from the last row |
| `POST /api/plot` `{sources, spec, range, points=1500, events=true}` | a Plot. `range` is `[from, to]` on the x axis, or null |
| `POST /api/batch/plot` `{batch, rocket, spec, points=300, lines=100}` | a Plot with one series per sample (at most `lines` of them, evenly picked), plus `bands: [{label, unit, x, p05, p50, p95, mean}]`, one per y, only when x is time |
| `POST /api/batch/table` `{batch, rocket}` | Table |
| `POST /api/batch/histogram` `{batch, rocket, column, bins}` | `{edges, counts, stats, unit}`, bins is a number or null |
| `POST /api/batch/sensitivity` `{batch, rocket, column}` | `[{path, label, unit, correlation, slope, low, high}]`, strongest first. `correlation` is Spearman's, `low` and `high` are the metric at minus and plus spread for a sensitivity study, else null |
| `POST /api/batch/dispersion` `{batch, rocket, about: "target"\|"mean"}` | `{points: [{sample, x, y}], mean: [x, y], cep, ellipses: [{sigma, x, y, a, b, angle}], airborne, unit: "m"}`: `angle` in radians from x, `airborne` counts samples that were still flying, last position of every sample, x is cross-range and y is downrange, along the line from launch to target |
| `POST /api/separation` `{sources, keep_out}` | `{approaches: [{pair, t, sep, v_rel, altitude, inside, note, impact}], problems: [text]}`, an impact first, then nearest first |
| `GET /api/batch/table.csv?batch=&rocket=` | the Table as a file |
| `GET /api/csv?source=` | the CSV of one flight as a file |
| `POST /api/batches/{id}/csv` | `{folder, files}`, writes the CSVs of all samples into the batch's `csv/` |

Plot: `{title, x: {label, unit, is_time}, series: [{label, unit, source, y_index, x, y, t}], events: [{t, label, source}],
problems: [text]}`. Series are thinned to about `points` points inside `range` without losing peaks.

`sep`, `sep_rate`, `v_rel` and `impact` in a spec make the sources pairwise: one series per two sources of the same run.
Whether two rockets hit each other comes from the sim's `COLLISION` line in the run's log. A pair's data ends there,
because the sim only flies wreckage afterwards. Around every closest approach a pair has extra rows, from the cubic
path between the exported ones.

`POST /api/figure` answers a PNG or PDF file. It takes what `Chart.figure` in `web/chart.js` makes: the plot as the page
shows it, with its zoom and without hidden lines, in the units of the axes. The size, the font and the colours are
matplotlib's, whatever the window and the theme. The plots on the page stay canvas, because they zoom and update live.

Table: `{columns: [{name, label, unit, kind: "parameter"|"metric", help}], rows: [{sample, id, state, values: [..]}],
stats: {<column name>: {n, mean, std, min, p05, p50, p95, max}}, flights, landing}`. `flights` and `landing` say if there
is data for plots over time and for the landing dispersion. Parameter columns are named by their path. Metrics
are the expressions under `metrics` in `plots.json`, each reduced to its last value. Their `missing` lists the columns
they need that weren't exported. One with `"share": true` is 0 or 1 per sample; its stats also have `hits`, `share`,
`share_low` and `share_high`, in percent with a 95 % confidence range.

## Texts in the page

The page guides by what can be seen and clicked, not by sentences. Name the action on the object it acts on (hover a
stage: *Edit*), show a control only when it does something (*Reset zoom*), and put a default in the empty box. A key's
`placeholder` in `config_keys.json` does that, `help` is a hover text for what the label can't say. Whole texts are for
errors, warnings and results. An empty page gets a button for the next step.
