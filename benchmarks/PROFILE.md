# Profile

One CUDA `newtonian_gravity()` call at N = 4096 on the RTX 3070 (see [ENVIRONMENT.md](ENVIRONMENT.md)), from `./benchmarks/profile.sh`.

| | Before | Now |
|---|---|---|
| Host/device copies | 2,059 ms (91 copies) | 0.02 ms (2 copies) |
| Kernels | 90.6 ms (34 launches) | 2.46 ms (1 launch) |

## Now

Raw data is in [profile/](profile/).

- **Where the time goes:** `gravity_kernel` takes 2.46 ms. The upload takes 0.015 ms and the download 0.005 ms. Allocating and freeing the GPU buffer costs another 0.25 ms per call, which `sim_run` pays once per run instead of once per tick.
- **Not measured:** occupancy and the limiting pipeline. Nsight Compute needs root for the performance counters and was skipped in this run.

## Before

The version at commit `8c7e18f`, which ran gravity as 34 matrix operations. Raw data is in [profile/before/](profile/before/), with Nsight Compute run as root.

- **Where the time went:** about 2.06 s in host/device copies against 0.09 s in kernels. `matrix_power_kernel` was 77% of the kernel time.
- **Achieved occupancy:** 82.1% of a theoretical 83.3% for `matrix_power_kernel`, limited by registers.
- **Compute or memory bound:** compute bound, with the FP64 pipeline at 86% utilization and DRAM throughput at 5.5%.
- **What changed as a result:** the copies outweighed the kernels more than 20 to 1, so the bodies now stay on the GPU. One kernel computes the forces directly, without the N x N intermediates or the general `pow()`.
