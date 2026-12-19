# GIGE-MEL-SURFACE-002 — Validation

The [design](GIGE-MEL-SURFACE-002-design.md) records the refreshed main, upstream
pins, before/after result matrix and compatibility boundary. No physical camera
or proprietary SDK is used for this qualification.

## Focused regression

The two new CTests execute the same test source before and after the correction.
The baseline run used main `5fad0550eff5dabb5ace211d457871c4584446e4`, tree
`714c4046ab9c508441598bdf885c9b8378e14c22`, unmodified `channel_core.cpp` blob
`6b352889d60bfbc31c4229b958b78d1b104c28f9`, with only the CMake test registration
and test translation unit added (`CMakeLists.txt` blob
`f3f2abfdad976dfaec7206fac7e4f676a6811f9f` and test blob
`0ea1849f9d788d8a503b9d99de71040864912120`).

| Stage | CTest | Result |
| --- | --- | --- |
| Before | `provider_non_frame_buffers` | Failed `results.failures == 0`. Example: `C2 attached/disabled unregisterBuffer(same-manager) #1: expected Return 3, got 1` (`NotSupported` vs `BadPointer`). Scheduling showed the same error. Both returned 2 (`Fail`) for register and unregister while enabled. |
| Before | `provider_frame_buffer_isolation` | Failed `results.failures == 0`. Example: `Scheduling disabled unregisterBuffer(registered frame destination) #1: expected Return 3, got 1`; when enabled with a held delivery both calls returned 2. |
| After | Both | 2/2 passed. Admitted non-frame calls consistently return 3 without touching the pool; missing Control, detach and callback reentry still return 2. |

The matrix uses typed MEL handles and repeats both operations across arguments,
enable/disable, callback reentry, detach and Control retirement. The isolation
test uses the existing SDK-free recording Stack and task sources and the
synthetic Image source. It checks actual callback buffer identity, duplicate
registration, unchanged address/size/flags/context, explicit release,
unregistration, and source counters. A bounded callback wait and Stack receive
barrier replace sleeps or retry loops. Image is stopped and drained before byte
inspection, including on a regression that would permit an unexpected refill.
The old return policy is exercised only by testing the unchanged baseline; no
negative-control mutation is present in production.

Raw logs, commands and identities are retained in the ignored
`build/surface-002/` directory of the feature worktree. Baseline and corrected
focused results are `logs/before-ctest.log` (exit 8) and
`logs/after-focused.log` (exit 0).

## Completeness

Only `Channel.registerBuffer` and `Channel.unregisterBuffer` assessments were
updated; scope and upstream questions prevent upgrades. The regenerated
[dashboard](../mel-completeness.md) remains 30 generic, 8 delegated, 22 partial,
24 stubbed, 10 unimplemented, 24 not applicable and seven excluded type seams.
Functional coverage is 38/94 (40.4%); surface coverage is 62/94 (66.0%). The
remaining work is recorded as `GIGE-MEL-SURFACE-BUFFER-AUTHORITY` in the
[backlog](../mel-completion-backlog.md).