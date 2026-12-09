# GIGE-MEL-TIME-001A — validation

## Scope and fixture oracles

See the [baseline audit and design](GIGE-MEL-TIME-001A-design.md) and
[selected report contract](../aravis-integration.md#selected-multi-stream-timing-observation-time-001a).
All camera operations use controlled loopback fixtures or the in-process
Fake. No detector or Cognex was contacted, opened or configured.

The `aravis_selected_timing` test uses the pinned SDK's real GVCP/GVSP paths.
A batch-only `AuxGvsp` profile selects transports in reverse order. There is
one device open, one camera-wide Start/Stop pair, and eight allocated/retired
SDK buffers for the two receivers. Channel 0 supplies products 100 and 300
from one native buffer; channel 1 supplies product 200 independently. Three
admitted payloads per transport yield six payload records and nine component
records. The test checks the explicit parent key, distinct receiver and exact
configuration generations, measured geometry/stride and native identities.

The controlled sender uses 1 GHz and scripts repeated SDK values above
`INT64_MAX` followed by a zero timestamp on channel 0; independently, the
plain channel starts at native block ID 65535 and wraps to 1. Additional
cases force zero frequency and a failed frequency read, with the pinned SDK
substituting host wall time. The diagnostic cannot see the branch and reports
`unverified` even in these cases. The independently scripted fixture ticks
are not raw-tick access through the SDK. Offline tests include repeated block
IDs, absent values and receiver-generation changes without bridging clocks.

Lifetime/failure coverage includes staging failure of the second receiver;
one stalled, incomplete or malformed transport with independent healthy-peer
progress; overall deadline and missing products; pending sibling cancellation;
observation during receiver stop and device close; retained leases in both
release orders; invalid UTF-8 and injected allocation failures; exclusive
output refusal and real `RLIMIT_FSIZE` write failure; and uncertain native
cleanup. Destination readback, command history and weak buffer-destruction
checks distinguish successful retirement from a falsely successful report.

## Remaining qualification

`FrameTimestamp` remains invalid. No physical clock, integration event,
exposure mapping, cross-transport correspondence, epoch, UTC, PTP,
accuracy or continuity through device restart is established. Keep
PROFILE-001 `BLOCKED_SENSOR_INTERFACE_EVIDENCE` and the separate physical
[timing checklist](../aravis-integration.md#camera-timing-qualification-checklist).