---
area: bots
type: fix
audience: users
title: WSG carriers walk into the flag trigger before reporting a capture
---

Measured on 253: carriers reported the capture area trigger at 4.4-5.0 yd from the stand and the
score never moved (541 snapshots at 0:0), so the report was outside the trigger. Carriers now walk
to within 1 yd of the stand's centre and only then report, logging carrier-at-stand-too-far while
still short and carrier-report-trigger when the packet is actually sent. The hunt-check line also
reports the real acquisition allowance instead of a hard-coded 0.
