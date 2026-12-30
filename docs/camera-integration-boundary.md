# Camera integration responsibility matrix

Follow the [external integration guide](installed-profile-authoring.md) for the
supported routes, from no camera code to an installed profile or a backend adapter.

The [operation inventory](mel-traceability-evidence.md) assigns a boundary to
every applicable operation. Combined labels describe different parts or
admission branches of the same operation, not extra entries in the denominator.

| Code | Target responsibility | Examples |
| --- | --- | --- |
| A | Entirely generic provider behavior | Factories, instance and handle affinity, listener admission/drain, command translation and correlation, host buffer state and release. |
| B | Generic behavior using deployment/profile facts | Physical identity, feature aliases and units, layouts, installation/face data, calibrated optics when configuration suffices. |
| C | Generic MEL behavior with execution or live data delegated | Open/configure/readback/receive/retire, qualified time and live metadata, optional navigation ingestion, hardware BIT, source-defined stacks and tasks. |
| D | Explicit unsupported when the selected camera does not supply a capability | Unavailable actuation, telemetry and source-dependent requests: preserve state and omit advertisement. |

## Health and device diagnostics

The provider owns Health publication, admission, callbacks, lifecycle, schema-1
diagnostics, software BIT and subsystem correlation without camera-specific MEL
code. Provider initialization, committed configuration, logical acquisition
ownership, delivery history, terminal failure and unresolved retirement are
different observations. Current device reachability/condition, physical BIT,
discrete states, security audit events and NUC temperatures are unknown without
genuine sources. Unsupported registrations stay unadvertised; software BIT is
not hardware BIT. No new companion is required or available in this revision.

The [Path B design](tasks/GIGE-MEL-SURFACE-HEALTH-design.md#future-optional-diagnostic-source-not-a-public-spi)
specifies a future small read-only boundary: the adapter owns genuine,
fresh observations and bounded native lifetime; the provider validates,
constructs MEL reports, keeps independent provenance, and drains admitted
sampling before retirement. Hardware BIT execution needs its own contract.

## Unsupported optional operations

Calibration configuration/status, camera protection, erase/zeroize, LF status,
NUC temperature and candidate-object metadata need **no camera-specific code**.
The provider returns typed `Unsupported` futures with correlated rejection
status for commands and lifecycle-first `NotSupported` for registrations, and
advertises nothing. That is an intentional, correct rejection, not an
implementation (see the
[classification vocabulary](tasks/GIGE-MEL-SURFACE-OPTIONAL-design.md#classification-vocabulary)).
No source interface exists for these operations. A future integrator must first
establish applicability, exact source identity, payload semantics and units,
authorized operations, genuine outcomes and readback, ownership/timing/retirement
and discovery policy, listed per operation in the
[minimum-facts table](tasks/GIGE-MEL-SURFACE-OPTIONAL-design.md#minimum-facts-for-a-future-positive-implementation).
Erase and protection additionally require a separately authorized device contract.

## Integration routes today and next

| Area | Existing boundary and limitations | Proposed next step |
| --- | --- | --- |
| Standard camera | Named [deployment binding](deployment-configuration.md), compiled Aravis/Pleora catalog, built-in `mono_free_running_v1`, exact device ID and camera readback. The built-in policy owns aliases and units; the deployment file does not override them. | Start without a module where the policy fits; use explicit deployment facts and publication agreements where supported. Reject unproven facts. |
| Vendor-specific camera profile | [Installed matched-C++ profile SPI](installed-profile-authoring.md): model policy over the typed feature service, reusable monochrome defaults and existing lifetime pins. Build independently, then select it explicitly with an ordinary native factory. | Qualify each model/backend/firmware and actual camera timing. No stable cross-toolchain ABI, implicit discovery or arbitrary backend plug-ins. |
| Complex external device | Installed `ICameraBackend`, `ICameraDevice`, `IFrameStream` and `make_api_manager` already allow a source-level embedding consumer to compose an independent backend without implementing MEL. They do not register arbitrary external backend DSOs in the existing factory catalog. Keep vendor SDK/protocol in its adapter. | Qualify installed embedding separately; only propose a standard-factory composition path if a concrete deployment needs it. Do not expose `Runtime`, `ChannelCore`, provider test hooks or selection internals. |
| Configuration and responses | **A:** The provider owns MEL future/error translation, command-ID correlation, response eligibility and routing, callback registration/reservation, and detach/Control retirement. **C/D:** The device supplies supported configuration with the existing apply/readback interfaces, reports genuine failures and exposes actual values even after partial writes. | Use the [configuration contract](configuration.md#configuration-response-ordering); no camera SDK, profile or integration module implements MEL callback handling or receives MEL identifiers. |
| Channel buffer operations | **A:** The provider owns the Host pool for Image and source-admitted Stack. Attached C2, Health and Scheduling have no pool and return `NotSupported` without inspecting storage, after the common reentry/retirement checks. Neither the camera nor its profile implements these operations. | [SURFACE-BUFFER-AUTHORITY](mel-completion-backlog.md#gige-mel-surface-buffer-authority--inherited-scope-and-memory-types): confirm upstream inherited scope and external-memory requirements without changing the camera boundary. |
| Image products and time | Provider owns discovery, fixed product routing, copy, normalized `FrameHeader`, validation and buffer lifetime. Sources supply authoritative descriptors, pixels, readback exposure, `FrameTimestamp` and clock generation. Known policies include writable legacy Mono and explicit fixed plans, not arbitrary raw/spectral interpretation. Standard factory still fails closed without real time. | `GIGE-MEL-REF-TIME`: prove integration-start timing on the reference camera and verify exported-factory delivery. Optional raw16 or additional product mappings require a justified consumer, never a general dependency. |
| Geometry, installation and sensor metadata | Profile/session and product-specific FOV companions exist. Attachment supplies location; provider maps normalized exposure and raster facts, and does not assert calibrated install transforms or sensor state from defaults. `ILineOfSightSource` supplies independently delivered live LOS. `IStaticDefectListSource` supplies fixed-product calibration facts; the provider validates, owns and delivers them with no camera-specific MEL. Legacy known-empty remains a separate capability bit. | Supply real device provenance for the admitted profile. Distortion, other LOS families and NUC still need their own semantics and sources. Never infer LOS, band meaning or navigation state from image layout. |
| Navigation | Provider validates and retains one latest report per receiving legacy or sink-free fixed Image attachment and echoes receipt. Legacy Image requires acceptance if the installed `INavigationSink` is exposed; a fixed Image with that device-wide sink is unsupported. | Supply and independently qualify protocol, acceptance, ownership and timing for real source processing. A future fixed-product sink would need explicit logical product targeting. Receipt is not frame-associated metadata. |
| Health/BIT and protection | Common software observations, catalogue and correlation exist. No qualified detector health/BIT, protection, NUC, audit or authorization/erase seam. Diagnostics from `provider_statistics` are not detector or MEL instrumentation results. | `GIGE-MEL-SURFACE-HEALTH` then source-specific follow-ups; choose static profile data, backend observations or a narrowly justified optional interface only once semantics and advertisement are known. |
| Scheduling | The provider owns [typed admission, rejection, ack correlation and retirement](task-scheduling-provider.md). Unsupported operations never call into a source. `ITaskExecutionSource`/`ITaskExecutionSession` are optional installed seams; the only positive profile today is the recording executor. | Supply only actual capabilities, validation, admission/execution results, cancellation/retirement and authoritative observations. Resolve [profile and metadata authority](mel-completion-backlog.md#gige-mel-surface-task-authority--scheduling-profile-and-source-contracts) before advertising more. No mandatory task methods on a camera. |
| Stack and Track | Generic Stack admission/retirement/copy is reusable through installed `IStackedImageSource`; the current positive source is a recording. A Stack requires a source-formed product, not multiple Image products, receivers or bands. Track has no provider façade, source or install closure for its channel header. | Supply validated Stack descriptors and owned leases with bounded cooperative stop. For Track, obtain the [pinned audit's missing authority and source facts](tasks/GIGE-MEL-SURFACE-MISSION-design.md#minimum-facts-to-unblock-track) before defining a companion. Generic admission and lifetime remain provider responsibilities. No synthetic TSI or fabricated track data. |
| Instrumentation | No provider façade, source or install closure for its channel headers. The [pinned report audit](tasks/GIGE-MEL-SURFACE-INSTR-design.md) found no measurement payload or defined way to retrieve a recording. | Obtain the authoritative command/record/report workflow before proposing a source boundary. The provider should own MEL admission, correlation and retirement; a future detector integration should supply only approved observations/control and provenance. |

The service owns consumer listener behavior, external allocation lifetime,
explicit buffer release and coordinated DSO shutdown. The integrator implements
camera facts and device work, not the service or MEL provider surface. These are
source/matched-build contracts; this inventory adds no public interface.