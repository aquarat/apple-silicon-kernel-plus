# apple_wdt: start the watchdog at boot (opt-in)

Kernel patch `0005-watchdog-apple-Optionally-start-the-watchdog-at-prob.patch`,
first in 7.3.7 `plus2`.

| | |
|---|---|
| package | `kernel` (`kernel-16k-modules-core`: `apple_wdt.ko`, `CONFIG_APPLE_WATCHDOG=m`) |
| default | **off**: without the parameter the driver behaves exactly as before |
| switch | `apple_wdt.arm_at_boot=1` on the kernel command line (one boot) |
| hardware | every SoC the `apple_wdt` driver binds (`apple,wdt`): M1, M1 Pro/Max/Ultra, M2 and later |

## What it does

`apple_wdt` gets a read-only boolean parameter, `arm_at_boot`. With it set,
the driver's probe starts the watchdog that resets the machine (watchdog 1
of the block) if it is not already running, and marks it running
(`WDOG_HW_RUNNING`). The kernel's watchdog core then feeds it until user
space opens `/dev/watchdog0`. If the kernel stops running, nothing feeds
it and the machine resets.

If the boot loader left the watchdog running, the unpatched driver already
sees that (the reset-enable bit in its control register) and marks it
running; the parameter then changes nothing. Either way the driver logs one
line when the parameter is set (t600x shown):

```
apple-watchdog 2922b0000.watchdog: arm_at_boot: started, 30s timeout
apple-watchdog 2922b0000.watchdog: arm_at_boot: already running at probe, 30s timeout
```

`/sys/module/apple_wdt/parameters/arm_at_boot` shows `Y` or `N`.

## Why

A boot that should fall back to another kernel by itself (a one-shot boot
entry, a health check that reverts) needs a reset it can count on when the
new kernel hangs. `panic=N` covers a panic, and `rd.emergency=reboot` a
failed initramfs, but not a kernel that hangs without panicking: these
machines have no hard-lockup detector (the kernel logs
`watchdog: Hard watchdog permanently disabled`: no NMI), and nothing in the
kernel starts the hardware watchdog. Whether it runs before user space
depends on the boot loader. On the one machine checked (an M1 Max
MacBook Pro, with an earlier lab build of this change), the boot loader had
left it running; that is a property of the boot loader's version and
configuration, not something the kernel can rely on. The parameter makes it
certain, for the boots that ask for it.

## Behaviour in detail

From the 7.3.7 watchdog core (`drivers/watchdog/watchdog_dev.c`), with
Fedora's configuration (`CONFIG_WATCHDOG_CORE=y`,
`CONFIG_WATCHDOG_HANDLE_BOOT_ENABLED=y`, `CONFIG_WATCHDOG_OPEN_TIMEOUT=0`,
`CONFIG_WATCHDOG_NOWAYOUT` off):

- **Timeout: 30 s**, the driver's default (`APPLE_WDT_TIMEOUT_DEFAULT`; no
  Apple device tree sets `timeout-sec`). The counter runs from the 24 MHz
  reference clock, so the longest timeout the hardware can hold is
  `U32_MAX` / 24 MHz = **178 s** (`max_hw_heartbeat_ms`).
- **Before user space opens it:** registration sees the watchdog running,
  takes a reference on the module (it cannot be unloaded) and pings it at
  once, then every 15 s (half the timeout) from the watchdog kthread. A boot
  that keeps running is never reset by this.
- **The kernel stops** (a panic without `panic=N`, a hard lockup, anything
  that keeps the watchdog kthread from running): the machine resets within
  30 s, 15-30 s after the hang. A panic with `panic=N` restarts after N
  seconds through the restart handler, as without the patch.
- **User space hangs before it opens the watchdog** (a stuck initramfs, a
  root file system that never appears): the kernel still runs and keeps
  feeding it, so this alone does **not** reset. `watchdog.open_timeout=N`
  covers that case: if nothing has opened the watchdog N seconds after it
  registered, the core stops feeding it and the machine resets about N
  seconds after registration (its last ping is 30 s before the deadline).
  Use `open_timeout` only on a boot where something opens the watchdog
  (systemd with `RuntimeWatchdogSec=` set), or it resets a healthy boot as
  well.
- **systemd opens it** (`RuntimeWatchdogSec=` set; systemd logs `Using
  hardware watchdog /dev/watchdog0`): from then on systemd feeds it, as for
  any running watchdog, with its own timeout (`WDIOC_SETTIMEOUT`); for a
  timeout above 178 s the core feeds the hardware in between. If PID 1
  hangs, the machine resets within that timeout. A close with the magic
  character (systemd turning the watchdog off) stops the hardware; a close
  without it leaves it running, as the core always does.
- **Nothing ever opens it** (`RuntimeWatchdogSec=` unset or off, no
  `open_timeout`): the core feeds it for the whole uptime, so a later
  kernel hang still resets the machine.
- **System sleep:** the driver stops the watchdog on suspend and starts it
  on resume, as before.
- **Probe failure:** if registering the watchdog fails, probe stops a
  watchdog it started itself (nothing would feed it).
- **Do not combine it with `watchdog.handle_boot_enabled=0`:** the core then
  does not feed it, and a boot that takes more than 30 s to open the
  watchdog is reset.

Coverage starts when the driver probes, not when the kernel starts.
`apple_wdt` is a module; Fedora's initramfs includes the watchdog drivers
(`lsinitrd | grep apple_wdt`), so it binds early in the initramfs. A hang before that relies on the boot
loader's watchdog, if it left one running, and on `panic=N`.

A trial boot that should revert itself might use, on that boot entry only:

```
apple_wdt.arm_at_boot=1 watchdog.open_timeout=180 panic=10 softlockup_panic=1 rd.emergency=reboot
```

with `RuntimeWatchdogSec=` set in systemd (in the initramfs too, if the
initramfs should already be covered by systemd). `softlockup_panic=1` turns
a soft lockup, which leaves the other CPUs running and the watchdog fed,
into a panic.

## Design and alternatives

- **A parameter, off by default**, so a normal boot is unchanged and only
  boot entries that want it get it. Building the driver in, or starting the
  watchdog always, would change every boot and every machine.
- **`WDOG_HW_RUNNING` and the core's boot handling** instead of a timer of
  the driver's own: the core already knows how to feed a watchdog the boot
  loader started, how to hand it to user space and how to give up after
  `open_timeout`. Started this way, the watchdog behaves exactly like one
  the boot loader left running.
- **No timeout parameter:** 30 s is the driver's default and what systemd
  sees until it sets its own. A different boot timeout can come later if
  needed.

## Tests

- Compiled warning-free in the 7.3.7 `plus2` kernel build (`rpmbuild
  --rebuild` of the SRPM); `modinfo apple_wdt.ko` of the built
  `kernel-16k-modules-core` lists `parm: arm_at_boot:... (bool)`;
  `checkpatch.pl --strict` is clean.
- An earlier lab build with the same arming logic (without the log line and
  the probe-failure stop) booted on an M1 Max MacBook Pro with
  `apple_wdt.arm_at_boot=1 watchdog.open_timeout=180`: the parameter read
  `Y`, the watchdog was already running at probe (left on by the boot
  loader), and systemd took it over (`Watchdog running with a hardware
  timeout of 30s`).
- Not yet booted with this patch, and the reset paths (hang, open timeout)
  have not been provoked on hardware.

## Upstream status and provenance

This project's own change to the Asahi tree's `apple_wdt` driver (Sven
Peter's driver, mainline since 5.17), written with an AI assistant
(`Assisted-by:` in the patch). Not sent upstream.

## Pull requests

- [#48](https://github.com/aquarat/apple-silicon-kernel-plus/pull/48): the patch, 7.3.7 `plus2`.
