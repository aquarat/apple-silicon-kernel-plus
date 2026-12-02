# Describe the ANE without starting it

Use disabled SoC nodes and Linux-owned DART and power-state providers.
The resource and provenance tables are in [ane-device-tree.md](../ane-device-tree.md).
The verified unit is one T6001 engine or one per T6002 die; the latter
must never use the other die's power registers. Keep T8112 at DART
resources until the mailbox routing is known; leave T8103 and T6000 out
without an independent local cross-check.

A board overlay that turns on the DARTs, enlarges an active syscon,
or exposes power and translation registers directly to the engine
driver changes hardware ownership. None is needed to describe the
hardware. Keep the board trees disabled and use an exact SoC match for
a future, separately qualified consumer.
