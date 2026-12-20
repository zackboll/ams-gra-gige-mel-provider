# Camera Integration

For a separate repository, start with <!-- subpage --> [installed profile authoring](installed-profile-authoring.md).

For a new model on an existing SDK, start with a camera profile. A new SDK or
transport needs a backend, not a camera-specific branch in the MEL provider.

1. Choose an existing adapter with <!-- subpage --> [Backend Selection](backend-selection.md).
2. Select the exact device and model with [runtime selection](runtime-selection.md).
3. <!-- subpage --> [Create a Camera Profile](camera-profile-tutorial.md) — implement or load the profile for that device, then compare the [Cognex and teaching examples](camera-profile-examples.md).
4. Use the [authoring contract](camera-profile-authoring.md) to check feature admission, configuration readback, and frame validation.
5. Check which [MEL capabilities](mel-capabilities.md) require extra sensor support, such as LOS or stacked imagery.
6. Use the tutorial's [qualification checklist](camera-profile-tutorial.md#8-qualify-your-profile) to validate with fixtures before authorized hardware qualification.

See the <!-- subpage --> [responsibility matrix](camera-integration-boundary.md) for what can be
integrated against installed headers today and what remains provider or adapter work.

The common provider implements MEL buffer registration and unregistration.
Only Image and source-admitted StackedImage accept consumer-owned Host frame
destinations. C2, Health and Scheduling deliver commands/status/metadata, not
frames; admitted handles return `Return::NotSupported` for both inherited
calls, even if the buffer belongs to another channel. That does not move the
registration or release a frame: the consumer must still call
`Buffer::release()`. See [buffer results and precedence](implementation-profile.md#registered-host-memory-and-release).
Supply real acquisition data and source leases through the backend; do not
implement this generic pool or rejection logic in a camera adapter or profile.

## Backend guides

- <!-- subpage --> [Native Deployment](native-deployment.md) — install the alternative factory and configure named instances and profiles.
- <!-- subpage --> [Aravis Integration](genicam-sdk-guide.md) — native acquisition, timing gates, and fixture records.
- <!-- subpage --> [Pleora Integration](pleora-guide.md) — native reception, licensing, and evaluation limits.
- <!-- subpage --> [GenTL Status and Limitations](gentl-status.md) — advanced, internal work; not a streaming option.