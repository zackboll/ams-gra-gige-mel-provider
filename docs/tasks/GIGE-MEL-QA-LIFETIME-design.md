# GIGE-MEL-QA-LIFETIME — Manager, Control and Buffer ownership

## Baseline and scope

Start from refreshed `origin/main` at `6a4d402d2a27bdb2c0d042b655f7627d4a2ee337`
(tree `5491236ae9bf68d4c4addadf8b00e6646b9f339b`), which includes merged PR #99.
Use the dedicated `feature/gige-mel-qa-lifetime` worktree. This is qualification
of the existing SDK-free copy path, not a change to MEL, the installed profile
SPI, native SDK ownership, Instrumentation or Cognex time mapping.

The [implementation profile](../implementation-profile.md) and
[architecture](../architecture.md#frame-and-buffer-ownership) describe the
copy and callback boundaries. The pinned `API_Manager` and `Control` virtual
destructors do not prescribe the provider's internal owner graph. Pinned
`Buffer::init` takes an address, byte size and context; `getSize` reports the
associated storage size. `release` controls future reuse of a delivered slot.

## Owner graph and existing coverage

| Object | Provider contract |
| --- | --- |
| `API_Manager` | Pins one runtime. Dropping it does not close a device or transfer acquisition if dependent runtime owners remain. It does not need to stay alive for already-admitted operations. |
| `Control` | Pins runtime and owns its attachments. Before init there is no open device. Repeated init reuses the opened device; a new Control obtained with the same Manager after retirement also reuses it. Destroying Control detaches old channels and retires acquisition, not the device. |
| `Channel` | Retained wrapper pins runtime, not the Control. After detach or Control retirement, old operations requiring admission fail, even while a replacement Control exists. Read-only facts and wrapper retention do not imply a usable acquisition handle. |
| Runtime | Owns the backend and opened device. On final release it closes the device; then the device and backend are destroyed if these are their final owners. Callbacks can hold short-lived pins, so the test drains them before dropping ordinary-thread owners. |
| `Buffer` | Factory allocates a wrapper with an affinity token, not a runtime pin. Registration and the delivered shared pointer hold the wrapper, not its bytes. Detach drops registration but does not release a held delivery. |
| Destination memory | Solely caller-owned. No service/provider-owned MEL destination allocation is supported. A null address is rejected rather than interpreted as an allocation request. Backend source leases and their allocations are a different contract. |

Existing `provider_contract` cases already cover factory identity, affinity,
overlap, starvation/reuse, explicit release after detach, callback reentry and
retained-channel rejection. `provider_stacked_image` and `provider_stack_admission`
already cover Stack bytes, lifecycle and callback ordering. The buffer contract
cases cover non-frame rejection and repeat it with Image/Stack holding frames;
the merged Instrumentation checks assert no advertised source and no attachment.
The gaps were direct Manager/Buffer destruction evidence, exact final device
and source retirement observations, exact capacity across delivery, and
positive distinct flag append. No existing assertion is removed.

## Added assertions in the existing buffer contract executable

- **Manager first:** start a Stack source, wait at receive, then drop Manager.
  The Manager weak reference expires but the same wrapper, registration, device
  and source serve the next frame and communications echo. Disable retires the
  source; Control destruction does not retire it again. Retained Channels keep
  the device open until the last one is dropped.
- **Control first:** reset Control while the Stack source is active and has
  returned to receive after callback completion. The source drains and retires;
  old channels reject even with a live replacement Control. Retired frame
  input and communications/configuration attempts produce no callback or device
  mutation. This time Manager is the final runtime owner. Both orders require
  one source destruction before `open → close → device destroyed → backend
  destroyed` is complete. Request-stop calls (external, worker exit, fixture
  destructor) are counted separately from source destruction. The observation
  state holds no provider, stream or device references.
- **Wrapper vs allocation:** drop the initial Buffer and storage references
  while registration and a separate consumer storage owner remain. Observe the
  original wrapper in the callback and the same storage through final runtime
  retirement and explicit release. Drop the callback's last wrapper reference;
  verify wrapper expiration and valid, unchanged, writable consumer memory.
  The consumer deleter runs exactly once on the final consumer reference drop.
  No freed storage is inspected and no installed hook or allocator is added.
- **Capacity:** 23 bytes cannot register for a 24-byte Stack. A 24-byte exact
  fit and a 28-byte destination both deliver 24 known bytes and preserve the
  tail canary and reported capacity. Check address, context and size before and
  after delivery/retirement/release, and for the existing 3072-byte Image and
  oversized Stack isolation paths. Null address, zero and extent larger than
  `int64_t` fail without replacing the previous valid state.
- **Flags:** append `Host`, then `RDMA` to an idle unbound wrapper. Require both
  exactly, independent of ordering; local duplicate append is a no-op, not an
  upstream ordering or duplicate rule. `RDMA` is a real pinned enumerator but
  unsupported for capture: mixed flags reject registration. Restoring only
  `Host` admits it. Bound and detached-but-held mutation remains a no-op.

The [validation record](GIGE-MEL-QA-LIFETIME-validation.md) covers the focused
campaign and negative controls. No supported operation is added; the
[completeness dashboard](../mel-completeness.md) measures implementation, not
the amount of evidence attached to an operation.