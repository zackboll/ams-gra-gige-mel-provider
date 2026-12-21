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
#include <limits>
#include <mutex>
#include <string_view>

namespace ir = ams::iface::irmel;
namespace mel = ams::iface::mel;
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

    explicit Fixture(bool initialize = true) {
        CHECK(control);
        if (initialize) CHECK(control->init() == Return::Success);
    }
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

void check_storage(const Buffer& buffer, void* address, std::size_t capacity, std::int64_t context) {
    CHECK(buffer->getBufferAddress() == address && buffer->getImageAddress() == address);
    CHECK(buffer->getSize() == static_cast<std::int64_t>(capacity));
    CHECK(buffer->getContext() == context);
}

void unbound_buffer_capacity_and_flags() {
    using Flag = ir::BufferFlag;
    std::array<std::byte, 25> bytes{};
    Fixture f;
    auto stack = f.attach<ir::StackedImageChannel>(ir::ChannelType::StackedImage, std::make_shared<Listener>());
    auto buffer = ir::getBuffer("synthetic", f.manager);
    CHECK(buffer);
    check_storage(buffer, nullptr, 0, 0);
    CHECK(buffer->init(bytes.data(), 24, -17) == Return::Success);
    check_storage(buffer, bytes.data(), 24, -17);
    const BufferState initial{bytes.data(), bytes.data(), 24, -17, {Flag::Host}};
    CHECK(inspect(buffer) == initial);
    CHECK(buffer->init(nullptr, 24, 81) == Return::BadPointer); // not an allocation request
    CHECK(buffer->init(bytes.data(), 0, 81) == Return::BadPointer);
    CHECK(buffer->init(bytes.data(), std::numeric_limits<std::size_t>::max(), 81) == Return::BadPointer);
    CHECK(inspect(buffer) == initial);

    buffer->setFlags({});
    CHECK(inspect(buffer).flags.empty());
    buffer->addFlag(Flag::Host);
    CHECK(inspect(buffer) == initial);
    buffer->addFlag(Flag::RDMA);
    const std::array expected{Flag::Host, Flag::RDMA};
    const auto distinct = inspect(buffer).flags;
    CHECK(std::is_permutation(distinct.begin(), distinct.end(), expected.begin(), expected.end()));
    buffer->addFlag(Flag::RDMA); // local append is idempotent; no upstream ordering assumption
    const auto after_duplicate = inspect(buffer).flags;
    CHECK(std::is_permutation(after_duplicate.begin(), after_duplicate.end(), expected.begin(), expected.end()));
    CHECK(stack->registerBuffer(buffer) == Return::NotSupported);
    buffer->setFlags({Flag::Host});
    CHECK(stack->registerBuffer(buffer) == Return::Success);
    buffer->addFlag(Flag::GPU);
    buffer->setFlags({Flag::RDMA});
    CHECK(inspect(buffer) == initial);
    CHECK(stack->unregisterBuffer(buffer) == Return::Success);
    CHECK(buffer->release() == Return::Fail);
    CHECK(inspect(buffer) == initial);
}

using DeviceEvent = recording_stack::Recording::DeviceEvent;

void check_device_events(const recording_stack::Recording& recording, std::initializer_list<DeviceEvent> expected) {
    CHECK(recording.device_event_count == expected.size());
    CHECK(std::equal(expected.begin(), expected.end(), recording.device_events.begin()));
}

void check_stream_retired(recording_stack::Subscription& stream) {
    std::lock_guard lock(stream.mutex);
    CHECK(stream.stopped && stream.destroyed == 1);
    // One request wakes receive, one is the worker's exit cleanup and one
    // comes from the fixture destructor. Subsequent owner drops must add none.
    CHECK(stream.stop_requests == 3);
}

void manager_control_and_buffer_lifetime(bool manager_first) {
    constexpr std::size_t payload = 24;
    constexpr auto guard = std::byte{0x5a};
    unsigned storage_deletions = 0;
    using Storage = std::array<std::byte, 29>;
    auto storage = std::shared_ptr<Storage>(new Storage, [&storage_deletions](Storage* address) {
        delete address;
        ++storage_deletions;
    });
    storage->fill(guard);
    auto retained_storage = storage; // consumer ownership, never passed to the provider
    const std::weak_ptr<Storage> weak_storage = storage;
    const auto address = storage->data();
    const std::size_t capacity = manager_first ? payload : 28;

    auto listener = std::make_shared<Listener>();
    unsigned comms = 0;
    Fixture f(false);
    const std::weak_ptr<API_Manager> weak_manager = f.manager;
    const std::weak_ptr<ir::Control> weak_control = f.control;
    CHECK(ir::getControl("synthetic", f.manager) == f.control);
    auto buffer = ir::getBuffer("synthetic", f.manager);
    CHECK(buffer);
    CHECK(f.control->init("unsupported-aperture") == Return::NotSupported);
    check_device_events(*f.stacks, {});
    CHECK(f.control->init() == Return::Success);
    CHECK(f.control->init() == Return::Success);
    check_device_events(*f.stacks, {DeviceEvent::opened});
    auto stack = f.attach<ir::StackedImageChannel>(ir::ChannelType::StackedImage, listener);
    auto c2 = f.attach<ir::C2Channel>(ir::ChannelType::CommandAndControl);
    CHECK(stack->getCapabilities().getBufferSize() == payload);
    CHECK(stack->registerMetadataCallback(CommsCallback{[&comms](auto&, auto*) { ++comms; }}) == Return::Success);
    CHECK(buffer->init(address, payload - 1, 45) == Return::Success);
    check_storage(buffer, address, payload - 1, 45);
    CHECK(stack->registerBuffer(buffer) == Return::BadPointer);
    CHECK(stack->enable() == Return::Fail);
    f.check_sources(0, 0);
    CHECK(std::ranges::all_of(*storage, [](auto byte) { return byte == guard; }));
    CHECK(buffer->init(address, capacity, 46) == Return::Success);
    CHECK(stack->registerBuffer(buffer) == Return::Success);
    check_storage(buffer, address, capacity, 46);
    const std::weak_ptr<ir::Buffer> weak_buffer = buffer;
    buffer.reset();
    storage.reset();
    CHECK(!weak_buffer.expired() && !weak_storage.expired() && storage_deletions == 0);

    CHECK(stack->enable() == Return::Success);
    const auto stream = f.stacks->latest; // observation state only; not the stream object
    CHECK(stream);
    stream->wait(1);
    if (manager_first) {
        f.manager.reset();
        CHECK(weak_manager.expired() && !weak_control.expired());
        CHECK(f.control->init() == Return::Success);
        CHECK(stack->getCapabilities().getBufferSize() == payload);
        CHECK(stack->enable() == Return::Success && f.stacks->latest == stream);
        check_device_events(*f.stacks, {DeviceEvent::opened});
        f.check_sources(0, 1);
    }
    CHECK(stack->send(ir::ChannelCommsTestReq{}).get());
    CHECK(comms == 1);
    stream->deliver();
    auto held = listener->wait(1);
    CHECK(held && held == weak_buffer.lock());
    stream->wait_after_delivery(); // callback and its transient Control/Channel pins have returned
    check_storage(held, address, capacity, 46);
    const auto pixels = recording_stack::pixels();
    CHECK(std::equal(pixels->begin(), pixels->end(), retained_storage->begin()));
    CHECK(std::ranges::all_of(std::span{*retained_storage}.subspan(payload), [](auto byte) { return byte == guard; }));
    const auto delivered = *retained_storage;
    check_device_events(*f.stacks, {DeviceEvent::opened});
    if (manager_first) {
        CHECK(stack->disable() == Return::Success);
        CHECK(stack->unregisterBuffer(held) == Return::Fail);
        check_stream_retired(*stream); // Control must not retire the already disabled source again
    }

    f.control.reset(); // Control-first reaches here with the source still active
    CHECK(weak_control.expired());
    check_stream_retired(*stream);
    check_device_events(*f.stacks, {DeviceEvent::opened});
    // Try to feed the retired source, and actively submit through old handles.
    // Retaining its observation state does not retain an IStackedImageStream.
    stream->deliver(recording_stack::support(), 702);
    std::shared_ptr<ir::Control> replacement;
    if (!manager_first) {
        replacement = ir::getControl("synthetic", f.manager);
        CHECK(replacement && replacement->init() == Return::Success);
        CHECK(weak_control.expired());
    }
    CHECK(stack->enable() == Return::Fail);
    CHECK(stack->disable() == Return::Fail);
    CHECK(stack->registerBuffer(held) == Return::Fail);
    CHECK(stack->unregisterBuffer(held) == Return::Fail);
    const auto echo = stack->send(ir::ChannelCommsTestReq{}).get();
    CHECK(!echo && echo.getError().getCode() == mel::ErrorCode::InvalidState);
    ir::CameraCommand request;
    request.setWidth(64); request.setHeight(48);
    request.setIntegrationTime(1ms); request.setFrameRate(30);
    request.setImageType(ir::ImageType::Staring);
    const auto command = c2->send(request).get();
    CHECK(!command && command.getError().getCode() == mel::ErrorCode::InvalidState);
    CHECK(f.stacks->applies == 0 && listener->count() == 1 && comms == 1);
    f.check_sources(0, 1);
    CHECK(*retained_storage == delivered);
    CHECK(held->init(address, capacity, 99) == Return::Fail); // detach did not end delivery
    held->addFlag(ir::BufferFlag::RDMA);
    CHECK(inspect(held).flags == std::vector{ir::BufferFlag::Host});

    replacement.reset();
    c2.reset();
    const std::weak_ptr<ir::Channel> weak_stack = stack;
    stack.reset();
    CHECK(weak_stack.expired());
    if (!manager_first) {
        check_device_events(*f.stacks, {DeviceEvent::opened}); // Manager is the final runtime owner
        f.manager.reset();
    }
    CHECK(weak_manager.expired());
    check_device_events(*f.stacks, {DeviceEvent::opened, DeviceEvent::closed,
                                    DeviceEvent::device_destroyed, DeviceEvent::backend_destroyed});
    check_stream_retired(*stream);
    CHECK(listener->count() == 1 && *retained_storage == delivered);
    check_storage(held, address, capacity, 46);
    CHECK(held->release() == Return::Success);
    CHECK(held->release() == Return::Fail);
    check_storage(held, address, capacity, 46);
    held.reset(); // the listener still owns the wrapper but not the allocation
    CHECK(!weak_buffer.expired());
    listener.reset();
    CHECK(weak_buffer.expired());
    CHECK(!weak_storage.expired() && storage_deletions == 0);
    CHECK(*retained_storage == delivered);
    retained_storage->back() = std::byte{0x3c}; // consumer still owns valid, writable memory
    CHECK(retained_storage->back() == std::byte{0x3c});
    retained_storage.reset();
    CHECK(weak_storage.expired() && storage_deletions == 1);
    check_device_events(*f.stacks, {DeviceEvent::opened, DeviceEvent::closed,
                                    DeviceEvent::device_destroyed, DeviceEvent::backend_destroyed});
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
        const auto check_capacity = [&] { check_storage(buffer, bytes.data(), bytes.size(), 45); };
        check_capacity();
        CHECK(frame->registerBuffer(buffer) == Return::Success);
        check_capacity();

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
        check_capacity();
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
        check_capacity();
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
        if (mode == "matrix") {
            non_frame_matrix();
            unbound_buffer_capacity_and_flags();
        } else if (mode == "isolation") {
            frame_isolation();
            manager_control_and_buffer_lifetime(true);
            manager_control_and_buffer_lifetime(false);
        }
        else throw std::runtime_error("unknown buffer test mode");
        std::cout << mode << " buffer contracts passed\n";
    } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}