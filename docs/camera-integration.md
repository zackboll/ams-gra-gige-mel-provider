# Camera Integration

Start with <!-- subpage --> [Integrate an External GenICam/GigE Camera](installed-profile-authoring.md).
It takes you from a configuration-only binding or an installed SDK build to
explicit selection and staged qualification. For adapter trade-offs see
<!-- subpage --> [Backend Selection](backend-selection.md). For the model-specific code see
<!-- subpage --> [the minimal profile walkthrough and Cognex case study](camera-profile-tutorial.md).

See the <!-- subpage --> [responsibility matrix](camera-integration-boundary.md) for what can be
integrated against installed headers today and what remains provider or adapter work.

Use [MEL Capabilities](mel-capabilities.md) for operation support and
[Engineering & Qualification](engineering-qualification.md) for evidence.

## Backend guides

- <!-- subpage --> [Native Deployment](native-deployment.md) — install the alternative factory and configure named instances and profiles.
- <!-- subpage --> [Aravis Integration](genicam-sdk-guide.md) — native acquisition, timing gates, and fixture records.
- <!-- subpage --> [Pleora Integration](pleora-guide.md) — native reception, licensing, and evaluation limits.
- <!-- subpage --> [GenTL Status and Limitations](gentl-status.md) — advanced, internal work; not a streaming option.