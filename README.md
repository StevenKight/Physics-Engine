# High-Performance Physics Engine

[![pre-commit](https://github.com/StevenKight/Physics-Engine/actions/workflows/pre-commit.yml/badge.svg?branch=main)](https://github.com/StevenKight/Physics-Engine/actions/workflows/pre-commit.yml)
[![build-and-test](https://github.com/StevenKight/Physics-Engine/actions/workflows/build-test.yml/badge.svg?branch=main)](https://github.com/StevenKight/Physics-Engine/actions/workflows/build-test.yml)
[![cuda-compile-check](https://github.com/StevenKight/Physics-Engine/actions/workflows/cuda-compile.yml/badge.svg?branch=main)](https://github.com/StevenKight/Physics-Engine/actions/workflows/cuda-compile.yml)

A research project building a physics simulation engine using C/C++, Fortran, and CUDA. The goal is N-body gravity and convex collision simulation with computation routed to whatever hardware makes the most sense for the job.

The short version: CUDA handles the big parallel workloads, Fortran handles small problems where a GPU call costs more than the work itself, and C/C++ manages everything in between. Getting all three to compile together through CMake was its own adventure.

---

## Why This Stack

CUDA for GPU-accelerated parallel work is a straightforward choice. The Fortran decision gets more questions. Its array syntax maps closely to the matrix form the physics is derived in, and it avoids the fixed cost of a GPU call, so it beats CUDA below about 30 bodies. It isn't the fastest CPU option, though: in the [benchmarks](#gravity-on-the-gpu), a direct OpenMP loop beats the Fortran matrix path at every size. Rather than forcing everything onto the GPU, the idea is to use the right tool for the scale of the problem, and to measure where that line falls.

C/C++ ties it all together and handles the core simulation logic.

---

## Current State

- CMake build system configured for all three languages compiling together; `Makefile` wraps common workflows (`build`, `test`, `package`, `clean`)
- Complete matrix operation suite (addition, subtraction, multiplication, scalar operations, element-wise division, Hadamard product, power, row/column summing) implemented in both CUDA and Fortran backends
- `Vec3` 3D vector type and `PhysicsObject` model with Velocity Verlet integration (`object_update_position` / `object_update_velocity`)
- Newtonian N-body gravity with adaptive CPU/GPU routing (Fortran for ≤32 bodies, CUDA above that threshold); on the GPU, bodies stay in device memory for the whole run
- Two-phase collision detection: octree broad phase (AABB overlap) + SAT narrow phase (convex meshes; parallelised with OpenMP)
- Inelastic collision response with configurable coefficient of restitution applied along the collision normal
- Top-level `sim_run` simulation loop running collision detection and response, then a Velocity Verlet step with gravity evaluated at the updated positions, each tick
- Python ctypes interface (`interface/nbody.py`) for driving simulations from Python; `PhysicsObject.set_mesh()` attaches convex geometry for collision detection
- Blender addon (`blender/`) integrating the simulation into Blender's physics system — convex hulls are extracted automatically from object meshes and baked N-body motion is written as keyframes
- Unit test suite covering matrix operations, gravity, AABB helpers, collision detection, inelastic response, and Velocity Verlet integration
- Analytic validation and backend benchmarks (see [Results](#results))

The [Wiki](https://github.com/StevenKight/Physics-Engine/wiki) has derivations and math notes as they get worked out.

---

## Results

All numbers below come from scripts in this repo and the files they write. Measured on an **NVIDIA RTX 3070** (driver 580.196.07, CUDA 12.1) and **AMD Ryzen 7 5800X**, GCC/gfortran 14.2, CMake 3.30, Linux 6.11, Release build. Full details: [benchmarks/ENVIRONMENT.md](benchmarks/ENVIRONMENT.md).

### Validation

Each case runs through `sim_run` and is compared with the analytic answer ([validation/RESULTS.md](validation/RESULTS.md), also run by `make test`):

| Case | Metric | Tolerance | Measured | Result |
|---|---|---|---|---|
| Free flight | position error after 100 s (m) | 1.0e-09 | 4.307e-11 | pass |
| Free flight | velocity change (m/s) | 1.0e-12 | 0.000e+00 | pass |
| Kepler orbit (e=0.5) | period relative error | 1.0e-04 | 4.064e-05 | pass |
| Kepler orbit (e=0.5) | max energy drift over 10 orbits | 1.0e-04 | 2.682e-05 | pass |
| Kepler orbit (e=0.5) | max angular momentum drift over 10 orbits | 1.0e-12 | 1.196e-14 | pass |
| Verlet convergence | observed order - 2 | 1.0e-01 | -4.064e-04 | pass |
| Inelastic collision | momentum change (relative) | 1.0e-12 | 0.000e+00 | pass |
| Inelastic collision | v_rel_after / v_rel_before + e | 1.0e-06 | 1.208e-13 | pass |

Halving the time step cuts the orbit error by 3.98x, 4.00x and 4.00x, so the integrator is second order as Velocity Verlet should be. Pendulum and projectile cases are left out because the engine has no external or constraint forces.

### Gravity on the GPU

![CUDA speedup over each CPU version](benchmarks/plots/speedup.png)

Median of 10 runs after a warm-up, double precision, one `newtonian_gravity()` call including copies ([benchmarks/CROSSOVER.md](benchmarks/CROSSOVER.md)):

| N | CUDA before | CUDA now | Fortran matrices, 1 thread | OpenMP, 1 thread | OpenMP, 16 threads |
|---|---|---|---|---|---|
| 1024 | 115.8 ms | 0.64 ms | 177 ms | 1.02 ms | 0.13 ms |
| 4096 | 2,735 ms | 2.80 ms | 3,792 ms | 13.1 ms | 1.71 ms |
| 8192 | 10,644 ms | 9.16 ms | 14,951 ms | 52.2 ms | 6.88 ms |

- **About 1,160x faster than the previous CUDA version at N = 8192.** Profiling showed over 2 s of host/device copies around 0.09 s of kernels at N = 4096. The old version ran 34 matrix operations, each with its own copies. Now the bodies are uploaded once and a single kernel sums the forces, which leaves 0.02 ms of copies around a 2.5 ms kernel ([benchmarks/PROFILE.md](benchmarks/PROFILE.md)).
- **Crossover against Fortran: N ≈ 30**, down from about 251, so the router threshold is now 32. Most of the 1,632x over Fortran at N = 8192 comes from the algorithm: Fortran still runs the N x N matrix form.
- **Against the same algorithm on the CPU**, CUDA is 5.7x faster than one thread at N = 8192 but reaches only 0.75x the speed of all 16 threads (0.84x per tick in a full `sim_run`). The RTX 3070 runs double precision at 1/64 of its single-precision rate, and the engine uses double precision throughout.
- The OpenMP loop beats the Fortran matrix path at every N, so it is the natural next CPU backend. It is only a benchmark baseline today.
- **Known limit:** collision detection examines at most 8192 candidate pairs per tick and silently drops the rest. The benchmark box scenes go over that from N = 1024 (dense) and N = 2048 (sparse), which is why their times level off in the simulation plot.

More plots: [gravity scaling](benchmarks/plots/gravity_scaling.png), [full simulation tick, 1 vs 16 threads](benchmarks/plots/sim_scaling.png). Raw data: [benchmarks/results/](benchmarks/results/).

### Reproducing

```bash
./benchmarks/run.sh                 # builds in Release, records the environment, writes a new CSV (~15 min)
python3 benchmarks/crossover.py     # comparison tables from the newest CSV
python3 benchmarks/plot.py          # plots from the newest CSV
./benchmarks/profile.sh             # Nsight Systems and Compute profile of one gravity call
OMP_NUM_THREADS=1 ./build/validation/validate > validation/RESULTS.md
```

---

## Build

### Prerequisites

- NVIDIA GPU and the [CUDA Toolkit](https://developer.nvidia.com/cuda-toolkit)
- Fortran compiler (GNU Fortran or Intel Fortran)
- [CMake](https://cmake.org/download/) 3.18+
- CuBLAS (optional, for optimized matrix operations)

### Instructions

```bash
git clone https://github.com/StevenKight/Physics-Engine.git
cd Physics-Engine
make
```

### Running Tests

```bash
make test
```

---

## Blender Addon

The `blender/` directory contains a Blender addon that exposes the simulation through the Physics properties panel, allowing objects to be tagged as N-Body participants with their mass and initial velocity set directly in the UI.

### Prerequisites

- Blender 4.2 or later
- The project cloned and built locally (see [Build](#build) above)

### Installation

**1. Build the addon zip**

From the project root:

```bash
make package
```

**2. Install in Blender**

- Open **Edit > Preferences > Get Extensions**
- Click the dropdown arrow (top right) and select **Install from Disk**
- Select `physics_engine.zip` from the project root

**3. Configure the project root**

- Go to **Edit > Preferences > Add-ons** and find **Physics Engine**
- Set **Project Root** to the absolute path of this repository (e.g. `/home/user/Physics-Engine`)
- This allows the addon to locate `interface/nbody.py` and the compiled library at runtime

### Usage

With the addon enabled, select any object and open the **Physics** tab in the Properties panel. An **N-Body** button will appear alongside the built-in physics types. Enabling it marks the object as an N-Body participant and exposes its **Mass** and **Initial Velocity** for use in simulation.

---

## Sample Scene

Two sample scenes are included. Open either in Blender (with the addon installed and configured) and hit **Run Simulation**.

**`Sample - Solar System.blend`** — Newtonian N-body gravity with planetary orbits. Planet models by **FyorDev** on SketchFab — [Solar System (Real Scale, 2k Textures)](https://sketchfab.com/3d-models/solar-system-real-scale-2k-textures-febde2b6e3f64b06965620fd3ddc97c2), used for demonstration purposes.

**`Sample - Collisions.blend`** — Demonstrates inelastic collision detection and response between objects with convex mesh geometry.

---

## Roadmap

- Optimized matrix operations replacing naive implementations
- Rotational dynamics (orientation, angular velocity, torque)
- Benchmarking against existing engines
- Soft-body dynamics and constraint systems
- Additional Rendering pipeline integrations

---

## License

Licensed under the [GNU General Public License v3.0](./LICENSE). Derivative works must carry the same license.

---

## Contributing

Not open for contributions yet. If you want to discuss the project or have ideas, open an issue or reach out directly. See [CONTRIBUTING.md](./CONTRIBUTING.md) for more details.
