# Apple AMX context tests

Tests for patch 0100 (`docs/apple-amx-context.md`): the kernel-managed AMX
context for user tasks. Build with `make` (two static aarch64 binaries). Run
as an ordinary user on an M1 or M1 Max booted with `apple_amx=on`; only `denied`
and `amx-kvm-test probe` are meant for other boots too. `amx-kvm-test` needs
`/dev/kvm`.

| Command | What it shows |
|---|---|
| `amx-ctx-test denied` | `DENIED` with ESR `0xfe000003` when AMX is off, `ALLOWED` when it is on |
| `amx-ctx-test image T S` | T threads for S seconds keep a full 5,120-byte image intact while they yield, sleep, spin, change CPU with a live context, and clear and set it again |
| `amx-ctx-test fma T S` | 256 FMA32 steps, disturbed between steps, give the same image as an undisturbed run of the same input |
| `amx-ctx-test idle N MS CPU` | N times: a live context, then MS ms of sleep on CPU, then the image is checked. The CPU's "CPU PD" count must rise by at least N/2 |
| `amx-ctx-test kill N` | N children die with a live context: by SIGKILL, by SIGILL from an undefined instruction, by SIGSEGV. The CPUs then idle for 20 ms |
| `amx-ctx-test fork N` | a fork child inherits the live context and changes its own copy only; a new thread starts without one |
| `amx-ctx-test exec` | exec with a live context, then the new image uses AMX from scratch |
| `amx-ctx-test signal S` | no record without a live context; a live context comes back intact after a handler that uses AMX itself; a handler that rewrites the record changes the context; then S seconds of timer signals (one every 150 µs) at random points of an AMX loop. Prints `AT_MINSIGSTKSZ` |
| `amx-ctx-test ptrace` | `PTRACE_GETREGSET` `NT_ARM_APPLE_AMX` shows a stopped child's live context, `PTRACE_SETREGSET` replaces it, and a child that never used AMX reads flags 0 |
| `amx-ctx-test core-child` | dies by SIGABRT with a live context. Then `coredumpctl -o FILE dump PID` and |
| `amx-ctx-test core-check FILE` | the core has one `NT_ARM_APPLE_AMX` note with the live image |
| `amx-ctx-test switch CPU N` | two threads on CPU pass a byte back and forth N times, without and with live contexts that each uses after every switch: the extra cost of a switch |
| `amx-ctx-test peak CPU S [amx\|neon]` | fp32 multiply-add rate on one CPU: AMX FMA32 into four independent 16x16 accumulators, and NEON FMLA into 16 registers |
| `amx-kvm-test probe CPU` | a minimal KVM guest at EL1 reads `AMX_CTL` and `AMX_STATE`, stores an X row without and after `SET`, and tries to open its own gate; prints each result or exception |
| `amx-kvm-test hostlive CPU` | the same while the VMM thread holds a live context: the context must come back intact and the guest must not see its rows |

Each command ends with a line that says PASS, DONE or FAIL, and exits 0 on
success. The kernel's counters are in `/sys/kernel/debug/apple_amx/stats`, and
`/sys/kernel/debug/apple_amx/selftest` (write as root, pinned with `taskset`)
runs the kernel's own save and restore sequence on that CPU and logs how long
each takes.
