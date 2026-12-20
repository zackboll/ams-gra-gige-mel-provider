#include "profiles/native_frame_policy.hpp"
#include "aravis_stream.hpp"
#include "acquisition_policy.hpp"
#include "aravis_features.hpp"
#include "aravis_private.hpp"

#ifdef GIGE_MEL_NATIVE_QUALIFICATION_TIME
#include "native_qualification_time.hpp"
#endif

#include <arpa/inet.h>
#include <dirent.h>
#include <netinet/in.h>
#include <sys/socket.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <limits>
#include <new>
#include <utility>

namespace gige_mel::backend::aravis {
namespace detail {

namespace {

namespace profile = profiles;

// ---------------------------------------------------------------------------
// Acquisition helpers (GIGE-MEL-009). Callers hold the device lock.

// A command must be a GenICam Command node that is implemented, available
// and not read-only. Nothing is executed here.
Result<ArvGcCommand*> command_node(ArvDevice* device, std::string_view name) {
    const std::string feature(name);
    ArvGcNode* node = arv_device_get_feature(device, feature.c_str());
    if (!node || !ARV_IS_GC_COMMAND(node))
        return fail(ErrorCode::unsupported, "required command '" + feature + "' is not present as a GenICam command");
    auto* feature_node = ARV_GC_FEATURE_NODE(node);
    ErrorSlot error;
    const bool implemented = arv_gc_feature_node_is_implemented(feature_node, error.out());
    if (error.failed()) return translate("query implementation of", feature, *error.take());
    const bool available = implemented && arv_gc_feature_node_is_available(feature_node, error.out());
    if (error.failed()) return translate("query availability of", feature, *error.take());
    if (!implemented || !available)
        return fail(ErrorCode::unsupported, "required command '" + feature + "' is not implemented/available");
    const auto mode = arv_gc_feature_node_get_actual_access_mode(feature_node);
    if (mode != ARV_GC_ACCESS_MODE_WO && mode != ARV_GC_ACCESS_MODE_RW)
        return fail(ErrorCode::unsupported, "command '" + feature + "' has access mode " +
                                                std::to_string(static_cast<int>(mode)) + "; write access is required");
    return ARV_GC_COMMAND(node);
}

// `outcome` becomes `uncertain` immediately BEFORE the SDK call that may have
// a camera side effect. It is a plain store (no allocation), so the state
// survives any exception while the error diagnostic is built. A failure
// before that point (command missing, unavailable or not writable; a
// throwing test hook) leaves `outcome` unchanged: no command was attempted.
// No SDK error is classified as side-effect-free: once the executor was
// called, the caller decides the outcome only on success.
Status execute_command(ArvDevice* device, std::string_view name, const TestHooks* hooks, Acquisition& outcome) {
    auto node = command_node(device, name);
    if (!node) return node.error();
    if (hooks && hooks->before_command) hooks->before_command(name, device);
    ErrorSlot error;
    outcome = Acquisition::uncertain;
    arv_gc_command_execute(node.value(), error.out());
    if (error.failed()) return translate("execute", name, *error.take());
    if (hooks && hooks->command_result)
        if (auto substituted = hooks->command_result(name, device)) return std::move(*substituted);
    return {};
}

// Public-accessor decoding of one popped buffer. Image accessors are called
// only when their documented precondition (successful 2-D image part) holds,
// so no GLib critical is provoked by an unexpected payload.
static_assert(ARV_PIXEL_FORMAT_MONO_8 == profile::pfnc_mono8 &&
              ARV_PIXEL_FORMAT_MONO_12 == profile::pfnc_mono12 &&
              ARV_PIXEL_FORMAT_MONO_16 == profile::pfnc_mono16);

profile::NativeFrameFacts decode(ArvBuffer* buffer, std::size_t capacity, ByteOrder word_order) {
    profile::NativeFrameFacts f;
    f.capacity_bytes = capacity;
    f.frame_id = arv_buffer_get_frame_id(buffer);
    const ArvBufferStatus status = arv_buffer_get_status(buffer);
    f.raw_status = static_cast<int>(status);
    switch (status) {
    case ARV_BUFFER_STATUS_SUCCESS: f.status = profile::NativeStatus::success; break;
    case ARV_BUFFER_STATUS_TIMEOUT:
    case ARV_BUFFER_STATUS_MISSING_PACKETS:
    case ARV_BUFFER_STATUS_WRONG_PACKET_ID:
    case ARV_BUFFER_STATUS_ABORTED: f.status = profile::NativeStatus::incomplete; break;
    default: f.status = profile::NativeStatus::other; break; // size mismatch, unsupported, cleared, ...
    }
    if (f.status != profile::NativeStatus::success) return f;
    const ArvBufferPayloadType payload = arv_buffer_get_payload_type(buffer);
    f.raw_payload = static_cast<int>(payload);
    f.payload = payload == ARV_BUFFER_PAYLOAD_TYPE_IMAGE ? profile::NativePayload::image
              : payload == ARV_BUFFER_PAYLOAD_TYPE_MULTIPART ? profile::NativePayload::multipart
              : (payload == ARV_BUFFER_PAYLOAD_TYPE_CHUNK_DATA || payload == ARV_BUFFER_PAYLOAD_TYPE_EXTENDED_CHUNK_DATA)
                  ? profile::NativePayload::chunk_or_extended
                  : profile::NativePayload::other;
    f.has_chunks = arv_buffer_has_chunks(buffer);
    f.parts = arv_buffer_get_n_parts(buffer);
    if (f.payload != profile::NativePayload::image || f.parts < 1) return f;
    f.part_is_2d_image = arv_buffer_get_part_data_type(buffer, 0) == ARV_BUFFER_PART_DATA_TYPE_2D_IMAGE;
    if (!f.part_is_2d_image) return f;
    f.native_format = {static_cast<std::uint32_t>(arv_buffer_get_image_pixel_format(buffer))};
    // The profile checked the native stream order at open and start. Aravis
    // supplies the image bytes unchanged, including numeric Mono32f (not named
    // in 0.8.36). PFNC itself does not give word order.
    f.representation = profile::unpacked_pfnc(f.native_format, word_order);
    gint x = 0, y = 0, w = 0, h = 0, px = 0, py = 0;
    arv_buffer_get_image_region(buffer, &x, &y, &w, &h);
    arv_buffer_get_image_padding(buffer, &px, &py);
    f.offset_x = x; f.offset_y = y; f.width = w; f.height = h; f.padding_x = px; f.padding_y = py;
    std::size_t received = 0, image = 0;
    const auto* base = static_cast<const unsigned char*>(arv_buffer_get_data(buffer, &received));
    const auto* data = static_cast<const unsigned char*>(arv_buffer_get_image_data(buffer, &image));
    f.received_bytes = received;
    f.image_bytes = image;
    if (base && data && data >= base) {
        f.data_present = true;
        f.part_offset = static_cast<std::size_t>(data - base);
    }
    return f;
}

// ---------------------------------------------------------------------------
// GVSP socket receive buffer (GIGE-MEL-019); docs/gvsp-receive-buffer.md.
// Only public SDK accessors and ordinary per-process OS facts are used: the
// stream's own port, the device's reported interface address, this
// process's /proc/self/fd entries, getsockname and getsockopt(SO_RCVBUF).

// What a GigE run requests and what the receive path later measures. The
// identification facts are captured under the device lock in start(), so the
// receiving thread never touches the ArvDevice.
std::optional<std::int64_t> read_rmem_max() {
    std::FILE* file = std::fopen("/proc/sys/net/core/rmem_max", "r");
    if (!file) return std::nullopt;
    long long value = -1;
    const bool ok = std::fscanf(file, "%lld", &value) == 1 && value >= 0;
    std::fclose(file);
    return ok ? std::optional<std::int64_t>(value) : std::nullopt;
}

struct SocketLookup {
    std::optional<std::int64_t> kernel_reported_bytes;
    std::string problem; // set when kernel_reported_bytes is absent
};

// Exactly one UDP IPv4 socket of this process bound to address:port.
// Ambiguity, absence or a failed query is a problem, never a guess.
SocketLookup lookup_receive_buffer(std::uint32_t address, std::uint16_t port) {
    SocketLookup result;
    DIR* directory = opendir("/proc/self/fd");
    if (!directory) {
        result.problem = std::string("cannot list /proc/self/fd: ") + std::strerror(errno);
        return result;
    }
    const int own = dirfd(directory);
    int matches = 0;
    int value = 0;
    while (const dirent* entry = readdir(directory)) {
        if (entry->d_name[0] < '0' || entry->d_name[0] > '9') continue;
        char* end = nullptr;
        const long parsed = std::strtol(entry->d_name, &end, 10);
        if (!end || *end != '\0' || parsed < 0 || parsed > std::numeric_limits<int>::max()) continue;
        const int fd = static_cast<int>(parsed);
        if (fd == own) continue;
        int type = 0, protocol = 0;
        socklen_t length = sizeof type;
        if (getsockopt(fd, SOL_SOCKET, SO_TYPE, &type, &length) != 0 || type != SOCK_DGRAM) continue;
        length = sizeof protocol;
        if (getsockopt(fd, SOL_SOCKET, SO_PROTOCOL, &protocol, &length) != 0 || protocol != IPPROTO_UDP) continue;
        sockaddr_in local{};
        socklen_t local_length = sizeof local;
        if (getsockname(fd, reinterpret_cast<sockaddr*>(&local), &local_length) != 0 || local.sin_family != AF_INET)
            continue;
        if (ntohs(local.sin_port) != port || local.sin_addr.s_addr != address) continue;
        int reported = 0;
        length = sizeof reported;
        if (getsockopt(fd, SOL_SOCKET, SO_RCVBUF, &reported, &length) != 0) {
            result.problem = std::string("getsockopt(SO_RCVBUF) failed: ") + std::strerror(errno);
            closedir(directory);
            return result;
        }
        ++matches;
        value = reported;
    }
    closedir(directory);
    char text[INET_ADDRSTRLEN] = "?";
    in_addr in{};
    in.s_addr = address;
    inet_ntop(AF_INET, &in, text, sizeof text);
    const std::string where = std::string(text) + ":" + std::to_string(port);
    if (matches == 1) result.kernel_reported_bytes = value;
    else if (matches == 0) result.problem = "no UDP IPv4 socket of this process is bound to " + where;
    else result.problem = std::to_string(matches) + " UDP sockets of this process are bound to " + where + " (ambiguous)";
    return result;
}

} // namespace

// ---------------------------------------------------------------------------
// Acquisition ownership (GIGE-MEL-009); docs/aravis-integration.md,
// "Acquisition ownership and retirement", is the normative description.
//
// Strong references (no cycles):
//   AravisDevice ──┐
//   AravisStream ──┴─> DeviceCore ─> Run (active / most recent) ─> ArvStream ─> ArvDevice
//   AravisStream ────> Run (its own most recent)                  (until retirement)
//   lease owner (LeasedBuffer) ─> Run, and owns exactly one popped ArvBuffer
// A Run references no DeviceCore, wrapper or lease. Retirement drops
// Run::stream, so outstanding leases keep only their own SDK buffer storage
// and the small Run record, never the native stream, receiver or device.
//
// Locks: DeviceCore::mutex (D) serializes native feature I/O and every
// acquisition transition (start, stop/retirement, close). Run::mutex (R)
// guards the run's stream pointer, retirement, in-flight native waits and
// lease accounting. AravisStream::mutex_ (W) guards only the wrapper's run
// pointer and is held briefly, never while acquiring D or R. Order: D -> R.
// receive() and lease release take only R and never wait for D, so stop() and
// close(), which hold D while waiting (at most one polling slice) for in-flight
// native waits and while the SDK finalizer joins its receiver, cannot deadlock
// with them. No native wait happens while R is held.

struct ReceiveBufferProbe {
    std::int64_t requested_bytes{0};
    std::optional<std::int64_t> sdk_property_bytes;
    std::uint16_t port{0};
    std::optional<std::uint32_t> interface_ipv4; // network byte order
    std::string setup_problem;                   // non-empty: unobservable from the start
};

struct Run {
    Run(std::uint64_t stream_gen, std::uint64_t config_gen, const CameraConfiguration& frozen, std::size_t buffers,
        std::size_t bytes)
        : stream_generation(stream_gen), configuration_generation(config_gen), configuration(frozen),
          buffer_count(buffers), buffer_bytes(bytes) {}
    const std::uint64_t stream_generation;
    const std::uint64_t configuration_generation;
    const CameraConfiguration configuration; // frozen from start()'s fresh readback
    PixelRepresentation representation{mono8}; // fixed before run publication
    StreamId source{};
    ImageProductId product{};
    std::optional<profiles::NativeImageTransport> multipart; // immutable after staging
    std::optional<std::uint32_t> native_channel;
    TimestampPath timestamp_path{TimestampPath::unverified};
    std::uint64_t payload_occurrence{}; // single receive owner, reset on each run
#ifdef GIGE_MEL_NATIVE_QUALIFICATION_TIME
    native_qualification::Mode qualification_mode{native_qualification::Mode::absent};
#endif
    using Pending = std::array<std::optional<ObservedFrame>, profiles::max_native_image_components - 1>;
    Pending pending; // R; at most one pop, in declaration order
    struct Destination {
        std::uint32_t channel;
        std::int64_t address;
    };
    std::optional<Destination> destination;
    const std::size_t buffer_count;
    const std::size_t buffer_bytes;

    std::atomic<bool> cancel{false}; // request_stop/stop/close: receive returns promptly
    std::mutex mutex;                // R
    std::condition_variable idle;    // waiters dropped to zero
    GObjectPtr<ArvStream> stream;    // null after retirement
    bool retired{false};
    std::atomic<bool> closed{false}; // retired by logical device close
    unsigned waiters{0};             // receive slices inside a native pop
    std::size_t outstanding{0};      // pool buffers held by leases
    bool starved{false};             // current pool-starvation episode already counted

    // GIGE-MEL-019. Written by start() under D before publication, then only
    // by the receiving thread, which claims the single measurement with
    // `receive_buffer_claimed`. Readers copy `receive_buffer` under R.
    ReceiveBufferProbe receive_buffer_probe;              // immutable after start()
    ReceiveBufferObservation receive_buffer;              // R
    std::atomic<bool> receive_buffer_claimed{false};      // at most one measurement per native stream
};

std::uint64_t active_generation_locked(const DeviceCore& core) noexcept {
    return core.active.front()->stream_generation;
}

// One bounded AcquisitionStop attempt (device lock held, device present): a
// single SDK command, no internal retry loop. Success clears the current
// uncertainty and marks an unreported historical failure recovered. Any
// failure - before or after execution - leaves the outcome `uncertain`,
// because the caller is retiring (or has retired) the receiver while the
// camera may still be acquiring.
Status stop_command_locked(DeviceCore& core, const char* recovered_by) {
    if (core.lost()) return control_loss_error(); // no command/reclaim after confirmed loss
    auto stopped = execute_command(core.device.get(), "AcquisitionStop", core.hooks.get(), core.acquisition);
    if (!stopped) {
        core.acquisition = Acquisition::uncertain;
        return stopped;
    }
    core.acquisition = Acquisition::none;
    core.owner = 0;
    if (core.fault && !core.fault->recovered_by) core.fault->recovered_by = recovered_by;
    return {};
}

namespace {

// Keeps the first unrecovered failure of the void stop() interface for one
// report by close(). A new failure after a recovered one is chained onto it,
// so neither episode is lost and the report reflects the latest outcome.
void record_fault(DeviceCore& core, Error error) {
    if (core.fault && !core.fault->recovered_by) return; // same unresolved episode
    if (core.fault)
        error.message = core.fault->error.message + "; recovered by " + core.fault->recovered_by + "; later: " +
                        error.message;
    core.fault = DeviceCore::Fault{std::move(error), nullptr};
}

} // namespace

namespace {
void cleanup_destination(DeviceCore&, Run::Destination) noexcept;

void cancel_run(Run& run) noexcept {
    run.cancel.store(true);
    if (!run.multipart) return;
    Run::Pending retired;
    {
        std::lock_guard lock(run.mutex);
        retired.swap(run.pending);
    }
    // Lease destruction may take R to return the buffer.
}

// Retire one receiver without touching camera acquisition commands. D is held.
void retire_receiver(DeviceCore& core, Run& run) noexcept {
    cancel_run(run);
    GObjectPtr<ArvStream> stream;
    {
        std::unique_lock lock(run.mutex);
        run.retired = true;
        run.idle.wait(lock, [&] { return run.waiters == 0; });
        stream = std::move(run.stream);
    }
    stream.reset(); // synchronous SDK finalization (sole strong reference)
    if (run.destination) cleanup_destination(core, *run.destination);
}

constexpr auto selector_feature = "ArvGevStreamChannelSelector";
constexpr auto count_feature = "ArvGevStreamChannelCount";
constexpr auto destination_address = "ArvGevSCDA";
constexpr auto destination_port = "ArvGevSCPHostPort";

void fence_setup(DeviceCore& core, Error error) noexcept {
    core.setup_fenced = true;
    if (!core.setup_fault) core.setup_fault.emplace(std::move(error));
}

Error context(Error error, std::string message) {
    error.message = std::move(message) + ": " + error.message;
    return error;
}

Status checked_write(AravisDeviceFeatures& features, const char* name, std::int64_t value) {
    if (auto status = features.write_integer(name, value); !status) return status;
    auto actual = features.read_integer(name);
    if (!actual) return actual.error();
    if (actual.value() != value)
        return fail(ErrorCode::io_error, std::string(name) + " readback mismatch: expected " +
                    std::to_string(value) + ", got " + std::to_string(actual.value()));
    return {};
}

// The original selector is saved before attempting a write. Verify restoration
// even when selection or the operation returns an error or throws. D is held.
template <class Operation>
Status with_channel(DeviceCore& core, std::uint32_t channel, Operation operation) {
    if (core.lost()) return control_loss_error();
    AravisDeviceFeatures features(core.device.get());
    auto original = features.read_integer(selector_feature);
    if (!original) return original.error();
    const bool change = original.value() != channel;
    const auto restore = [&]() {
        if (core.lost()) {
            if (change) fence_setup(core, context(control_loss_error(), "Cannot restore native selector"));
            return;
        }
        if (!change) {
            auto current = features.read_integer(selector_feature);
            if (current && current.value() == original.value()) return;
        }
        if (auto status = checked_write(features, selector_feature, original.value()); !status)
            fence_setup(core, context(status.error(), "Native selector restoration failed"));
    };
    Status result;
    try {
        if (change) result = checked_write(features, selector_feature, channel);
        if (result) result = core.lost() ? Status(control_loss_error()) : operation(features);
    } catch (...) {
        try { restore(); } catch (...) { core.setup_fenced = true; }
        throw;
    }
    try { restore(); } catch (...) { core.setup_fenced = true; throw; }
    if (!result) {
        auto error = context(result.error(), "Native channel " + std::to_string(channel));
        if (core.setup_fenced && core.setup_fault) error.message += "; " + core.setup_fault->message;
        return error;
    }
    if (core.setup_fenced) return setup_refusal(core);
    if (core.lost()) return control_loss_error();
    return {};
}

void cleanup_destination(DeviceCore& core, Run::Destination destination) noexcept {
    try {
        auto status = with_channel(core, destination.channel, [&](AravisDeviceFeatures& features) -> Status {
            // The SDK finalizer clears only the port. Also handle an incomplete
            // SDK creation or an unreported finalizer failure before restoring IP.
            auto port = features.read_integer(destination_port);
            if (!port) return port.error();
            if (port.value() != 0) {
                if (core.lost()) return control_loss_error();
                if (auto cleared = checked_write(features, destination_port, 0); !cleared) return cleared;
            }
            auto address = features.read_integer(destination_address);
            if (!address) return address.error();
            if (address.value() == destination.address) return {};
            if (core.lost()) return control_loss_error();
            return checked_write(features, destination_address, destination.address);
        });
        if (!status) fence_setup(core, context(status.error(), "Native destination cleanup could not be verified"));
    } catch (...) { core.setup_fenced = true; }
}
} // namespace

Error setup_refusal(const DeviceCore& core) {
    return fail(ErrorCode::invalid_state, "Aravis native selector or destination state is uncertain; close explicitly" +
                (core.setup_fault ? ": " + core.setup_fault->message : std::string{}));
}

Status discover_native_images_locked(DeviceCore& core) {
    auto plan = core.policy->native_image_plan();
    if (!plan) {
        if (profiles::image_timing_handler(*core.policy))
            return fail(ErrorCode::unsupported, "Profile timing configuration requires a fixed native image plan");
        return {};
    }
    if (!ARV_IS_GV_DEVICE(core.device.get()) || plan->transports.empty() ||
        plan->transports.size() > maximum_image_transports)
        return fail(ErrorCode::unsupported, "The profile needs a bounded GigE native image transport plan");
    if (plan->join_while_acquiring && (!plan->select_while_acquiring || !plan->retire_while_acquiring))
        return fail(ErrorCode::unsupported, "Aravis live join requires live selection and independent retirement, including setup rollback");
    // 0.8.36's unconditional raw port clear in arv_gv_stream_finalize runs
    // even if Stop fails or control is lost. There is no supported local-only
    // release operation. No whole-group companion or strict plan is admitted.
    if (!plan->retire_while_acquiring)
        return fail(ErrorCode::unsupported, "Aravis 0.8.36 cannot guarantee stopped-only retirement: its GVSP finalizer writes the destination port even after an unconfirmed AcquisitionStop");
    if (!plan->select_while_acquiring)
        return fail(ErrorCode::unsupported, "Aravis independent retirement requires live selection for checked destination restoration");
    if (core.lost()) return control_loss_error();
    AravisDeviceFeatures features(core.device.get());
    auto count = features.read_integer(count_feature);
    if (!count) return count.error();
    StreamTopology topology;
    for (const auto& entry : plan->transports) {
        if (entry.channel >= count.value() || entry.channel > UINT16_MAX ||
            std::count_if(plan->transports.begin(), plan->transports.end(),
                          [&](const auto& other) { return other.channel == entry.channel; }) != 1)
            return fail(ErrorCode::invalid_argument, "Invalid or duplicate native stream channel in profile");
        if (auto valid = profiles::validate_native_transport(entry); !valid) return valid;
        topology.streams.push_back({entry.source});
        for (const auto& c : entry.components) topology.products.push_back(c.image);
    }
    if (auto valid = validate_stream_topology(topology); !valid) return valid;
    // Optional timing companion: requires an explicitly declared multi-
    // transport scope over this exact topology. Its absence preserves fixed
    // timing and every existing rejection.
    const auto* timing = profiles::image_timing_handler(*core.policy);
    if (timing) {
        if (auto valid = validate_image_timing_support(topology, timing->image_timing_support()); !valid)
            return fail(ErrorCode::unsupported, "Invalid profile timing declaration: " + valid.error().message);
        core.timing_policy = timing;
    }
    for (const auto& entry : plan->transports) {
        if (auto verified = with_channel(core, entry.channel, [&](AravisDeviceFeatures& selected) {
                return core.policy->verify_native_image(selected, entry);
            }); !verified) return verified;
    }
    if (core.lost()) return control_loss_error();
    if (timing) {
        // read_image_timing_locked validates against the admitted topology and
        // plan; publish neither unless the admission readback is valid.
        core.topology = topology;
        core.image_plan = plan;
        auto actual = read_image_timing_locked(core);
        if (!actual) {
            core.topology = {};
            core.image_plan.reset();
            core.timing_policy = nullptr;
            return actual.error();
        }
        core.admitted_timing = std::move(actual).value();
    }
    core.image_bytes = std::make_shared<std::atomic<std::size_t>>(0);
    core.topology = std::move(topology);
    core.image_plan = std::move(plan);
    return {};
}

namespace {
// Borrowed access for one profile timing call. Selection is offered only with
// the existing checked save/select/restore and only for transports in the
// admitted plan. No receiver, destination or acquisition command is involved.
template <class Operation>
auto with_timing_access(DeviceCore& core, Operation operation) {
    AravisDeviceFeatures features(core.device.get());
    const auto check = [&core]() -> Status {
        if (core.lost()) return control_loss_error();
        if (core.setup_fenced) return setup_refusal(core);
        return {};
    };
    profiles::ImageTimingAccess access{features,
        [&core, &check](StreamId source, const std::function<Status(device_features::IDeviceFeatures&)>& op) -> Status {
            if (auto ok = check(); !ok) return ok;
            if (!core.active.empty() && !core.image_plan->select_while_acquiring)
                return fail(ErrorCode::invalid_state, "Native timing selection is not allowed during acquisition");
            const auto entry = std::ranges::find(core.image_plan->transports, source, &profiles::NativeImageTransport::source);
            if (entry == core.image_plan->transports.end()) return fail(ErrorCode::invalid_argument, "Unknown timing transport");
            return with_channel(core, entry->channel, [&](AravisDeviceFeatures& selected) { return op(selected); });
        },
        check,
        [&core, &check](std::string_view feature) -> Status {
            if (auto ok = check(); !ok) return ok;
            if (core.hooks && core.hooks->before_write) core.hooks->before_write(feature, core.device.get());
            return check();
        }};
    return operation(access);
}

Status timing_admission(const DeviceCore& core) {
    if (core.lost()) return control_loss_error();
    if (!core.device) return fail(ErrorCode::disconnected, "Aravis device is logically closed");
    if (!core.timing_policy || !core.image_plan) return fail(ErrorCode::unsupported, "The profile declares no timing configuration");
    if (core.setup_fenced) return setup_refusal(core);
    if (core.acquisition == Acquisition::uncertain) return uncertain_refusal(core, "native timing access refused");
    return {};
}
} // namespace

// Device lock held. Fresh, validated, complete readback; read-only.
Result<ImageTimingSnapshot> read_image_timing_locked(DeviceCore& core) {
    if (auto ok = timing_admission(core); !ok) return ok.error();
    auto actual = with_timing_access(core, [&](profiles::ImageTimingAccess& access) {
        return core.timing_policy->read_image_timing(access);
    });
    if (!actual) return actual.error();
    if (core.lost()) return control_loss_error();
    if (core.setup_fenced) return setup_refusal(core); // selector restoration failure during the read
    if (auto valid = validate_image_timing(core.topology, core.timing_policy->image_timing_support(), actual.value()); !valid)
        return fail(ErrorCode::io_error, "Profile timing readback is invalid: " + valid.error().message);
    return actual;
}

// Device lock held. Requires no receiver and no unresolved command. Never
// starts, stops or creates a receiver; the caller reads back afterwards.
Status apply_image_timing_locked(DeviceCore& core, const ImageTimingSnapshot& desired) {
    if (auto ok = timing_admission(core); !ok) return ok;
    if (!core.active.empty())
        return fail(ErrorCode::invalid_state, "Native acquisition owns this device; nothing was written");
    if (core.acquisition != Acquisition::none) return uncertain_refusal(core, "nothing was written");
    const auto& support = core.timing_policy->image_timing_support();
    if (auto valid = validate_image_timing(core.topology, support, desired); !valid) return valid;
    if (std::ranges::any_of(support, [](const auto& entry) {
            return entry.frame_rate == TimingControl::fixed || entry.exposure == TimingControl::fixed;
        })) {
        auto current = read_image_timing_locked(core);
        if (!current) return context(current.error(), "Cannot establish a fixed timing baseline");
        if (auto valid = validate_image_timing(core.topology, support, desired, &current.value()); !valid) return valid;
    }
    struct Invalidate {
        DeviceCore& core;
        ~Invalidate() { core.admitted_timing.reset(); } // a write may have changed native timing
    } invalidate{core};
    auto status = with_timing_access(core, [&](profiles::ImageTimingAccess& access) {
        return core.timing_policy->apply_image_timing(access, desired);
    });
    if (status && core.lost()) return control_loss_error();
    if (status && core.setup_fenced) return setup_refusal(core);
    return status;
}

// Retires every active receiver (device lock held, native device still open).
// Order:
//   1. cancel: receive returns within one polling slice;
//   2. AcquisitionStop through the SDK; a failure leaves the outcome
//      `uncertain` (never hidden) and is recorded for close(), or handed to
//      close() itself through `close_failure`;
//   3. mark retired, take the stream out, and wait (at most one slice) until
//      no receive is inside a native pop; lease releases now free storage;
//   4. drop the last native-stream reference: the SDK finalizer joins its own
//      receiver (Fake) or stops the receiver and writes the stream-channel
//      register (GigE) while this device's lock and reservation are held;
//      queued buffers are freed by that finalizer, leased ones by their lease.
// No second explicit thread stop is issued; arv_shutdown() is never called.
// The receiver is retired whatever the command outcome. Until AcquisitionStop
// succeeds the outcome is `uncertain` (plain stores made before the command,
// so an exception while describing a failure cannot lose them). The legacy
// wrapper can retry; fixed receivers defer recovery to explicit device close.
void retire_locked(DeviceCore& core, bool closing, std::optional<Error>* close_failure) noexcept {
    if (core.active.empty()) return;
    const auto generation = active_generation_locked(core);
    for (const auto& run : core.active) {
        if (closing) run->closed.store(true);
        cancel_run(*run);
    }
    core.acquisition = Acquisition::uncertain;
    core.attempted = "AcquisitionStop";
    core.attempted_generation = generation;
    if (core.device && !core.lost()) {
        try {
            if (auto stopped = stop_command_locked(core, "a later successful AcquisitionStop"); !stopped) {
                Error failure{stopped.error().code, stopped.error().message + " (stream generation " +
                                                        std::to_string(generation) +
                                                        "); local stream resources were retired anyway"};
                if (close_failure) *close_failure = std::move(failure);
                else record_fault(core, std::move(failure));
            }
        } catch (...) {
            // Allocation failure while describing the error: the outcome
            // stays `uncertain`; keep retiring.
        }
    }
    for (const auto& run : core.active) retire_receiver(core, *run);
    core.active.clear();
}

// Admission refusal while an acquisition-command outcome is uncertain (device
// lock held). Built only on the refusal path; `what` says what was refused.
Error uncertain_refusal(const DeviceCore& core, const std::string& what) {
    std::string message = "the outcome of " + std::string(core.attempted ? core.attempted : "an acquisition command") +
                          " (stream generation " + std::to_string(core.attempted_generation) +
                          ") is uncertain, so the camera may still be acquiring; configuration and acquisition are refused " +
                          (core.image_plan ? std::string("until explicit device close; ") :
                              "until stop() on the stream that owns this outcome succeeds in AcquisitionStop, or the device is closed; ") + what;
    if (core.fault && !core.fault->recovered_by) message += "; last failure: " + core.fault->error.message;
    return fail(ErrorCode::invalid_state, std::move(message));
}

namespace {

using Clock = std::chrono::steady_clock;
// Longest single native timed pop; bounds cancellation latency.
constexpr std::chrono::milliseconds receive_polling_slice{5};
// Process-wide, so generations are distinct across wrappers and devices.
std::atomic<std::uint64_t> stream_generations{0};

// The FrameLease owner: the Run record plus exactly one popped SDK buffer
// (transfer full from arv_stream_*pop_buffer). No wrapper, device or stream
// pointer is captured. Release is nonthrowing and runs on any thread:
//   run still active -> arv_stream_push_buffer() requeues it exactly once;
//   run retired      -> g_object_unref() frees it exactly once.
// A retired run has no stream, so the buffer can never enter a later run.
struct NativePixels {
    NativePixels(std::shared_ptr<std::atomic<std::size_t>> ledger, std::size_t n)
        : bytes(n), budget(std::move(ledger)), data(g_try_malloc(n)) {
        if (data) budget->fetch_add(bytes);
    }
    ~NativePixels() {
        if (!data) return;
        g_free(data);
        budget->fetch_sub(bytes);
    }
    NativePixels(const NativePixels&) = delete;
    NativePixels& operator=(const NativePixels&) = delete;
    const std::size_t bytes;
    const std::shared_ptr<std::atomic<std::size_t>> budget;
    void* const data;
};

struct LeasedBuffer {
    LeasedBuffer(std::shared_ptr<Run> owner, ArvBuffer* leased) noexcept : run(std::move(owner)), buffer(leased) {}
    ~LeasedBuffer() {
        if (auto live = run.lock()) {
            std::lock_guard lock(live->mutex);
            if (!live->retired && live->stream && (!live->multipart || !live->cancel.load()))
                arv_stream_push_buffer(live->stream.get(), buffer);
            else g_object_unref(buffer);
            --live->outstanding;
            live->starved = false;
        } else g_object_unref(buffer);
    }
    LeasedBuffer(const LeasedBuffer&) = delete;
    LeasedBuffer& operator=(const LeasedBuffer&) = delete;
    // The SDK buffer owns its bytes/budget ticket. Pending sibling leases
    // cannot keep the run (or its SDK stream/device) alive through a cycle.
    std::weak_ptr<Run> run;
    ArvBuffer* buffer;
};

// The SDK gives pointers into its allocation. Use numeric addresses to reject
// an out-of-range pointer without subtraction on unrelated C++ pointers;
// construct the final views only from the SDK-owned base after validation.
Result<profiles::ValidatedImages> decode_multipart(ArvBuffer* buffer, const Run& run,
                                                  const std::byte*& base, NativePayloadTimestampObservation& timing) {
    profiles::NativePayloadFacts f;
    f.category = arv_buffer_get_payload_type(buffer) == ARV_BUFFER_PAYLOAD_TYPE_MULTIPART
        ? profiles::NativePayload::multipart : profiles::NativePayload::other;
    f.status = arv_buffer_get_status(buffer) == ARV_BUFFER_STATUS_SUCCESS
        ? profiles::NativeStatus::success : profiles::NativeStatus::other;
    f.capacity = run.buffer_bytes;
    f.source = run.source;
    f.stream_generation = run.stream_generation;
    f.configuration_generation = run.configuration_generation;
    const auto validate = [&] {
        return profiles::validate_native_payload(*run.multipart, f, run.stream_generation, run.configuration_generation);
    };
    if (f.status != profiles::NativeStatus::success || f.category != profiles::NativePayload::multipart)
        return fail(ErrorCode::io_error, "Unqualified Aravis multipart buffer (status " +
            std::to_string(arv_buffer_get_status(buffer)) + ", payload " +
            std::to_string(arv_buffer_get_payload_type(buffer)) + ")");
    f.has_chunks = arv_buffer_has_chunks(buffer);
    base = static_cast<const std::byte*>(arv_buffer_get_data(buffer, &f.received));
    // Every fixed receiver queues only our arv_buffer_new_full allocations.
    // Verify the public data getter against that exact original allocation.
    const auto* allocation = static_cast<const NativePixels*>(arv_buffer_get_user_data(buffer));
    if (!base || !allocation || base != allocation->data || f.capacity != allocation->bytes ||
        f.received > f.capacity || f.received != run.multipart->received_bytes || f.has_chunks)
        return fail(ErrorCode::io_error, "Invalid Aravis multipart backing extent or chunks");
    f.frame_id = arv_buffer_get_frame_id(buffer);
    f.sdk_timestamp = arv_buffer_get_timestamp(buffer);
    f.sdk_system_timestamp = arv_buffer_get_system_timestamp(buffer);
    const auto n = arv_buffer_get_n_parts(buffer);
    std::array<profiles::NativeComponentFacts, profiles::max_native_image_components> parts;
    if (n != run.multipart->components.size() || n > parts.size())
        return fail(ErrorCode::io_error, "Unexpected Aravis multipart component count");
    for (guint i = 0; i < n; ++i) {
        auto& part = parts[i];
        part.identity = {profiles::ComponentIdentityKind::data_purpose, arv_buffer_get_part_component_id(buffer, i)};
        part.image_2d = arv_buffer_get_part_data_type(buffer, i) == ARV_BUFFER_PART_DATA_TYPE_2D_IMAGE;
        if (!part.image_2d) return fail(ErrorCode::unsupported, "Not an Aravis multipart 2-D image");
        part.format = {arv_buffer_get_part_pixel_format(buffer, i)};
        // The selected profile verifies the stream-wide word order at open and
        // start. This contract requires all word images to use that order.
        part.word_order = part.format.code == profiles::pfnc_mono8 ? ByteOrder::not_applicable : run.representation.sample.byte_order;
        gint x{}, y{}, w{}, h{}, px{}, py{};
        arv_buffer_get_part_region(buffer, i, &x, &y, &w, &h);
        arv_buffer_get_part_padding(buffer, i, &px, &py);
        part.width = w; part.height = h; part.x = x; part.y = y;
        if (w <= 0 || h <= 0 || px < 0 || py != 0) return fail(ErrorCode::io_error, "Invalid Aravis multipart geometry or padding");
        const auto layout = image_layout(profiles::unpacked_pfnc(part.format, part.word_order),
                                         static_cast<std::uint32_t>(w), static_cast<std::uint32_t>(h));
        const auto stride = layout ? checked_size_sum(layout->row_bytes, static_cast<std::size_t>(px)) : std::nullopt;
        if (!stride) return fail(ErrorCode::io_error, "Invalid Aravis multipart stride or PFNC");
        part.stride = *stride;
        const auto address = reinterpret_cast<std::uintptr_t>(arv_buffer_get_part_data(buffer, i, &part.length));
        const auto origin = reinterpret_cast<std::uintptr_t>(base);
        if (address < origin || address - origin > f.received)
            return fail(ErrorCode::io_error, "Aravis part pointer outside received backing");
        part.offset = address - origin;
    }
    f.components = std::span(parts).first(n);
    auto admitted = validate();
    if (admitted) timing = {run.source, run.stream_generation, f.frame_id, 0, run.native_channel,
                            f.category, f.sdk_timestamp, f.sdk_system_timestamp, run.timestamp_path};
    return admitted;
}

NativeTimestampObservation component_observation(const NativePayloadTimestampObservation& payload,
                                                 const FrameDescriptor& d, profiles::NativeComponentIdentity id) noexcept {
    return {payload, d.product, id, d.configuration_generation, d.configuration, d.representation, d.row_stride_bytes};
}

// GIGE-MEL-019. Device lock held; the native stream exists and no buffer is
// queued yet. A non-GigE stream is left completely untouched. For an
// ArvGvStream: FIXED policy with the request, then the public facts the
// measurement needs. Nothing here can fail acquisition: a fact that cannot be
// read makes the later observation `unknown`.
void configure_receive_buffer(Run& run, ArvDevice* device, const TestHooks& hooks) {
    ArvStream* stream = run.stream.get();
    if (ARV_IS_FAKE_STREAM(stream)) run.timestamp_path = TimestampPath::pinned_fake_fill_host_wall_clock;
    ReceiveBufferObservation& seen = run.receive_buffer;
    seen.stream_generation = run.stream_generation;
    if (!ARV_IS_GV_STREAM(stream) || !ARV_IS_GV_DEVICE(device)) {
        seen.state = ReceiveBufferState::not_applicable;
        seen.detail = std::string("not a GigE Vision stream (") + G_OBJECT_TYPE_NAME(stream) +
                      "); no receive-buffer property was set";
        return;
    }
    auto& probe = run.receive_buffer_probe;
    probe.requested_bytes = hooks.gvsp_receive_buffer_request_bytes.value_or(gvsp_receive_buffer_request_bytes);
    probe.requested_bytes = std::clamp<std::int64_t>(probe.requested_bytes, 1, std::numeric_limits<gint>::max());
    g_object_set(stream, "socket-buffer", ARV_GV_STREAM_SOCKET_BUFFER_FIXED, "socket-buffer-size",
                 static_cast<gint>(probe.requested_bytes), nullptr);
    gint policy = -1, size = -1;
    g_object_get(stream, "socket-buffer", &policy, "socket-buffer-size", &size, nullptr);
    probe.sdk_property_bytes = size;
    if (policy != ARV_GV_STREAM_SOCKET_BUFFER_FIXED || size != probe.requested_bytes)
        probe.setup_problem = "the SDK property readback (policy " + std::to_string(policy) + ", size " +
                              std::to_string(size) + ") differs from the request";
    probe.port = arv_gv_stream_get_port(ARV_GV_STREAM(stream));
    GSocketAddress* local = arv_gv_device_get_interface_address(ARV_GV_DEVICE(device)); // transfer none
    if (local && G_IS_INET_SOCKET_ADDRESS(local)) {
        GInetAddress* address = g_inet_socket_address_get_address(G_INET_SOCKET_ADDRESS(local));
        if (address && g_inet_address_get_family(address) == G_SOCKET_FAMILY_IPV4 &&
            g_inet_address_get_native_size(address) == sizeof(std::uint32_t)) {
            std::uint32_t raw = 0;
            std::memcpy(&raw, g_inet_address_to_bytes(address), sizeof raw);
            probe.interface_ipv4 = raw;
        }
    }
    if (probe.setup_problem.empty() && !probe.interface_ipv4)
        probe.setup_problem = "the device reported no IPv4 interface address for the stream socket";
    if (probe.setup_problem.empty() && probe.port == 0) probe.setup_problem = "the SDK reported stream port 0";
    seen.state = ReceiveBufferState::pending;
    seen.requested_bytes = probe.requested_bytes;
    seen.sdk_property_bytes = probe.sdk_property_bytes;
    seen.detail = "requested; measured after the first received buffer of this stream";
}

// Receiving thread, NO adapter lock held, at most once per native stream
// (after the first popped buffer, when the pinned SDK has applied the size).
// The stream is pinned for the call by the caller's waiter count.
void measure_receive_buffer(Run& run, const TestHooks& hooks) {
    if (run.receive_buffer_claimed.exchange(true)) return;
    const auto& probe = run.receive_buffer_probe;
    {
        std::lock_guard lock(run.mutex);
        if (run.receive_buffer.state != ReceiveBufferState::pending) return; // not GigE
    }
    std::optional<std::int64_t> reported;
    std::string problem = probe.setup_problem;
    if (problem.empty()) {
        std::uint16_t port = probe.port;
        if (hooks.receive_buffer_lookup_port) port = hooks.receive_buffer_lookup_port(port);
        auto found = lookup_receive_buffer(*probe.interface_ipv4, port);
        reported = found.kernel_reported_bytes;
        problem = found.problem;
    }
    auto observation = assess_receive_buffer(run.stream_generation, probe.requested_bytes, probe.sdk_property_bytes,
                                             reported, read_rmem_max(), problem);
    const auto warning = receive_buffer_warning(observation);
    observation.warned = !warning.empty();
    {
        std::lock_guard lock(run.mutex);
        run.receive_buffer = observation;
    }
    if (!warning.empty()) {
        std::cerr << warning << std::endl;
        if (hooks.receive_buffer_warning) hooks.receive_buffer_warning(warning);
    }
}

// Process-wide, never reused, never 0: a stable private recovery identity for
// each wrapper, compared under the device lock. It is a number, not a
// pointer, so no dangling reference or ownership cycle can arise.
std::atomic<std::uint64_t> stream_tokens{0};

// Lightweight wrapper. create_stream() performs no native work; legacy start()
// creates a FRESH native stream and pool. Selected acquisition stages fixed
// wrappers and publishes their runs only after successful setup. One camera-wide
// command owner serves all active receivers. Statistics are per wrapper and
// accumulate across its runs (fixed wrappers represent just one run).
class AravisStream final : public IFrameStream {
public:
    explicit AravisStream(std::shared_ptr<DeviceCore> core, bool fixed = false)
        : core_(std::move(core)), token_(stream_tokens.fetch_add(1) + 1), fixed_(fixed) {}
    // The caller has joined its receiving thread. Destruction makes the same
    // bounded attempt as stop(); if it fails, the outcome stays uncertain and
    // is NOT handed to another wrapper: only close() can then resolve it.
    ~AravisStream() override { if (!fixed_ || run_) stop(); }
    AravisStream(const AravisStream&) = delete;
    AravisStream& operator=(const AravisStream&) = delete;

    Status start(std::uint64_t configuration_generation) override;
    Result<FrameLease> receive(std::chrono::milliseconds timeout) override { return receive_observed(timeout, nullptr); }
    // GIGE-MEL-010 read-only observation: the SAME receive; when `observed`
    // is non-null and a lease is returned, it holds SDK facts read from that
    // lease's buffer on this (receiving) thread. Never touches the timestamp
    // in the descriptor, the buffer, the pool or the release order.
    Result<FrameLease> receive_observed(std::chrono::milliseconds timeout, NativeTimestampObservation* observed);

    void request_stop() noexcept override {
        if (const auto run = current()) cancel_run(*run);
    }

    // Retire only this run, stopping the camera if it is the last active run.
    // Legacy wrappers alone support their historical same-wrapper recovery.
    void stop() noexcept override { stop_impl(); }

    void publish(const std::shared_ptr<Run>& run) noexcept {
        std::lock_guard lock(mutex_);
        run_ = run;
    }

private:
    void stop_impl() noexcept {
        std::lock_guard lock(core_->mutex);
        DeviceCore& core = *core_;
        if (const auto run = current()) {
            cancel_run(*run);
            const auto found = std::find(core.active.begin(), core.active.end(), run);
            if (found != core.active.end()) {
                if (core.active.size() == 1) {
                    core.owner = fixed_ ? 0 : token_;
                    retire_locked(core, false);
                } else {
                    retire_receiver(core, *run);
                    core.active.erase(found);
                }
                return;
            }
        }
        // The provider may call stop from both the worker and lifecycle owner.
        // Fixed handles therefore never repeat an uncertain native command;
        // only close owns their explicit recovery. Legacy wrappers keep their
        // characterized same-wrapper recovery interface.
        if (fixed_ || core.lost() || !core.device || !core.active.empty() ||
            core.acquisition != Acquisition::uncertain || core.owner != token_) return;
        try {
            if (auto stopped = stop_command_locked(core, "an explicit stop() retry"); !stopped)
                record_fault(core, Error{stopped.error().code,
                                         stopped.error().message + " (explicit stop() retry; generation " +
                                             std::to_string(core.attempted_generation) + ")"});
        } catch (...) {
            // Allocation failure while describing the error: still uncertain.
        }
    }

public:
    // GIGE-MEL-019: copy of the most recent run's observation (no I/O).
    Result<ReceiveBufferObservation> receive_buffer() const {
        const auto run = current();
        if (!run) return fail(ErrorCode::stopped, "Aravis stream has not been started");
        std::lock_guard lock(run->mutex);
        return run->receive_buffer;
    }

    StreamStatistics statistics() const override {
        StreamStatistics s;
        s.delivered_frames = delivered_.load();
        s.incomplete_frames = incomplete_.load();
        s.timeout_count = timeouts_.load();
        s.pool_starvation_events = starvation_.load();
        return s;
    }

private:
    std::shared_ptr<Run> current() const noexcept {
        std::lock_guard lock(mutex_);
        return run_;
    }
    static Error ended(const Run& run) {
        return run.closed ? fail(ErrorCode::disconnected, "Aravis device was logically closed during acquisition")
                          : fail(ErrorCode::stopped, "Aravis stream generation " + std::to_string(run.stream_generation) +
                                                         " is stopped");
    }
    // Returns a popped buffer to its run (requeue while active, else free).
    static void recycle(Run& run, ArvBuffer* buffer) noexcept {
        std::lock_guard lock(run.mutex);
        if (!run.retired && run.stream) arv_stream_push_buffer(run.stream.get(), buffer);
        else g_object_unref(buffer);
    }

    const std::shared_ptr<DeviceCore> core_;
    const std::uint64_t token_; // private recovery identity (see stream_tokens)
    const bool fixed_;
    mutable std::mutex mutex_;  // W: guards run_ only
    std::shared_ptr<Run> run_;
    std::atomic<std::uint64_t> delivered_{0}, incomplete_{0}, timeouts_{0}, starvation_{0};
};

// Start order (device lock held throughout, so apply()/close()/other starts
// are serialized and see either no run or a fully published one):
//   reject closed / active acquisition / uncertain acquisition outcome /
//   outstanding leases of the previous run -> READ-ONLY PREFLIGHT of the
//   fresh snapshot (profile preconditions, structural limits, current ROI
//   geometry, the open-envelope comparison, representability) ->
//   AcquisitionMode Continuous, commands present and writable, PayloadSize ->
//   checked pool plan -> native stream (receiver starts) -> allocate & queue
//   the fixed pool -> AcquisitionStart -> publish.
//
// Failure handling (GIGE-MEL-009-R1):
//  - Before the SDK command executor is called (preflight, preparation,
//    allocation, a missing/unwritable command): no command was attempted.
//    The partial native stream/pool is retired, the outcome stays `none`, and
//    an explicit retry/configuration remains available.
//  - After AcquisitionStart was attempted: an SDK error does not prove the
//    command was unapplied. The ORIGINAL start error is preserved; one
//    compensating AcquisitionStop is attempted while the device and its
//    reservation are held; the partial stream/pool is retired whatever that
//    yields. If the stop succeeds, the result is still the start failure and
//    later explicit use is permitted. If it fails, the outcome stays
//    `uncertain`, owned by this wrapper for explicit stop() recovery, and the
//    diagnostic carries both failures. AcquisitionStart is never retried.
Status AravisStream::start(std::uint64_t configuration_generation) {
    if (fixed_) return fail(ErrorCode::unsupported, "Use selected acquisition to start a new native receiver run");
    std::lock_guard device_lock(core_->mutex);
    DeviceCore& core = *core_;
    if (core.lost()) return control_loss_error();
    if (!core.device) return fail(ErrorCode::disconnected, "Aravis device is logically closed");
    if (!core.active.empty())
        return fail(ErrorCode::busy, "an acquisition is already active on this Aravis device (stream generation " +
                                         std::to_string(active_generation_locked(core)) +
                                         "); stop it before starting another; no native stream was created");
    if (core.acquisition == Acquisition::uncertain)
        return uncertain_refusal(core, "no native stream was created and no command was sent");
    if (core.latest) {
        std::lock_guard run_lock(core.latest->mutex);
        if (core.latest->outstanding != 0)
            return fail(ErrorCode::resource_exhausted,
                        std::to_string(core.latest->outstanding) + " source lease(s) from stream generation " +
                            std::to_string(core.latest->stream_generation) +
                            " are still held; release them before restarting; no native stream was created");
    }
    ArvDevice* device = core.device.get();
    AravisDeviceFeatures features(device);
    auto frozen = core.policy->preflight(features);
    if (!frozen) return fail(frozen.error().code, frozen.error().message + "; no native stream was created");
    for (const char* command : {"AcquisitionStart", "AcquisitionStop"})
        if (auto node = command_node(device, command); !node) return node.error();
    auto payload = features.read_integer("PayloadSize");
    if (!payload) return payload.error();
    auto pool = profiles::plan_pool(payload.value(), frozen.value(), pool_buffers,
                                   maximum_frame_bytes, maximum_pool_bytes, core.caps.representation);
    if (!pool) return pool.error();
    if (core.lost()) return control_loss_error(); // last admission check before native stream creation

    auto run = std::make_shared<Run>(stream_generations.fetch_add(1) + 1, configuration_generation, frozen.value(),
                                     pool.value().buffers, pool.value().buffer_bytes);
    run->representation = core.caps.representation;
    core.active.reserve(1);
    {
        ErrorSlot error;
        run->stream.reset(arv_device_create_stream(device, nullptr, nullptr, error.out()));
        if (error.failed()) return translate("create stream on", "", *error.take());
        if (!run->stream) return fail(ErrorCode::io_error, "Aravis returned no stream object; nothing was started");
    }
    // Local partial-setup retirement: cancel, retire, and drop the sole
    // native-stream reference; the SDK finalizer stops its receiver and frees
    // every queued pool buffer. Nothing was published; nothing was written.
    const auto retire_partial = [&]() noexcept {
        run->cancel.store(true);
        GObjectPtr<ArvStream> stream;
        {
            std::lock_guard lock(run->mutex);
            run->retired = true;
            stream = std::move(run->stream);
        }
        stream.reset();
    };
    // After an ATTEMPTED AcquisitionStart: compensate, then retire. The
    // outcome was set to `uncertain` by execute_command() before the SDK
    // call; this wrapper is recorded as the recovery owner before anything
    // that allocates, so an exception cannot leave an unowned uncertainty.
    bool compensated = false; // at most ONE compensating attempt per start()
    const auto compensate = [&]() noexcept -> std::optional<Error> {
        compensated = true;
        core.owner = token_;
        core.attempted = "AcquisitionStart";
        core.attempted_generation = run->stream_generation;
        std::optional<Error> cleanup;
        try {
            if (auto stopped = stop_command_locked(core, "a compensating AcquisitionStop"); !stopped)
                cleanup = stopped.error();
        } catch (...) {
            core.acquisition = Acquisition::uncertain; // the diagnostic failed, not the state
        }
        retire_partial();
        return cleanup;
    };
    const auto attempted_failure = [&](const Error& primary) -> Status {
        const auto cleanup = compensate();
        const std::string retired = "; the native stream and " + std::to_string(run->buffer_count) +
                                    " queued buffers were released; configuration is unchanged";
        if (core.acquisition != Acquisition::uncertain)
            return fail(primary.code, primary.message + retired +
                                          "; a compensating AcquisitionStop succeeded; retry start() explicitly");
        // History keeps both failures but no current-state claim, so a later
        // report can truthfully say "recovered"; the returned error adds it.
        Error history{primary.code, primary.message + retired + "; the compensating AcquisitionStop also failed: " +
                                        (cleanup ? cleanup->message : std::string("(no diagnostic)"))};
        record_fault(core, history);
        history.message += "; the camera may still be acquiring; configuration and start() are refused until stop() "
                           "on this stream succeeds, or the device is closed";
        return history;
    };
    try {
        if (core.hooks->after_stream_created) core.hooks->after_stream_created(run->stream.get());
        // GIGE-MEL-019: receive-buffer policy, after creation and before any
        // buffer is queued, on a GigE Vision stream only.
        configure_receive_buffer(*run, device, *core.hooks);
        for (std::size_t i = 0; i < run->buffer_count; ++i) {
            GObjectPtr<ArvBuffer> buffer(arv_buffer_new_allocate(run->buffer_bytes));
            if (!buffer) {
                retire_partial();
                return fail(ErrorCode::resource_exhausted, "Aravis buffer allocation failed; no command was sent");
            }
            if (core.hooks->after_buffer_allocated) core.hooks->after_buffer_allocated(buffer.get());
            arv_stream_push_buffer(run->stream.get(), buffer.release()); // transfer full
        }
        if (core.lost()) {
            retire_partial();
            return control_loss_error();
        }
        if (auto ok = execute_command(device, "AcquisitionStart", core.hooks.get(), core.acquisition); !ok) {
            if (core.acquisition != Acquisition::uncertain) {
                // The executor was never called: nothing to compensate.
                retire_partial();
                return fail(ok.error().code, ok.error().message +
                                                 "; AcquisitionStart was not executed; the native stream and queued "
                                                 "buffers were released; retry start() explicitly");
            }
            return attempted_failure(ok.error());
        }
        publish(run);
        core.active.push_back(run);
        core.latest = run;
        core.acquisition = Acquisition::owned;
        core.owner = token_;
        core.attempted = "AcquisitionStart";
        core.attempted_generation = run->stream_generation;
        if (core.lost()) {
            retire_locked(core, false);
            return control_loss_error();
        }
        return {};
    } catch (...) {
        // Unexpected exception (test hook or allocation). If the executor was
        // reached, compensate first; otherwise only retire locally.
        if (!compensated && core.acquisition == Acquisition::uncertain && core.active.empty()) (void)compensate();
        else retire_partial();
        throw;
    }
}

// One overall steady-clock deadline. Negative timeouts are invalid_argument;
// zero performs one non-blocking poll (no native wait). Each native wait is a
// timed pop of at most receive_polling_slice (the SDK unit is microseconds),
// so cancellation and close are observed within one slice. A null pop is a
// transient wait result, never evidence of disconnection. Incomplete and
// malformed buffers are recycled and the loop continues within the SAME
// deadline. timeout_count counts expired public calls, not slices.
Result<FrameLease> AravisStream::receive_observed(std::chrono::milliseconds timeout,
                                                 NativeTimestampObservation* observed) {
    if (timeout < std::chrono::milliseconds::zero())
        return fail(ErrorCode::invalid_argument, "receive timeout must not be negative");
    if (core_->lost()) return control_loss_error();
    const auto run = current();
    if (!run) return fail(ErrorCode::stopped, "Aravis stream has not been started");
    const auto entry = Clock::now();
    // Saturating deadline: a huge timeout cannot overflow the time point.
    const auto room = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::time_point::max() - entry);
    const auto deadline = timeout >= room ? Clock::time_point::max() : entry + timeout;
    const auto& hooks = core_->hooks;
    if (run->multipart) {
        std::lock_guard lock(run->mutex);
        if (!core_->lost() && !run->cancel.load() && !run->retired) {
            for (auto& pending : run->pending) if (pending) {
                auto result = std::move(*pending);
                pending.reset();
                delivered_.fetch_add(1);
                if (observed) *observed = result.native;
                return std::move(result.frame);
            }
        }
    }
    std::optional<Error> malformed; // last rejected complete buffer, reported on expiry
    for (;;) {
        if (core_->lost()) { cancel_run(*run); return control_loss_error(); }
        if (run->cancel.load()) return ended(*run);
        // Borrowed: retirement waits for waiters == 0 before it drops the
        // run's reference, so the stream outlives this slice. No reference is
        // taken here, so this thread can never run the SDK finalizer.
        ArvStream* stream = nullptr;
        std::size_t outstanding = 0;
        {
            std::lock_guard lock(run->mutex);
            if (run->retired || !run->stream) return ended(*run);
            stream = run->stream.get();
            ++run->waiters;
            outstanding = run->outstanding;
        }
        const auto now = Clock::now();
        const auto remaining = now >= deadline ? Clock::duration::zero() : deadline - now;
        const auto slice = std::min<Clock::duration>(remaining, receive_polling_slice);
        ArvBuffer* popped = nullptr;
        if (slice <= Clock::duration::zero()) {
            popped = arv_stream_try_pop_buffer(stream);
        } else {
            try {
                if (hooks->before_native_wait) hooks->before_native_wait();
            } catch (...) {
                { std::lock_guard lock(run->mutex); --run->waiters; }
                run->idle.notify_all();
                throw;
            }
            if (core_->lost()) {
                { std::lock_guard lock(run->mutex); --run->waiters; }
                run->idle.notify_all();
                return control_loss_error();
            }
            const auto micros = std::chrono::duration_cast<std::chrono::microseconds>(slice).count();
            popped = arv_stream_timeout_pop_buffer(stream, static_cast<guint64>(std::max<std::int64_t>(micros, 1)));
        }
        // GIGE-MEL-019: one bounded measurement per native stream, while this
        // slice's waiter count still pins the stream (and so its socket)
        // against retirement. No adapter lock is held across the lookup. It
        // can throw only on allocation; the popped buffer is then returned to
        // its run exactly like a decoded_facts exception (requeued while
        // active, freed after retirement), so the pool never shrinks.
        if (popped && !run->receive_buffer_claimed.load()) {
            try {
                measure_receive_buffer(*run, *hooks);
            } catch (...) {
                { std::lock_guard lock(run->mutex); --run->waiters; }
                run->idle.notify_all();
                recycle(*run, popped);
                throw;
            }
        }
        bool starved_now = false;
        {
            std::lock_guard lock(run->mutex);
            --run->waiters;
            // Pool starvation: nothing arrived while every pool buffer was held
            // by a lease for the whole slice. Counted once per episode; a
            // release clears the episode.
            if (!popped && outstanding == run->buffer_count && run->outstanding == run->buffer_count &&
                !run->starved) {
                run->starved = true;
                starved_now = true;
            }
        }
        run->idle.notify_all();
        if (core_->lost()) {
            if (popped) g_object_unref(popped); // transfer-full, never deliver/requeue this result
            return control_loss_error();
        }
        if (starved_now) starvation_.fetch_add(1);
        if (popped) {
            GObjectPtr<ArvBuffer> buffer(popped); // transfer full from the pop
            if (run->multipart) {
                const std::byte* base{};
                NativePayloadTimestampObservation timing;
                auto validated = decode_multipart(popped, *run, base, timing);
                if (validated) {
                    const auto& images = validated.value();
                    const auto lease_check = [&](const auto& image) {
                        return image.descriptor.representation != mono12 || profiles::mono12_unused_bits_zero(
                            {base + image.offset, image.length}, image.descriptor.row_stride_bytes, image.descriptor.configuration);
                    };
                    if (!std::ranges::all_of(std::span(images.slices).first(images.count), lease_check)) {
                        malformed = fail(ErrorCode::io_error, "Aravis multipart Mono12 sample has nonzero unused bits");
                    } else {
                        std::lock_guard lock(run->mutex);
                        if (core_->lost()) return control_loss_error();
                        if (run->cancel.load() || run->retired) return ended(*run);
                        auto owner = std::make_shared<const LeasedBuffer>(run, popped);
                        (void)buffer.release();
                        ++run->outstanding;
                        timing.occurrence = ++run->payload_occurrence;
#ifdef GIGE_MEL_NATIVE_QUALIFICATION_TIME
                        const auto test_time = native_qualification::stamp(
                            run->qualification_mode, run->stream_generation, timing.occurrence);
#endif
                        const auto lease = [&](std::size_t i) noexcept {
                            const auto& image = images.slices[i];
#ifdef GIGE_MEL_NATIVE_QUALIFICATION_TIME
                            auto descriptor = image.descriptor;
                            descriptor.timestamp = test_time;
#else
                            const auto& descriptor = image.descriptor;
#endif
                            return ObservedFrame{{descriptor, {base + image.offset, image.length}, owner},
                                component_observation(timing, descriptor, run->multipart->components[i].identity)};
                        };
                        for (std::size_t i = 1; i < images.count; ++i) run->pending[i - 1].emplace(lease(i));
                        delivered_.fetch_add(1);
                        auto first = lease(0);
                        if (observed) *observed = first.native;
                        return std::move(first.frame);
                    }
                } else {
                    if (arv_buffer_get_status(popped) != ARV_BUFFER_STATUS_SUCCESS) incomplete_.fetch_add(1);
                    malformed = validated.error();
                }
                recycle(*run, buffer.release());
                if (Clock::now() >= deadline) break;
                continue;
            }
            auto facts = decode(buffer.get(), run->buffer_bytes, run->representation.sample.byte_order);
            if (hooks->decoded_facts) {
                try {
                    hooks->decoded_facts(facts);
                } catch (...) {
                    recycle(*run, buffer.release());
                    throw;
                }
            }
            const auto decision = core_->policy->validate_frame(facts, run->configuration, run->representation);
            if (decision.verdict == profile::FrameVerdict::accept) {
                const auto* data = static_cast<const std::byte*>(arv_buffer_get_image_data(buffer.get(), nullptr));
                if (facts.representation == mono12 &&
                    !profile::mono12_unused_bits_zero({data, decision.span_bytes}, decision.row_stride, run->configuration)) {
                    malformed = Error{ErrorCode::io_error, "Aravis Mono12 sample has nonzero unused bits"};
                    recycle(*run, buffer.release());
                    if (Clock::now() >= deadline) break;
                    continue;
                }
                FrameDescriptor d;
                d.width = run->configuration.width;
                d.height = run->configuration.height;
                d.row_stride_bytes = decision.row_stride;
                d.representation = facts.representation;
                d.status = FrameStatus::complete;
                d.native_frame_id = facts.frame_id; // SDK value, unmodified
                d.stream_generation = run->stream_generation;
                d.configuration_generation = run->configuration_generation;
                d.configuration = run->configuration;
                d.source = run->source;
                d.product = run->product;
                d.timestamp = FrameTimestamp{}; // deliberately unqualified (GIGE-MEL-009); observation never changes it
                // GIGE-MEL-010 observation: constant-time public getters on the
                // still-owned buffer, read directly from the SDK (not from the
                // possibly test-edited decoded facts). Unsigned values are
                // copied unconverted; nothing is written to the buffer.
                NativeTimestampObservation native;
                if (observed) {
                    gint x = 0, y = 0, w = 0, h = 0;
                    arv_buffer_get_image_region(buffer.get(), &x, &y, &w, &h);
                    native = component_observation({run->source, run->stream_generation,
                        arv_buffer_get_frame_id(buffer.get()), 0, run->native_channel, profiles::NativePayload::image,
                        arv_buffer_get_timestamp(buffer.get()), arv_buffer_get_system_timestamp(buffer.get()),
                        run->timestamp_path}, d, {});
                    // Accepted geometry equals the frozen unsigned ROI, so the
                    // SDK's gint values are nonnegative here.
                    native.configuration.width = static_cast<std::uint32_t>(w);
                    native.configuration.height = static_cast<std::uint32_t>(h);
                    native.configuration.offset_x = static_cast<std::uint32_t>(x);
                    native.configuration.offset_y = static_cast<std::uint32_t>(y);
                }
                {
                    std::lock_guard lock(run->mutex);
                    // Admission linearizes at this atomic observation. A loss
                    // observed later cannot retroactively revoke this lease.
                    if (core_->lost()) return control_loss_error();
                    // Retired after the pop: the guard frees the buffer.
                    if (run->retired || run->cancel.load()) return ended(*run);
                    ++run->outstanding;
                }
                std::shared_ptr<const LeasedBuffer> owner;
                try {
                    owner = std::make_shared<const LeasedBuffer>(run, buffer.get());
                } catch (...) {
                    { std::lock_guard lock(run->mutex); --run->outstanding; }
                    throw; // the guard requeues nothing; it frees the buffer
                }
                (void)buffer.release(); // owned by the lease from here on
                ++run->payload_occurrence;
#ifdef GIGE_MEL_NATIVE_QUALIFICATION_TIME
                d.timestamp = native_qualification::stamp(
                    run->qualification_mode, run->stream_generation, run->payload_occurrence);
#endif
                delivered_.fetch_add(1);
                if (observed) {
                    native.payload.occurrence = run->payload_occurrence;
                    *observed = native;
                }
                return FrameLease{d, std::span<const std::byte>(data, decision.span_bytes), std::move(owner)};
            }
            if (decision.verdict == profile::FrameVerdict::incomplete) incomplete_.fetch_add(1);
            else malformed = Error{decision.code, decision.reason};
            recycle(*run, buffer.release());
        }
        if (Clock::now() >= deadline) break;
    }
    if (core_->lost()) return control_loss_error();
    timeouts_.fetch_add(1);
    if (malformed)
        return fail(ErrorCode::timeout, "no valid frame before the receive deadline; last rejected buffer: " +
                                            malformed->message);
    return fail(ErrorCode::timeout, "no valid frame before the receive deadline (stream generation " +
                                        std::to_string(run->stream_generation) + ")");
}

} // namespace

std::unique_ptr<IFrameStream> make_stream(std::shared_ptr<DeviceCore> core) {
    return std::make_unique<AravisStream>(std::move(core));
}

namespace {

Status prepare_receiver(DeviceCore& core, const profiles::NativeImageTransport& entry, Run& run) {
    return with_channel(core, entry.channel, [&](AravisDeviceFeatures& features) -> Status {
        auto packet = features.read_integer("ArvGevSCPSPacketSize");
        if (!packet) return packet.error();
        // Avoid the pinned SDK's unchecked fallback write for small values.
        if (packet.value() < 576 || packet.value() > UINT16_MAX)
            return fail(ErrorCode::unsupported, "Native channel packet size is not preconfigured in [576, 65535]");
        auto port = features.read_integer(destination_port);
        if (!port) return port.error();
        if (port.value() != 0) return fail(ErrorCode::busy, "Native channel already has a destination port");
        auto address = features.read_integer(destination_address);
        if (!address) return address.error();
        auto* device = core.device.get();
        auto* endpoint = arv_gv_device_get_interface_address(ARV_GV_DEVICE(device));
        if (!G_IS_INET_SOCKET_ADDRESS(endpoint)) return fail(ErrorCode::io_error, "Missing Aravis interface endpoint");
        auto* ip = g_inet_socket_address_get_address(G_INET_SOCKET_ADDRESS(endpoint));
        if (g_inet_address_get_family(ip) != G_SOCKET_FAMILY_IPV4)
            return fail(ErrorCode::unsupported, "Expected an IPv4 Aravis interface endpoint");
        std::uint32_t network_ip = 0;
        std::memcpy(&network_ip, g_inet_address_to_bytes(ip), sizeof network_ip);
        if (core.lost()) return control_loss_error();
        run.destination = Run::Destination{entry.channel, address.value()};
        ErrorSlot error;
        run.stream.reset(arv_device_create_stream(device, nullptr, nullptr, error.out()));
        if (error.failed()) return translate("create native stream", "", *error.take());
        if (!ARV_IS_GV_STREAM(run.stream.get())) return fail(ErrorCode::io_error, "Aravis returned no GVSP receiver");
        g_object_set(run.stream.get(), "packet-resend", ARV_GV_STREAM_PACKET_RESEND_NEVER, nullptr);
        if (core.hooks->after_stream_created) core.hooks->after_stream_created(run.stream.get());
        if (core.lost()) return control_loss_error();
        auto selected = features.read_integer(selector_feature);
        if (!selected) return selected.error();
        auto actual_port = features.read_integer(destination_port);
        if (!actual_port) return actual_port.error();
        auto actual_ip = features.read_integer(destination_address);
        if (!actual_ip) return actual_ip.error();
        const auto bound = arv_gv_stream_get_port(ARV_GV_STREAM(run.stream.get()));
        if (selected.value() != entry.channel || !bound || actual_port.value() != bound || actual_ip.value() != ntohl(network_ip))
            return fail(ErrorCode::io_error, "Aravis native destination readback mismatch (selector, port or IPv4 address)");
        configure_receive_buffer(run, device, *core.hooks);
        for (std::size_t i = 0; i < run.buffer_count; ++i) {
            if (core.hooks->before_pool_allocation && !core.hooks->before_pool_allocation(entry.channel, i))
                return fail(ErrorCode::resource_exhausted, "Aravis native pixel allocation refused");
            auto storage = std::make_unique<NativePixels>(core.image_bytes, run.buffer_bytes);
            if (!storage->data) return fail(ErrorCode::resource_exhausted, "Aravis native pixel allocation failed");
            GObjectPtr<ArvBuffer> buffer(arv_buffer_new_full(run.buffer_bytes, storage->data, storage.get(),
                [](gpointer p) { delete static_cast<NativePixels*>(p); }));
            if (!buffer) return fail(ErrorCode::resource_exhausted, "Aravis native buffer allocation failed");
            (void)storage.release();
            if (core.hooks->after_buffer_allocated) core.hooks->after_buffer_allocated(buffer.get());
            arv_stream_push_buffer(run.stream.get(), buffer.release());
        }
        return {};
    });
}

} // namespace

Result<std::vector<std::unique_ptr<IFrameStream>>> start_native_images_locked(
    const std::shared_ptr<DeviceCore>& owner, std::span<const StreamId> selected, std::uint64_t generation) {
    auto& core = *owner;
    if (core.lost()) return control_loss_error();
    if (!core.device) return fail(ErrorCode::disconnected, "Aravis device is logically closed");
    if (selected.size() > maximum_image_transports)
        return fail(ErrorCode::invalid_argument, "Selected native receiver set exceeds adapter limit");
    if (auto valid = validate_stream_selection(selected); !valid) return valid.error();
    const auto& plan = *core.image_plan;
    std::vector<const profiles::NativeImageTransport*> entries;
    for (const auto id : selected) {
        auto entry = std::ranges::find(plan.transports, id, &profiles::NativeImageTransport::source);
        if (entry == plan.transports.end()) return fail(ErrorCode::invalid_argument, "Unknown selected native transport ID " + std::to_string(id.value));
        if (std::any_of(core.active.begin(), core.active.end(), [&](const auto& r) { return r->source == id; }))
            return fail(ErrorCode::busy, "Selected native transport already has a receiver");
        entries.push_back(&*entry);
    }
    if (core.setup_fenced) return setup_refusal(core);
    if (core.acquisition == Acquisition::uncertain) return uncertain_refusal(core, "no native receiver was prepared");
    const bool fresh = core.active.empty();
    if (!plan.join_while_acquiring && (!fresh || selected.size() != plan.transports.size()))
        return fail(ErrorCode::unsupported, "This camera profile requires a complete native receiver batch before AcquisitionStart");
    if (fresh) for (const char* command : {"AcquisitionStart", "AcquisitionStop"})
        if (auto node = command_node(core.device.get(), command); !node) return node.error();

    // MSTREAM-007: freeze the last observed timing into every new run and
    // refuse if native timing drifted. Do not adopt or repair changed values.
    if (core.timing_policy) {
        if (!core.admitted_timing)
            return fail(ErrorCode::invalid_state, "Native timing is not known valid; read back or reconfigure before acquisition");
        auto fresh_timing = read_image_timing_locked(core);
        if (!fresh_timing) return context(fresh_timing.error(), "Native timing preflight");
        if (!same_image_timing(fresh_timing.value(), *core.admitted_timing))
            return fail(ErrorCode::invalid_state, "Native timing changed since the last authoritative readback; "
                                                  "acquisition refused and the changed values were not adopted");
    }
    const auto frozen_entry = [&](const profiles::NativeImageTransport& entry) {
        auto copy = entry;
        if (core.admitted_timing) for (auto& component : copy.components) set_image_timing(component.image, *core.admitted_timing);
        return copy;
    };

    AravisDeviceFeatures features(core.device.get());
    auto count = features.read_integer(count_feature);
    if (!count) return count.error();
    auto total = core.image_bytes->load(); // D excludes new allocations; concurrent releases can only lower this snapshot
    std::vector<std::shared_ptr<Run>> staged;
    std::vector<std::unique_ptr<IFrameStream>> receivers;
    staged.reserve(entries.size());
    receivers.reserve(entries.size());
    core.active.reserve(core.active.size() + entries.size());
    for (const auto* declared : entries) {
        const auto frozen = frozen_entry(*declared);
        const auto* entry = &frozen;
        if (entry->channel >= count.value()) return fail(ErrorCode::unsupported, "Native stream channel count changed since open");
        const auto& image = entry->components.front().image;
        auto pool = profiles::plan_pool(entry->payload_bytes, image.configuration, pool_buffers,
                                        maximum_frame_bytes, maximum_pool_bytes, image.representation);
        if (!pool) return context(pool.error(), "Native channel " + std::to_string(entry->channel));
        if (auto verified = with_channel(core, entry->channel, [&](AravisDeviceFeatures& selected_features) {
                return core.policy->verify_native_image(selected_features, *entry);
            }); !verified) return verified.error();
        const auto sum = checked_size_sum(total, pool.value().total_bytes);
        if (!sum || *sum > maximum_device_pool_bytes)
            return fail(ErrorCode::resource_exhausted, "Aravis aggregate native pool limit (384 MiB, including retained buffers) exceeded");
        total = *sum;
        auto run = std::make_shared<Run>(stream_generations.fetch_add(1) + 1, generation, image.configuration,
                                         pool.value().buffers, pool.value().buffer_bytes);
        run->representation = image.representation;
        run->source = image.source;
        run->product = image.id;
        run->native_channel = entry->channel;
#ifdef GIGE_MEL_NATIVE_QUALIFICATION_TIME
        run->qualification_mode = native_qualification::select_for_profile(core.profile_owner->id());
#endif
        if (entry->category == profiles::NativePayload::multipart) run->multipart = *entry;
        staged.push_back(std::move(run));
        receivers.push_back(std::make_unique<AravisStream>(owner, true));
    }

    const auto rollback = [&]() noexcept {
        for (auto it = staged.rbegin(); it != staged.rend(); ++it) retire_receiver(core, **it);
    };
    const auto compensate = [&]() noexcept -> std::optional<Error> {
        core.owner = 0; // unpublished set: only explicit close can resolve a failed compensation
        core.attempted = "AcquisitionStart";
        core.attempted_generation = staged.front()->stream_generation;
        try {
            if (auto result = stop_command_locked(core, "a compensating AcquisitionStop"); !result) return result.error();
        } catch (...) { return Error{ErrorCode::io_error, {}}; }
        return {};
    };
    std::optional<Error> error;
    std::optional<Error> compensation;
    try {
        arv_gv_device_set_packet_size_adjustment(ARV_GV_DEVICE(core.device.get()), ARV_GV_PACKET_SIZE_ADJUSTMENT_NEVER);
        for (std::size_t i = 0; i < staged.size() && !error; ++i)
            if (auto prepared = prepare_receiver(core, *entries[i], *staged[i]); !prepared) error = prepared.error();
        if (!error && core.lost()) error = control_loss_error();
        if (!error && fresh) {
            if (auto started = execute_command(core.device.get(), "AcquisitionStart", core.hooks.get(), core.acquisition); !started)
                error = started.error();
            else if (core.lost()) error = control_loss_error();
            else core.acquisition = Acquisition::owned;
        }
    } catch (...) {
        if (fresh && core.acquisition == Acquisition::uncertain) (void)compensate();
        rollback();
        throw;
    }
    if (error) {
        const bool attempted = fresh && core.acquisition == Acquisition::uncertain;
        if (attempted) compensation = compensate();
        rollback();
        if (attempted) {
            if (compensation) {
                error->message += "; compensating AcquisitionStop failed: " + compensation->message;
                record_fault(core, *error);
                error->message += "; acquisition outcome remains uncertain; close explicitly";
            } else error->message += "; compensating AcquisitionStop succeeded";
        } else if (fresh) error->message += "; AcquisitionStart was not executed";
        if (core.setup_fenced) error->message += "; " + setup_refusal(core).message;
        return std::move(*error);
    }
    for (std::size_t i = 0; i < staged.size(); ++i) {
        static_cast<AravisStream&>(*receivers[i]).publish(staged[i]);
        core.active.push_back(std::move(staged[i]));
    }
    return receivers;
}

} // namespace detail

Result<ObservedFrame> receive_with_native_timestamps(IFrameStream& stream, std::chrono::milliseconds timeout) {
    auto* concrete = dynamic_cast<detail::AravisStream*>(&stream);
    if (!concrete) return detail::fail(ErrorCode::invalid_argument, "timestamp observation requires a stream created by the Aravis adapter");
    NativeTimestampObservation native;
    auto received = concrete->receive_observed(timeout, &native);
    if (!received) return received.error();
    return ObservedFrame{std::move(received).value(), native};
}

std::string_view receive_buffer_state_name(ReceiveBufferState state) {
    switch (state) {
    case ReceiveBufferState::not_applicable: return "not_applicable";
    case ReceiveBufferState::pending: return "pending";
    case ReceiveBufferState::sufficient: return "sufficient";
    case ReceiveBufferState::insufficient: return "insufficient";
    case ReceiveBufferState::unknown: return "unknown";
    }
    return "unknown";
}

ReceiveBufferObservation assess_receive_buffer(std::uint64_t stream_generation, std::int64_t requested_bytes,
                                               std::optional<std::int64_t> sdk_property_bytes,
                                               std::optional<std::int64_t> kernel_reported_bytes,
                                               std::optional<std::int64_t> rmem_max_bytes,
                                               const std::string& lookup_problem) {
    ReceiveBufferObservation o;
    o.stream_generation = stream_generation;
    o.requested_bytes = requested_bytes;
    o.sdk_property_bytes = sdk_property_bytes;
    o.kernel_reported_bytes = kernel_reported_bytes;
    o.rmem_max_bytes = rmem_max_bytes;
    if (requested_bytes <= 0) {
        o.state = ReceiveBufferState::unknown;
        o.kernel_reported_bytes.reset();
        o.detail = "no positive receive-buffer request was recorded";
        return o;
    }
    if (!kernel_reported_bytes || *kernel_reported_bytes <= 0) {
        o.state = ReceiveBufferState::unknown;
        o.kernel_reported_bytes.reset();
        o.detail = lookup_problem.empty() ? std::string("the GVSP socket's SO_RCVBUF could not be observed")
                                          : "the GVSP socket's SO_RCVBUF could not be observed: " + lookup_problem;
        return o;
    }
    // Linux doubles the requested value for its own bookkeeping (socket(7)).
    o.granted_bytes = *kernel_reported_bytes / 2;
    const bool enough = *kernel_reported_bytes / 2 >= requested_bytes;
    o.state = enough ? ReceiveBufferState::sufficient : ReceiveBufferState::insufficient;
    o.detail = "kernel SO_RCVBUF " + std::to_string(*kernel_reported_bytes) + " (" +
               std::to_string(*o.granted_bytes) + " bytes granted, Linux reports twice the grant) " +
               (enough ? ">= " : "< ") + std::to_string(requested_bytes) + " bytes requested";
    if (!enough && rmem_max_bytes && *rmem_max_bytes < requested_bytes)
        o.detail += "; net.core.rmem_max " + std::to_string(*rmem_max_bytes) + " is below the request";
    return o;
}

std::string receive_buffer_warning(const ReceiveBufferObservation& o) {
    if (o.state != ReceiveBufferState::insufficient && o.state != ReceiveBufferState::unknown) return {};
    const auto bytes = [](const std::optional<std::int64_t>& v) {
        return v ? std::to_string(*v) : std::string("unknown");
    };
    std::string text = "gige_mel aravis WARNING: GVSP receive buffer " +
                       std::string(receive_buffer_state_name(o.state)) + " for stream generation " +
                       std::to_string(o.stream_generation) + ": requested " + std::to_string(o.requested_bytes) +
                       " bytes, granted " + bytes(o.granted_bytes) + " bytes (kernel SO_RCVBUF " +
                       bytes(o.kernel_reported_bytes) + "), net.core.rmem_max " + bytes(o.rmem_max_bytes) + "; " +
                       o.detail + ". Acquisition continues; packet loss under host load is more likely";
    if (o.state == ReceiveBufferState::insufficient)
        text += ". See docs/gvsp-receive-buffer.md for the host prerequisite";
    return text;
}

Result<ReceiveBufferObservation> receive_buffer_observation(IFrameStream& stream) {
    auto* concrete = dynamic_cast<detail::AravisStream*>(&stream);
    if (!concrete)
        return detail::fail(ErrorCode::invalid_argument, "receive-buffer observation requires a stream created by the Aravis adapter");
    return concrete->receive_buffer();
}

} // namespace gige_mel::backend::aravis
