# GIGE-MEL-SURFACE-INSTR — Instrumentation contract audit

**Decision: Path C — report and recording semantics unresolved.** The common
provider has useful software observations, but no defined way to record or
deliver them through the pinned Instrumentation contract. This decision is
independent of [REF-TIME](GIGE-MEL-REF-TIME-design.md); it does not change that
blocker or any production timestamp admission rule.

## Pinned contract

Reviewed the complete source trees at IR MEL
[`8d9224519f12b44e0b28815755c56a32a28d24a0`][ir] and Common MEL
[`f6908437d8fd2f7fb69896f9eb9cfd272d10c439`][common], including their README
documentation and Instrumentation references. The three IR Instrumentation
headers are in the pinned declaration census but not the provider's vendored
build/install closure. The audit does not enlarge either.

| Declaration | Established by the pin | Not established by the pin |
| --- | --- | --- |
| [`InstrumentationChannel`][channel], destructor, and members | Virtual `Channel` base; `~InstrumentationChannel() override = default`. Class, destructor, command and registration are annotated `@RequiredIfInstrumentation`. The command's prose ends with “all IR MEL implementations”; its conditional tag and enclosing class predicate are explicit. | No obligation to attach a no-source façade; no instrumentation-specific destructor or recording-resource shutdown protocol. |
| [`InstrumentationLevelCmd`][command] and [`Priority`][priority] | The command controls how much MFA data is recorded. It carries a `uint32_t commandID` (default 0) and a `Priority` (default `Normal`). `Priority : std::uint32_t` names only `Normal = 0` and `Debug = 1` (implicit values). | What each priority records, which are mandatory, whether the setting persists, the scope/reset of any state, and whether the command samples existing data or starts/stops recording. No separate snapshot action is declared. |
| `send(InstrumentationLevelCmd)` and [`RequestFor<T>`][request] | The command expressly returns an `InstrumentationReport` via `std::future<ErrorOr<std::shared_ptr<InstrumentationReport>>>`. Success is a shared-owned report, not a bare ack or callback-only result. Failure is a Common MEL error rather than a fabricated report. | When the future must become ready and the expected results for invalid or unsupported priorities, source rejection, or unavailable observations. The future does not require inline execution. |
| [`InstrumentationReport`][report] | The only fields are `uint32_t commandID`, `uint32_t size`, `std::chrono::nanoseconds timestamp`, and `Priority instrumentationPriority`. Defaults are zero/`Normal`, not validity indicators. There is no metrics payload, attachment/accessor for bytes, extension key, or observation validity field. | What `size` measures, whether it references an external artifact and how to obtain it, what instant and epoch `timestamp` uses, whether priority is requested or effective, or exact ID echo/unsolicited-ID rules. The request future naturally associates a response with its call; that does not define the report fields or callback correlation. |
| `registerMetadataCallback(std::function<void(Channel&, const InstrumentationReport* const)>)` | `NotSupported` if not implemented; `Success` for successful registration; `Fail` if one is already registered for this type on this channel. The pointer does not transfer ownership. [`ChannelMetadataCapabilityType::InstrumentationReport`][metadata] identifies a supported registration type, not a universal capability. | Whether to mirror a command result to the callback, publish separate events, replay anything, or provide periodic reports; no periodic requirement or cadence is stated. No callback payload lifetime beyond the signature is specified. |
| [`Control`][control], [`Config`][config], [`ChannelType`][type], [`ChannelCapability`][cap] and [alternate registry declarations][factory] | `Control` discovers capabilities and attaches via `Config`, which carries channel type, ID, and a nullable image listener pointer. `ChannelType` includes `Instrumentation`; metadata discovery is a set. The separate loader declares `loadChannelInstrumentation` and its factory types include [`fnInstrumentationChannel`][create]. | No Instrumentation listener type or special Config payload, source admission predicate beyond support, or registry runtime contract for this provider. The function-pointer alias is not an exported provider symbol. Alternate loading remains out of scope. |
| Inherited [`Channel`][base] | Destructor, keepalive, comms test and typed callback, frame buffer registration/removal, enable/disable and capability query are inherited. Common `send` and registration overloads are re-exposed. | Frame-oriented inherited wording does not define instrumentation recording or enable/disable semantics. An attached non-frame handle would use the local SURFACE-002 buffer policy, not a new frame pool. |

The direct reading is a recording-control request **with** a typed report
result. It does not establish either a persistent logging switch or a
one-shot counter snapshot, or mandate that the two delivery interfaces yield
the same report. A source that merely returns these four fields without an
agreed recording and report contract would not resolve those questions. This
rules out Path B as well as Path A at this pin, even for a recording fixture.

## Available observations and why they stay separate

| Observation | Existing definition and limits |
| --- | --- |
| Delivered frames/products, destination pressure, validation rejection | `frame_delivery.cpp` increments manager-runtime counters. Delivery counts Image or Stack products committed to consumer buffers before listener entry, not successful consumer handling. No-buffer drops count eligible products with no suitable available destination, not SDK starvation or packet loss. Rejections count invalid Image input contracts or malformed Stack products, not every frame skipped by routing, dormancy or cancellation. Their sum is not a received total or an acquisition/product counter. |
| Callback and stream failure counts, latest diagnostic | Existing callback containment, stack and receiver failure paths record software outcomes. Expected cancellation and transient receive timeouts are excluded from terminal stream failures. Latest diagnostic is history, may be empty and does not clear on success. It is not detector health or a log artifact. |
| Acquisition/ownership and command outcomes | Runtime exposes current acquisition/configuration state through software Health snapshots, not a lifecycle event history. Task occupancy describes a session/active task, not a general telemetry queue. C2 produces request-specific status/actual readback (where supported); there is no aggregate command-outcome counter to substitute. |
| Backend stream statistics | `IFrameStream::statistics()` has adapter-specific coverage/reset, separate from destination delivery and reader state. Absence of a qualified native observation is not an observed zero. |

`provider_statistics` atomically samples the existing counters independently
and copies diagnostics under the runtime state lock; it is safe to read but is
not a coherent multi-counter transaction. Counters start at zero in a new
manager runtime and accumulate across acquisition generations, attachments
and Control replacement. They aggregate all admitted products for that
runtime, not all handles to a physical device. Null/foreign managers yield a
default value, not an observation of actual zero from a known manager. Health
detailed status already publishes these software observations under its own
contract. None can be encoded by overloading `size`, ID, timestamp, or
priority, and neither project diagnostics nor Health can be relabeled as a MEL
Instrumentation report. No counters, state, recording priority, reset or
clock policy are added. No provider, SDK or detector measurements or levels
are supported by Instrumentation today.

## Provider boundary and smallest follow-up

Currently Control publishes neither the channel type nor the metadata type,
and returns an empty handle for `Config` specifying Instrumentation, before
looking at listener or source. No command, listener registration, typed
metadata registration, enable/disable or detach is callable on this family.
Neither a valid UUID from another channel nor the presence of a genuine
Scheduling/Stack source bypasses that boundary. No report storage, callback
reservation, periodic worker, backend companion, matched profile SPI or
compatibility/ABI change is justified. Other channels remain unchanged.

First obtain an upstream clarification or an explicit target Skill profile
approved by its authority: **what does one successful Normal command record,
how can a consumer obtain or interpret that record through this pin, and when
does the report callback fire relative to the future?** Supply a worked
command/response/event example with the four field meanings, ID association
and clock provenance. Before admitting a priority also specify its recording
scope, lifetime/reset and rejection behavior, whether callbacks depend on
enable, and any unsolicited/periodic requirements. If telemetry requires a new
payload/accessor, resolve it upstream instead of encoding it into existing
fields. A vendor counter, by itself, answers none of these questions.

Once that contract exists, detector integrators should provide only approved
native observations or recording controls, with model/firmware/SDK provenance,
availability/unknown handling, priority support, errors, ownership and
cancellation bounds. If software measurements are approved, use the existing
provider observations where their scope and consistency match; otherwise
define the smallest new measured input. Add an optional source seam only if
needed, and review any impact on the matched module compatibility boundary.

The provider, not integrator code, would own discovery and Config admission,
handle identity/affinity, typed futures, metadata lifetime, and callback
dispatch. Reuse `ChannelCore` and the existing paths: Health for stop/drain of
periodic work **if required**, Scheduling for source admission, C2 for command
reservation before detach, and Image for generation-bound auxiliary source
retirement. Define callback admission at the actual event, pin report storage
through invocation, dispatch outside provider locks, contain exceptions, and
drain reservations on detach/Control teardown before a new attachment can
reuse the route. Preserve unavailable/reentry precedence and the local
non-frame `NotSupported` buffer contract without releasing held Image/Stack
bytes. These are reuse constraints, not implemented Instrumentation behavior.

See the [validation record](GIGE-MEL-SURFACE-INSTR-validation.md) for the
no-source regression and affected-input qualification.

[ir]: https://github.com/open-arsenal/ams-gra-hello-world-sk-interfaces-ir-mel/tree/8d9224519f12b44e0b28815755c56a32a28d24a0
[common]: https://github.com/open-arsenal/ams-gra-hello-world-sk-interfaces-common-mel/tree/f6908437d8fd2f7fb69896f9eb9cfd272d10c439
[channel]: https://github.com/open-arsenal/ams-gra-hello-world-sk-interfaces-ir-mel/blob/8d9224519f12b44e0b28815755c56a32a28d24a0/include/irmel/library/instrumentation/InstrumentationChannel.h#L17-L43
[command]: https://github.com/open-arsenal/ams-gra-hello-world-sk-interfaces-ir-mel/blob/8d9224519f12b44e0b28815755c56a32a28d24a0/include/irmel/library/instrumentation/InstrumentationLevelCmd.h#L14-L49
[priority]: https://github.com/open-arsenal/ams-gra-hello-world-sk-interfaces-ir-mel/blob/8d9224519f12b44e0b28815755c56a32a28d24a0/include/irmel/library/irmel-types/CommonIR_MEL.h#L345-L349
[request]: https://github.com/open-arsenal/ams-gra-hello-world-sk-interfaces-common-mel/blob/f6908437d8fd2f7fb69896f9eb9cfd272d10c439/include/mel/library/CommonMEL.h#L116-L126
[report]: https://github.com/open-arsenal/ams-gra-hello-world-sk-interfaces-ir-mel/blob/8d9224519f12b44e0b28815755c56a32a28d24a0/include/irmel/library/instrumentation/InstrumentationReport.h#L19-L71
[metadata]: https://github.com/open-arsenal/ams-gra-hello-world-sk-interfaces-ir-mel/blob/8d9224519f12b44e0b28815755c56a32a28d24a0/include/irmel/library/irmel-types/ChannelMetadataCapabilityType.h#L15-L44
[control]: https://github.com/open-arsenal/ams-gra-hello-world-sk-interfaces-ir-mel/blob/8d9224519f12b44e0b28815755c56a32a28d24a0/include/irmel/library/irmel-types/Control.h#L36-L52
[config]: https://github.com/open-arsenal/ams-gra-hello-world-sk-interfaces-ir-mel/blob/8d9224519f12b44e0b28815755c56a32a28d24a0/include/irmel/library/irmel-types/Config.h#L25-L62
[type]: https://github.com/open-arsenal/ams-gra-hello-world-sk-interfaces-ir-mel/blob/8d9224519f12b44e0b28815755c56a32a28d24a0/include/irmel/library/irmel-types/ChannelType.h#L13-L30
[cap]: https://github.com/open-arsenal/ams-gra-hello-world-sk-interfaces-ir-mel/blob/8d9224519f12b44e0b28815755c56a32a28d24a0/include/irmel/library/irmel-types/ChannelCapability.h#L158-L201
[factory]: https://github.com/open-arsenal/ams-gra-hello-world-sk-interfaces-ir-mel/blob/8d9224519f12b44e0b28815755c56a32a28d24a0/include/irmel/library/factory/IRFactory.h#L59-L63
[create]: https://github.com/open-arsenal/ams-gra-hello-world-sk-interfaces-ir-mel/blob/8d9224519f12b44e0b28815755c56a32a28d24a0/include/irmel/library/factory/IRCreateFunctions.h#L46-L49
[base]: https://github.com/open-arsenal/ams-gra-hello-world-sk-interfaces-ir-mel/blob/8d9224519f12b44e0b28815755c56a32a28d24a0/include/irmel/library/irmel-types/Channel.h#L26-L68