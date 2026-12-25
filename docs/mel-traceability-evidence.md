# MEL Operations and Evidence

The generated documentation contains the full **operation and gap report**.
In a source checkout, review the [machine-readable inventory and schema](traceability/README.md)
or build the SDK-free documentation to browse it by family, project-local ID or gap.
See the [scoped completeness dashboard](mel-completeness.md) for measured counts.

PIXEL-002 adds [Float32 discovery and Image delivery evidence](tasks/GIGE-MEL-PIXEL-002-validation.md).
Control admits the full deployment agreement before publishing any capability;
Image callbacks still deliver native bytes through the pinned MEL buffer
contract. The per-product representation is not a new MEL metadata field.

DEPLOY-003 adds [deployment schema v3 agreement evidence](tasks/GIGE-MEL-DEPLOY-003-validation.md):
the standard factories forward a version 3 row's per-product list to the same
authoritative `Control::init` admission. Native factory evidence is admission
over a controlled loopback fixture only.

The [Instrumentation audit](tasks/GIGE-MEL-SURFACE-INSTR-design.md) and
[no-source regression](tasks/GIGE-MEL-SURFACE-INSTR-validation.md) distinguish
Control rejection from callable Instrumentation operations; all three remain missing.

[SURFACE-MISSION](tasks/GIGE-MEL-SURFACE-MISSION-validation.md) records the
same distinction for Track and qualifies the Stack LOS3D rejection boundary.
The Track operation rows have no direct test evidence because none are callable.

SURFACE-HEALTH adds [deterministic lifecycle and timing evidence](tasks/GIGE-MEL-SURFACE-HEALTH-validation.md#deterministic-before-and-after)
without promoting any Health or C2 BIT operation. The device-source and missing
capability requirements remain open.

[QA-LIFETIME](tasks/GIGE-MEL-QA-LIFETIME-validation.md) adds direct SDK-free
Manager and Buffer destruction evidence and strengthens Control retirement,
Buffer capacity and flag qualification. MEL destination storage remains
consumer-owned; no operation is added.

[Requirements Traceability](mel-traceability.md) ·
[Provider source organization](architecture.md#private-provider-source-organization) ·
[Current qualification status](status.md) · [Historical validation](validation.md)
