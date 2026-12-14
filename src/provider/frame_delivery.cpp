#include "channel_core.hpp"
#include "stream_state.hpp"
#include "test_hooks.hpp"
#include <irmel/library/irmel-types/FrameHeader.h>
#include <irmel/library/stacked-image/StackedImageListener.h>
#include <cstring>
#include <limits>

namespace gige_mel {
namespace [[gnu::visibility("hidden")]] provider_detail {

void ChannelCore::run_stacks(const std::shared_ptr<StreamState>& state,
                       const std::weak_ptr<ChannelCore>& weak) noexcept {
    const auto fail = [&](const char* message, bool callback) {
        state->failed = true;
        if (callback) ++state->runtime->callback_failures;
        else ++state->runtime->stream_failures;
        state->runtime->report(message);
    };
    try {
        const auto listener = std::dynamic_pointer_cast<ir::StackedImageListener>(state->listener);
        while (!state->stopping) {
            auto received = state->stack_stream->receive(50ms);
            if (state->stopping) break;
            if (!received) {
                if (received.error().code == backend::ErrorCode::timeout) continue;
                fail(received.error().message.c_str(), false);
                break;
            }
            auto lease = std::move(received).value();
            const auto& d = lease.descriptor();
            const auto& s = d.product;
            if (!backend::valid_stack_support(s) || s != state->runtime->stack_support ||
                d.configuration_generation != state->generation || !lease.owns_pixels() ||
                lease.pixels().size() != s.packed_bytes || !lease.pixels().data()) {
                ++state->runtime->rejected;
                fail("inconsistent stack descriptor, generation or payload; acquisition stopped", false);
                break;
            }
            const auto bytes = static_cast<std::size_t>(s.packed_bytes);
            std::shared_ptr<HostBuffer> target;
            for (const auto& buffer : state->buffers) if (buffer->acquire(bytes)) { target = buffer; break; }
            if (!target) { ++state->runtime->dropped; continue; }
            struct FillGuard {
                std::shared_ptr<HostBuffer> buffer;
                ~FillGuard() { buffer->cancel_fill(); }
            } fill{target};
            ir::StackFrameHeader header(static_cast<std::uint16_t>(s.platform_id),
                static_cast<std::uint8_t>(s.txa_fom), static_cast<std::uint16_t>(s.depth),
                mel::UCI_ID(s.capability.uuid, s.capability.label),
                mel::UCI_ID(s.activity.uuid, s.activity.label), d.stack_id,
                static_cast<std::uint32_t>(bytes), static_cast<std::uint16_t>(s.height),
                static_cast<std::uint16_t>(s.width), static_cast<std::uint8_t>(s.storage_bits),
                static_cast<std::uint8_t>(s.logical_bits), 0);
            std::memcpy(target->getImageAddress(), lease.pixels().data(), bytes);
            const auto control_pin = state->runtime->control.load().lock();
            const auto channel = weak.lock();
            if (!control_pin || !channel) break;
            GIGE_MEL_STACK_SEAM(before_admission);
            {
                std::lock_guard lock(channel->callback_mutex_);
                if (channel->is_detached() || state->stopping) break;
                ++channel->active_metadata_callbacks_;
            }
            struct Admission {
                ChannelCore& channel;
                ~Admission() {
                    { std::lock_guard lock(channel.callback_mutex_); --channel.active_metadata_callbacks_; }
                    channel.callback_cv_.notify_all();
                }
            } admission{*channel};
            GIGE_MEL_STACK_SEAM(after_reservation);
            // Admission is serialized against detach closure. Join drains
            // this delivery even when detach begins before user entry.
            target->publish();
            ++state->runtime->delivered;
            CallbackGuard guard(state->runtime.get());
            try {
                const auto result = listener->onImageStack(*channel, header, target);
                if (result != ir::Return::Success) {
                    fail(result == ir::Return::NotSupported ?
                        "stack callback returned NotSupported; delivered buffer still requires release" :
                        "stack callback returned failure; delivered buffer still requires release", true);
                    break;
                }
            } catch (...) {
                fail("stack callback threw; delivered buffer still requires release", true);
                break;
            }
        }
    } catch (const std::exception& error) {
        state->failed = true;
        ++state->runtime->stream_failures;
        try { state->runtime->report(error.what()); } catch (...) {}
    } catch (...) {
        state->failed = true;
        ++state->runtime->stream_failures;
    }
    state->stack_stream->request_stop();
}

namespace {

void report(Runtime& runtime, const char* message) noexcept {
    try { runtime.report(message); } catch (...) {}
}

// All product fields, including optional fixed source pitch/span, are frozen
// on the receiver. Span may include trailing native padding or other unused
// bytes; all declared readable bytes must be present, but only rows are copied.
bool valid_frame(const Runtime& runtime, const ImageTransport& receiver, const ImageRoute& route,
                 const std::optional<std::uint64_t>& run, const backend::FrameLease& frame) {
    const auto& d = frame.descriptor();
    const auto& p = route.product;
    const auto& c = p.configuration;
    const auto& l = route.layout;
    if (d.configuration != c || d.width != c.width || d.height != c.height ||
        d.representation != p.representation ||
        d.configuration_generation != receiver.generation || (!runtime.legacy_image && d.stream_generation == 0) ||
        (run && d.stream_generation != *run) || d.status != backend::FrameStatus::complete ||
        !d.timestamp.valid || d.timestamp.domain != runtime.settings.timestamp_domain ||
        d.timestamp.event != backend::TimestampEvent::integration_start ||
        (p.row_stride_bytes && d.row_stride_bytes != *p.row_stride_bytes))
        return false;
    const auto span = backend::minimum_source_span(l, d.height, d.row_stride_bytes);
    return span && frame.bytes().data() && frame.bytes().size() >= *span &&
        (!p.span_bytes || frame.bytes().size() >= *p.span_bytes);
}

// A retired generation must not fault a replacement subscription. Routing
// serializes fault accounting and removal. The product's gate also observes
// failed so no further callbacks can be reserved on that generation.
void fault_product(ImageTransport& receiver, ImageRoute& route,
                   const std::shared_ptr<ImageSubscription>& sub) {
    std::lock_guard routing(receiver.routing);
    if (sub && route.subscription == sub && !sub->failed.exchange(true))
        ++receiver.faulted_subscriptions;
}

} // namespace

void ChannelCore::run_images(const std::shared_ptr<Runtime>& runtime,
                             const std::shared_ptr<ImageTransport>& receiver,
                             PreparedImageGroup* group) noexcept {
    using Phase = PreparedImageGroup::Phase;
    const auto stopping = [&] { return group ? group->phase != Phase::active : receiver->stopping.load(); };
    const auto fail = [&](const char* message) {
        if (group) {
            {
                std::lock_guard state(runtime->state_mutex);
                if (stopping()) return;
                group->phase = Phase::faulted;
                group->terminal_fault = true;
                ++runtime->stream_failures;
                try { runtime->last_error = message; } catch (...) {}
            }
            group->cancel(); // each worker exits; none retires native ownership
        } else {
            {
                std::lock_guard routing(receiver->routing);
                if (receiver->stopping) return;
                receiver->failed = true;
            }
            ++runtime->stream_failures;
            report(*runtime, message);
        }
    };
    try {
        std::optional<std::uint64_t> stream_generation;
        while (!stopping()) {
            auto received = receiver->stream->receive(50ms);
            if (stopping()) break;
            if (!received) {
                if (received.error().code == backend::ErrorCode::timeout) continue;
                fail(received.error().code == backend::ErrorCode::stopped && received.error().message.empty()
                    ? "backend stream stopped without provider cancellation" : received.error().message.c_str());
                break;
            }
            auto frame = std::move(received).value();
            const auto& d = frame.descriptor();
            const auto route = std::find_if(receiver->routes.begin(), receiver->routes.end(),
                [&](const auto& r) { return r.product.id == d.product; });
            if (d.source != receiver->source || route == receiver->routes.end() ||
                !valid_frame(*runtime, *receiver, *route, stream_generation, frame)) {
                ++runtime->rejected;
                report(*runtime, "rejected incomplete frame or mismatched source, product, layout, generation, or timestamp contract");
                continue;
            }
            stream_generation = d.stream_generation;
            std::shared_ptr<ImageSubscription> sub;
            bool clock_fault = false;
            {
                std::unique_lock state(runtime->state_mutex, std::defer_lock);
                if (group) state.lock();
                std::lock_guard routing(receiver->routing);
                if (group && stopping()) break;
                if (route->clock_fault) continue;
                sub = route->subscription;
                if ((route->clock_generation && *route->clock_generation != d.timestamp.clock_generation) ||
                    (route->last_timestamp && d.timestamp.value < *route->last_timestamp)) {
                    // Atomically prevent a concurrent enable from joining a
                    // product whose time mapping is no longer usable.
                    route->clock_fault = true;
                    clock_fault = true;
                    if (group) ++receiver->clock_faults;
                    if (sub && !sub->failed.exchange(true)) ++receiver->faulted_subscriptions;
                }
            }
            if (clock_fault) {
                ++runtime->stream_failures;
                report(*runtime, "timestamp epoch changed or clock regressed; disable and resolve the time mapping before restart");
                if (!group && receiver->routes.size() == 1) break;
                continue;
            }
            route->clock_generation = d.timestamp.clock_generation;
            route->last_timestamp = d.timestamp.value;
            if (sub && !sub->failed) deliver_image(runtime, *receiver, *route, sub, std::move(frame), group);
            if (!group && receiver->routes.size() == 1 && sub && sub->failed) break;
        }
    } catch (const std::exception& error) { fail(error.what()); }
    catch (...) { fail("Image transport worker threw an unknown exception"); }
    // On self-retirement from deliver_image the handle is already gone. On
    // external retirement it is kept alive until this worker has been joined.
    if (!group && receiver->stream) receiver->stream->stop();
}

void ChannelCore::deliver_image(const std::shared_ptr<Runtime>& runtime, ImageTransport& receiver,
                                ImageRoute& route, const std::shared_ptr<ImageSubscription>& sub,
                                backend::FrameLease incoming, const PreparedImageGroup* group) {
    const auto control_pin = runtime->control.load().lock();
    const auto channel = sub->channel.lock();
    auto frame = std::move(incoming); // retire even a dropped lease before releasing Control
    if (!control_pin || !channel) return;
    GIGE_MEL_IMAGE_ADMISSION_SEAM();
    {
        std::lock_guard lock(channel->callback_mutex_);
        if (channel->is_detached() || !sub->accepting || sub->failed ||
            (group && group->phase != PreparedImageGroup::Phase::active)) return;
        sub->in_flight = true;
    }
    // Covers filling as well as callback entry. A stale subscription cannot
    // acquire a buffer after disable drains it and the channel registers again.
    struct Admission {
        ChannelCore& channel;
        ImageSubscription& subscription;
        ~Admission() {
            { std::lock_guard lock(channel.callback_mutex_); subscription.in_flight = false; }
            channel.callback_cv_.notify_all();
        }
    } admission{*channel, *sub};
    const auto& layout = route.layout;
    std::shared_ptr<HostBuffer> target;
    for (const auto& buffer : sub->buffers) if (buffer->acquire(layout.image_bytes)) { target = buffer; break; }
    if (!target) { ++runtime->dropped; return; }
    struct FillGuard {
        HostBuffer& buffer;
        ~FillGuard() { buffer.cancel_fill(); }
    } fill_guard{*target};
    const auto d = frame.descriptor();
    auto* destination = static_cast<std::byte*>(target->getBufferAddress());
    for (std::size_t row = 0; row < d.height; ++row)
        std::memcpy(destination + row * layout.row_bytes,
                    frame.bytes().data() + row * d.row_stride_bytes, layout.row_bytes);
    // Retire this logical source view before consumer code. A pending sibling
    // may still pin its backing payload; target is separate registered storage.
    frame = backend::FrameLease({}, {}, {});

    ir::FrameHeader header;
    header.setSystemTime(d.timestamp.value);
    header.setIntegrationTime(d.configuration.exposure);
    header.setWidth(d.width);
    header.setHeight(d.height);
    header.setBitsPerPixel(static_cast<std::uint32_t>(layout.storage_bits_per_pixel));
    header.setNumBands(d.representation.components_per_pixel);
    header.setFormat(ir::PixelFormat::Mono);
    header.setFrameID(static_cast<std::uint32_t>(d.native_frame_id & 0xffffffffULL));
    header.setSubframeID(0);
    header.setSubframeTotal(1);
    header.setImageType(ir::ImageType::Staring);
    header.setImageFlip(ir::ImageFlip::None);
    header.setFlags({ir::ImageFlag::StareSnapshot});
    header.setColumnOffset(d.configuration.offset_x);
    header.setRowOffset(d.configuration.offset_y);
    header.setHorizontalFieldOfView(sub->field_of_view.horizontal_radians);
    header.setVerticalFieldOfView(sub->field_of_view.vertical_radians);
    header.setFace({sub->location, 0});
    target->publish();
    ++runtime->delivered;
    CallbackGuard guard(runtime.get());
    try { sub->listener->onImage(*channel, header, target); }
    catch (...) {
        // The consumer may have retained the destination even when throwing.
        {
            std::unique_lock state(runtime->state_mutex, std::defer_lock);
            if (group) state.lock();
            fault_product(receiver, route, sub);
        }
        ++runtime->callback_failures;
        report(*runtime, !group && receiver.routes.size() == 1
            ? "image callback threw; acquisition stopped, delivered buffer still requires release"
            : "image callback threw; product publication stopped, delivered buffer still requires release");
    }
}

} // namespace provider_detail
} // namespace gige_mel
