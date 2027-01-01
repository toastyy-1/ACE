# Active Control Environment

A 6DoF active control testing suite for flight controllers.

## 1. Dependencies

| Dependency                                 | needed for                |
| ------------------------------------------ | ------------------------- |
| `g++` (C++20), `gcc` (C11), `make`, `curl` | its quite obvious         |
| raylib                                     | raylib renderer (default) |
| cmake, glfw, git-lfs, unzip                | bgfx renderer             |
| python3, `tools/launcher/requirements.txt` | optional launcher         |

## 2. Build and run

```sh
git clone <repo> && cd <dir_name>
make run
```

Program variants:

| cmd                                  | resulting program: sim with...                                                                        |
| ------------------------------------ | ----------------------------------------------------------------------------------------------------- |
| `make run`                           | raylib renderer, wireframe                                                                            |
| `make run-bgfx`                      | bgfx renderer, textured (experimental). Run `make bgfx-deps` before compiling. WIP just to look fancy |
| `make run-headless`                  | no window, ideal for batched sim runs                                                                 |
| `make controllers`                   | only rebuild flight controllers                                                                       |
| `python3 tools/launcher/launcher.py` | GUI to configure, run, batch and plot                                                                 |

At the end of any particular one of these commands, you must add `SETUP=my_setup` or whatever your sim configuration may be called to load your own parameters into the program. Otherwise it will just run the `example` configuration.

### Renderer Controls

| input       | action                                 |
| ----------- | -------------------------------------- |
| `WASD` `QE` | move                                   |
| mouse       | look                                   |
| `shift`     | boost                                  |
| `F`         | recenter on the vehicle                |
| `TAB`       | next rocket                            |
| `V`         | switch view (orbit, chase, launch pad) |

## 3. Configuration

Each folder in `config/` is one setup, and follows the below structure:

```
config/my_setup/
  sim.yaml         # time step, gravity, integrator, epoch
  rocket.yaml      # rockets, launch sites, targets, stages
  imu.yaml         # sensor errors
  controllers/     # flight controllers, one folder each
  thrust_curves/   # thrust curve CSVs
```

To make your own setup configuration, I suggest you copy the example and edit it. Most entries are explained by comments in the files, and should otherwise be self-explanatory. An example:

```sh
cp -r config/example config/my_setup
make run SETUP=my_setup
```

### Rules

- Each primary entry in `rockets` is a separate vehicle with its own `fc`. They all fly at the same time.
- Stages are listed in flight order, booster first.
- Stage distances are measured from the tip of that stage, going aft, with the nose being in the positive (+z) direction from the center of mass.
- Paths in `rocket.yaml` are relative to the setup folder.
- Thrust curves are `time (s), thrust (N)` rows with increasing time.

**For more advanced setups, there are additional config parameters in `rocket.yaml`:**

| parameter         | location | meaning                                                                                                                                                                                      |
| ----------------- | -------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `collision_group` | rocket   | rockets only collide within the same group (default `0`). This is useful when you want to launch a bunch of rockets from the same place, but don't want them to hit one another immediately. |
| `fins`            | stage    | optional, may be applied to cylinder stages only                                                                                                                                             |

`fins` takes:

| parameter                                                           | units |
| ------------------------------------------------------------------- | ----- |
| `count`                                                             |       |
| `root_chord`, `tip_chord`, `span`, `sweep`, `thickness`, `distance` | m     |
| `mass`                                                              | kg    |
| `cant_deg`, `max_deflection_deg`                                    | deg   |
| `max_deflection_rate_deg_s`                                         | deg/s |

## 4. Flight controllers

1. FC code is placed in `config/my_setup/controllers/my_fc/`. C and C++ are supported.
2. Include in your FC `flight-controller-api/fc_api.h`.
3. Define the following three entry points and `struct fc_state`:

```c
fc_state* fc_init(const fc_vehicle* vehicle);                                 // once per rocket
void      fc_update(fc_state* state, const fc_sensors* s, fc_commands* cmd);  // every step
void      fc_free(fc_state* state);                                           // on vehicle destruction
```

4. Set `fc: my_fc` on a rocket in `rocket.yaml`.
5. `make run SETUP=my_setup`

Ideally you should read `fc_api.h` to understand how to use it. It is relatively simple to use and shouldn't impose much work to migrate your flight controller to use it.

### Conventions

- Sim calculaates the positions and velocities in ECI. The target is ECEF.
- Sensors are in the body frame. Body `+z` is in the direction of the nose.
- The identity gimbal quaternion points the nozzle directly in the body's `-z` direction

## AI Disclosure

All of the simulation code was written and reviewed by humans. However, all renderer and related non-essential code had varying levels of assistance with AI models. Heavy AI use was employed to build the renderer. LLM Assistance was used in building configs for NASA NESC test cases, but all inputs and outputs were verified individually by a human.
