# GIGE-MEL-DEPLOY-004 design: native exported-factory Image delivery boundary

## Feasibility decision

The fixed Aravis path supports the required **native source pixels**, including
the auxiliary image. It does not support **MEL Image publication** through the
standard native factory. The missing prerequisite is a qualified integration-start
timestamp on the source lease, not a missing Float32 agreement or receiver.

## Controlled topology and ownership

| Native receiver | SDK image source | MEL product | Native row pitch / full region | Packed Image |
| --- | --- | --- | --- | --- |
| 0 | Multipart Data Purpose 21, offset 0 | 100, 13×3 Mono32f | 56 / 168 bytes | 156 bytes |
| 0 | Multipart Data Purpose 47, offset 168 | 300, 5×2 Mono16 | 14 / 28 bytes | 20 bytes |
| 1 | Plain GVSP image | 200, 13×3 Mono32f | 52 / 156 bytes | 156 bytes |

Both streams use the same pinned Aravis 0.8.36 receive path as the earlier
[auxiliary contract](GIGE-MEL-PAYLOAD-001-design.md). Each transport pops actual
`ArvBuffer` objects from its own `ArvStream`. The profile verifies width, height,
offsets, named and numeric PFNC, payload size, stream-wide `LittleEndian` and
fixed timing at admission and start. The plain path checks the actual image
buffer facts against the frozen run. The multipart path checks the buffer status,
payload category, backing allocation and received extent, then uses Aravis's
part getters and matches by Data Purpose (not by ordinal or wire Source ID).
It verifies each part's PFNC, geometry, stride and exact bounded region, and
leases from the checked backing. Products 100 and 300 share the native buffer
owner; product 200 uses an independent native pool. No sample conversion or
byte-order normalization occurs. The runtime would pack the checked rows into
independent registered Image pools and require explicit release, but only after
all frame admission checks have passed.

The matched `controlled_two_gvsp_v1` module declares live selection, join and
retirement. Products sharing transport 0 use one receiver and separate logical
subscriptions. The first active transport starts device-wide acquisition; the
last retires it. This is not the prepared-batch profile and does not bypass the
[stopped-only refusal](../aravis-integration.md#stopped-only-receiver-plans-mstream-006).
The pinned SDK's finalizer may write the captured destination port even after an
unconfirmed Stop. That restriction is unchanged.

## Publication gate

1. The native factory selects the Aravis backend and the explicit matched module
   from the deployment row. `Control::init()` validates the v3 agreements against
   the fixed topology; the agreements authorize representation, not time.
2. In `src/backends/aravis/aravis_stream.cpp` the plain path assigns
   `FrameTimestamp{}`. The multipart path never sets the parts' `integration_start`
   facts, so the validated component descriptors also carry invalid timestamps.
   Reading SDK buffer times is observation only. Neither wire leader values nor
   `timestamp_domain` can make those descriptors valid.
3. `valid_frame()` in `src/provider/frame_delivery.cpp` requires an explicitly
   valid timestamp in the configured domain with `integration_start` semantics.
   It checks that before subscription dispatch or registered buffer acquisition.
4. The loaded profile interface has no timestamp source. `validate_frame()`
   returns a verdict, stride and span, not a replacement descriptor, and is not
   the fixed multipart timing path. The existing optional image timing policy
   addresses configuration/readback, not frame time. Prior positive fixtures
   use an out-of-factory backend decorator with an explicit virtual clock. They
   are not evidence for the standard native deployment path.

## Controlled evidence and smallest follow-up

The standalone reproducer loads the actual exported factories and existing
matched modules. It activates each receiver in isolation, with independently
attached Image listeners and sentinel-filled registered destinations. It waits
for positive fixture emission and provider rejection progression, checks that
the inactive receiver emits nothing, and requires zero callbacks and unchanged
destinations after disable. It verifies Start/Stop history, restored destinations,
device control release, and fixture socket rebind. The integer-only profile
without agreements is a differential control. The read-only exported provider
statistics disambiguate MEL rejection from lack of traffic; the diagnostic
itself is intentionally generic, so attribution also depends on the source audit.
See the [validation record](GIGE-MEL-DEPLOY-004-validation.md).

A separately reviewed follow-up would need an explicitly selected, uninstalled
qualification-only time source available to the genuine native factory's receive
path, covering both plain and multipart leases without changing their pixels,
IDs or ownership. An absent or invalid source must still fail closed. Keeping
the production artifact untouched and proving the qualification artifact's
isolation are part of that design decision. Simply changing the deployment
domain, interpreting raw SDK time, or wrapping acquisition outside the factory
does not meet this task. Until that prerequisite exists, a new payload oracle,
positive listener ownership and isolation tests, and accepted-delivery matrix
markers would not establish DEPLOY-004. No upstream, schema, adapter, or factory
change is made here.