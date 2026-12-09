# GPU engine time per client from the firmware's stage stamps

GPU monitors need per-process GPU use, and asahi printed only `drm-driver`
and `drm-client-id` in fdinfo. Nothing in the Asahi tree, mainline (7.4-rc6)
or the other Rust GPU drivers adds engine or memory statistics, and the
Rust DRM abstraction had no driver hook for them, so we carry our own
(patches 0060-0062).

Time source: the `Timestamp` micro-sequence ops that bracket each vertex,
fragment and compute stage, written into the command's existing kernel-owned
timestamp object, charged to the file when the command completes without
error. With accounting on (`asahi.engine_stats`, default 1) the ops are
always added; before, only commands with user timestamps had them. The
stamps count the 24 MHz GPU timer and are converted to ns (measured: taken
as ns, a saturated compute queue read 0.0235 of wall time).

Engine names follow the firmware's pipes: `vertex`, `fragment`, `compute`.
Memory keys come from `drm_show_memory_stats()`, with residency reported by
the Rust shmem objects.

Rejected: host-side submit-to-completion time (includes queueing behind other
clients, so two busy clients would each read near 100 %); a combined `render`
engine (vertex and fragment of different commands overlap, and panfrost
already reports its vertex/tiler and fragment separately); `drm-cycles-*`
(the stamps count time, not GPU cycles); default off (the measured cost is
two firmware ops per stage, about 8 µs per tiny render submission and
nothing measurable on real loads).

Tested on an M2 only (2026-12-09, docs/asahi-gpu-fdinfo.md).
