# GIGE-MEL-TIME-001A-R1 — offline timing evidence validation design

## Baseline audit

Started at fetched `origin/main` `0b1cf5d0428630ef40effd03f9df8b7567c415ac`,
tree `8fdefcbf3bc4dc8dd1d40bb98f74a442bdd0e1bc` (PRs #74–#77 merged).
The independent P3 review finding on PR #76 was a **completeness** failure:
the analyzer checked sibling sets for the parents it saw but did not prove it
saw the requested parents, declarations or reconciled final counts. Removing
the last payload of one receiver and both siblings preserves every remaining
association and even preserves occurrence continuity. See the
[before/after reproduction](GIGE-MEL-TIME-001A-R1-validation.md#baseline-reproduction).

| Audited surface | Producer contract relevant to the reader |
| --- | --- |
| `aravis_selected_time_probe.hpp`, `aravis_time_probe.cpp`: `selected_probe`, `collect`, `write_selected` | Open once, start the selected batch once, collect the exact per-receiver request and all siblings, close successfully, then write one `session`, all `product` declarations, `payload`/`component` observations and one final `summary`. A deadline or cleanup failure does not produce a completed artifact. |
| `aravis_backend.cpp`: `timing_context`; `aravis_features.cpp`: identity read | Selected report records provider/SDK/device/profile identities and the optional manifest revision (null if absent). The vendor/model/version/firmware fields are present (possibly empty) or explicitly unavailable. XML size is recorded if available and the digest if computed. Frequency is `observed` with an unsigned value (including zero), `read_failed` with null for a failed GV read, or `not_available` with null when no accessor exists. |
| `backend.hpp`, `pixel_representation.hpp`, `frame_policy.hpp/.cpp`, `aravis_stream.cpp` | IDs are unsigned (transport, product and component IDs use 32 bits); dimensions, offsets and frame rate are uint32, exposure is a signed nanosecond count. The recorded Aravis tuples are Mono8, unpacked Mono12, Mono16 and Mono32f. Source row geometry must fit the stated extent; fixed multipart declares its row stride and exact minimum source span. No native pool admission, pixel reading, sensor capability or wire-region validation belongs in Python. |
| `aravis_stream.cpp`: `Run` and receive admission | A new receiver has a nonzero generation unique within the session and starts admitted-payload occurrence at 1. It increments once per admitted payload (not per SDK pop or sibling). A completed selected observer never restarts an individual receiver. Peers may interleave; all siblings of a receiver's current payload precede its next payload. Native block IDs are not occurrence counters. |
| `aravis_stream.cpp`, `frame_policy.cpp`, `write_selected` | Category and verified native channel are fixed per receiver. A native channel is a fixed-plan GVSP fact, not a logical transport ID; legacy singleton transport/product zero has no such evidence. Plain images use the synthetic namespace/key `plain_image_field`/`0`; fixed GVSP multipart uses nonzero unique Data Purpose IDs. V1 declarations do not serialize native component mappings: only category, within-parent uniqueness and mapping stability across the observed payloads can be checked, not agreement with an external profile or sensor manifest. |
| `aravis_timing_analysis.py`, `tests/aravis_timing_analysis_test.py`, CTest | The previous selected-only CLI accepted abbreviated records (even a synthetic generation transition); the full v1 producer layout is now the contract. The SDK-free test remains registered as `aravis_timing_analysis`. The legacy singleton `time-probe` v2 producer, evidence collector and timestamp contract remain unchanged; v2 is not a selected-analyzer input. |
| `tests/aravis_multistream_contract.cpp`, `docs/aravis-integration.md`, [TIME-001A design](GIGE-MEL-TIME-001A-design.md) and [validation](GIGE-MEL-TIME-001A-validation.md) | Retain the existing loopback fixture and checks. Pass the three untouched production-observer reports from that same run to the CLI; do not start an extra receiver or session. |

## Validation boundary

1. **Read** bounded JSONL with strict UTF-8, one newline-terminated JSON object
   per record, no duplicate keys at any nesting level and no NaN/Infinity.
   The producer and reader bounds are 2 MiB, 4,096 bytes per line, 8 transports,
   32 payloads each, 4 products per payload and 1,024 components. The derived
   maximum is 1,314 records including declarations and bookends. Selected
   identity values and input IDs have a 256-byte bound; the receive deadline is
   1–10,000 ms. Declared limits must match v1 and cannot raise reader limits.
2. **Check schema, session and topology**: exact v1 fields and types, one first
   session, nonempty unique selection, request and configuration token, then
   globally unique declared products belonging to selected transports. Check
   the whole configuration and representation and declared stride/span. Every
   selected receiver has at least one declared product.
3. **Associate** by the exact `(transport_id, receiver_generation,
   payload_occurrence)` key. Check contiguous receiver-local occurrences,
   stable generation/category/channel, declared payload product sets, and one
   matching component per declared product. Component configuration token,
   geometry, representation, stride and namespace must agree with the evidence.
   Neither block-ID repetition nor wrap is an identity error.
4. **Reconcile** the observed payloads and images with each receiver's request,
   and each product's actual images with that request. Check the last summary
   against independently counted transport payloads, product components and
   null SDK values (zero counts as observed). Both missing payload and image
   totals must be zero. The observer exclusively receives from fresh wrappers;
   `delivered_frames` counts successful logical leases, so in a completed
   report it agrees with logical image observations, not native payloads.
   Incomplete, timeout and starvation statistics have different boundaries;
   require unsigned values without fabricating or reconciling them.
5. **Analyze only after all inputs validate**. Keep exact signed integer
   differences, even when timestamp values exceed `INT64_MAX`. Retain missing,
   repeated, decreasing and block discontinuity observations. Separate reports
   are independent clock boundaries even if generation numbers match. Never
   unwrap counters, align transports or infer integration times from siblings.

## Provenance and integrity boundary

For native GVSP, the SDK's actual timestamp path remains `unverified` regardless
of the separately measured frequency. The Fake path describes pinned SDK
host-wall-clock fill, not sensor time. `raw_device_ticks` is null and neither
component descriptors nor successful analysis may claim qualified timing.
Human-readable session source descriptions are metadata, not branch selectors.
The analyzer does not authenticate origin or detect a consistently rewritten
report. Formal engineering evidence may require separately retained source
identities, file digests and authorized evidence-storage procedures. No digital
signing or evidence-management system is added. Physical integration-event,
clock-domain, synchronization and accuracy qualification still require the
[physical timing checklist](../aravis-integration.md#camera-timing-qualification-checklist).