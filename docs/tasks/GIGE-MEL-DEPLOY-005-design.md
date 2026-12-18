# GIGE-MEL-DEPLOY-005 design: isolated native test time

[Validation](GIGE-MEL-DEPLOY-005-validation.md) · [DEPLOY-004 design](GIGE-MEL-DEPLOY-004-design.md)

## Boundary and inventory

| Boundary | Existing behavior and decision |
| --- | --- |
| `backend::FrameTimestamp` | Nanosecond value, domain, event, validity and mapping generation. No public provenance member is added. Test provenance is established out of band by the explicit artifact, source and scenario. |
| Plain Aravis `receive_observed()` | Checks decoded native facts, freezes the descriptor and leases the SDK image span. Production time is invalid. |
| Multipart Aravis `receive_observed()` | Validates the backing allocation, Data Purpose IDs, formats and disjoint slices; one `LeasedBuffer` owns the native block and sibling leases. Read-only SDK observations are separate from descriptor time. |
| Aravis `TestHooks` and virtual-clock decorator | Native hooks do not supply multipart time. The decorator rebuilds leases around an already composed backend. Reuse the virtual-clock model (checked epoch plus sequence times a step), not the outside-factory wrapper. |
| Native composition and profiles | Use the same factory and catalog sources with a separately compiled Aravis adapter. The matched-C++ profile identity and dependency closure are unchanged; profiles cannot opt into time. |
| Provider validation | The existing validation requires valid integration start in the configured domain before acquiring a MEL destination. Clock-generation changes and regression still fault the applicable route. Float32 agreements remain a separate `Control::init()` gate. |

## Artifact boundary

An opt-in test build produces `libgige_mel_provider_native_qualification.so`
with its own SONAME. Only its private Aravis adapter compiles the time source
and receive seam. The ordinary adapter, factories and SDK-free targets do not
link that object or define its build macro. Only the qualification DSO exports
the narrowly scoped test driver for fault selection; it is not a MEL or profile
interface and there is no installed header, target, export, example, deployment
member or environment switch for it. Both DSOs use the same exported MEL factory
functions; load them in separate processes. Check the coexistence build graph,
ELF identities, symbols, installation components and package exports rather
than relying on the name alone.

## Controlled clock and ownership

Only the two matched fixed controlled profiles use the source. The in-process
test selects a mode before receiver creation; it is snapshotted into each run.
The default mode supplies nothing. Nominal time is explicitly test-generated:
device-domain **virtual** integration start, 1,000 s plus 7 ms per validated
native payload occurrence counting from one. The sequence is a logical input
to the simulator, not a measured time, configured period or hardware mapping.
The existing receiver generation identifies the mapping. Each new native
receiver run starts its own sequence and mapping (including on restart); no
cross-transport synchronization is asserted. Rejected native payloads do not
get a timestamp. Missing source or exhausted arithmetic leaves time invalid;
explicit invalid, wrong-domain and reception-event scenarios reach ordinary
provider validation. There is no fallback to SDK time, wire ticks, host time
or the configured rate.

Assign the stamp only where validated descriptors are assembled for leasing.
Multipart assigns once before creating sibling leases; all siblings carry the
same evidence, retaining offsets, strides, lengths and the same allocation
owner. Pending sibling dispatch does not advance the clock. No result borrows
the source object. Mode selection is atomic, run state is immutable after setup,
and the occurrence counter stays with the existing single receive owner.
There are no new callbacks, locks, buffer operations or retirement commands.
The stopped-only Aravis restriction remains unchanged.