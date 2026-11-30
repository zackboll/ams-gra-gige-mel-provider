# GIGE-MEL-MSTREAM-003 — Native Aravis multi-stream design audit

Baseline: `8aeedc765f38f6fcecdf3d1eef38bbdc55624a26`, the merged `origin/main` and
merge commit for [PR #71](https://github.com/zackboll/ams-gra-gige-mel-provider/pull/71).
PRs #68–#70 are its ancestors. This audit precedes implementation.

## Repository contracts and singleton assumptions

| Boundary | Baseline and change needed |
| --- | --- |
| [`backend.hpp`](../../include/gige_mel/backend.hpp), [`pixel_representation.hpp`](../../include/gige_mel/pixel_representation.hpp) | Owned topology, selected receiver set, product IDs, checked native extent, configuration token and move-only lease already suffice. Do not change installed interfaces. |
| [`aravis_stream.hpp`](../../src/backends/aravis/aravis_stream.hpp), [`aravis_stream.cpp`](../../src/backends/aravis/aravis_stream.cpp) | `active` owns one run, `latest` prevents restart with any older held lease, wrapper token owns command recovery, and generation is assigned on each fresh run. Make active membership per transport; keep commands, loss and uncertainty device-wide. Keep the legacy restart rule for the legacy profile, not for independent peer receivers. |
| [`aravis_backend.cpp`](../../src/backends/aravis/aravis_backend.cpp) | The interface lock and exact-ID reservation precede native open. Device operations and synchronous retirement are serialized. Close must retire all streams, drain the heartbeat emission, destroy the native device and only then release the identity. A lease must not retain either the device or reservation. Raw register borrows must not be allowed to bypass qualified selector/destination ownership. |
| [`aravis_features.cpp`](../../src/backends/aravis/aravis_features.cpp), [`aravis_features.hpp`](../../src/backends/aravis/aravis_features.hpp) | Borrowed typed feature reads/writes report `GError`. They provide mechanics, not camera semantics. Selector readback must be checked separately after each write. |
| [`camera_profile.hpp`](../../src/profiles/camera_profile.hpp), [`mono_free_running_profile.hpp`](../../src/profiles/mono_free_running_profile.hpp), [`mono_free_running_device.cpp`](../../src/profiles/mono_free_running_device.cpp) | The existing snapshot admits a single geometry, numeric PFNC and endian declaration; `preflight` freezes one configuration. An opt-in profile declaration can describe channel mapping and qualified feature facts without SDK types. Preserve existing Mono free-running and Cognex Mono8/rate policy. |
| [`frame_policy.hpp`](../../src/profiles/frame_policy.hpp), [`frame_policy.cpp`](../../src/profiles/frame_policy.cpp) | `plan_pool` checks native `PayloadSize` independently of image layout. Existing strict native admission distinguishes incomplete frames from malformed complete frames and checks PFNC, endian, geometry, stride and readable extent. Reuse it with each run's frozen representation. |
| [`channel_core.cpp`](../../src/provider/channel_core.cpp), [`synthetic_multistream_tests.cpp`](../../tests/synthetic_multistream_tests.cpp), [`provider_multistream_tests.cpp`](../../tests/provider_multistream_tests.cpp) | One worker per transport, one route per product. Enabling a new transport selects just that ID and assigns its own configuration token. The synthetic join behavior is not evidence of native live join. A backend refusal leaves existing subscriptions in place. |
| [`aravis_gige_loopback_contract.cpp`](../../tests/aravis_gige_loopback_contract.cpp), [`aravis_stream_contract.cpp`](../../tests/aravis_stream_contract.cpp) | Existing Fake and one-channel GVSP cover retirement, held buffers, uncertainty and actual heartbeat loss. The virtual clock gives positive test MEL delivery only. Neither fixture qualifies multi-destination operation. |

## Pinned native SDK and fixture audit

Aravis 0.8.36 official release archive SHA-256:
`246deaa0042a387ff1bc00332d0fb80537ce14abde2c28d1a54c91f17adc51bf`.
Reviewed `arvgvdevice.h`, `arvgvstream.h`, `arvcamera.c`, `arvgvdevice.c`,
`arvgvstream.c`, `arvgc.c`, `arvfakecamera.c` and `arvgvfakecamera.c`.

- `arv_camera_gv_get_n_stream_channels`, `arv_camera_gv_select_stream_channel`
  and `arv_camera_gv_get_current_stream_channel` wrap integer features
  `ArvGevStreamChannelCount` and `ArvGevStreamChannelSelector`. The adapter can
  use those nodes on its existing `ArvDevice`, without a second camera owner.
  The default count reads bootstrap `0x904`. The default selector is **local
  GenApi state**, not a camera register, and indexes default channel transport
  registers by `selector * 0x40`. A device XML definition with the same name
  supersedes the default. An ordinary `GevStreamChannelSelector` is not an
  automatic alias for that private SDK selector.
- `arv_gv_device_create_stream` tests count and controller privilege. Optional
  auto packet probing is unsuitable for this transaction; disable it for the
  opt-in path. `arv_gv_stream_constructed` captures the selected channel, reads
  packet size and may write a fallback if invalid, binds an ephemeral local
  UDP port, writes `ArvGevSCDA` and `ArvGevSCPHostPort` **without checking
  errors**, then reads `ArvGevSCSP`. Preflight packet size and verify address
  and port against the actual Aravis interface and `arv_gv_stream_get_port`.
- `arv_gv_stream_finalize` joins its thread and clears the port of its
  **captured** channel with a raw register write (`0xd00 + 0x40 * channel`),
  independent of current selector. Failure is logged, not returned. The
  qualified path must verify/restore the selected destination after finalizing,
  including when stream creation fails after touching destination state. A
  nonzero original port is not ours to take over. No arbitrary existing
  destination may be replaced. On lost control, SDK best-effort finalization
  cannot establish camera cleanup; do not issue new adapter writes or reclaim.
- Resend is sent directly from each receiver socket to the camera GVCP port;
  the pinned resend builder supplies frame/block identifiers but no selected
  channel argument. Disable resend in the qualified multi-stream path. Do not
  change legacy resend behavior or qualify recovery of packet loss. The
  fixture itself also does not advertise resend capability.
- Fake initializes the count to one. `arv_fake_camera_get_stream_address`
  reads only channel-zero destination registers and `arvgvfakecamera.c` sends
  via a single cached `stream_address`. Changing only the count cannot create
  a second traffic source. Use a repository-controlled loopback fixture with
  one GVCP owner, two independent register banks and real Aravis GVSP receivers.
  Record selector writes, destination changes, and global native commands.

## Qualification contract and transaction

Explicit profile selection is required. The controlled model may bind the
SDK selector to a fixture-backed integer in XML, so its readback and restoration
are wire-observable. Channel-scoped geometry, exact PFNC, `PayloadSize` and byte
order are separate evidence from device-wide Continuous mode, acquisition
commands and shared timing. Profile data, not channel count, declares logical
products, mapping, timing/geometry and permission for live selection, join and
retirement. Initially admit one plain image per receiver; keep topology and
provider routing capable of several products per transport in the future.
Never use representation or dimensions as routing keys.

Discovery reads the count and bounded profile declarations and validates the
owned topology. Any authorized selector transaction saves/selects/verifies and
restores under the device operation lock, with no stream creation or commands.
Before a fresh start: validate all selected IDs, read and check the frozen
facts, plan every pool, then create/verify all destinations and queue all
buffers. Restore the selector before sending one `AcquisitionStart` and
publish only on success in selection order. Stage rollback issues no command
before a start is attempted. Attempted uncertain start gets one compensating
stop; never retry start. For fixed receivers an uncertain final stop remains
visible until explicit close attempts recovery; repeated `stop()` must not
repeat an uncertain command, including the worker/teardown pair in MEL. The
legacy wrapper's characterized same-wrapper retry remains unchanged. Selector
and destination uncertainty fence affected device operations and must not be reported as GVCP
loss or as proof of successful stop. Preserve primary and cleanup diagnostics.

Qualified live join prepares destinations without another start; retire a
nonfinal receiver without stopping the camera. Unsupported join must leave
its peers' acquisition unchanged. For a batch-only model, the current provider
cannot separately enable both transports. A future pre-armed route set would
need an explicit backend-independent policy, resource bounds and a last-active
subscription owner for dormant receivers. It must not publish disabled routes,
duplicate workers, or restart a running camera. No implicit pre-arm or MEL API
change is part of this design.

## Ownership, locking and error boundaries

```text
Opened device / receiver wrappers --> DeviceCore (D)
DeviceCore --> device, identity reservation, loss latch, active ReceiverRuns
Each wrapper -------------------------------> its ReceiverRun (R)
Each FrameLease --> popped ArvBuffer --------> originating ReceiverRun
Active ReceiverRun --> ArvStream --> SDK device reference
Retired ReceiverRun has no SDK stream and no edge back to DeviceCore.
```

Interface serialization covers discovery/exact open only. Provider lifecycle
operations precede `D`. Under `D`, wrapper publication may take its own lock
and then release it; run mutation may take `R`. Receives take the wrapper
lock only to copy the run reference, and `R` only to pin/unpin a native wait
or move a buffer. No path takes `D` while holding `R`; no `D` across native
pop or pixel validation. Control-loss callback stores in a shared atomic only;
every receiver observes it at its next bounded receive slice and before frame
admission. Loss signal draining remains teardown-only and precedes final
device unref. No consumer callbacks from the SDK adapter.

Retirement closes admission first and cancels bounded pops (5 ms slices).
Final retirement attempts camera stop once if still authorized. Drain in-flight
native waits, detach the SDK stream under `R`, then finalize it outside `R`
while still serializing device operations. Verify channel cleanup and restore
the selector, then on close disconnect the loss latch and retire device before
reservation. Leases can release on any thread: return only to the original
live pool, or unref if retired. Device run bookkeeping must not retain leased
pixel storage on its own. Apply 64 MiB/frame, four buffers, 256 MiB/pool and
a checked aggregate per open acquisition owner, charging retained retired
buffers as well as full staged/active pools. Outstanding leases after logical
close are outside a later open's budget, not a claim of a process-wide cap.

Timeout and incomplete frame are local polling outcomes; malformed complete
images preserve their rejection diagnostic. Terminal source errors are local
unless native evidence says disconnect/control loss. Explicit close and the
shared lost latch make every associated receive fail disconnected. Do not
automatically reopen, reacquire control, repeat uncertain commands or infer
camera state from socket retirement. Production timestamps remain invalid;
only the existing test clock may qualify fixture MEL publication.