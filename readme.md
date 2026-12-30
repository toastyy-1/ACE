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

**launcher:**

One window to configure rockets, run the sim (also Monte Carlo and other batches) and plot the results. See
[`tools/launcher/readme.md`](tools/launcher/readme.md).

```sh
python3 tools/launcher/launcher.py
```

Camera: `WASD` + `QE` to move, mouse to look, `shift` to boost, `F` to recenter on the vehicle,
`TAB` to cycle tracked rocket, `V` to switch view (orbit, chase, launch pad).

---

## 4. Configuring the environment (`config/`)

Each folder in `config/` is a setup, with everything one simulation needs:

```
config/
  example/
  my_setup/
    sim.yaml           # sim settings (time step and such)
    rocket.yaml        # every rocket, its geometry, launch site/target, and stages
    imu.yaml           # error model of the INS sensors the FC reads
    controllers/       # flight controllers, one folder each
    thrust_curves/     # thrust curve CSVs
```

I suggest copying the example and just changing its parameters for the .yaml files, as the yamls have comments to help guide your way through configuring the program.

```sh
cp -r config/example config/my_setup
make run SETUP=my_setup
```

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
| `rockets` | — | list, one entry per vehicle. All of them fly simultaneously and independently, each with its own `fc` |

#### Per rocket

| key | default | meaning |
| --- | --- | --- |
| `name` | `rocket_<index>` | identifier, also names the exported data file |
| `fc` | — | folder name in the setup's `controllers/`, or a path to a `.so`. |
| `track_data` | `false` | write this rocket's flight data to `data/<name>.csv` |
| `export_interval` | `0.0` | sim seconds between exported rows (`0` = every step) |
| `export_columns` | every column | list of the columns to export |
| `origin_lat` / `origin_lon` | `0.0` | launch site, degrees |
| `target_lat` / `target_lon` | `0.0` | aim point, degrees. given to the FC as `r_target_ecef` |
| `target_vehicle` | — | `name` of another rocket to target. given to the FC as `target_vehicle` |
| `collision_group` | `0` | rockets only collide with others in the same group |
| `start_in_orbit` | `false` | start on the orbit below instead of at `origin_lat` / `origin_lon`, nose prograde |
| `semi_major_axis_km` / `eccentricity` | `0.0` | orbit size (km) and shape` |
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
| `max_deflection_deg` | deg |
| `max_deflection_rate_deg_s` | deg/ |

#### Thrust curves

Each stage's `thrust_curve` is a csv of thrust over time since ignition, one `time (s), thrust (N)` pair per row. The first line may be a header, and time must be increasing:

```csv
time_s,thrust_N
0.000,0.0
0.500,903692.0
60.416,903692.0
61.416,0.0
```

The rocket loads each curve into its stage as a `ThrustCurve`, with separate `time` and `thrust` arrays. Paths are relative to the setup's folder.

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
        thrust_curve: thrust_curves/stage1.csv
        # ...

  - origin_lat: 45.0
    origin_lon: -100.0
    target_lat: 50.0
    target_lon: 40.0
    radius: 0.7
    stage:
      - id: 1
        thrust_curve: thrust_curves/other_booster.csv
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

1. Put your code in its own folder, `config/my_setup/controllers/my_fc/`.
2. Point a rocket at it in `config/my_setup/rocket.yaml`:

```yaml
rockets:
  - name: rocket_1
    fc: my_fc
  - name: rocket_2
    fc: other_fc # every rocket can have a different one
```

3. `make run SETUP=my_setup` (or `run-bgfx` / `run-headless`).

`make` compiles every `.c` and `.cpp` file in each folder of the setup's `controllers/` into `build/controllers/<setup>/<name>.so`, which the sim loads at startup. To only rebuild controllers use `make controllers SETUP=my_setup`. Loading controllers needs Linux or Mac.

Rules you should probably follow:

- Your code must define exactly three things: `fc_init`, `fc_update`, `fc_free`.
- C and C++ both work and can be mixed. Your folder is on the include path, so `#include "inc/my_header.h"` finds `controllers/my_fc/inc/my_header.h`.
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
cmd->fin_delta[i] = delta;       // deflection of fin i on the active stage (rad)
cmd->debug_rcs_on = 1;
cmd->debug_rcs_moment = m;
```

You can also ask which stage is active with `int stage = fc_active_stage();`.

The sim applies the commands after `fc_update` returns, in a fixed order (cutoff, separate, light, launch_abort, gimbal, fins, RCS). `light`, `cutoff`, `separate` and `launch_abort` are one shot and cleared before every step. Gimbal, fins, and RCS keep whatever you last wrote.

### Frames

- Positions and velocities the sim provides are **ECI**; the target is **ECEF**. One can convert it with `fc_ecef_to_eci(p, t)` / `fc_eci_to_ecef(p, t)` using mission time.
- Sensors are **body frame**. Body `+z` is the nose; `q_origin_eci` is the launch attitude.
- Gimbal quaternion is the nozzle relative to the body, identity q = straight aft (identity is straight down, no attitude applied).

### Example

```c
#include "flight-controller-api/fc_api.h"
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

Save it as `config/my_setup/controllers/my_fc/my_fc.c`, set `fc: my_fc` and `make run SETUP=my_setup`.

## AI Disclosure
All of the simulation code was written and reviewed by humans. However, all renderer and related non-essential code had varying levels of assistance with LLM models. LLM Assistance was used in building configs for NASA NESC test cases, but all inputs and outputs were verified individually by a human.
