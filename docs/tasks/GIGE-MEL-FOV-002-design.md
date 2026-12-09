# GIGE-MEL-FOV-002 — Product-aware Image optics design

## Baseline audit (before implementation)

Fetched `origin/main`: `abb1e3888103abda3e983ce47026ba268e38cdbd`, tree
`ba1cc9d376963c9f6dc4b4177a70f103666aa5ca`. PR #66 merged as `9593bde`;
its [qualification](../validation.md#optional-profile-image-fov-2026-11-22)
established nonlinear, offset-sensitive **virtual** optics with actual readback,
pre-acquisition rejection, module retirement and unchanged Stack behavior.

| Boundary audited | Baseline and decision |
| --- | --- |
| `backend.hpp`, installed `image_field_of_view.hpp` | `ImageProductId` is device-local and independent of `StreamId`; singleton is product zero. Legacy optics takes configuration alone. Add a separate optional interface, not a virtual on `ICameraDevice`. |
| `camera_profile.hpp`, profile `image_field_of_view.hpp`, `profile_module.hpp`, `profile_loader.cpp` | The opened state is independent of the profile and can expose optional companions. Existing wrapper has four navigation/legacy combinations; state and its module-side deleter retire before the module pin. Preserve all eight combinations, revision 3, descriptor and entry point. Changed companion headers are already in the hash closure; update its audit/test. Rebuild modules, including unchanged policies. |
| `channel_core.cpp`, `stream_state.hpp`, `frame_delivery.cpp` | Enable uses the fixed product descriptor or substitutes actual singleton readback, checks the packed layout and registered buffers, then resolves FOV before taking the receiver routing lock or starting acquisition. Subscription stores owned scalars; delivery already publishes them to standard `FrameHeader`. Change only resolution, not delivery or receiver ownership. |
| `aravis_backend.cpp`, `pleora_device.cpp` | Both admit an actual selected profile state but expose only device/register operations. Instantiate the concrete adapter directly, optionally with optics forwarding bases retaining aliases to that state. No outer delegating device, new native owner or acquisition-coordinator changes. |
| Concrete-device/stream casts | Aravis device helpers for native access, raw observations, selected timing and evidence still see the Aravis base subobject; the Aravis backend cast and the two native stream casts are unaffected. Pleora has no concrete-device cross-cast; native GenApi/SDK casts and register access remain unchanged. Production Pleora fixed-plan rejection stays in native admission. |
| `profile_image_fov_tests.cpp`, `provider_multistream_tests.cpp`, virtual module | Keep existing legacy and readback cases. Extend the fictional model and capability matrix, and exercise three identically configured products with two controlled receivers and an independent angular oracle. Use existing test clock wherever native positive MEL publication is exercised. |

## Contract and failure boundary

Prefer the product-aware source whenever present. An owned angle pair means model
success; an empty successful optional explicitly allows the session-pitch
approximation **for that product**, and never invokes the legacy source. An
error (including unknown product or required model missing), exception, or
nonpositive/nonfinite extent fails enable. If the product companion is absent,
preserve legacy semantics; only absence of both sources uses pitch directly.
The approximation is not physical calibration.

The call uses the admitted logical identity and complete effective configuration,
runs synchronously under serialized Image enable, outside native-buffer, routing
and callback locks, and does not access native state, acquire, block, or reenter.
No route is changed on optics failure, including when a sibling already receives.
One owned pair is frozen per enable generation; no per-frame model work, extra
workers or pixel copies. No configuration, timestamp, MEL or Stack contract changes.

Qualification is limited to fictional optics and controlled devices. No detector
geometry, physical calibration or production timing is inferred. PROFILE-001
remains `BLOCKED_SENSOR_INTERFACE_EVIDENCE`.