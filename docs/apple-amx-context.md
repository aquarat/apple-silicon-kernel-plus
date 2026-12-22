# Apple AMX for user tasks (opt-in, M1 and M1 Max)

Kernel patch `0100-arm64-apple-Opt-in-AMX-context-for-user-tasks-t6001-.patch`,
first in 7.3.8 `plus4`. Tests: [tests/apple-amx-context](../tests/apple-amx-context/README.md).

| | |
|---|---|
| package | `kernel` (`CONFIG_ARM64_APPLE_AMX=y`, built in) |
| default | **off**: without the parameter an AMX instruction gives `SIGILL`, as before, and nothing else changes |
| switch | `apple_amx=on` on the kernel command line; KVM may stay on |
| hardware | M1 (t8103) and M1 Max (t6001) only; the kernel refuses on every other SoC |
| covered | switches, exit, exec, fork, signal frames, ptrace, core dumps, KVM guests, CPUs stopping for reboot, panic or kexec |
| not covered | other SoCs; CPU hotplug (these CPUs cannot go offline) |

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
| KVM guest at EL1 | reading or writing `AMX_CTL` or `AMX_STATE` gives the guest an undefined-instruction exception (KVM traps the implementation-defined registers). An AMX instruction, with or without `SET` first, traps **inside the guest** with ESR `0xfe000003`; nothing is stored. So a guest cannot open a gate or create a context, on the default kernel as well as with this patch |

The kernel itself can run AMX at EL2 with the gate open, on kernel
addresses. The operand takes the address in bits 55:0, so the top byte of a
kernel address is cut off and bit 55 selects the kernel half. This was not
known before this patch, and its self-test showed it (below).

On the M1 (t8103) the gate-closed trap, the KVM guest behaviour and the
kernel's own AMX at EL2 are the same. The fatal power-down with a live
context was not provoked there; the patch never lets it happen on either SoC.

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
- **Signals.** If the interrupted code has a live context, delivery saves it
  into the frame as an `apple_amx_context` record (magic `APPLE_AMX_MAGIC`,
  `0x414d5830`, 5,152 bytes, always in the `extra_context` area), and the
  handler starts with no context, as with SME's ZA. At `sigreturn` the record
  becomes the task's context again; a handler may change it. Without a record
  the handler's own context is discarded, so a frame built by hand without
  one leaves no live context (with ZA a missing record changes nothing).
  Once the feature is on, `AT_MINSIGSTKSZ` includes the record: 6,384 bytes
  on the M1 and the M1 Max.
- **ptrace and core dumps.** The regset `NT_ARM_APPLE_AMX` (`0x4a0`) is a
  `struct apple_amx_state`: `flags` (bit 0 = live), three reserved words,
  then the 80 rows in the order X0-X7, Y0-Y7, Z0-Z63. `PTRACE_GETREGSET`
  reads a stopped task's context, `PTRACE_SETREGSET` replaces it. A core
  dump has the note only if the task's context was live; the dumping thread
  saves its own first. The record, the note type and the structures are
  defined in this kernel's uapi headers and are not upstream ABI.
- **KVM.** Just before a vCPU enters the guest, with interrupts off, the
  vCPU thread's own context is saved and cleared and the gate closed, so the
  guest never runs on the host's gate or rows; the thread's next AMX
  instruction in user space brings the context back. After each guest exit
  the kernel checks that no context is live and the gate is closed, clears
  them if not, and counts it (`guest_live`, never seen).
- **CPUs that stop for good.** The stop IPI for reboot and panic, the crash
  stop before kdump, and the CPU that jumps to a kexec kernel all clear
  their context and close the gate first, because the next kernel may idle
  the core. The task that calls kexec has already been switched out and
  saved by then; this is for cores stopped in the middle of a task.
- **Backstops,** for cases that should not happen:
  - a `cpu_pm` notifier refuses power-down while the gate is open or a
    context is live, and logs a warning;
  - the trap handler clears a live context that no task owns;
  - kernel-side AMX instructions open the gate first if it is closed, so
    they never trap at EL2;
  - CPU online and offline callbacks check the same things. These M1 and M1 Max
    CPUs cannot be taken offline, so this only runs at boot.

The kernel says, at boot:

```
apple-amx: enabled for user tasks (t6001, VHE); experimental
```

(`t8103` on an M1.)

There is no HWCAP. A program finds out by trying: `SIGILL` means off.

`/sys/kernel/debug/apple_amx/stats` counts the following:
- first uses, restores, saves, discards;
- contexts carried through signal frames, and saved before guest entry;
- contexts cleared by a stopping CPU;
- refused power-downs and offline clean-ups;
- owner inconsistencies, allocation failures, and contexts found after a guest.

The last three groups must stay at zero.

`/sys/kernel/debug/apple_amx/selftest` runs the kernel's own `SET`, loads,
stores and `CLR` on the writer's core, 16 patterns, then times 1,000
restores and saves. Write it as root, pinned with `taskset`.

## Measurements

14-inch MacBook Pro, M1 Max (J314c, t6001), on 22 December 2026, each boot a
guarded one-shot trial with a dead-man timer and the hardware watchdog armed.

### M1 Max, lab kernel `plus3amx2` (7.3.8 `plus3` plus this patch; `plus4`'s 0100 differs only in also allowing t8103), `apple_amx=on`, KVM on

| test | result |
|---|---|
| boot | enabled, `/dev/kvm` present |
| kernel self-test, CPUs 0 (E), 2 and 6 (both P clusters) | pass |
| `fork 50`, `exec`, `kill 100`, `idle 100 20` on CPUs 0, 2 and 6 | pass; 907 power-downs with a live context just saved |
| `image 10 30`, `fma 10 30` | 2.0 M image checks, 9,107 FMA runs, 0 bad |
| `signal 30` | 200,003 timer signals at random points of an AMX loop, each handler using AMX itself, half of them leaving their own context live: 115 M image checks, 0 bad; every record matched; a rewritten record became the context |
| `ptrace` | `GETREGSET` shows the live image, `SETREGSET` replaces it, a task without AMX reads flags 0 |
| core dump | `systemd-coredump` core of a SIGABRT with a live context has one `NT_ARM_APPLE_AMX` note with the right image |
| `amx-kvm-test probe` (also on the default 7.1.13 kernel) | see "KVM guest at EL1" above |
| `amx-kvm-test hostlive` on CPUs 0, 2 and 6 | the VMM thread's live context is intact after the guest ran; the guest's stores never contain its rows |
| 60 s: 29,640 `hostlive` VMs on CPUs 0-8 while `image 6 60` and `fma 4 60` run | 0 failures, 0 bad images |
| sustained, 10 min: `image 6 600`, `fma 4 600`, `signal 600` and a loop of `hostlive` VMs and `fork 2` | 18.7 M image checks, 55,205 FMA runs, 3.8 M signals with 1.85 G checks, 283,795 VM and fork runs: 0 bad, 0 failed. 16.7 M saves, 3.8 M signal records, 283,175 saves before guest entry |
| warnings | none from this patch: `idle_refused`, `offline_live`, `bad_owner`, `alloc_fail`, `guest_live` all 0. Boot showed the known `iommu.c:656` and a deferred-probe `core.c:1510` (device links) warning, neither in AMX code |

### Cost and speed (same boot)

| measurement | P core (CPU 2) | E core (CPU 0) |
|---|---|---|
| kernel restore: `SET` and 80 row loads (self-test, mean of 1,000) | 259 ns | 363 ns |
| kernel save: 80 row stores, `DSB SY`, `CLR`, `DSB SY` | 106 ns | 177 ns |
| `switch`: pipe round trip between two threads on one CPU, without / with live contexts used after every switch | 2.10 / 3.28 µs | 4.49 / 6.08 µs |
| extra cost per switch (save, trap, restore) | 0.59 µs | 0.79 µs |
| `peak`: AMX FMA32, four independent 16x16 fp32 accumulators | 1,360-1,373 GFLOP/s | 260 GFLOP/s |
| `peak`: NEON FMLA, 16 registers, fp32 | 94-95 GFLOP/s | 32.5 GFLOP/s |
| whole-machine power during each 20 s run (SMC "Total System Power"; idle measured at 4.3 and 6.3 W) | AMX 11.0 W, NEON 9.6 W | AMX 5.0 W, NEON 4.6 W |

On a P core AMX does about 14 times the fp32 multiply-adds of NEON for a
little more power, so roughly ten times the work per joule. The E core
differences are within the drift of the idle baseline, so only its rates
count. Switches cost only tasks that use AMX after being switched in;
other switches cost one per-CPU load.

### M1: Mac mini (J274, t8103), lab kernel `plus3amx3`, `apple_amx=on`, KVM on

One guarded one-shot boot on 22 December 2026. The lab kernel was `plus3amx2`
plus a one-line change allowing t8103, which is in 0100 now; the rest of 0100
is unchanged. CPUs 0-3 are E cores and 4-7 P cores.

| test | result |
|---|---|
| default 7.3.8 `plus3` kernel, `denied` on CPUs 0 and 4; `amx-kvm-test probe` | `SIGILL`, ESR `0xfe000003`; the guest sees the same as on the M1 Max |
| kernel self-test, CPUs 0, 4 and 7 | pass |
| `fork 50`, `exec`, `kill 100`, `idle 100 20` on CPUs 0, 4 and 7 | pass; 1,038 power-downs |
| `image 6 30`, `fma 6 30` | 1.2 M image checks, 5,627 FMA runs, 0 bad |
| `signal 30`, `ptrace`, core dump | pass; 199,993 signals, 116 M checks, 0 bad |
| `amx-kvm-test hostlive` on CPUs 0, 4 and 7, then 59,860 VMs on CPUs 0, 2, 4 and 6 under `image 4 60` and `fma 3 60` | 0 failures, 0 bad images |
| sustained, 10 min: `image 4 600`, `fma 3 600`, `signal 600` and a loop of `hostlive` VMs and `fork 2` | 12.1 M image checks, 39,822 FMA runs, 3.9 M signals with 1.8 G checks, 428,556 VM and fork runs: 0 bad, 0 failed |
| warnings | none; `idle_refused`, `offline_live`, `bad_owner`, `alloc_fail`, `guest_live` all 0 |

| measurement | P core (CPU 4) | E core (CPU 0) |
|---|---|---|
| kernel restore / save (self-test, mean of 1,000) | 253 / 103 ns | 338 / 171 ns |
| `switch` without / with live contexts | 2.13 / 3.29 µs | 4.52 / 6.11 µs |
| extra cost per switch | 0.59 µs | 0.79 µs |
| `peak` AMX FMA32 / NEON FMLA, fp32 | 1,408 / 94 GFLOP/s | 261 / 32.5 GFLOP/s |
| whole-machine power (idle 4.7 W) | AMX 9.4 W, NEON 7.9 W | AMX 5.6 W, NEON 5.2 W |

`amx-kvm-test` asks KVM for the largest guest address size the host supports:
the M1's is 36 bits, below KVM's 40-bit default.

### M1 Max, first lab kernel `plus3amx1` (no signal, ptrace or KVM support), `kvm-arm.mode=none`

| test | result |
|---|---|
| default 7.1.13 kernel, `amx-ctx-test denied` | `SIGILL`, ESR `0xfe000003` |
| kernel self-test, CPUs 0-9 (2 E, 8 P, both P clusters) | 10 of 10 pass |
| `idle 200 20` on CPUs 2, 0 and 6: live context, then 20 ms sleep, 600 rounds | 1,747 power-downs, 0 bad images, 0 refused power-downs. **Before this patch, the same situation crashed the machine the first time** |
| `kill 300` (SIGKILL, SIGILL, SIGSEGV with a live context, then 20 ms idle) | 300 of 300, no crash |
| `fma 10 60`, `image 20 60` | 18,137 FMA runs, 8.6 M image checks, 2.4 M migrations, 0 bad |
| sustained, 10 min: `image 10 600` and `fma 10 600` | 43.1 M image checks, 190,548 FMA runs, 16.2 M migrations, 0 bad. CPUs 0, 2 and 6 powered down 634,313 times during the run |

Not measured: SoCs other than these two; suspend (`s2idle` goes through the
same `cpu_pm` path); a machine with a display session doing AMX work; a real kexec or
kdump (non-crash kexec needs every other CPU offline, which these CPUs
cannot do, so it only works with `maxcpus=1`, where the caller's context is
already saved by the switch).

## Limits

- **Other SoCs:** only t6001 and t8103 have been tested. The check is
  `of_machine_is_compatible()` with `apple,t6001` or `apple,t8103`. The M1
  Pro (t6000) and M1 Ultra (t6002) have the same cores but are refused until
  someone runs the tests on them.
- **CPU hotplug:** the offline callback clears a context, but these CPUs
  cannot be taken offline, so it has never run.
- **ABI:** the signal record, `NT_ARM_APPLE_AMX` and their structures are
  this kernel's own. Debuggers and core-dump readers that don't know them
  skip them.
- **Signal stacks:** a program with a hand-sized alternate signal stack
  smaller than `AT_MINSIGSTKSZ` (6,384 bytes here) gets `SIGSEGV` when a
  signal arrives during AMX use.
