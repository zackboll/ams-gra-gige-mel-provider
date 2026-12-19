#include "channel_core.hpp"
#include "capabilities.hpp"
#include "host_buffer.hpp"
#include "stream_state.hpp"
#include "test_hooks.hpp"
#include "../config_parser.hpp"
#include <algorithm>
#include <cmath>
#include <limits>

namespace gige_mel {
namespace [[gnu::visibility("hidden")]] provider_detail {
namespace {

bool accepts_frame_buffers(ir::ChannelType type) {
    return type == ir::ChannelType::IRSTImage || type == ir::ChannelType::StackedImage;
}

// Under the operations lock, after admission and before any source is opened.
// Keep exception containment specific to the non-reentrant extension.
backend::Result<backend::ImageFieldOfView> resolve_image_field_of_view(
    const Runtime& runtime, const backend::ImageProductDescriptor& product) {
    const auto& configuration = product.configuration;
    std::optional<backend::ImageFieldOfView> custom;
    try {
        if (const auto* source = dynamic_cast<const backend::IProductImageFieldOfViewSource*>(runtime.device.get())) {
            auto result = source->product_image_field_of_view(product.id, configuration);
            if (!result) return backend::Error{result.error().code, "Image FOV source: " + result.error().message};
            custom = result.value();
        } else if (const auto* legacy = dynamic_cast<const backend::IImageFieldOfViewSource*>(runtime.device.get())) {
            auto result = legacy->image_field_of_view(configuration);
            if (!result) return backend::Error{result.error().code, "Image FOV source: " + result.error().message};
            custom = result.value();
        }
    } catch (const std::exception& error) {
        return backend::Error{backend::ErrorCode::io_error, std::string("Image FOV source exception: ") + error.what()};
    } catch (...) {
        return backend::Error{backend::ErrorCode::io_error, "Image FOV source threw an unknown exception"};
    }
    const auto value = custom ? *custom : backend::ImageFieldOfView{
        configuration.width * runtime.settings.horizontal_radians_per_pixel,
        configuration.height * runtime.settings.vertical_radians_per_pixel};
    const auto valid = [](double angle) { return std::isfinite(angle) && angle > 0; };
    if (!valid(value.horizontal_radians) || !valid(value.vertical_radians)) {
        const auto* axis = !valid(value.horizontal_radians) ? "horizontal" : "vertical";
        return backend::Error{backend::ErrorCode::invalid_argument,
            std::string(custom ? "Image FOV source: " : "Image FOV session pitch: ") + axis + " angle must be finite and positive"};
    }
    return value;
}

std::shared_ptr<ImageTransport> make_image_transport(const Runtime& runtime, backend::StreamId source,
    std::uint64_t generation, const backend::ImageProductDescriptor& initiating_product) {
    auto receiver = std::make_shared<ImageTransport>();
    receiver->source = source;
    receiver->generation = generation;
    for (const auto& p : runtime.topology.products) if (p.source == source) {
        auto product = p.id == initiating_product.id ? initiating_product : p;
        if (runtime.actual_timing) backend::set_image_timing(product, *runtime.actual_timing);
        const auto layout = mel_image_layout(product.representation, product.configuration);
        if (!layout) throw std::logic_error("Image transport has an invalid admitted route layout");
        receiver->routes.push_back({product, *layout, {}, false, {}, {}});
    }
    return receiver;
}

ImageRoute& image_route(ImageTransport& receiver, backend::ImageProductId id) {
    const auto route = std::find_if(receiver.routes.begin(), receiver.routes.end(),
        [&](const auto& candidate) { return candidate.product.id == id; });
    if (route == receiver.routes.end()) throw std::logic_error("Image product is missing its admitted receiver route");
    return *route;
}

} // namespace

ChannelCore::ChannelCore(std::shared_ptr<Runtime> runtime, ir::Config config,
                         const backend::ImageProductDescriptor* product)
    : runtime_(std::move(runtime)), config_(std::move(config)), product_(product) {}

ChannelCore::~ChannelCore() {
    // Public detach/disable normally joins first. If a consumer destroys its
    // control graph from a callback, state captured by the thread still owns
    // every object it needs; never join the current thread.
    // Derived auxiliary cleanup belongs to disable/detach and the derived
    // destructor, never a virtual hook reached from this base destructor.
    stop_locked();
    for (auto& buffer : buffers_) buffer->unbind();
}

ir::ChannelType ChannelCore::type() const { return config_.getChannelType(); }

bool ChannelCore::is_detached() const { return detached_.load(); }

mel::RequestFor<ir::Return> ChannelCore::sendKeepAliveRep() {
    if (is_detached()) return failed<ir::Return>(mel::ErrorCode::InvalidState, "channel is detached");
    return ready(ir::Return::Success);
}

mel::RequestFor<ir::ChannelCommsTestRep> ChannelCore::send(ir::ChannelCommsTestReq request) {
    if (in_navigation_submission)
        return failed<ir::ChannelCommsTestRep>(mel::ErrorCode::InvalidState, "communications unavailable during backend navigation submission");
    const auto control_pin = runtime_->control.load().lock();
    if (!control_pin || is_detached()) return failed<ir::ChannelCommsTestRep>(mel::ErrorCode::InvalidState, "channel is detached");
    const auto self = shared_from_this();
    ir::ChannelCommsTestRep reply(request.getCommandID(), request.getRequestID());
    auto result = ready(reply);
    std::function<void(ir::Channel&, const ir::ChannelCommsTestRep*)> callback;
    { std::lock_guard lock(callback_mutex_); callback = comms_callback_; }
    invoke(callback, reply);
    return result;
}

ir::Return ChannelCore::registerBuffer(std::shared_ptr<ir::Buffer> buffer) {
    if (in_provider_callback()) return ir::Return::Fail;
    const auto control_pin = runtime_->control.load().lock();
    if (!control_pin) return ir::Return::Fail;
    std::lock_guard operation(runtime_->operations);
    if (is_detached()) return ir::Return::Fail;
    // Once the handle is admitted, a non-frame channel has no buffer pool
    // regardless of enablement. Do not inspect or retain the argument.
    if (!accepts_frame_buffers(type())) return ir::Return::NotSupported;
    if (enabled_) return ir::Return::Fail;
    auto host = std::dynamic_pointer_cast<HostBuffer>(buffer);
    if (!host) return ir::Return::BadPointer;
    if (buffers_.size() >= runtime_->settings.maximum_registered_buffers) return ir::Return::Fail;
    const auto minimum_size = static_cast<std::size_t>(getCapabilities().getBufferSize());
    const auto status = host->bind(this, runtime_->affinity, minimum_size);
    if (status != ir::Return::Success) return status;
    const auto start = reinterpret_cast<std::uintptr_t>(host->getBufferAddress());
    const auto end = start + static_cast<std::size_t>(host->getSize());
    std::erase_if(runtime_->registered_memory, [&](const auto& entry) {
        const auto registered = entry.lock();
        return !registered || registered == host || !registered->reserved();
    });
    for (const auto& entry : runtime_->registered_memory) {
        const auto registered = entry.lock();
        if (registered && registered != host && registered->overlaps_reserved(start, end)) {
            host->unbind(); return ir::Return::Fail;
        }
    }
    try { runtime_->registered_memory.push_back(host); buffers_.push_back(host); }
    catch (...) { host->unbind(); throw; }
    return ir::Return::Success;
}

ir::Return ChannelCore::unregisterBuffer(std::shared_ptr<ir::Buffer> buffer) {
    if (in_provider_callback()) return ir::Return::Fail;
    const auto control_pin = runtime_->control.load().lock();
    if (!control_pin) return ir::Return::Fail;
    std::lock_guard operation(runtime_->operations);
    if (is_detached()) return ir::Return::Fail;
    if (!accepts_frame_buffers(type())) return ir::Return::NotSupported;
    if (enabled_) return ir::Return::Fail;
    const auto found = std::find(buffers_.begin(), buffers_.end(), buffer);
    if (found == buffers_.end()) return ir::Return::BadPointer;
    if ((*found)->outstanding()) return ir::Return::Fail;
    (*found)->unbind();
    buffers_.erase(found);
    return ir::Return::Success;
}

ir::Return ChannelCore::enable() {
    if (in_provider_callback()) return ir::Return::Fail;
    const auto control_pin = runtime_->control.load().lock();
    if (!control_pin) return ir::Return::Fail;
    std::lock_guard operation(runtime_->operations);
    if (is_detached()) return ir::Return::Fail;
    if (enabled_) {
        const bool failed = (stream_state_ && stream_state_->failed) ||
            (image_subscription_ && (image_subscription_->failed || (runtime_->prepared_images
                ? runtime_->prepared_images->phase != PreparedImageGroup::Phase::active
                : runtime_->image_receivers[receiver_index_]->failed.load())));
        return failed ? ir::Return::Fail : ir::Return::Success;
    }
    if (type() != ir::ChannelType::IRSTImage && type() != ir::ChannelType::StackedImage) { enabled_ = true; return ir::Return::Success; }
    if (runtime_->task_session) return ir::Return::Fail;
    if (buffers_.empty() || !config_.getImgLstnr()) return ir::Return::Fail;
    if (product_) {
        try { return start_image_locked(); }
        catch (const std::exception& error) { runtime_->report(error.what()); }
        catch (...) { runtime_->report("Image acquisition startup threw an unknown exception"); }
        return ir::Return::Fail;
    }

    auto state = std::make_shared<StreamState>();
    state->runtime = runtime_;
    state->buffers = buffers_;
    state->listener = config_.getImgLstnr();
    {
        std::lock_guard lock(runtime_->state_mutex);
        if (!runtime_->configuration_valid || runtime_->acquisition_active_locked() || runtime_->prepared_cleanup_fault)
            return ir::Return::Fail;
        state->generation = runtime_->configuration_generation;
    }
    const auto bytes = static_cast<std::size_t>(runtime_->stack_support.packed_bytes);
    for (const auto& buffer : buffers_) {
        if (buffer->outstanding() || static_cast<std::size_t>(buffer->getSize()) < bytes) return ir::Return::Fail;
    }
    try {
        auto* source = dynamic_cast<backend::IStackedImageSource*>(runtime_->device.get());
        if (!source || source->stacked_image_support() != runtime_->stack_support) return ir::Return::Fail;
        auto opened = source->open_stacked_images(state->generation);
        if (!opened) { runtime_->report(opened.error().message); return ir::Return::Fail; }
        state->stack_stream = std::move(opened).value();
        if (!state->stack_stream) return ir::Return::Fail;
        {
            std::lock_guard lock(runtime_->state_mutex);
            runtime_->stack_acquisition = state;
        }
        stream_state_ = state;
        enabled_ = true;
        worker_ = std::thread([state, weak = weak_from_this()] { run_stacks(state, weak); });
        return ir::Return::Success;
    } catch (const std::exception& error) {
        state->stopping = true;
        if (state->stack_stream) state->stack_stream->request_stop();
        {
            // Unpublish while the local state still owns the acquisition,
            // including thread-construction failure after publication.
            std::lock_guard lock(runtime_->state_mutex);
            runtime_->stack_acquisition.reset();
        }
        stream_state_.reset();
        enabled_ = false;
        runtime_->report(error.what());
        return ir::Return::Fail;
    }
}

ir::Return ChannelCore::start_image_locked() {
    if (!runtime_->configuration_valid || !runtime_->stack_acquisition.expired()) return ir::Return::Fail;
    if (runtime_->prepared_cleanup_fault || (runtime_->prepared_images &&
        runtime_->prepared_images->phase != PreparedImageGroup::Phase::active)) return ir::Return::Fail;
    auto product = *product_;
    if (runtime_->legacy_image) {
        const auto changed = product.configuration != runtime_->configuration;
        product.configuration = runtime_->configuration;
        if (changed) { product.row_stride_bytes.reset(); product.span_bytes.reset(); }
    } else if (runtime_->actual_timing) backend::set_image_timing(product, *runtime_->actual_timing);
    const auto& c = product.configuration;
    const auto layout = mel_image_layout(product.representation, c);
    if (!layout) return ir::Return::Fail;
    for (const auto& buffer : buffers_)
        if (buffer->outstanding() || static_cast<std::size_t>(buffer->getSize()) < layout->image_bytes)
            return ir::Return::Fail;
    auto fov = resolve_image_field_of_view(*runtime_, product);
    if (!fov) { runtime_->report(fov.error().message); return ir::Return::Fail; }
    auto sub = std::make_shared<ImageSubscription>();
    sub->channel = weak_from_this();
    sub->listener = config_.getImgLstnr();
    sub->buffers = buffers_;
    sub->field_of_view = fov.value();
    sub->location = config_.getSensorLocation();

    const auto& sources = runtime_->topology.streams;
    const auto source = std::find_if(sources.begin(), sources.end(), [&](const auto& s) { return s.id == product.source; });
    if (source == sources.end()) return ir::Return::Fail;
    const auto index = static_cast<std::size_t>(source - sources.begin());
    if (runtime_->image_coordination != backend::ImageReceiverCoordination::IndependentReceivers)
        return start_prepared_image_locked(index, product, sub);
    auto& slot = runtime_->image_receivers[index];
    if (slot) {
        std::lock_guard routing(slot->routing);
        auto& route = image_route(*slot, product.id);
        if (slot->stopping || slot->failed || route.clock_fault || route.subscription) return ir::Return::Fail;
        route.subscription = sub;
        image_subscription_ = std::move(sub);
        receiver_index_ = index;
        enabled_ = true;
        return ir::Return::Success;
    }

    if (!runtime_->legacy_image && runtime_->image_run_token == std::numeric_limits<std::uint64_t>::max())
        return ir::Return::Fail;
    // Use a fresh echoed token for each attempted fixed-plan start, independent
    // of any timing revision, so even the
    // first returned lease cannot replay an earlier run's token.
    const auto generation = runtime_->legacy_image ? runtime_->configuration_generation : ++runtime_->image_run_token;
    auto receiver = make_image_transport(*runtime_, product.source, generation, product);
    image_route(*receiver, product.id).subscription = sub;
    const std::array selected{receiver->source};
    auto started = runtime_->device->start_acquisition(selected, receiver->generation);
    if (!started) { runtime_->report(started.error().message); return ir::Return::Fail; }
    auto streams = std::move(started).value();
    if (streams.size() != 1 || !streams.front()) {
        for (const auto& stream : streams) if (stream) stream->stop();
        runtime_->report("backend returned an invalid selected receiver set");
        return ir::Return::Fail;
    }
    receiver->stream = std::move(streams.front());
    try {
        if (!start_auxiliary_locked()) throw std::runtime_error("auxiliary source subscription failed");
        GIGE_MEL_IMAGE_STARTUP_SEAM(before_worker);
        receiver->worker = std::thread([runtime = runtime_, receiver] {
            receiver->ready.wait();
            run_images(runtime, receiver);
        });
    } catch (...) {
        stop_auxiliary_locked();
        receiver->stream->stop();
        throw;
    }
    image_subscription_ = std::move(sub);
    receiver_index_ = index;
    enabled_ = true;
    {
        std::lock_guard lock(runtime_->state_mutex);
        slot = receiver;
    }
    receiver->ready.count_down();
    return ir::Return::Success;
}

ir::Return ChannelCore::start_prepared_image_locked(std::size_t index, const backend::ImageProductDescriptor& product,
                                                   const std::shared_ptr<ImageSubscription>& sub) {
    using Phase = PreparedImageGroup::Phase;
    const auto commit_channel = [&] {
        image_subscription_ = sub;
        receiver_index_ = index;
        enabled_ = true;
    };
    if (runtime_->prepared_cleanup_fault) return ir::Return::Fail;
    if (const auto group = runtime_->prepared_images) {
        auto& receiver = *group->receivers[index];
        auto& route = image_route(receiver, product.id);
        const auto admissible = [&] {
            return group->phase == Phase::active && !route.clock_fault && !route.subscription;
        };
        {
            std::lock_guard routing(receiver.routing);
            if (!admissible()) return ir::Return::Fail;
        }
        // No auxiliary startup under the route/state locks. The final check
        // linearizes the subscription against a concurrent source/clock fault.
        try {
            GIGE_MEL_IMAGE_STARTUP_SEAM(before_auxiliary);
            if (start_auxiliary_locked()) {
                std::lock_guard state(runtime_->state_mutex);
                std::lock_guard routing(receiver.routing);
                if (admissible()) {
                    route.subscription = sub;
                    ++group->subscriptions;
                    commit_channel();
                    return ir::Return::Success;
                }
            }
        } catch (...) {
            stop_auxiliary_locked();
            throw;
        }
        stop_auxiliary_locked();
        return ir::Return::Fail;
    }

    if (runtime_->image_run_token == std::numeric_limits<std::uint64_t>::max()) return ir::Return::Fail;
    const auto group = std::make_shared<PreparedImageGroup>();
    group->generation = ++runtime_->image_run_token;
    group->retirement = runtime_->prepared_retirement;
    std::vector<backend::StreamId> selected;
    for (const auto& source : runtime_->topology.streams) {
        selected.push_back(source.id);
        group->receivers.push_back(make_image_transport(*runtime_, source.id, group->generation, product));
    }
    image_route(*group->receivers[index], product.id).subscription = sub;

    const auto report_startup = [&](const char* message) noexcept {
        try { runtime_->report(message); } catch (...) {}
    };
    {
        std::lock_guard state(runtime_->state_mutex);
        runtime_->prepared_starting = true;
        runtime_->prepared_retirement_state.reset();
    }
    bool auxiliary_attempted = false;
    bool admitted = false;
    std::vector<std::unique_ptr<backend::IFrameStream>> streams;
    try {
        auto started = runtime_->device->start_acquisition(selected, group->generation);
        if (!started) report_startup(started.error().message.c_str());
        else {
            admitted = true;
            streams = std::move(started).value();
            if (streams.size() != selected.size() || std::ranges::any_of(streams, [](const auto& s) { return !s; })) {
                report_startup("backend returned an invalid prepared receiver set");
            } else {
                for (std::size_t i = 0; i < streams.size(); ++i) group->receivers[i]->stream = std::move(streams[i]);
                auxiliary_attempted = true;
                GIGE_MEL_IMAGE_STARTUP_SEAM(before_auxiliary);
                if (start_auxiliary_locked()) {
                    for (const auto& receiver : group->receivers) {
                        GIGE_MEL_IMAGE_STARTUP_SEAM(before_worker);
                        receiver->worker = std::thread([runtime = runtime_, group, receiver] {
                            group->ready.wait();
                            if (group->phase == Phase::active) run_images(runtime, receiver, group.get());
                        });
                    }
                    {
                        std::lock_guard state(runtime_->state_mutex);
                        commit_channel();
                        group->subscriptions = 1;
                        group->phase = Phase::active;
                        runtime_->prepared_images = group;
                        runtime_->prepared_starting = false;
                    }
                    group->ready.count_down();
                    return ir::Return::Success;
                }
                // The auxiliary hook supplies its primary diagnostic, if any.
            }
        }
    } catch (const std::exception& error) { report_startup(error.what()); }
    catch (...) { report_startup("prepared Image startup threw an unknown exception"); }

    group->phase = Phase::retiring;
    group->cancel();
    for (const auto& stream : streams) if (stream) stream->request_stop();
    group->ready.count_down();
    if (auxiliary_attempted) stop_auxiliary_locked();
    // A malformed success still owns the exact native token. Its unadmitted
    // wrappers stay alive until explicit group retirement has returned.
    if (!group->retirement) for (const auto& stream : streams) if (stream) stream->stop();
    runtime_->retire_prepared_locked(*group, admitted);
    streams.clear();
    runtime_->observe_prepared_cleanup_locked();
    {
        std::lock_guard state(runtime_->state_mutex);
        runtime_->prepared_starting = false;
    }
    return ir::Return::Fail;
}

void ChannelCore::close_image_admission_locked() {
    if (image_subscription_) {
        std::lock_guard lock(callback_mutex_);
        image_subscription_->accepting = false;
    }
}

void ChannelCore::stop_image_locked() {
    close_image_admission_locked();
    const auto sub = std::move(image_subscription_);
    if (const auto group = runtime_->prepared_images) {
        auto& receiver = *group->receivers[receiver_index_];
        bool last;
        {
            std::lock_guard state(runtime_->state_mutex);
            std::lock_guard routing(receiver.routing);
            image_route(receiver, product_->id).subscription.reset();
            if (sub->failed) --receiver.faulted_subscriptions;
            last = --group->subscriptions == 0;
            if (last) group->phase = PreparedImageGroup::Phase::retiring;
        }
        if (last) group->cancel();
        {
            std::unique_lock lock(callback_mutex_);
            callback_cv_.wait(lock, [&] { return !sub->in_flight; });
        }
        if (last) runtime_->finish_prepared_retirement_locked();
        return;
    }
    const auto receiver = runtime_->image_receivers[receiver_index_];
    bool last;
    {
        std::lock_guard routing(receiver->routing);
        last = std::none_of(receiver->routes.begin(), receiver->routes.end(), [&](const auto& route) {
            return route.subscription && route.subscription != sub;
        });
        for (auto& route : receiver->routes) if (route.subscription == sub) {
            if (!last && sub->failed) --receiver->faulted_subscriptions;
            route.subscription.reset();
        }
        if (last) receiver->stopping = true;
    }
    if (last) {
        receiver->stream->request_stop();
        if (receiver->worker.get_id() == std::this_thread::get_id()) receiver->worker.detach();
        else receiver->worker.join(); // Also drains the last subscription.
    }
    // A delivery pin outlives this reservation. If destruction occurs on that
    // worker, its reservation is already gone and no other callback owns Control.
    {
        std::unique_lock lock(callback_mutex_);
        callback_cv_.wait(lock, [&] { return !sub->in_flight; });
    }
    if (!last) return;
    receiver->stream->stop();
    {
        std::lock_guard lock(runtime_->state_mutex);
        runtime_->image_receivers[receiver_index_].reset();
    }
    // The local owner keeps destruction outside state_mutex. On a self-detach
    // the worker observes stopping before attempting another receive.
    receiver->stream.reset();
}

ir::Return ChannelCore::disable() {
    if (in_provider_callback()) return ir::Return::Fail;
    // Pin before taking operations: a callback dropping the last external
    // Control must not run its destructor while this thread joins it.
    const auto control_pin = runtime_->control.load().lock();
    if (!control_pin) return ir::Return::Fail;
    std::lock_guard operation(runtime_->operations);
    if (is_detached()) return ir::Return::Fail;
    if (runtime_->prepared_images) close_image_admission_locked();
    stop_auxiliary_locked();
    stop_locked();
    return ir::Return::Success;
}

ir::ChannelCapability ChannelCore::getCapabilities() const {
    return capability(*runtime_, type(), config_.getChanID(), &config_, product_);
}

ir::Return ChannelCore::registerMetadataCallback(std::function<void(ir::Channel&, const ir::ChannelCommsTestRep* const)> callback) {
    return register_callback(comms_callback_, std::move(callback));
}

void ChannelCore::detach_locked() {
    { std::lock_guard lock(callback_mutex_); detached_ = true; }
    stop_auxiliary_locked();
    stop_locked();
    // Only defensive destruction involving this runtime may skip its own
    // drain. External detach must still wait for every admitted callback.
    if (!in_runtime_callback(runtime_.get())) {
        std::unique_lock lock(callback_mutex_);
#if defined(GIGE_MEL_PROVIDER_TEST_SEAMS)
        if (active_metadata_callbacks_ != 0) GIGE_MEL_CONFIGURATION_RESPONSE_SEAM(detach_waiting);
#endif
        callback_cv_.wait(lock, [this] { return active_metadata_callbacks_ == 0; });
    }
    for (auto& buffer : buffers_) buffer->unbind();
    buffers_.clear();
}

ConfigurationOutcome ChannelCore::configure_locked(const backend::CameraConfiguration& requested, bool profile_valid) {
    if (!runtime_->legacy_image)
        return ConfigurationOutcome::failure({backend::ErrorCode::unsupported, "fixed Image products do not provide device-wide camera configuration"});
    if (runtime_->task_session)
        return ConfigurationOutcome::failure({backend::ErrorCode::invalid_state, "retire tasking before configuring"});
    {
        std::lock_guard lock(runtime_->state_mutex);
        if (runtime_->acquisition_active_locked())
            return ConfigurationOutcome::failure({backend::ErrorCode::invalid_state, "disable image acquisition before configuring"});
    }
    if (!profile_valid || !valid_layout(requested, runtime_->camera_capabilities)) {
        const std::string message = "camera configuration cannot be satisfied: requires a complete, valid Mono8 staring configuration";
        runtime_->report(message);
        return ConfigurationOutcome::failure({backend::ErrorCode::invalid_argument, message}, false);
    }
    auto applied = runtime_->device->apply(requested);
    // Even an apply failure may have partially mutated the device.
    auto actual = runtime_->device->configuration();
    bool valid;
    {
        std::lock_guard lock(runtime_->state_mutex);
        ++runtime_->configuration_generation;
        valid = actual && valid_layout(actual.value(), runtime_->camera_capabilities);
        runtime_->configuration_valid = valid;
        if (valid) runtime_->configuration = actual.value();
    }
    ConfigurationOutcome outcome;
    if (!actual) outcome = ConfigurationOutcome::failure(actual.error());
    else if (!applied) {
        const auto code = applied.error().code;
        outcome = ConfigurationOutcome::failure(applied.error(),
            code != backend::ErrorCode::invalid_argument && code != backend::ErrorCode::unsupported);
    } else if (!valid || actual.value() != requested) {
        outcome.description = "camera readback differs from requested configuration or violates the supported layout";
    } else outcome.success = true;
    if (!outcome.success) runtime_->report(outcome.description);
    return outcome;
}

ConfigurationOutcome ChannelCore::configure_timing_locked(const backend::ImageTimingSnapshot& requested) {
    using namespace backend;
    auto& r = *runtime_;
    const auto failure = [](ErrorCode code, std::string message) {
        return ConfigurationOutcome::failure({code, std::move(message)});
    };
    if (!r.initialized) return failure(ErrorCode::invalid_state, "initialize the manager before configuring timing");
    if (!r.timing_device) return failure(ErrorCode::unsupported, "multi-image timing configuration is unsupported");
    if (r.task_session || r.acquisition_active_locked() || r.prepared_starting || r.prepared_cleanup_fault)
        return failure(ErrorCode::invalid_state, "retire all acquisition and tasking and resolve native ownership before configuring timing");
    if (r.configuration_generation == std::numeric_limits<std::uint64_t>::max())
        return failure(ErrorCode::resource_exhausted, "configuration generation exhausted");
    if (const auto valid = validate_image_timing(r.topology, r.timing_support, requested,
            r.configuration_valid ? r.actual_timing.get() : nullptr); !valid)
        return ConfigurationOutcome::failure(valid.error());

    if (const auto* coordination = dynamic_cast<const IImageReceiverCoordination*>(r.device.get())) {
        // Check latched native ownership before any baseline I/O (which may
        // select a transport). This check neither creates nor clears a fence.
        try {
            if (auto status = coordination->prepared_retirement_status(); !status)
                return failure(ErrorCode::invalid_state, "native acquisition/setup outcome is unresolved: " + status.error().message);
        } catch (...) {
            return failure(ErrorCode::invalid_state, "native acquisition/setup outcome could not be reported");
        }
    }

    const auto exception_error = [](const std::exception_ptr& exception, const char* operation) -> Error {
        try { std::rethrow_exception(exception); }
        catch (const std::bad_alloc&) { return {ErrorCode::resource_exhausted, std::string(operation) + " allocation failed"}; }
        catch (const std::exception& e) { return {ErrorCode::io_error, std::string(operation) + ": " + e.what()}; }
        catch (...) { return {ErrorCode::io_error, std::string(operation) + " threw an unknown exception"}; }
    };
    if (!r.configuration_valid && std::ranges::any_of(r.timing_support, [](const auto& entry) {
            return entry.frame_rate == TimingControl::fixed || entry.exposure == TimingControl::fixed;
        })) {
        // Historical values cannot authorize changes to read-only fields.
        try {
            const auto baseline = r.timing_device->read_image_timing();
            if (!baseline) return ConfigurationOutcome::failure(baseline.error());
            if (const auto valid = validate_image_timing(r.topology, r.timing_support, baseline.value()); !valid)
                return ConfigurationOutcome::failure(valid.error());
            if (const auto valid = validate_image_timing(r.topology, r.timing_support, requested, &baseline.value()); !valid)
                return ConfigurationOutcome::failure(valid.error());
        } catch (...) {
            return ConfigurationOutcome::failure(exception_error(std::current_exception(), "read-only timing baseline"));
        }
    }
    std::exception_ptr apply_exception, readback_exception;
    Status applied, valid;
    std::optional<Result<ImageTimingSnapshot>> actual;
    std::shared_ptr<const ImageTimingSnapshot> observed;
    {
        std::lock_guard state(r.state_mutex);
        r.timing_in_progress = true;
    }
    try { applied = r.timing_device->apply_image_timing(requested); }
    catch (...) { apply_exception = std::current_exception(); }
    try {
        actual.emplace(r.timing_device->read_image_timing());
        if (*actual) {
            valid = validate_image_timing(r.topology, r.timing_support, actual->value());
            if (valid) observed = std::make_shared<const ImageTimingSnapshot>(std::move(*actual).value());
        }
    } catch (...) { readback_exception = std::current_exception(); }
    const bool exact = observed && applied && !apply_exception && same_image_timing(requested, *observed);
    {
        std::lock_guard state(r.state_mutex);
        ++r.configuration_generation;
        // Valid partial results preserve existing authorization but can never
        // restore it after invalidation. Keep the observation as history.
        r.configuration_valid = observed && (r.configuration_valid || exact);
        if (observed) r.actual_timing = observed;
        r.timing_in_progress = false;
    }

    // Primary apply error first; readback failure is appended and, like the
    // legacy transaction, makes the result error-only. A valid actual snapshot
    // after an ordinary apply rejection or a quantized readback is a negative
    // response (Return::Fail), never Accepted.
    std::optional<Error> error;
    bool error_only = false;
    if (apply_exception) { error = exception_error(apply_exception, "timing apply"); error_only = true; }
    else if (!applied) {
        error = applied.error();
        error_only = error->code != ErrorCode::invalid_argument && error->code != ErrorCode::unsupported;
    }
    const auto readback_failed = [&](Error secondary) {
        if (error) error->message += "; actual timing readback: " + secondary.message;
        else error = std::move(secondary);
        error_only = true;
    };
    if (readback_exception) readback_failed(exception_error(readback_exception, "actual timing readback"));
    else if (!*actual) readback_failed(actual->error());
    else if (!valid) readback_failed({ErrorCode::io_error, "invalid actual timing: " + valid.error().message});
    ConfigurationOutcome outcome;
    if (error) outcome = ConfigurationOutcome::failure(*error, error_only);
    else if (!exact) {
        outcome.description = "actual timing readback differs from the requested values; actual values retained";
    } else outcome.success = true;
    if (!outcome.success) r.report(outcome.description);
    return outcome;
}

ChannelCore::ConfigurationCallbacks ChannelCore::reserve_configuration_callbacks(ChannelCore* image) {
    ConfigurationCallbacks callbacks;
    // Only this path takes two callback mutexes; always acquire the submitter
    // first and only take the second mutex for the routed C2 -> Image reply.
    std::lock_guard sender(callback_mutex_);
    std::unique_lock<std::mutex> recipient;
    if (image && image != this) recipient = std::unique_lock(image->callback_mutex_);
    callbacks.status = status_callback_;
    if (image) callbacks.camera = image->camera_callback_;
    admit_callback_locked(callbacks.status);
    if (image) image->admit_callback_locked(callbacks.camera);
    return callbacks;
}

mel::RequestFor<ir::Return> ChannelCore::config_set(const ir::ConfigSetCommand& command) {
    // Must precede parsing, operation locks and callback admission, including
    // cross-provider callbacks: a rejection must not recursively send status.
    if (in_provider_callback())
        return failed<ir::Return>(mel::ErrorCode::InvalidState, "schedule configuration outside callbacks");
    const auto control_pin = runtime_->control.load().lock();
    if (!control_pin) return failed<ir::Return>(mel::ErrorCode::InvalidState, "control is closing");
    const auto self = shared_from_this();
    GIGE_MEL_CONFIGURATION_RESPONSE_SEAM(before_admission);
    mel::RequestFor<ir::Return> result;
    ir::CommandStatus status;
    ConfigurationCallbacks callbacks;
    {
        std::lock_guard operation(runtime_->operations);
        if (is_detached()) return failed<ir::Return>(mel::ErrorCode::InvalidState, "channel is detached");
        ConfigurationOutcome outcome;
        if (runtime_->timing_device) {
            const auto parsed = parse_image_timing(command.getConfig());
            outcome = parsed ? configure_timing_locked(parsed.value()) : ConfigurationOutcome::failure(parsed.error());
        } else if (!runtime_->legacy_image) outcome = configure_locked({}); // do not parse an unsupported operation
        else {
            const auto parsed = parse_camera_config(command.getConfig());
            outcome = parsed ? configure_locked(parsed.value()) : ConfigurationOutcome::failure(parsed.error());
        }
        result = outcome.error ? failed<ir::Return>(map_error(outcome.error->code), outcome.description)
                               : ready(outcome.success ? ir::Return::Success : ir::Return::Fail);
        status = outcome.status(command.getCommandID());
        callbacks = reserve_configuration_callbacks(nullptr);
    }
    GIGE_MEL_CONFIGURATION_RESPONSE_SEAM(before_dispatch);
    invoke(callbacks.status, status, nullptr, true);
    return result;
}

mel::RequestFor<ir::CameraCommandResp> ChannelCore::camera_command(const ir::CameraCommand& command) {
    if (in_provider_callback())
        return failed<ir::CameraCommandResp>(mel::ErrorCode::InvalidState, "schedule camera changes outside callbacks");
    const auto control_pin = runtime_->control.load().lock();
    if (!control_pin) return failed<ir::CameraCommandResp>(mel::ErrorCode::InvalidState, "control is closing");
    const auto self = shared_from_this();
    GIGE_MEL_CONFIGURATION_RESPONSE_SEAM(before_admission);
    std::shared_ptr<ChannelCore> image_recipient;
    mel::RequestFor<ir::CameraCommandResp> result;
    ir::CommandStatus status;
    ConfigurationCallbacks callbacks;
    ir::CameraCommandResp reply;
    reply.setCommandID(command.getCommandID());
    // size is left at zero: this C++ object has no specified serialized wire
    // encoding. sizeof(CameraCommandResp) would not be a portable wire size.
    {
        std::lock_guard operation(runtime_->operations);
        if (is_detached()) return failed<ir::CameraCommandResp>(mel::ErrorCode::InvalidState, "channel is detached");
        backend::CameraConfiguration requested;
        requested.width = command.getWidth();
        requested.height = command.getHeight();
        requested.offset_x = command.getColumnOffset();
        requested.offset_y = command.getRowOffset();
        requested.frame_rate_hz = command.getFrameRate();
        requested.exposure = command.getIntegrationTime();
        const auto outcome = configure_locked(requested,
            command.getImageType() == ir::ImageType::Staring && command.getNumberOfStages() == 0);
        if (outcome.error) result = failed<ir::CameraCommandResp>(map_error(outcome.error->code), outcome.description);
        else {
            reply.setCommandSuccess(outcome.success);
            reply.setTimestamp(std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::steady_clock::now().time_since_epoch()));
            result = ready(reply);
            if (runtime_->legacy_image) image_recipient = product_ ? self : runtime_->legacy_image_channel.lock();
        }
        if (!product_) status = outcome.status(command.getCommandID()); // C2 only.
        callbacks = reserve_configuration_callbacks(image_recipient.get());
        // With operations held, Control still owns the attached Image. Drop an
        // unused pin here, without destroying any attachment before dispatch.
        if (!callbacks.camera) image_recipient.reset();
    }
    GIGE_MEL_CONFIGURATION_RESPONSE_SEAM(before_dispatch);
    // Dispatch the reserved Image reply first, including on C2 submission.
    if (image_recipient) image_recipient->invoke(callbacks.camera, reply, nullptr, true);
    invoke(callbacks.status, status, nullptr, true);
    return result;
}

bool ChannelCore::start_auxiliary_locked() { return true; }

void ChannelCore::stop_auxiliary_locked() {}

void ChannelCore::stop_locked() {
    if (image_subscription_) stop_image_locked();
    const bool owned_stream = static_cast<bool>(stream_state_);
    if (stream_state_) {
        stream_state_->stopping = true;
        if (stream_state_->stack_stream) stream_state_->stack_stream->request_stop();
    }
    if (worker_.joinable()) {
        if (worker_.get_id() == std::this_thread::get_id()) worker_.detach();
        else worker_.join();
    }
    if (owned_stream) {
        // Retain the strong stream owner until no snapshot can promote the
        // weak publication. Earlier snapshots release their temporary owner
        // before this lock is acquired. No backend destruction under lock.
        std::lock_guard lock(runtime_->state_mutex);
        runtime_->stack_acquisition.reset();
    }
    stream_state_.reset();
    enabled_ = false;
}

} // namespace provider_detail
} // namespace gige_mel
