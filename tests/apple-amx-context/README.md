# Apple AMX context tests

Tests for patch 0100 (`docs/apple-amx-context.md`): the kernel-managed AMX
context for user tasks. Build with `make` (a static aarch64 binary). Run as an
ordinary user on an M1 Max booted with `apple_amx=on kvm-arm.mode=none`; only
`denied` is meant for other boots too.

| Command | What it shows |
|---|---|
| `amx-ctx-test denied` | `DENIED` with ESR `0xfe000003` when AMX is off, `ALLOWED` when it is on |
| `amx-ctx-test image T S` | T threads for S seconds keep a full 5,120-byte image intact while they yield, sleep, spin, change CPU with a live context, and clear and set it again |
| `amx-ctx-test fma T S` | 256 FMA32 steps, disturbed between steps, give the same image as an undisturbed run of the same input |
| `amx-ctx-test idle N MS CPU` | N times: a live context, then MS ms of sleep on CPU, then the image is checked. The CPU's "CPU PD" count must rise by at least N/2 |
| `amx-ctx-test kill N` | N children die with a live context: by SIGKILL, by SIGILL from an undefined instruction, by SIGSEGV. The CPUs then idle for 20 ms |
| `amx-ctx-test fork N` | a fork child inherits the live context and changes its own copy only; a new thread starts without one |
| `amx-ctx-test exec` | exec with a live context, then the new image uses AMX from scratch |

Each command ends with a line that says PASS or FAIL, and exits 0 on PASS.
The kernel's counters are in `/sys/kernel/debug/apple_amx/stats`, and
`/sys/kernel/debug/apple_amx/selftest` (write as root, pinned with
`taskset`) runs the kernel's own save and restore sequence on that CPU.
