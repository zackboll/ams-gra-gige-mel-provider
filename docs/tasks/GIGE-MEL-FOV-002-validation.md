# GIGE-MEL-FOV-002 — Validation

See the [baseline audit and design](GIGE-MEL-FOV-002-design.md). All operations
are SDK-free recordings, Aravis loopback, or the controlled eBUS fixture. No
physical camera, detector, physical calibration or production timing is in scope.

## Callback and lifecycle contracts

The SDK-free recording uses the loaded virtual product companion with the same
80×60 Mono16 layout and the same complete configuration for the three modeled
products. The native Aravis callback case reuses the actual auxiliary multipart
fixture (products 100 and 300 on receiver 0, 200 on receiver 1). The controlled
Pleora case uses identical Float32 products 100 and 200 on separate receivers
through the same adapter composition path, not production fixed-plan admission.
The native tests use the existing test clock without changing frame bytes or
the production time admission path. For both test sets, the oracle is the angle
between two edge vectors `atan2(abs(cross), dot)`, not the production example's
difference of edge angles.

| Product | Transport | SDK-free callback radians (horizontal, vertical) | Native callback radians (horizontal, vertical) |
| --- | --- | --- | --- |
| 100 | 0 | `(0.27363323832149694, 0.33096297879202810)` | `(0.03371091232258621, 0.01138811905751001)` |
| 300 | 0 | `(0.29953176373852824, 0.33455705395770174)` | `(0.016322184143879055, 0.00954624938287688)` (Aravis) |
| 200 | 1 | `(0.32055249558880955, 0.35747380168564996)` | `(0.036176705951031014, 0.013528940012997743)` |
| 400 | 0 | `(0.08, 0.06)` (pitch approximation) | Not exercised |

The tests check one Control, stable logical IDs, independent listeners and
registered buffers, one receive owner per active transport, byte-exact samples,
no per-frame model calls, and new resolution on enable after disable. The
controlled case joins a receiver while the sibling callback is in flight;
failed queries on the shared and not-yet-started transports have no acquisition
side effects. The sibling resumes and delivers, then retains bytes and its copied
header across Standby, detach and device close. The singleton case repeats
optics publication after size, offset and timing changes, including actual
readback from a partially unsuccessful request. Legacy FOV, no-source pitch,
invalid pitch, errors, exceptions, invalid angles and precedence are covered.
The geometry-only negative control aliases product 200 to product 100's
optical model without altering its otherwise identical configuration or
routing. The normal callback oracle detects the wrong angles for 200.

## Profile module compatibility

The v1 discovery symbol and descriptor, C++ profile revision 3 and existing
vtables are unchanged. Both changed FOV companion headers are already included
in the interface SHA-256 closure. Rebuild all modules against matching host
headers/toolchain/settings, even modules without optics. The loader still rejects
identity mismatches before the module factory. The eight-combination test checks
exact capability exposure, independent companion aliases, final unload and
owned angles usable after unload.