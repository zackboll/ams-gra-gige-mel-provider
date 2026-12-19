# GIGE-MEL-SURFACE-003 — Configuration responses

## Authority and scope

Starting main: `4f80ccf63194e89f8feae6cfb62e277a7a3bbce5`, tree
`be8e67ab84657ab0d67acdc40a8034dc3cb57a61`, the verified merge of PR #93.
IR MEL is `8d9224519f12b44e0b28815755c56a32a28d24a0` (tree
`bfc72a6a2e1929db9a90c0af78328085fb0ae3ec`); Common MEL is
`f6908437d8fd2f7fb69896f9eb9cfd272d10c439` (tree
`f1f146d79f03a2ca0a59412aaf3d2c6d7dfba40f`). See the
[operation report](../mel-traceability-evidence.md) and pinned header paths in
the [declaration census](../traceability/upstream-lock.json).

- `C2Channel.h` and `ImageChannel.h`: both `send(CameraCommand)` overloads
  return `RequestFor<CameraCommandResp>` and are required when camera control
  applies. C2 `send(ConfigSetCommand)` is required and returns `RequestFor<Return>`.
  The C2 `CommandStatus` registration is required; Image `CameraCommandResp`
  registration is required when camera control applies. These declarations do
  not specify a per-command callback matrix, retirement drain, replacement API,
  delivery thread, or publication order.
- `CommonMEL.h` and `ErrorOr.h`: `RequestFor<T>` is a future of
  `ErrorOr<std::shared_ptr<T>>`; the value arm is not a successful device
  transaction when it contains `Return::Fail` or `commandSuccess=false`.
- `ConfigSetCommand.h`, `CameraCommand.h`, `CommandStatus.h`, and
  `CameraCommandResp.h`: correlate with the exact `std::uint32_t commandID`;
  there is no request ID field in any of these types. `ChannelCommsTestReq`
  and its reply do have a separate request ID; do not borrow that scheme.
  `systemTime` is not correlation or a schedule, and reply timestamp is steady
  host response time, not the input time or an observed integration clock.
- `Channel.h` ties enable/disable to frame data; `Control.h` declares attachment
  and detach but does not define response retirement. Registration precedence,
  attach-only response availability, no replace/remove, and drain details are
  local policy. The first successful registration is immutable for its attachment.

## Audit and response matrix

`ChannelCore::camera_command` and `config_set` reject reentry and unavailable
Control and pin the submitting channel. `Runtime::operations` serializes the
attached check, parsing, validation, backend calls and readback/state updates
with detach. Legacy and multi-image timing use distinct validation/readback
logic, unchanged here. A device can start changing on the first setter; the
provider commits observed configuration state/generation at readback, including
valid partial results. Neither is a callback admission boundary.

| Request | Future (unchanged) | Eligible callbacks (unchanged) | Before | After |
| --- | --- | --- | --- | --- |
| C2 ConfigSet | `Return` or error | Submitting C2 status, for all formed ordinary outcomes | Unlock; build future/status; snapshot and try to admit C2 | Form result; reserve status under operations; unlock; deliver |
| C2 CameraCommand | `CameraCommandResp` or error | Legacy Image typed response when attached and a value exists, then submitting C2 status even for error-only outcomes | Unlock; build future; invoke Image if present; only then attempt C2 admission | Form result; snapshot and reserve both eligible slots under operations; unlock; deliver in the same order |
| Image CameraCommand | `CameraCommandResp` or error | Submitting legacy Image typed response for a value, never C2 status | Unlock; build future; then try Image admission | Form result; reserve Image under operations; unlock; deliver |
| Software BIT | `Return` or error | BIT_Status for completed evaluation, then C2 terminal status | Commit stored observation; unlock; independent dispatch-time admission | Unchanged |
| ModeCmd | `MFA_Mode` or error | Terminal C2 status | Form future/status and reserve under operations | Unchanged |
| Five unsupported C2 commands | Typed `Unsupported` error | Terminal C2 rejection | Prepare error/status; reserve under operations after attachment check; no I/O | Unchanged |

In the original configuration paths even a formed future after verified apply
could lose callbacks: detach acquired `operations`, marked the recipient
detached, observed zero reservations, and returned before dispatch tried
admission. For C2 CameraCommand the C2 status was not reserved even while an
earlier Image callback was already running. This was allowed by the previous
documented late-admission policy, not a pinned MEL violation. We replace only
the configuration gap with the established Mode/unsupported reservation model.

## Commit and retirement rules

| Forced ordering | Configuration outcome and response obligation |
| --- | --- |
| Submitter detached before lifecycle check (or no Control / callback reentry) | `InvalidState`, no apply or responses. |
| Routed Image detached first, C2 still attached | C2 proceeds; no Image recipient, no transfer to a replacement during publication. |
| Detach requested during validation, before apply, or between apply and readback | It cannot pass the operation mutex; no mid-transaction cancellation. The transaction determines its outcome first. |
| Result prepared with callback slot present | Reserve on each eligible recipient while still holding operations. Snapshot the slots atomically with respect to registration; no replay for a later registration. |
| Detach after reservation or during dispatch | Close admission; drain this attachment's accepted reservations, including those that have not entered consumer code. Return only after they finish. |
| No registered slot or no typed Image response | No reservation or drain obligation for that response. |
| Last external Control owner released after pin | The dispatch pin delays destruction through accepted synchronous responses. Retained channel handles are detached by retirement. |
| Callback throws | Existing scoped release drains that reservation, counts the failure, and continues any subsequent reserved response. The determined result is unchanged. |
| Preparation throws (including callback copy) | No reservation has been taken yet; no partial callback batch or rollback is promised. Legacy thrown backend exceptions continue to propagate; timing captures apply exceptions and still attempts readback. |

The dispatch path uses `operations → submitter callback_mutex → distinct
Image callback_mutex` only for slot selection/reservation. No other path holds
two callback mutexes; registration takes only its own slot mutex, and
`invoke` drops its reservation on every consumer exit. Scope retains Control
and channel through synchronous publication. Consumer code holds none of these
locks. Detach's existing condition-variable wait releases the callback mutex;
it does keep operations, so callbacks must not wait for threads doing
operation-locked work. Existing callback guards reject mutation across providers
before taking that lock and still allow capability/statistics, keep-alive,
communications and explicit buffer release as applicable. Public detach cannot
reenter; defensive same-runtime teardown behavior is unchanged. No worker,
cancellation protocol, unconditional callback for failed preparation, or total
ordering across distinct submissions is introduced.

No change to schemas, timing recovery, acquisitions, device/profile interfaces,
or public ABI. Legacy routing has one Image attachment and one C2; fixed multiple
products do not support CameraCommand, so concurrent legacy Image recipients
on one device are inapplicable. There is no replacement/removal API to test;
duplicate rejection and no replay are covered. Readback values do not belong in
either MEL response payload: inspect Image capability/layout or actual timing
through Health. External integrators supply device-specific apply and truthful
readback, not MEL correlation, response scheduling or callback ownership.

See [validation](GIGE-MEL-SURFACE-003-validation.md) for the forced interleaving
and qualification checkpoint.