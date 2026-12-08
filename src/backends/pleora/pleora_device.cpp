#include "pleora_device.hpp"

#include <algorithm>
#include <new>

namespace gige_mel::backend::pleora {
namespace {
constexpr std::size_t max_transports = 8;
constexpr auto lock_feature = "TLParamsLocked";

void append(Status& primary, Status secondary) {
    if (secondary) return;
    if (primary) primary = secondary.error();
    else primary = Error{primary.error().code, primary.error().message + "; cleanup: " + secondary.error().message};
}

struct Run {
    std::mutex mutex;
    std::atomic<bool> retired{true}; // unpublished until the transaction commits
    std::shared_ptr<HostPool> host;
    std::unique_ptr<NativeReceiver> native;
    RunConfiguration config;
    std::uint32_t channel{};
    std::optional<Destination> original;
    std::size_t native_bytes{};
};

struct State {
    std::mutex mutex;
    std::atomic<bool> closed{false};
    std::atomic<bool> link_lost{false};
    std::shared_ptr<void> reservation; // released after native close/destruction
    const std::unique_ptr<NativeDevice> native; // stable for receive-side lost()
    const std::shared_ptr<const profiles::ICameraProfile> owner;
    std::shared_ptr<const profiles::ICameraProfileState> profile;
    CameraCapabilities caps;
    std::optional<profiles::NativeImagePlan> plan;
    StreamTopology topology;
    std::weak_ptr<NativeSource> legacy;
    std::vector<std::shared_ptr<Run>> active;
    std::shared_ptr<std::atomic<std::size_t>> host_bytes = std::make_shared<std::atomic<std::size_t>>(0);
    std::uint64_t generation{};
    enum class Acquisition { idle, owned, uncertain } command{Acquisition::idle};
    bool enable_attempted{false};
    Status cleanup_fault;

    State(std::unique_ptr<NativeDevice> n, std::shared_ptr<const profiles::ICameraProfile> p, std::shared_ptr<void> r)
        : reservation(std::move(r)), native(std::move(n)), owner(std::move(p)) { active.reserve(max_transports); }
    ~State() { try { (void)close(); } catch (...) {} }

    bool lost() const noexcept { return link_lost.load() || native->lost(); }
    Status link_status() {
        if (lost() || !native->connected()) {
            link_lost.store(true);
            return Error{ErrorCode::disconnected, "eBUS connection lost; camera state cannot be established"};
        }
        return {};
    }
    Status ready() {
        if (closed.load()) return Error{ErrorCode::stopped, "eBUS device logically closed"};
        if (auto s = link_status(); !s) return s;
        if (!cleanup_fault || command == Acquisition::uncertain)
            return Error{ErrorCode::invalid_state, "eBUS native setup or acquisition state uncertain; close explicitly" +
                (cleanup_fault ? std::string{} : ": " + cleanup_fault.error().message)};
        return {};
    }

    template<class Operation> Status with_channel(std::uint32_t channel, Operation operation) {
        if (auto s = link_status(); !s) return s;
        auto saved = native->selector();
        if (!saved) return saved.error();
        const auto select = [&](std::int64_t value) -> Status {
            if (auto s = link_status(); !s) return s;
            if (auto s = native->select(value); !s) return s;
            auto got = native->selector();
            if (!got) return got.error();
            if (got.value() != value) return Error{ErrorCode::io_error, "eBUS selector readback mismatch"};
            return {};
        };
        const auto restore = [&]() -> Status {
            if (auto s = link_status(); !s) return s;
            auto value = native->selector();
            if (value && value.value() == saved.value()) return {};
            return select(saved.value());
        };
        const auto checked_restore = [&]() -> Status {
            auto s = restore();
            if (!s) {
                s = Error{s.error().code, "eBUS selector restoration failed: " + s.error().message};
                append(cleanup_fault, s);
            }
            return s;
        };
        Status status;
        try {
            if (saved.value() != channel) status = select(channel);
            if (status) status = link_status();
            if (status) status = operation();
        } catch (...) {
            (void)checked_restore();
            throw;
        }
        append(status, checked_restore());
        return status;
    }

    Status verify(const profiles::NativeImageTransport& entry) {
        return with_channel(entry.channel, [&]() -> Status {
            auto& features = native->features();
            auto payload = features.read_integer("PayloadSize");
            if (!payload) return payload.error();
            if (payload.value() != entry.payload_bytes)
                return Error{ErrorCode::unsupported, "eBUS native PayloadSize differs from declared extent"};
            return profile->verify_native_image(features, entry);
        });
    }

    Status discover() {
        auto declared = profile->native_image_plan();
        if (!declared) return {};
        if (declared->transports.empty() || declared->transports.size() > max_transports)
            return Error{ErrorCode::unsupported, "eBUS requires a bounded native image transport plan"};
        const auto sequencing = native->sequencing();
        if (!sequencing.independent_retirement)
            return Error{ErrorCode::unsupported, "eBUS native fixed-plan retirement is not qualified"};
        if ((declared->transports.size() > 1 && !declared->retire_while_acquiring) ||
            (declared->join_while_acquiring && !declared->select_while_acquiring))
            return Error{ErrorCode::unsupported, "Unsupported eBUS native acquisition sequencing"};
        auto count = native->channel_count();
        if (!count) return count.error();
        StreamTopology candidate;
        for (const auto& entry : declared->transports) {
            if (entry.channel >= count.value() || entry.channel > UINT16_MAX ||
                std::count_if(declared->transports.begin(), declared->transports.end(),
                    [&](const auto& other) { return entry.channel == other.channel; }) != 1)
                return Error{ErrorCode::invalid_argument, "Invalid or duplicate eBUS native stream channel"};
            const auto format = entry.image.representation;
            if (format != mono8 && format != mono12 && format != mono16 && format != float32)
                return Error{ErrorCode::unsupported, "Unqualified eBUS native pixel representation"};
            candidate.streams.push_back({entry.image.source});
            candidate.products.push_back(entry.image);
        }
        if (auto s = validate_stream_topology(candidate); !s) return s;
        for (const auto& entry : declared->transports) {
            auto layout = image_layout(entry.image.representation, entry.image.configuration.width,
                                       entry.image.configuration.height);
            auto extent = minimum_source_span(*layout, entry.image.configuration.height,
                entry.image.row_stride_bytes.value_or(layout->row_bytes));
            if (entry.payload_bytes <= 0 || static_cast<std::uint64_t>(entry.payload_bytes) <
                    entry.image.span_bytes.value_or(*extent))
                return Error{ErrorCode::unsupported, "Invalid eBUS declared image extent"};
            if (auto s = verify(entry); !s) return s;
        }
        topology = std::move(candidate);
        plan = std::move(declared);
        return {};
    }

    bool live_join() const {
        return plan && plan->select_while_acquiring && plan->join_while_acquiring && native->sequencing().live_join;
    }

    Status require_lock(std::int64_t value) {
        if (!plan) return {};
        if (auto s = link_status(); !s) return s;
        auto actual = native->features().read_integer(lock_feature);
        if (!actual) return actual.error();
        if (actual.value() != value)
            return Error{ErrorCode::invalid_state, "eBUS TLParamsLocked readback differs from expected " + std::to_string(value)};
        return {};
    }

    Status program(Run& run, Destination destination) {
        if (auto s = link_status(); !s) return s;
        auto written = native->destination(run.channel, destination);
        if (!plan) return written;
        if (auto s = link_status(); !s) {
            append(written, s);
            return written;
        }
        auto got = native->destination(run.channel);
        if (!got) append(written, got.error());
        else if (got.value() != destination)
            append(written, Error{ErrorCode::io_error, "eBUS native destination readback mismatch on channel " + std::to_string(run.channel)});
        return written;
    }

    Status stage(Run& run) {
        if (auto s = link_status(); !s) return s;
        if (plan) {
            auto destination = native->destination(run.channel);
            if (!destination) return destination.error();
            if (destination.value().port)
                return Error{ErrorCode::busy, "eBUS native destination is already owned on channel " + std::to_string(run.channel)};
            run.original = destination.value(); // record before uncertain stream Open or destination programming
        }
        run.native = native->receiver();
        auto endpoint = run.native->open(run.channel, plan.has_value());
        if (!endpoint) return endpoint.error();
        if (auto s = program(run, endpoint.value()); !s) return s;
        return run.native->prepare(run.config.payload_bytes, plan.has_value());
    }

    // D held; no code under R acquires D. No native operation on a destroyed
    // pipeline, even when close races retrieval and the host copy.
    Status retire(std::span<const std::shared_ptr<Run>> runs, bool final, bool drop_host) {
        Status status;
        for (const auto& run : runs) run->retired.store(true);
        if (final && command != Acquisition::idle) {
            command = Acquisition::uncertain;
            auto stopped = link_status();
            if (stopped) stopped = native->acquisition(false);
            if (stopped) command = Acquisition::idle;
            else append(status, Error{stopped.error().code, "eBUS AcquisitionStop uncertain: " + stopped.error().message});
        }
        for (auto it = runs.rbegin(); it != runs.rend(); ++it) {
            auto& run = **it;
            std::lock_guard receiver_lock(run.mutex);
            if (run.native) {
                append(status, run.native->retire());
                run.native.reset();
            }
            if (drop_host) run.host->retire();
        }
        if (final && enable_attempted && command == Acquisition::idle) {
            auto disabled = link_status();
            if (disabled) disabled = native->streaming(false);
            if (disabled) disabled = require_lock(0);
            append(status, disabled);
            enable_attempted = false; // do not issue a duplicate after an uncertain result
        }
        for (auto it = runs.rbegin(); it != runs.rend(); ++it) {
            auto& run = **it;
            if (!run.original) continue;
            if (command == Acquisition::uncertain)
                append(status, Error{ErrorCode::invalid_state, "eBUS destination not restored after uncertain camera stop"});
            else {
                auto restored = link_status();
                if (restored) {
                    auto current = native->destination(run.channel);
                    if (!current || current.value() != *run.original) restored = program(run, *run.original);
                }
                if (!restored) append(status, Error{restored.error().code,
                    "eBUS destination restoration failed: " + restored.error().message});
            }
            run.original.reset();
        }
        append(cleanup_fault, status);
        return status;
    }

    Status budget(std::span<const std::shared_ptr<Run>> staged) {
        auto total = host_bytes->load();
        for (const auto& run : active) {
            const auto sum = checked_size_sum(total, run->native_bytes);
            if (!sum) return Error{ErrorCode::resource_exhausted, "eBUS active pool size overflow"};
            total = *sum;
        }
        for (const auto& run : staged) {
            const auto n = checked_size_product(run->config.payload_bytes, native_slots + host_slots);
            const auto sum = n ? checked_size_sum(total, *n) : std::nullopt;
            if (!sum || *sum > device_limit)
                return Error{ErrorCode::resource_exhausted, "eBUS aggregate native and retained host pool budget exceeded"};
            total = *sum;
        }
        return {};
    }

    Result<RunConfiguration> size_run(Run& run, CameraConfiguration config, PixelRepresentation format,
                                     std::int64_t payload, StreamId source = {}, ImageProductId product = {}) {
        const auto native_pool = profiles::plan_pool(payload, config, native_slots, frame_limit, pool_limit, format);
        if (!native_pool) return native_pool.error();
        const auto host_pool = profiles::plan_pool(payload, config, host_slots, frame_limit, pool_limit, format);
        if (!host_pool) return host_pool.error();
        run.native_bytes = native_pool.value().total_bytes;
        return RunConfiguration{config, format, native_pool.value().buffer_bytes, source, product, ++generation};
    }

    Status start(std::span<const std::shared_ptr<Run>> staged) {
        if (auto s = budget(staged); !s) return s;
        const bool fresh = active.empty();
        if (auto s = require_lock(fresh ? 0 : 1); !s) return s;
        Status status;
        try {
            for (const auto& run : staged) {
                status = native->prepare_host(*run->host, run->config, host_bytes);
                if (!status) break;
            }
            if (status) for (const auto& run : staged) {
                status = stage(*run);
                if (!status) break;
            }
            if (status) status = link_status();
            if (status && fresh) {
                enable_attempted = true;
                status = native->streaming(true);
                if (status) status = require_lock(1);
                if (status) status = link_status();
                if (status) {
                    command = Acquisition::uncertain;
                    status = native->acquisition(true);
                    if (status) command = Acquisition::owned;
                }
            }
            if (status && !fresh) status = require_lock(1);
            if (status) status = link_status();
        } catch (const std::bad_alloc&) {
            status = Error{ErrorCode::resource_exhausted, "eBUS receiver preparation allocation failed"};
        } catch (...) {
            (void)retire(staged, fresh, true);
            throw;
        }
        if (!status) {
            append(status, retire(staged, fresh, true));
            return status;
        }
        for (const auto& run : staged) {
            active.push_back(run); // reserved before any native operation
            run->retired.store(false);
        }
        return {};
    }

    Status close() {
        std::lock_guard lock(mutex);
        if (closed.exchange(true)) return cleanup_fault;
        if (!active.empty()) {
            (void)retire(active, true, true);
            active.clear();
        }
        if (lost() && cleanup_fault)
            cleanup_fault = Error{ErrorCode::disconnected, "eBUS connection lost; closed without claiming camera cleanup"};
        append(cleanup_fault, native->close());
        reservation.reset();
        return cleanup_fault;
    }
};

class Source final : public NativeSource {
public:
    explicit Source(std::shared_ptr<State> state, std::shared_ptr<Run> run = {})
        : state_(std::move(state)), run_(std::move(run)), fixed_(bool(run_)) {}
    Result<RunConfiguration> start() override {
        return Error{ErrorCode::invalid_state, "eBUS start requires a host pool"};
    }
    Result<RunConfiguration> start_with_pool(const std::shared_ptr<HostPool>& host) override {
        std::lock_guard lock(state_->mutex);
        if (auto s = state_->ready(); !s) return s.error();
        if (!state_->active.empty()) return Error{ErrorCode::busy, "eBUS acquisition already active"};
        {
            std::lock_guard host_lock(host->mutex);
            for (const auto& slot : host->slots)
                if (slot && slot.use_count() > 1)
                    return Error{ErrorCode::resource_exhausted, "eBUS retained leases prevent legacy restart"};
            host->slots = {};
        }
        auto run = std::make_shared<Run>();
        run->host = host;
        auto config = state_->profile->preflight(state_->native->features());
        if (!config) return config.error();
        auto payload = state_->native->features().read_integer("PayloadSize");
        if (!payload) return payload.error();
        auto sized = state_->size_run(*run, config.value(), state_->caps.representation, payload.value());
        if (!sized) return sized.error();
        run->config = sized.value();
        if (auto s = state_->start(std::span(&run, 1)); !s) return s.error();
        run_ = std::move(run); // source operations serialized by wrapper
        return sized;
    }
    Status receive_status() const override {
        if (state_->lost()) return Error{ErrorCode::disconnected, "eBUS device connection lost; close and reopen"};
        if (state_->closed.load() || !run_ || run_->retired.load())
            return Error{ErrorCode::stopped, "eBUS receiver retired"};
        return {};
    }
    Result<NativeBuffer> next(std::uint32_t ms) override {
        if (!run_) return Error{ErrorCode::stopped, "eBUS receiver not started"};
        std::unique_lock lock(run_->mutex);
        if (auto s = receive_status(); !s) return s.error();
        auto next = run_->native->next(ms);
        if (next && next.value().buffer) borrowed_ = std::move(lock);
        else if (auto s = receive_status(); !s) return s.error();
        return next;
    }
    Status release(PvBuffer* buffer) override {
        auto guard = std::move(borrowed_);
        return run_->native->release(buffer);
    }
    Status stop() override {
        if (!run_ || run_->retired.load()) return {}; // also used by unpublished wrappers
        std::lock_guard lock(state_->mutex);
        auto& active = state_->active;
        const auto it = std::find(active.begin(), active.end(), run_);
        if (it == active.end()) return {};
        auto result = state_->retire(std::span(&run_, 1), active.size() == 1, fixed_);
        active.erase(it);
        return result;
    }
private:
    const std::shared_ptr<State> state_;
    std::shared_ptr<Run> run_;
    const bool fixed_;
    std::unique_lock<std::mutex> borrowed_;
};

class Device final : public ICameraDevice, public device_registers::IRegisterDevice {
public:
    explicit Device(std::shared_ptr<State> state) : state_(std::move(state)) {}
    ~Device() override { try { (void)close(); } catch (...) {} }
    CameraCapabilities capabilities() const override { return state_->caps; }
    device_registers::Status with_registers(
        const std::function<device_registers::Status(device_registers::IDeviceRegisters&)>& operation) override {
        if (!operation) return Error{ErrorCode::invalid_argument, "empty register transaction"};
        std::lock_guard lock(state_->mutex);
        if (auto s = state_->ready(); !s) return s.error();
        if (state_->plan) return Error{ErrorCode::unsupported, "Raw registers unavailable for fixed eBUS transports"};
        return state_->native->registers(operation, [&] { return state_->ready(); });
    }
    Result<CameraConfiguration> configuration() const override {
        std::lock_guard lock(state_->mutex);
        if (auto s = state_->ready(); !s) return s.error();
        if (state_->plan) return Error{ErrorCode::unsupported, "Use fixed eBUS product configuration"};
        if (!state_->active.empty()) return Error{ErrorCode::busy, "eBUS configuration snapshot requires stopped acquisition"};
        return state_->profile->configuration(state_->native->features(), [&] { return state_->ready(); });
    }
    Result<CameraConfiguration> apply(const CameraConfiguration& request) override {
        std::lock_guard lock(state_->mutex);
        if (auto s = state_->ready(); !s) return s.error();
        if (state_->plan) return Error{ErrorCode::unsupported, "Fixed eBUS products cannot be reconfigured"};
        if (!state_->active.empty()) return Error{ErrorCode::busy, "eBUS configuration writes require stopped acquisition"};
        return state_->profile->apply(state_->native->features(), request,
            [&] { return state_->ready(); }, [&](std::string_view) { return state_->ready(); });
    }
    Result<std::unique_ptr<IFrameStream>> create_stream() override {
        std::lock_guard lock(state_->mutex);
        if (auto s = state_->ready(); !s) return s.error();
        if (state_->plan) return Error{ErrorCode::unsupported, "Use selected acquisition for fixed eBUS transports"};
        if (!state_->legacy.expired()) return Error{ErrorCode::busy, "eBUS device already has a stream"};
        auto source = std::make_shared<Source>(state_);
        state_->legacy = source;
        return make_stream(std::move(source), state_->profile);
    }
    Result<StreamTopology> stream_topology() const override {
        if (!state_->plan) return ICameraDevice::stream_topology();
        std::lock_guard lock(state_->mutex);
        if (auto s = state_->ready(); !s) return s.error();
        return state_->topology;
    }
    Result<std::vector<std::unique_ptr<IFrameStream>>> start_acquisition(
        std::span<const StreamId> selected, std::uint64_t configuration_generation) override {
        if (!state_->plan) return ICameraDevice::start_acquisition(selected, configuration_generation);
        std::lock_guard lock(state_->mutex);
        auto& state = *state_;
        if (auto s = state.ready(); !s) return s.error();
        const auto& transports = state.plan->transports;
        if (selected.size() > transports.size()) return Error{ErrorCode::invalid_argument, "Too many selected eBUS transports"};
        if (auto s = validate_stream_selection(selected); !s) return s.error();
        std::vector<std::shared_ptr<Run>> staged;
        std::vector<std::unique_ptr<IFrameStream>> receivers;
        try {
            std::array<const profiles::NativeImageTransport*, max_transports> entries{};
            for (std::size_t i = 0; i < selected.size(); ++i) {
                const auto entry = std::ranges::find_if(transports, [&](const auto& e) { return e.image.source == selected[i]; });
                if (entry == transports.end()) return Error{ErrorCode::invalid_argument, "Unknown selected eBUS transport"};
                if (std::ranges::any_of(state.active, [&](const auto& r) { return r->config.source == selected[i]; }))
                    return Error{ErrorCode::busy, "Selected eBUS transport already active"};
                entries[i] = &*entry;
            }
            if (!state.live_join() && (!state.active.empty() || selected.size() != transports.size()))
                return Error{ErrorCode::unsupported, "eBUS batch-only acquisition requires the complete selected set at rest"};
            staged.reserve(selected.size());
            receivers.reserve(selected.size());
            for (std::size_t i = 0; i < selected.size(); ++i) {
                const auto& entry = *entries[i];
                if (auto s = state.verify(entry); !s) return s.error();
                auto run = std::make_shared<Run>();
                run->host = std::make_shared<HostPool>();
                run->channel = entry.channel;
                auto config = state.size_run(*run, entry.image.configuration, entry.image.representation,
                                             entry.payload_bytes, entry.image.source, entry.image.id);
                if (!config) return config.error();
                run->config = config.value();
                receivers.push_back(make_stream(std::make_shared<Source>(state_, run), state.profile, run->host,
                                                run->config, configuration_generation));
                staged.push_back(std::move(run));
            }
            if (auto s = state.start(staged); !s) return s.error();
        } catch (const std::bad_alloc&) {
            return Error{ErrorCode::resource_exhausted, "eBUS acquisition allocation failed"};
        }
        return receivers;
    }
    Status close() override { return state_->close(); }
private:
    const std::shared_ptr<State> state_;
};
} // namespace

Result<std::shared_ptr<ICameraDevice>> admit_device(std::unique_ptr<NativeDevice> native,
    std::shared_ptr<const profiles::ICameraProfile> owner, std::shared_ptr<void> reservation) {
    auto state = std::make_shared<State>(std::move(native), std::move(owner), std::move(reservation));
    if (auto s = state->ready(); !s) return s.error();
    auto policy = state->owner->open(state->native->features());
    if (!policy) return policy.error();
    if (!policy.value()) return Error{ErrorCode::invalid_state, "profile open returned null state"};
    state->profile = std::move(policy).value();
    state->caps = state->profile->capabilities();
    if (auto s = state->discover(); !s) return s.error();
    if (auto s = state->ready(); !s) return s.error();
    return std::shared_ptr<ICameraDevice>(std::make_shared<Device>(std::move(state)));
}
} // namespace gige_mel::backend::pleora