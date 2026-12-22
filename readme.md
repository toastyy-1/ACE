# Active Control Environment

A 6DoF active control testing suite for flight controllers.

---

## 1. Dependencies

| what | why | note |
| --- | --- | --- |
| `g++` with C++20, `gcc` C11, `make` | self explanatory | 
| raylib | raylib renderer (default) | 
| cmake, glfw | bgfx renderer only | 
| git-lfs, unzip | bgfx earth textures only | `git-lfs unzip` |


## 2. Downloading

```sh
git clone <repo> && cd <dir_name>
git submodule update --init --recursive   # bgfx.cmake, only needed for `make bgfx`
```

## 3. Build

There are two renderers. Pick based on what graphics you want. The sim itself always uses a perfectly round Earth as its ground, whichever one you build.

**raylib (lightweight):**

Wireframe graphics on a smooth Earth. This is the main renderer.

```sh
make run
```

**bgfx (full graphics, experimental):**

Textured Earth with terrain (only for looks, it is flattened to sea level around rockets and launch sites), clouds, atmosphere, and
night lights. Needs the ~500 MB texture archive and the bgfx submodule.

```sh
make bgfx-deps
make bgfx
OR 
make run-bgfx
```

`make bgfx-deps` only has to be run once on project config.

**headless:**

Runs the sim with no window. Would be useful for monte-carlo.

```sh
make headless
OR
make run-headless
```

Camera: `WASD` + `QE` to move, mouse to look, `shift` to boost, `F` to recenter on the vehicle,
`TAB` to cycle tracked rocket, `V` to switch view (orbit, chase, launch pad).

Overlays: `1` predicted trajectory, `2` flown path, `3` labels, `4` pads, `5` telemetry, `6` debug (axes and forces), `7` effects.
The smoke and the falling spent stages are only drawn, the sim does not simulate them.

---

## 4. Configuring the environment (`config/`)

The sim is set up by two YAML files. If you decide not to add a field it will resolve to its default.

- `config/sim.yaml`: sim settings (time step and such)
- `config/rocket.yaml`: every rocket, its geometry, launch site/target, and stages
- `config/imu.yaml`: error model of the INS sensors the FC reads

### `sim.yaml`

| key | default | meaning |
| --- | --- | --- |
| `time_step` | `0.01` | integration step in seconds, and therefore the `fc_update` period |
| `step_delay` | `0.001` | real life sleep between steps, purely to slow the sim down for viewing |
| `max_time` | `0` | sim seconds to run before the sim stops (`0` = run forever) |
| `moon_gravity` | `true` | include the moon's gravity |
| `sun_gravity` | `true` | include the sun's gravity |
| `ephemeris` | `config/de440s.bsp` | JPL DE440 kernel for the sun and moon positions |
| `epoch` | `2026-01-01T00:00:00` | UTC date and time at sim t = 0 |

### `rocket.yaml`

| key | default | meaning |
| --- | --- | --- |
| `rockets` | — | list, one entry per vehicle. All of them fly simultaneously and independently using the designated FC |

Note that while there might be multiple vehicles, the FC is the same for all of them.

#### Per rocket

| key | default | meaning |
| --- | --- | --- |
| `name` | `rocket_<index>` | identifier, also names the exported data file |
| `track_data` | `false` | write this rocket's flight data to `data/<name>.csv` |
| `export_interval` | `0.0` | sim seconds between exported rows (`0` = every step) |
| `origin_lat` / `origin_lon` | `0.0` | launch site, degrees |
| `target_lat` / `target_lon` | `0.0` | aim point, degrees. given to the FC as `r_target_ecef` |
| `start_in_orbit` | `false` | start on the orbit below instead of at `origin_lat` / `origin_lon`, nose prograde |
| `semi_major_axis_km` / `eccentricity` | `0.0` | orbit size (km) and shape, `0 <= eccentricity < 1` |
| `inclination_deg` / `raan_deg` / `arg_periapsis_deg` / `true_anomaly_deg` | `0.0` | orbit orientation and starting point, degrees. RAAN is measured from the greenwich meridian at `t = 0` |
| `radius` | `0.0` | tank radius (m) |
| `nosecone_length` | `0.0` | m |
| `nosecone_mass` | `0.0` | nosecone/payload mass on top of the last stage (kg) |
| `nosecone_com_distance` | 2/3 of `nosecone_length` | nosecone CoM back from the nose tip (m) |
| `stage` | — | list, in flight order: first entry is the booster |

#### Per stage

Stage geometry is measured **from the leading edge (tip) of that stage, pointing aft**. This means that, for example, length is the top tip of the stage to the back.

| key | units | meaning |
| --- | --- | --- |
| `dry_mass` | kg | stage mass with no fuel |
| `fuel_mass` | kg | propellant mass before ignition |
| `length` | m | tip to tail |
| `com_distance` | m | CoM from the tip with full tanks |
| `fuel_com_distance` | m | propellant CoM from the tip, full (defaults to `com_distance`) |
| `fuel_length` | m | propellant length, full (should not be greater than `length`) |
| `engine_distance` | m | gimbal point from the tip (usually `length`) |
| `gimbal_range_deg` | deg | max nozzle deflection off the body axis |
| `thrust_curve` | — | path to the stage's thrust curve csv, relative to `rocket.yaml` (required) |
| `rcs_max_moment` | N·m | 3 element `[x, y, z]` torque authority. Omit for no RCS (experimental feature, kind of a chud temporary solution) |
| `fins` | — | optional set of fins |

The number of stage entries defines the number of stages. Every stage you define is reported to the FC in `fc_vehicle.stages`.

#### Fins

| key | units |
| --- | --- |
| `count` | — |
| `root_chord` / `tip_chord` | m |
| `span` | m |
| `sweep` | m |
| `thickness` | m |
| `distance` | m | 
| `cant_deg` | deg |
| `mass` | kg | 

#### Thrust curves

Each stage's `thrust_curve` is a csv of thrust over time since ignition, one `time (s), thrust (N)` pair per row. The first line may be a header, and time must be increasing:

```csv
time_s,thrust_N
0.000,0.0
0.500,903692.0
60.416,903692.0
61.416,0.0
```

The rocket loads each curve into its stage as a `ThrustCurve`, with separate `time` and `thrust` arrays. Csv files under `config/` and `src/flight-controller/` are tracked by git, everything else ending in `.csv` is ignored.

Adding more vehicles is just another list entry as shown:

```yaml
rockets:
  - origin_lat: 48.209
    origin_lon: -101.406
    target_lat: 53.9
    target_lon: 43.3
    radius: 0.835
    stage:
      - id: 1
        dry_mass: 2292.0
        thrust_curve: stage1_thrust_curve.csv
        # ...

  - origin_lat: 45.0
    origin_lon: -100.0
    target_lat: 50.0
    target_lon: 40.0
    radius: 0.7
    stage:
      - id: 1
        thrust_curve: other_booster.csv
        # ...
```

### `imu.yaml`

| key | default | meaning |
| --- | --- | --- |
| `seed` | `94058` | noise random seed |
| `accelerometer` / `gyroscope` | — | — |

#### Per sensor

| key | default (acc / gyro) | meaning |
| --- | --- | --- |
| `noise_std` | `0.001` / `0.0001` | white noise standard deviation per sample |
| `bias` | `[0, 0, 0]` | constant bias per axis |
| `bias_walk` | `0.0` | bias random walk |
| `scale_factor` | `0.0` | scale factor error in % |
| `range` | `0.0` | saturation per axis |

---

## 5. Plugging in your own flight controller

### Building with your own custom FC code

** **DISCLAIMER**: Ideally you remove your other dependencies and just focus on flight controller math/logic for testing with this program. Including other dependencies (such as embedded firmware libraries) is not suggested or supported and may cause unwanted behavior. 

The FC is selected at build time with `FC_SRC`:

```sh
make FC_SRC=src/flight-controller/my_fc/my_fc.c                  # single C file
make FC_SRC="src/flight-controller/my_fc/nav.cpp src/flight-controller/my_fc/guid.cpp"  # several files
make bgfx FC_SRC=src/flight-controller/my_fc/my_fc.c             # same for the bgfx target
```

Default is `FC_SRC := src/flight-controller/sub-o-example/src/fc.cpp src/flight-controller/sub-o-example/src/stages.cpp` (my own epic controller).

### FC per rocket

A flight controller's path may be specified as such as to allow multiple different rockets to be compiled with different flight controllers. You may do this via the following configurations, listed as examples:

```sh
make fc-lib FC_SRC=src/flight-controller/my_fc/my_fc.c FC_LIB=build/flight-controller/my_fc.so
make fc-lib FC_SRC="src/flight-controller/other_fc/nav.cpp src/flight-controller/other_fc/guid.cpp" FC_LIB=build/flight-controller/other_fc.so
```

```yaml
rockets:
  - name: rocket_1
    fc: build/flight-controller/my_fc.so # this s relative to the working directory
  - name: rocket_2
    fc: build/flight-controller/other_fc.so
```

Rules you should probably follow:

- Your code must define exactly three things: `fc_init`, `fc_update`, `fc_free`.
- C++ files are compiled into the main build. C files are compiled separately and linked in. Either can live anywhere, `src/flight-controller/<name>/` is the convention.
- `fc_api.h` is the only header you need. It works from both C and C++ and already carries the vector/quaternion helpers, gravity model, ECI/ECEF conversions, and stage math (`fc_stage_burn_time`, `fc_stage_delta_v`, …). ((please read the API file completely)). You are welcome to interface your own math for internal flight controller operations, but when interfacing with the API it easier to use the API's helpers.

### The three entry points

```c
fc_state* fc_init(const fc_vehicle* vehicle);                             // once per rocket, return your state
void      fc_update(fc_state* state, const fc_sensors* s, fc_commands* cmd); // once per step
void      fc_free(fc_state* state);                                        // on vehicle destruction
```

`fc_state` is yours: the header only forward declares it, so define `struct fc_state { ... };` in your own source with whatever your controller needs.


### What the Sim's API exposes

`fc_sensors` provides mission time, `dt`, body frame accelerometer and gyro (both
carrying INS noise from ins.hpp), plus `g`, which is the sim's own gravity at
the true position. `g` is a debug tool, so you're a chud if you use it.

The accelerometer measures specific force (everything except gravity), so sitting on the pad it
reads about `+9.81` along body `+z`, and in free fall it reads about zero. The gyro measures rates
relative to inertial space, so on the pad it picks up the earth's rotation. To get an inertial
acceleration, rotate `a_spec` into ECI with your attitude estimate and add your own gravity.

### API Commands

`fc_update` writes what it wants into `cmd`:

```c
cmd->light = 1;                  // light the active stage
cmd->cutoff = 1;                 // cut off the active stage (permanent)
cmd->cutoff_fraction = f;        // optional: burn f of this step first, then cut off
cmd->separate = 1;
cmd->launch_abort = 1;
cmd->gimbal = q;                 // nozzle in body frame
cmd->rcs_on = 1;
cmd->rcs_moment = m;
```

You can also ask which stage is active with `int stage = fc_active_stage();`.

The sim applies the commands after `fc_update` returns, in a fixed order (cutoff, separate, light, launch_abort, gimbal, RCS). `light`, `cutoff`, `separate` and `launch_abort` are one shot and cleared before every step. Gimbal and RCS keep whatever you last wrote.

### Frames

- Positions and velocities the sim provides are **ECI**; the target is **ECEF**. One can convert it with `fc_ecef_to_eci(p, t)` / `fc_eci_to_ecef(p, t)` using mission time.
- Sensors are **body frame**. Body `+z` is the nose; `q_origin_eci` is the launch attitude.
- Gimbal quaternion is the nozzle relative to the body, identity q = straight aft (identity is straight down, no attitude applied).

### Example

```c
#include "flight-controller/fc_api.h"
#include <stdlib.h>

struct fc_state { const fc_vehicle* veh; fc_vec3 r, v; fc_quat q; int lit; };

fc_state* fc_init(const fc_vehicle* vehicle) {
    fc_state* s = calloc(1, sizeof(fc_state));
    s->veh = vehicle;
    s->r = vehicle->r_origin_eci;
    s->v = fc_surface_velocity_eci(vehicle->r_origin_eci);
    s->q = vehicle->q_origin_eci;
    return s;
}

void fc_update(fc_state* s, const fc_sensors* sen, fc_commands* cmd) {
    // attitude from the gyro
    fc_quat dq = fc_q_mul(s->q, fc_q(0.0, sen->w.x, sen->w.y, sen->w.z));
    s->q = fc_q_normalize(fc_q(s->q.w + 0.5 * dq.w * sen->dt, s->q.x + 0.5 * dq.x * sen->dt,
                               s->q.y + 0.5 * dq.y * sen->dt, s->q.z + 0.5 * dq.z * sen->dt));

    // accelerometer is body frame specific force: rotate to ECI and add gravity back
    fc_vec3 a = fc_v3_add(fc_q_rotate(s->q, sen->a_spec), fc_gravity_j2(s->r));
    s->v = fc_v3_add(s->v, fc_v3_scale(a, sen->dt));
    s->r = fc_v3_add(s->r, fc_v3_scale(s->v, sen->dt));

    if (!s->lit) { cmd->light = 1; s->lit = 1; }
}

void fc_free(fc_state* s) { free(s); }
```

Build it with `make FC_SRC=src/flight-controller/my_fc/my_fc.c && ./program`.

## AI Disclosure
All of the simulation code was written and reviewed by humans. However, all renderer and related non-essential code had varying levels of assistance with LLM models. LLM Assistance was used in building configs for NASA NESC test cases, but all inputs and outputs were verified individually by a human.
