#include <gige_mel/provider.hpp>
#include "support/recording_stack_backend.hpp"
#include "support/recording_task_backend.hpp"
#include <irmel/library/c2/C2Channel.h>
#include <irmel/library/health-status/HealthStatusChannel.h>
#include <irmel/library/image/ImageChannel.h>
#include <irmel/library/scheduling/SchedulingChannel.h>
#include <irmel/library/stacked-image/StackedImageChannel.h>
#include <irmel/library/stacked-image/StackedImageListener.h>
#include <algorithm>
#include <array>
#include <condition_variable>
#include <iostream>
#include <mutex>
#include <string_view>

namespace ir = ams::iface::irmel;
namespace b = gige_mel::backend;
using namespace std::chrono_literals;
#define CHECK(e) do { if (!(e)) throw std::runtime_error(std::string{__FILE__} + ":" + std::to_string(__LINE__) + ": " #e); } while(false)

namespace {
using Return = ir::Return;
using Buffer = std::shared_ptr<ir::Buffer>;
using Bytes = std::array<std::byte, 3072>;
using CommsCallback = std::function<void(ir::Channel&, const ir::ChannelCommsTestRep*)>;

struct Listener final : ir::StackedImageListener {
    void onImage(const ir::Channel&, const ir::FrameHeader&, Buffer buffer) override { record(std::move(buffer)); }
    Return onImageStack(ir::Channel&, const ir::StackFrameHeader&, Buffer buffer) override {
        record(std::move(buffer));
        return Return::Success;
    }
    Buffer wait(unsigned expected) {
        std::unique_lock lock(mutex);
        CHECK(changed.wait_for(lock, 3s, [&] { return calls >= expected; }));
        CHECK(calls == expected);
        return latest;
    }
    unsigned count() { std::lock_guard lock(mutex); return calls; }
private:
    void record(Buffer buffer) {
        std::lock_guard lock(mutex);
        latest = std::move(buffer);
        ++calls;
        changed.notify_all();
    }
    std::mutex mutex;
    std::condition_variable changed;
    unsigned calls{};
    Buffer latest;
};

using Family = std::pair<std::string_view, std::shared_ptr<ir::Channel>>;
struct Fixture {
    std::shared_ptr<recording_stack::Recording> stacks{std::make_shared<recording_stack::Recording>()};
    std::shared_ptr<recording_task::Recording> tasks{std::make_shared<recording_task::Recording>()};
    std::shared_ptr<API_Manager> manager{gige_mel::make_api_manager({}, std::make_shared<recording_task::Backend>(
        tasks, std::make_shared<recording_stack::Backend>(stacks)))};
    std::shared_ptr<ir::Control> control{ir::getControl("synthetic", manager)};

    Fixture() { CHECK(control && control->init() == Return::Success); }
    template<class Channel> std::shared_ptr<Channel> attach(ir::ChannelType type,
                                                          std::shared_ptr<ir::ImageListener> listener = {}) {
        for (const auto& cap : control->getCapabilities()) if (cap.getChannelTypes() == std::vector{type}) {
            ir::Config config;
            config.setChannelType(type);
            config.setChanID(cap.getChanID());
            config.setImgLstnr(listener);
            auto channel = std::dynamic_pointer_cast<Channel>(control->attachChannel(config));
            CHECK(channel);
            return channel;
        }
        throw std::runtime_error("missing fixture channel");
    }
    std::array<Family, 3> non_frame_channels() {
        return {{
            {"C2", attach<ir::C2Channel>(ir::ChannelType::CommandAndControl)},
            {"Health", attach<ir::HealthStatusChannel>(ir::ChannelType::HealthAndStatus)},
            {"Scheduling", attach<ir::SchedulingChannel>(ir::ChannelType::Scheduling)}
        }};
    }
    void check_sources(unsigned images, unsigned volumes) const {
        CHECK(stacks->image_streams == images && stacks->opens == volumes);
        std::lock_guard lock(tasks->mutex);
        CHECK(!tasks->owned && tasks->opens == 0 && tasks->admissions == 0 && tasks->retirements == 0);
    }
};

Buffer initialized(const std::shared_ptr<API_Manager>& manager, Bytes& bytes, std::int64_t ctx) {
    auto buffer = ir::getBuffer("synthetic", manager);
    CHECK(buffer && buffer->init(bytes.data(), bytes.size(), ctx) == Return::Success);
    return buffer;
}

struct BufferState {
    void* address{};
    void* image{};
    std::int64_t size{};
    std::int64_t context{};
    std::vector<ir::BufferFlag> flags;
    bool operator==(const BufferState&) const = default;
};

BufferState inspect(const Buffer& buffer) {
    if (!buffer) return {};
    BufferState state{buffer->getBufferAddress(), buffer->getImageAddress(), buffer->getSize(), buffer->getContext(), {}};
    CHECK(buffer->getFlags(state.flags) == Return::Success);
    return state;
}

struct Rejections {
    unsigned failures{};
    void check(const Family& family, std::string_view lifecycle, std::string_view argument,
               const Buffer& buffer, Return expected) {
        const auto before = inspect(buffer);
        for (const auto& [name, method] : {std::pair{"registerBuffer", &ir::Channel::registerBuffer},
                                               {"unregisterBuffer", &ir::Channel::unregisterBuffer}}) {
            for (int attempt = 1; attempt <= 2; ++attempt) {
                const auto returned = ((*family.second).*method)(buffer);
                if (returned != expected) {
                    ++failures;
                    std::cerr << family.first << ' ' << lifecycle << ' ' << name << '(' << argument << ") #" << attempt
                              << ": expected Return " << static_cast<unsigned>(expected)
                              << ", got " << static_cast<unsigned>(returned) << '\n';
                }
            }
        }
        CHECK(inspect(buffer) == before);
    }
};

void non_frame_matrix() {
    Bytes local_bytes{}, foreign_bytes{};
    local_bytes.fill(std::byte{45}); foreign_bytes.fill(std::byte{93});
    const auto local_before = local_bytes, foreign_before = foreign_bytes;
    Fixture f;
    const auto foreign = gige_mel::make_api_manager({}, b::make_synthetic_backend());
    const auto local_buffer = initialized(f.manager, local_bytes, 13);
    const auto foreign_buffer = initialized(foreign, foreign_bytes, 24);
    const auto uninitialized = ir::getBuffer("synthetic", f.manager);
    CHECK(uninitialized);
    const std::array<std::pair<std::string_view, Buffer>, 4> arguments{{
        {"same-manager", local_buffer}, {"null", {}}, {"foreign-manager", foreign_buffer}, {"uninitialized", uninitialized}
    }};
    const auto families = f.non_frame_channels();
    Rejections results;
    auto check = [&](const Family& family, std::string_view lifecycle, Return expected) {
        for (const auto& [name, buffer] : arguments) {
            const auto references = buffer.use_count();
            results.check(family, lifecycle, name, buffer, expected);
            CHECK(buffer.use_count() == references);
        }
    };
    for (const auto& family : families) {
        const auto& channel = family.second;
        check(family, "attached/disabled", Return::NotSupported);
        CHECK(channel->enable() == Return::Success);
        check(family, "enabled", Return::NotSupported);
        unsigned callbacks = 0;
        CHECK(channel->registerMetadataCallback(CommsCallback{[&](auto&, auto*) {
            ++callbacks;
            check(family, "callback reentry", Return::Fail);
        }}) == Return::Success);
        ir::ChannelCommsTestReq request;
        request.setCommandID(12); request.setRequestID(23);
        CHECK(channel->send(request).get());
        CHECK(callbacks == 1 && gige_mel::provider_statistics(f.manager).callback_failures == 0);
        CHECK(channel->disable() == Return::Success);
        check(family, "disabled after enable", Return::NotSupported);
        CHECK(f.control->detachChannel(channel) == Return::Success);
        check(family, "retained detached handle", Return::Fail);
    }
    // Between detach and reattach no frame or device-source activity is needed.
    f.check_sources(0, 0);
    CHECK(local_bytes == local_before && foreign_bytes == foreign_before);
    CHECK(uninitialized->getBufferAddress() == nullptr);
    // The frame path still recognizes the original affinity; the idle buffer
    // was not bound by any of the repeated non-frame requests.
    auto image = f.attach<ir::ImageChannel>(ir::ChannelType::IRSTImage, std::make_shared<Listener>());
    CHECK(image->registerBuffer(foreign_buffer) == Return::BadPointer);
    CHECK(image->registerBuffer(local_buffer) == Return::Success);
    CHECK(image->unregisterBuffer(local_buffer) == Return::Success);

    const auto retiring = f.non_frame_channels();
    f.control.reset();
    for (const auto& family : retiring) check(family, "Control retired", Return::Fail);
    f.check_sources(0, 0);
    CHECK(results.failures == 0);
}

void check_no_instrumentation(const ir::ChannelCapability& cap) {
    const auto& types = cap.getChannelTypes();
    CHECK(std::find(types.begin(), types.end(), ir::ChannelType::Instrumentation) == types.end());
    CHECK(!cap.getChannelMetadataCapabilities().contains(ir::ChannelMetadataCapabilityType::InstrumentationReport));
}

void check_instrumentation_unavailable(const Fixture& f) {
    for (const auto& cap : f.control->getCapabilities()) check_no_instrumentation(cap);
    ir::Config config;
    config.setChannelType(ir::ChannelType::Instrumentation);
    const auto listener = std::make_shared<Listener>();
    CHECK(!f.control->attachChannel(config)); // no advertised identity
    config.setImgLstnr(listener);
    const auto refs = listener.use_count();
    for (const auto& cap : f.control->getCapabilities()) {
        config.setChanID(cap.getChanID());
        CHECK(!f.control->attachChannel(config)); // a valid identity for another family is not a route
    }
    CHECK(listener.use_count() == refs && listener->count() == 0);
    for (const auto& cap : f.control->getCapabilities()) check_no_instrumentation(cap);
}

void frame_isolation() {
    Rejections results;
    for (auto type : {ir::ChannelType::IRSTImage, ir::ChannelType::StackedImage}) {
        Bytes bytes{};
        Fixture f;
        const auto listener = std::make_shared<Listener>();
        const auto families = f.non_frame_channels();
        const bool stack = type == ir::ChannelType::StackedImage;
        std::shared_ptr<ir::Channel> frame;
        if (stack) frame = f.attach<ir::StackedImageChannel>(type, listener);
        else frame = f.attach<ir::ImageChannel>(type, listener);
        check_instrumentation_unavailable(f);
        check_no_instrumentation(frame->getCapabilities());
        for (const auto& family : families) check_no_instrumentation(family.second->getCapabilities());
        const auto buffer = initialized(f.manager, bytes, 45);
        CHECK(frame->registerBuffer(buffer) == Return::Success);

        auto attempt = [&](std::string_view lifecycle, std::string_view argument) {
            for (const auto& family : families)
                results.check(family, lifecycle, argument, buffer, Return::NotSupported);
        };
        const auto registered_refs = buffer.use_count();
        attempt("disabled", "registered frame destination");
        CHECK(buffer.use_count() == registered_refs);
        CHECK(frame->registerBuffer(buffer) == Return::Fail); // still registered with its owner
        CHECK(bytes == Bytes{} && listener->count() == 0);
        f.check_sources(0, 0);
        for (const auto& [name, channel] : families) CHECK(channel->enable() == Return::Success);

        CHECK(frame->enable() == Return::Success);
        const auto stream = f.stacks->latest;
        if (stack) { CHECK(stream); stream->wait(1); stream->wait(stream->deliver()); }
        CHECK(listener->wait(1) == buffer);
        const auto held_before_rejection = bytes;
        check_instrumentation_unavailable(f);
        CHECK(bytes == held_before_rejection);
        attempt("enabled", "consumer-held frame");
        if (stack) stream->wait(stream->deliver(recording_stack::support(), 702));
        CHECK(frame->disable() == Return::Success); // drain before inspecting bytes, even on regression
        CHECK(listener->count() == 1);
        CHECK(bytes != Bytes{});
        CHECK(bytes == held_before_rejection);
        const auto held = bytes;
        attempt("enabled", "held after frame disable");
        CHECK(bytes == held);
        CHECK(frame->unregisterBuffer(buffer) == Return::Fail); // cannot remove an outstanding delivery
        CHECK(buffer->release() == Return::Success);
        CHECK(buffer->release() == Return::Fail);
        CHECK(frame->unregisterBuffer(buffer) == Return::Success);
        CHECK(frame->unregisterBuffer(buffer) == Return::BadPointer);
        f.check_sources(stack ? 0 : 1, stack ? 1 : 0);
    }
    CHECK(results.failures == 0);
}
} // namespace

int main(int argc, char** argv) {
    try {
        CHECK(argc == 2);
        const std::string_view mode = argv[1];
        if (mode == "matrix") non_frame_matrix();
        else if (mode == "isolation") frame_isolation();
        else throw std::runtime_error("unknown buffer test mode");
        std::cout << mode << " buffer contracts passed\n";
    } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}