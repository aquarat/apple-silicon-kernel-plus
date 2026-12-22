# Apple AMX for user tasks (opt-in, M1 Max, KVM off)

Kernel patch `0100-arm64-apple-Opt-in-AMX-context-for-user-tasks-t6001-.patch`,
first in 7.3.8 `plus4`. Tests: [tests/apple-amx-context](../tests/apple-amx-context/README.md).

| | |
|---|---|
| package | `kernel` (`CONFIG_ARM64_APPLE_AMX=y`, built in) |
| default | **off**: without the parameter an AMX instruction gives `SIGILL`, as before, and nothing else changes |
| switch | `apple_amx=on` **and** `kvm-arm.mode=none` on the kernel command line |
| hardware | M1 Max (t6001) only; the kernel refuses on every other SoC |
| not handled | AMX state in signal frames, ptrace, core dumps; KVM; kexec |

## Why

Apple's M1 cores have a matrix coprocessor, AMX, which macOS uses through
Accelerate. Its instructions are in the `0x00201000` range, and Linux has no
support for them: the kernel denies them, and a program that tries one gets
`SIGILL`. AMX holds 5,120 bytes of state per core: 8 X rows, 8 Y rows and
64 Z rows of 64 bytes each.

An experiment on 13 December 2026 used a lab module that opened AMX for one
pinned process. The machine reset during a sustained run. The cause, found on
19 December: **a core that powers down (cpuidle "CPU PD") while its AMX
context is live takes a fatal SError.** "Live" means `SET` was executed and
`CLR` was not. The module had closed the AMX gate when the scheduler switched
its owner out, but closing the gate does not clear the context. The owner
was then killed, nothing ran `CLR`, and the core went idle. Two runs out of
two crashed on the first idle period, while 400 power-downs with the context
cleared were fine. The issue was kernel-plus #58.

So AMX is only safe if the kernel owns it: every path by which a core can
stop running an AMX user must clear the context first.

## What the hardware does (measured on the M1 Max)

| register | what it does |
|---|---|
| `S3_4_C15_C1_4` (`AMX_CTL`), bit 63 | admits AMX instructions. The boot loader leaves `0x100`. The kernel runs at EL2 (VHE), and writes through this encoding; `AMX_CTL_EL2` reads back the same |
| `S3_4_C15_C1_3` (`AMX_STATE`) | non-zero after `SET`, zero after `CLR` |
| gate closed | an EL0 AMX instruction traps with ESR `0xfe000003` (EC `0x3f`) at its own PC |

The kernel itself can run AMX at EL2 with the gate open, on kernel
addresses. The operand takes the address in bits 55:0, so the top byte of a
kernel address is cut off and bit 55 selects the kernel half. This was not
known before this patch, and its self-test showed it (below).

## How it works

- **First use.** The EC `0x3f` trap from EL0 checks that the instruction word
  is an AMX instruction. It then allocates the task's 5,120-byte context
  (accounted, aligned to 128 bytes), opens the gate on that core and records
  the task as the core's owner. If a saved context was live, it runs `SET`
  and 80 row loads. Then the instruction runs again.
- **Switching away.** The scheduler calls `prepare_arch_switch()` with
  interrupts off, before `switch_mm()`. There, if the outgoing task owns the
  core:
  1. `DSB SY`;
  2. if `AMX_STATE` is set, store the 80 rows to the task's context, then
     `DSB SY`, `CLR`, `DSB SY`;
  3. close the gate.

  This happens on every switch, including to a kernel thread or the idle
  task, so a core never idles with a live context. The context comes back on
  the task's next AMX instruction, on whichever core that runs.
- **exit and exec.** `deactivate_mm()` drains and clears a live context
  without saving it, before the old address space is switched away from or
  freed. exec then frees the context; exit frees it with the task.
- **fork and threads.** A fork child gets its own copy of the parent's
  context, live or saved. A new thread (`CLONE_VM`) starts without one, as
  with SME's ZA. Kernel threads and io_uring workers never get one.
- **Backstops,** for cases that should not happen:
  - a `cpu_pm` notifier refuses power-down while the gate is open or a
    context is live, and logs a warning;
  - the trap handler clears a live context that no task owns;
  - kernel-side AMX instructions open the gate first if it is closed, so
    they never trap at EL2;
  - CPU online and offline callbacks check the same things. These M1 Max
    CPUs cannot be taken offline, so this only runs at boot.
- **KVM must be off,** because a guest would run on the host's gate and
  context. The kernel refuses `apple_amx=on` unless `kvm-arm.mode=none`, and
  says so in the log:

  ```
  apple-amx: enabled for user tasks (t6001, VHE, KVM off); experimental
  apple-amx: not enabled: KVM must be off (kvm-arm.mode=none)
  ```

There is no HWCAP. A program finds out by trying: `SIGILL` means off.

`/sys/kernel/debug/apple_amx/stats` counts the following:
- first uses, restores, saves, discards;
- refused power-downs and offline clean-ups;
- owner inconsistencies and allocation failures.

The last three groups must stay at zero.

`/sys/kernel/debug/apple_amx/selftest` runs the kernel's own `SET`, loads,
stores and `CLR` on the writer's core, 16 patterns. Write it as root,
pinned with `taskset`.

## Measurements

14-inch MacBook Pro, M1 Max (J314c, t6001). Kernel `7.3.8-900.asahiwip.plus3amx1`, which is
7.3.8 `plus3` plus this patch (byte-identical to `plus4`'s 0100). Two guarded
one-shot boots on 22 December 2026, each with a dead-man timer and the
hardware watchdog armed.

| test | result |
|---|---|
| default 7.1.13 kernel, `amx-ctx-test denied` | `SIGILL`, ESR `0xfe000003` |
| this kernel, `apple_amx=on`, KVM on | "not enabled: KVM must be off"; `SET` still `SIGILL`, ESR `0xfe000003` |
| this kernel, `apple_amx=on kvm-arm.mode=none` | enabled, `/dev/kvm` absent, `SET` allowed |
| kernel self-test, CPUs 0-9 (2 E, 8 P, both P clusters) | 10 of 10 pass: the kernel's EL2 save and restore with kernel addresses works |
| `fork 50`, `exec` | pass |
| `idle 200 20` on CPU 2 (P), 0 (E), 6 (other P cluster): live context, then 20 ms sleep, 600 rounds | 1,747 power-downs, 0 bad images, 0 refused power-downs. **Before this patch, the same situation crashed the machine the first time** |
| `kill 300`: children die with a live context, by SIGKILL, SIGILL (undefined instruction, the 13 December sequence) and SIGSEGV, each followed by 20 ms idle | 300 of 300, no crash |
| `fma 10 60`: 256 FMA32 steps with a yield, sleep, spin or migration between steps, compared with an undisturbed run | 18,137 runs, 771,646 migrations, 0 differ |
| `image 20 60` (20 threads on 10 CPUs) | 8.6 M full-image checks, 1.6 M migrations, 0 bad |
| sustained, 10 min: `image 10 600` and `fma 10 600` together | 43.1 M image checks, 190,548 FMA runs, 16.2 M migrations, 36.9 M saves and restores (43.6 M over the whole boot), 0 bad. CPUs 0, 2 and 6 powered down 171,092, 222,449 and 240,772 times during the run |
| warnings | none from this patch. `refused`, `bad_owner` and `offline_live` all 0. The only WARNING was the known `iommu.c:656` at probe |

Not measured: the time a save and restore takes; AMX throughput or energy
against NEON; other SoCs; E cores under sustained load with other P-core
work; suspend (`s2idle` goes through the same `cpu_pm` path); a machine
with a display session doing AMX work.

## Limits

- **Signals.** The handler runs on the interrupted code's live context.
  A handler that uses AMX corrupts it, and nothing saves AMX state in the
  signal frame.
- **ptrace and core dumps** don't show AMX state.
- **kexec** is not supported: CPUs stopped by IPI keep their context, and
  the next kernel could idle them.
- **KVM** cannot be on at the same time.
- **Other SoCs:** only t6001 has been measured. The check is
  `of_machine_is_compatible("apple,t6001")`.
