# Backlog

Planned work that is not implemented yet. Each item records enough design to
resume it without reconstructing the discussion.

---

## Real Atari keyboard

**Status:** hardware verification pending.

A real Atari keyboard is connected only through the
[`key-pico-controller`](../key-pico-controller/README.md) USB adapter. The old
idea of wiring the keyboard matrix directly to the Pi's GPIO header is no longer
supported.

Remaining work:

- verify the XL and XE ribbon pinouts and key matrices on real hardware;
- confirm the reserved SHIFT/CONTROL/BREAK positions;
- verify the Pico firmware on all supported Pi models.
