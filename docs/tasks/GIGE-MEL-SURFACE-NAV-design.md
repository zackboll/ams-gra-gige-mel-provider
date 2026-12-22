# GIGE-MEL-SURFACE-NAV — Receipt by logical Image attachment

## Baseline and pinned contract

Refreshed `origin/main` includes [QA-LIFETIME PR #100](https://github.com/zackboll/ams-gra-gige-mel-provider/pull/100).
The starting commit is `eb6824f1e19d9e54c2b248450488da1338941f05`, tree
`dd27094b55e3203402e90894f44468e01457428f`; the dedicated feature branch is
`feature/gige-mel-surface-nav`. The lifetime regressions are inherited unchanged.

The [pinned input and Image signatures](../navigation-reception.md#pinned-interface)
place the required send and registration overloads on Image. The Common MEL
report describes the MFP-supplied data and has no request ID or recipient field.
`NavigationReportResp` explicitly acknowledges that the MFA received the
report; it does not confirm physical processing. The response metadata enum
describes that registration, not support for a timestamp source or navigation
frames. The pinned declarations neither require broadcast nor identify a
transport as a navigation target. Receipt on the logical Image being addressed
is compatible with those declarations and preserves the existing legacy
attachment model.

## Admission and state

| Image route | Discovery and attached response advertisement | Send |
| --- | --- | --- |
| Legacy compatibility Image without a sink | Advertised | Validated local receipt |
| Legacy compatibility Image with a sink | Advertised | Local receipt only after the sink confirms its defined acceptance |
| Fixed Image without a sink | Advertised for each product | Validated local receipt per logical product attachment |
| Fixed Image with a device-wide sink | Not advertised; live registration returns `NotSupported` | Typed `Unsupported` before submission/commit, including a fixed plan with only one product |

The opened device's optional `INavigationSink` is resolved before initial
discovery and borrowed for the immutable device lifetime. A shared predicate
drives send admission, registration and discovery/attached capabilities. The
registration path rejects callback reentry, closing Control and detach before
capability and callback argument checks. Non-Image discovery is unchanged.

No additional validator, cache or worker is needed. Each Image object already
holds one latest accepted full report under the runtime operation lock. Input
must pass the same structural validator and have positive, strictly increasing
time on *that attachment*. Accepted values are not converted. Receiver identity,
ordering and acquisition are irrelevant, including where logical siblings share
a receiver. A sibling may independently accept the same input. Disable and
enable preserve the report; detach fences the old handle and a new attachment
has fresh state. There is no device-wide cache, implicit fan-out or deduplication.

## Response and retirement

Preparation of the callback snapshot and typed response still precedes any
legacy sink call. The latest report is committed and an eligible callback
reserved only after validation and any required sink acceptance. Rejections
have typed error futures, no successful response or callback, and no local
mutation. Retrying the same timestamp after a legacy sink failure is locally
admissible; uncertainty may still mean external effects, as in the
[existing sink contract](../navigation-backend-forwarding.md).

The reply echoes exactly the input time; `commandID` and `reqId` stay zero
(unassigned). No acknowledgement clock is invented. Dispatch is on the sender
thread outside provider locks, on the receiving Image only, and exceptions
cannot change the successful future. Registration does not replay. Detach drains
reserved callbacks before it returns; an admitted send pins Control until
dispatch completes, including when the last external owner is dropped. There
is no total callback completion ordering guarantee across sender threads.

## Provider and camera-integrator boundaries

1. **Receipt:** provider validates and admits the message.
2. **Retention:** provider records one latest accepted report for the receiving
   logical Image attachment, not for a device, transport or image frame.
3. **Forwarding:** legacy Image may submit to an optional backend sink.
4. **Sink acceptance:** the backend defines and reports acceptance; profile
   preparation alone is not acceptance. `INavigationSink`, the owned navigation
   value, `IProfileNavigationHandler` and `ProfileNavigationBridge` carry no
   logical product/attachment identity. No new ABI or profile SPI is added.
5. **Detector processing:** neither local receipt nor sink acceptance shows the
   detector applied the data. A future integrator must establish explicit
   product targets, the source protocol, ownership, bounded execution, and
   definite/uncertain outcomes before adding product-aware forwarding.
6. **Frame association:** a separate feature needs qualified clocks, integration
   event and continuity, navigation freshness and alignment. Neither timestamp
   admission nor existing `sensorNavState`/`sensorInertialState` is changed.

Instrumentation's declaration/semantics blocker and Cognex's
`TIMESTAMP_PROVENANCE_BLOCKED` status are unchanged.

## Completeness decision

The required send remains **PARTIAL**: fixed products with an ambiguous sink
still cannot submit, and physical source handling and time/association remain
unqualified. The receipt callback is **IMPLEMENTED_GENERIC**: every admitted
receipt supports registration and correct publication, independent of source
or acquisition; an unsupported send cannot create an acknowledgement obligation.
The callback rating does not certify all required Image navigation support.
Functional coverage changes from **39/94 (41.5%) to 40/94 (42.6%)**; surface
from **65/94 (69.1%) to 66/94 (70.2%)**. No other assessment or declaration
changes.