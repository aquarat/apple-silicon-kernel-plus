# Stop polling the Neural Engine every microsecond

A submit polled the task manager with a 1 µs sleep until its job ended: about
5 ms of CPU time and 1,400-2,000 wakeups per detector call at the boot level
(M1 Max).

## Is there a completion interrupt?

Apple's device trees give the engine one interrupt of its own (AIC 770 on
T600x), separate from the DARTs' (771), and the task manager has registers
that m1n1's `hw/ane.py` calls interrupt enables and acknowledge (`0x68`,
`0x70`, `0x6c`). No public H13 driver takes the interrupt; all poll.

A test build did (2026-12-18, one M1 Max): it opened the line during each
job's sleep, with a timer as fallback. The line was open at the end of 32
jobs and never fired. The enables held the values every H13 driver writes;
other values were not tried, because nothing says what they do. Under macOS a
processor inside the engine runs the task manager and signals the host, so the
line probably belongs to its mailbox. The interrupt mode was removed.

## Decision

`tm_wait=1`: sleep through most of the time the program usually takes, then
look in coarse steps. The engine takes the same time for every run of a
program to within microseconds, so a few looks are enough. What counts as
completion does not change.

* **The sleep is marked as I/O wait.** Without the mark the detector's p50
  was worse in every case: the poll had kept the CPU clock up for the client's
  own work between jobs. Raising the clock by other means (a frequency or
  latency request) is a policy the driver should not own.
* **The default stays 0.** At level 5 the detector is 1.9 ms slower and uses
  4 % more gross energy, although everything else improves. The limit set
  before measuring was 0.1 ms.
* The old poll stays in the same build, for comparison and as a rollback that
  needs no reload.

Rejected: only a longer fixed step (50 µs still means over 300 wakeups per
detector call, and is too coarse for one-task jobs of 45 µs); estimating from
the task count (time per task varies by two orders of magnitude between
programs).

Measurements: [apple-ane.md](../apple-ane.md#completion-wait-05149).
