# GIGE-MEL-MSTREAM-004 — Pleora multi-stream design audit

Base: fetched `origin/main` at `773bdf33d614ea38d97a41100657aefcf186cc4f`
(merge of PR #72; tree `8fa043e41095774bc2c20ff42dd9a58a06aebabd`). This audit
precedes backend implementation. See also the
[Aravis design](GIGE-MEL-MSTREAM-003-design.md) and
[wire qualification](GIGE-MEL-MSTREAM-003-validation.md).

## Baseline and boundaries

| Boundary | Finding / decision |
| --- | --- |
| `backend.hpp`, `pixel_representation.hpp` | Selected-start, topology validation, product/transport IDs, generation tokens and immutable leases already suffice. Keep the installed interface unchanged. |
| `camera_profile.hpp`, `profile_module.hpp`, `frame_policy.hpp` | Reuse `NativeImagePlan`, selected `verify_native_image`, checked pool planning, and `validate_frame`. Keep matched profile interface revision 2. Exact PFNC plus independent byte order remains mandatory. Do not use occupied bits as identity. |
| `pleora_backend.cpp`, `pleora_backend.hpp`, `pleora_private.hpp` | Device owns exclusive connection, identity reservation, link sink and policy. Today it also owns one stream, pipeline and weak source; start is coupled to camera start, and stop tears everything down. Keep device authority and introduce receiver-local ownership; explicitly separate command outcome from setup/cleanup faults. |
| `pleora_stream.cpp`, `pleora_stream.hpp` | Today the wrapper copies into four slots after native start; each successful retrieval borrows the device mutex until release. Reuse this validator/copy implementation, prepare host slots before native start, and pin only a receiver-local mutex during retrieve/validate/copy/return. |
| `pleora_features.cpp/.hpp`, `pleora_registers.hpp` | GenApi view provides guarded uncached readback, type and access checks and `PvGenCommand::Execute`. Add checked native selector mechanics privately; don't weaken typed profile reads. Fixed plans disallow raw register transactions and arbitrary configuration. Preserve legacy register behavior. |
| `aravis_backend.cpp`, `aravis_stream.cpp` | Aravis uses `ArvGevStreamChannelSelector`; the profile should not need to know this. Pleora selects the camera's `GevStreamChannelSelector` (integer or enumeration), separate from independently channel-addressed GigE bootstrap destinations. Preserve Aravis behavior. |
| `pleora_controlled_backend.hpp`, `pleora_adapter_tests.cpp`, `pleora_contract_tests.cpp` | Real `PvBuffer` and local GenApi node-map tests are useful without working camera receive. Expand controlled evidence at the device/receiver operations boundary, not with a second frame-copy or provider implementation. |
| `aravis_multistream_contract.cpp`, `aravis_multistream_wire.cpp` | Two independently addressed wire banks and one command register can support an isolated native probe; extract the test camera profile for both adapters. Native Aravis success neither proves eBUS reception nor grants SDK entitlement. |

## Pinned SDK interface and sequencing evidence

**Headers** (external SDK `PvVersion.h` 6.5.3.7155; external GenApi
`_GenICamVersion.h` 3.4.1; no vendor modifications):

- `PvStreamGEV.h`: `PvResult Open(const PvString &, uint16_t localPort,
  uint16_t channel = 0, const PvString &localIP = PvString(), uint32_t
  buffersCapacity = 64)`. Zero port requests assignment; use
  `GetLocalIPAddress()` and `GetLocalPort()` to get its destination. The SDK
  may issue a reachability query on Open; Close is not remote destination
  restoration. Keep the legacy stream-opening policy for the empty plan.
- `PvDeviceGEV.h`: `PvResult SetStreamDestination(const PvString &, uint16_t,
  uint32_t channel = 0)` and `PvResult ResetStreamDestination(uint32_t channel
  = 0)`. Reset sets both IP and port to zero. Prefer restoring the saved IP
  with port zero if the IP was nonzero. Verify both channel-indexed bootstrap
  registers with raw native reads (count `0x904`, port word `0xd00 + 0x40*channel`,
  IP `port address + 0x18`, port in the low 16 bits). Never borrow another
  nonzero port. Do not infer success from local socket retirement.
- `PvDevice.h`: `PvResult StreamEnable(uint32_t channel = 0)` and
  `PvResult StreamDisable(uint32_t channel = 0)`. The GigE remarks explicitly
  say set/reset `TLParamsLocked` in the device's GenICam interface; the channel
  argument is not proof of locking isolation. Treat the lock as device-wide.
  Do not call either method on join or nonfinal retirement. Check native lock
  readback for any fixed plan; do not overwrite a preexisting lock.
- `PvPipeline.h`: `PvPipeline(PvStream *)`, `void SetBufferSize(uint32_t)`,
  `PvResult SetBufferCount(uint32_t)`, `void SetHandleBufferTooSmall(bool)`,
  `PvResult Start()`, `PvResult Stop()`, `PvResult RetrieveNextBuffer(PvBuffer **,
  uint32_t timeout, PvResult *operation)`, `PvResult ReleaseBuffer(PvBuffer *)`.
  Size/count precede Start; it starts a queue-maintenance thread. The separate
  operation result is not the retrieval result. Return each borrowed buffer
  once to its pipeline before stopping it. Disable automatic growth. The
  documented setters and Start do not alone prove a populated native pool;
  verify queue readiness separately for fixed receivers before camera start.
- `PvGenCommand.h`: `PvResult Execute()` and `PvResult IsDone(bool &)`;
  GenApi `ICommand.h`: `void Execute(bool Verify = true)` and `bool IsDone(bool
  Verify = true)`. Use the existing checked eBUS command wrapper, with one
  camera-wide start and stop; do not replay a failed acknowledgement. A
  successful wrapper result is not evidence of a physical exposure.
- Select/save/read back/restore the camera feature around `verify_native_image`;
  use uncached `PayloadSize` reads, not `PvDevice::GetPayloadSize()` fallback.
  Profile verification covers timing, effective selected geometry, exact PFNC
  and sample word order. A device XML with another mapping needs explicit
  adapter qualification, not name guessing.

**Shipped documentation/examples:** `receivingdata.html` and
`PvPipelineSample.cpp` describe/illustrate receiver and pipeline setup before
enable and Start, then Stop, disable and pipeline/stream teardown.
`MultiSource/MultiSource.cpp::Open` uses channel-specific Open and destination
setup followed by one pipeline per source. It selects a `SourceSelector`-scoped
command context in its acquisition methods; it is not evidence that multiple
commands are correct for this camera-wide profile contract, nor that nonfinal
retirement or destination restoration is safe while the camera runs.

**Execution evidence available at design time:** the earlier
[stream-only audit](../pleora-stream-only-audit.md) reached actual GVSP but
reported `NO_LICENSE` for its controlled transmitter and separately encountered
failed loopback Open. These are not results for two pipelines or for active
selector and lock transitions. New controlled operation recordings may qualify
adapter sequencing only. Real isolated SDK tests must independently establish
concurrent receive, join, retirement/restoration, rejoin and absence of peer
effects. Without that evidence, keep native fixed-plan admission disabled in
the production factory. A backend with proven independent retirement but no
live join requires the entire declared batch; current MEL sequential enable
then explicitly refuses it. Never pre-arm blank receivers or stop/restart a peer.

## Transaction, lifetime and faults

One device mutex serializes commands, configuration, membership, and selectors/
destinations. One run owns each native stream and pipeline. Receive uses only its
wrapper mutex and receiver-local buffer guard, never the device lock. Lock order
is wrapper → device → receiver → host-pool where needed; receive uses wrapper →
receiver → host-pool. Device close does not acquire wrapper locks. Link loss and
logical close are atomically visible during bounded receive. Adapter never calls
consumer code. Local retrieve/release failures do not imply the device link is
lost; the shared link sink provides that evidence.

Admission builds topology without native receivers, pool allocation or
destination writes. Start validates the full selected set and per-run native
readbacks, checks memory for all selected runs, and allocates host pools and
publication wrappers before native commands. Stage each receiver and remember
destination ownership before an uncertain write. Prepare/start all pipelines;
enable once, verify lock, then issue one AcquisitionStart. Commit the whole
selection in caller order. A join, when independently qualified, never changes
lock or command state. A pre-command rollback retires only staged receivers;
an attempted uncertain start gets at most one compensating Stop. Nonfinal stop
retire/drains just that receiver and restores just its destination. Final stop
closes admission, issues Stop once while authorized, retires native buffers and
unlocks after an established camera stop and local pipeline retirement, then
restores the saved destinations. No duplicate command from worker/lifecycle calls.
Unverified ownership/command cleanup fences the open session and is reported
on explicit close, which still retires local objects and releases reservation
after device destruction. No auto-reconnect or retry of uncertain acquisition.

Keep eight native and four host-copy slots per receiver; 64 MiB per frame and
256 MiB per pool, with a combined 512 MiB per opened device and at most eight
declared transports. Use checked arithmetic before setup; charge staged and
active native capacity and every live host slot, including slots retained after
retirement. A host lease pins only its slot and its accounting token, never an
SDK object or profile. Do not recycle retired storage to a new generation.
Across explicit reopen the old lease remains readable; its storage is separate
from the new device's budget. Neither budget includes SDK metadata, transport
packet/socket memory, allocator overhead, MEL registered buffers or other devices.

No upstream or installed API change, auxiliary parsing, numeric conversion,
third copy, extra receive workers, or production timestamp changes.