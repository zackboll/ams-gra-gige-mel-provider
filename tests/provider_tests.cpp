#include <gige_mel/provider.hpp>
#include "join_observer.hpp"
#include "clock_observer.hpp"
#include "public_navigation_demo.hpp"

#include <irmel/library/c2/C2Channel.h>
#include <irmel/library/image/ImageChannel.h>
#include <irmel/library/health-status/HealthStatusChannel.h>
#include <irmel/library/irmel-types/FrameHeader.h>
#include <irmel/library/irmel-types/ImageListener.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <functional>
#include <future>
#include <iostream>
#include <limits>
#include <memory>
#include <map>
#include <mutex>
#include <numbers>
#include <set>
#include <stdexcept>
#include <string>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

namespace ir = ams::iface::irmel;
namespace mel = ams::iface::mel;
namespace backend = gige_mel::backend;
using namespace std::chrono_literals;

namespace {

#define CHECK(expression)                                                                            \
    do {                                                                                             \
        if (!(expression)) {                                                                         \
            throw std::runtime_error(std::string{__FILE__} + ":" + std::to_string(__LINE__) +           \
                                     ": " #expression);                                              \
        }                                                                                            \
    } while (false)

template <class T> std::shared_ptr<T> response(mel::RequestFor<T> future) {
    CHECK(future.wait_for(0ms) == std::future_status::ready);
    auto result = future.get();
    CHECK(result);
    CHECK(result.get());
    return result.get();
}

template <class T> void expect_error(mel::RequestFor<T> future, mel::ErrorCode code) {
    CHECK(future.wait_for(0ms) == std::future_status::ready);
    auto result = future.get();
    CHECK(!result);
    CHECK(result.getError().getCode() == code);
    CHECK(!result.getError().getDescription().empty());
}

template <class Predicate> void eventually(Predicate predicate) {
    std::mutex mutex;
    std::condition_variable tick;
    std::unique_lock lock(mutex);
    const auto deadline = std::chrono::steady_clock::now() + 750ms;
    while (!predicate()) {
        CHECK(std::chrono::steady_clock::now() < deadline);
        tick.wait_for(lock, 1ms);
    }
}

ir::CameraCommand camera_command(std::uint32_t id = 17, std::uint32_t width = 64,
                                 std::uint32_t height = 48) {
    ir::CameraCommand command;
    command.setCommandID(id);
    command.setWidth(width);
    command.setHeight(height);
    command.setFrameRate(120);
    command.setIntegrationTime(1ms);
    command.setImageType(ir::ImageType::Staring);
    command.setNumberOfStages(0);
    command.setColumnOffset(0);
    command.setRowOffset(0);
    return command;
}

const std::string config_payload = R"({"schema":"gige-mel.camera-config","version":1,"width":64,"height":48,"offset_x":0,"offset_y":0,"frame_rate_hz":120,"exposure_ns":1000000})";

ir::ConfigSetCommand config_command(std::uint32_t id = 18, const std::string& payload = config_payload) {
    ir::ConfigSetCommand command;
    command.setCommandID(id);
    command.setSystemTime(-123ns); // Caller context, not scheduled execution.
    command.setConfig(payload);
    return command;
}

using StatusCallback = std::function<void(ir::Channel&, const ir::CommandStatus*)>;
using ImageReplyCallback = std::function<void(ir::Channel&, const ir::CameraCommandResp*)>;

void check_status(const ir::CommandStatus& status, std::uint32_t id, ir::CannotComply reason = ir::CannotComply::NotSet) {
    CHECK(status.getCommandID() == id);
    CHECK(status.getState() == (reason == ir::CannotComply::NotSet ? ir::CommandState::Accepted : ir::CommandState::Rejected));
    CHECK(status.getReasonID() == reason);
    CHECK(status.getReasonDescription().empty() == (reason == ir::CannotComply::NotSet));
}

std::string replace_once(std::string text, const std::string& from, const std::string& to) {
    const auto at = text.find(from);
    CHECK(at != std::string::npos);
    text.replace(at, from.size(), to);
    return text;
}

struct Delivered {
    ir::FrameHeader header;
    std::shared_ptr<ir::Buffer> buffer;
};

struct CallbackGate {
    std::mutex mutex;
    std::condition_variable changed;
    bool entered{false};
    bool leave{false};

    void enter_and_wait() {
        std::unique_lock lock(mutex);
        entered = true;
        changed.notify_all();
        (void)changed.wait_for(lock, 1s, [&] { return leave; });
    }
    void wait_for_entry() {
        std::unique_lock lock(mutex);
        CHECK(changed.wait_for(lock, 750ms, [&] { return entered; }));
    }
    void open() {
        { std::lock_guard lock(mutex); leave = true; }
        changed.notify_all();
    }
};

// New shutdown regressions use an explicit watchdog result (unlike the legacy
// CallbackGate's silent timeout). Owners open gates on every unwind path.
struct WatchdogGate {
    std::mutex mutex;
    std::condition_variable changed;
    bool entered{false}, opened{false}, expired{false};
    std::thread::id thread;

    void enter_and_wait() {
        std::unique_lock lock(mutex);
        entered = true;
        thread = std::this_thread::get_id();
        changed.notify_all();
        if (!changed.wait_for(lock, 5s, [&] { return opened; })) expired = true;
    }
    void wait_for_entry() {
        std::unique_lock lock(mutex);
        CHECK(changed.wait_for(lock, 2s, [&] { return entered; }));
        CHECK(!expired);
    }
    void open() {
        { std::lock_guard lock(mutex); opened = true; }
        changed.notify_all();
    }
    void check() {
        std::lock_guard lock(mutex);
        CHECK(entered && !expired);
    }
};

struct TestCleanup {
    std::function<void()> cleanup;
    ~TestCleanup() { cleanup(); }
};

class Listener final : public ir::ImageListener {
public:
    // Set only before enable or after disable has returned.
    bool auto_release{false};
    bool throw_after_record{false};
    std::function<void()> hook;

    void onImage(const ir::Channel&, const ir::FrameHeader& header,
                 std::shared_ptr<ir::Buffer> buffer) override {
        {
            std::lock_guard lock(mutex_);
            records_.push_back({header, buffer});
        }
        if (hook) hook();
        if (auto_release && buffer->release() != ir::Return::Success) {
            throw std::runtime_error("Listener could not release its delivered buffer");
        }
        {
            std::lock_guard lock(mutex_);
            ++completed_;
        }
        changed_.notify_all();
        if (throw_after_record) throw std::runtime_error("Deliberate consumer exception after retention");
    }

    void wait_for(std::size_t count) {
        std::unique_lock lock(mutex_);
        CHECK(changed_.wait_for(lock, 750ms, [&] { return completed_ >= count; }));
    }
    std::size_t count() const {
        std::lock_guard lock(mutex_);
        return completed_;
    }
    Delivered at(std::size_t index) const {
        std::lock_guard lock(mutex_);
        return records_.at(index);
    }
    void require_quiet(std::chrono::milliseconds interval = 30ms) {
        std::unique_lock lock(mutex_);
        const auto before = completed_;
        CHECK(!changed_.wait_for(lock, interval, [&] { return completed_ != before; }));
    }

private:
    mutable std::mutex mutex_;
    std::condition_variable changed_;
    std::vector<Delivered> records_;
    std::size_t completed_{0};
};

struct Fixture {
    // Storage is declared first and destroyed last, after worker quiescence and
    // every buffer reference. No test accidentally relies on provider ownership
    // of memory supplied through Buffer::init.
    std::vector<std::vector<std::byte>> storage;
    std::shared_ptr<API_Manager> manager;
    std::shared_ptr<ir::Control> control;
    std::shared_ptr<ir::ImageChannel> image;
    std::shared_ptr<ir::C2Channel> c2;
    std::vector<std::shared_ptr<ir::Buffer>> buffers;
    std::shared_ptr<Listener> listener{std::make_shared<Listener>()};

    explicit Fixture(bool initialize = true,
                     std::shared_ptr<backend::ICameraBackend> adapter = {}) {
        manager = adapter ? gige_mel::make_api_manager({}, std::move(adapter))
                          : getAPI_Manager("synthetic");
        CHECK(manager);
        control = ir::getControl("synthetic", manager);
        CHECK(control);
        if (initialize) {
            CHECK(control->init() == ir::Return::Success);
            attach();
            CHECK(response(c2->send(camera_command()))->getCommandSuccess());
        }
    }

    ~Fixture() {
        if (image) {
            try { (void)image->disable(); } catch (...) {}
        }
        for (const auto& buffer : buffers) {
            try { (void)buffer->release(); } catch (...) {}
        }
        if (control) {
            try { if (image) (void)control->detachChannel(image); } catch (...) {}
            try { if (c2) (void)control->detachChannel(c2); } catch (...) {}
        }
        image.reset();
        c2.reset();
        control.reset();
        buffers.clear();
        listener.reset();
        manager.reset();
    }

    ir::Config config(ir::ChannelType type) const {
        const auto& caps = control->getCapabilities();
        const auto found = std::find_if(caps.begin(), caps.end(), [type](const auto& cap) {
            const auto& types = cap.getChannelTypes();
            return std::find(types.begin(), types.end(), type) != types.end();
        });
        CHECK(found != caps.end());
        ir::Config selected;
        selected.setChanID(found->getChanID());
        selected.setChannelType(type);
        selected.setImgLstnr(listener);
        return selected;
    }

    void attach() {
        image = std::dynamic_pointer_cast<ir::ImageChannel>(control->attachChannel(config(ir::ChannelType::IRSTImage)));
        c2 = std::dynamic_pointer_cast<ir::C2Channel>(control->attachChannel(config(ir::ChannelType::CommandAndControl)));
        CHECK(image);
        CHECK(c2);
    }

    std::shared_ptr<ir::Buffer> add_buffer(std::size_t size = 3072, bool register_it = true) {
        storage.emplace_back(size);
        auto buffer = ir::getBuffer("synthetic", manager);
        CHECK(buffer);
        CHECK(buffer->init(storage.back().data(), size, static_cast<std::int64_t>(buffers.size())) == ir::Return::Success);
        buffers.push_back(buffer);
        if (register_it) CHECK(image->registerBuffer(buffer) == ir::Return::Success);
        return buffer;
    }

    void release_buffers() {
        for (const auto& buffer : buffers) (void)buffer->release();
    }
};

std::vector<std::byte> copy_image(const Delivered& delivered) {
    const auto* first = static_cast<const std::byte*>(delivered.buffer->getImageAddress());
    return {first, first + static_cast<std::size_t>(delivered.header.getWidth()) * delivered.header.getHeight()};
}

void check_pattern(const Delivered& delivered) {
    const auto bytes = copy_image(delivered);
    for (std::uint32_t y = 0; y < delivered.header.getHeight(); ++y) {
        for (std::uint32_t x = 0; x < delivered.header.getWidth(); ++x) {
            CHECK(bytes[static_cast<std::size_t>(y) * delivered.header.getWidth() + x] ==
                  static_cast<std::byte>((static_cast<std::uint64_t>(x) + y + delivered.header.getFrameID()) & 0xffU));
        }
    }
}

void factory_initialization_and_channel_identity() {
    CHECK(!getAPI_Manager("unknown"));
    CHECK(!ir::getControl("synthetic", {}));
    Fixture fixture(false);
    CHECK(ir::getControl("synthetic", fixture.manager) == fixture.control);
    CHECK(!ir::getControl("other", fixture.manager));
    CHECK(!ir::getBuffer("other", fixture.manager));
    CHECK(fixture.control->getCapabilities().empty());
    CHECK(!fixture.control->attachChannel(ir::Config{}));
    CHECK(fixture.control->init("unknown-profile") == ir::Return::NotSupported);
    CHECK(fixture.control->init("mono8-bootstrap") == ir::Return::Success);
    CHECK(fixture.control->init() == ir::Return::Success);
    CHECK(fixture.control->getCapabilities().size() == 3);
    auto selected = fixture.config(ir::ChannelType::IRSTImage);
    auto no_listener = selected;
    no_listener.setImgLstnr({});
    CHECK(!fixture.control->attachChannel(no_listener));
    auto unknown = selected;
    unknown.setChanID(mel::UCI_ID{});
    CHECK(!fixture.control->attachChannel(unknown));
    unknown = selected;
    unknown.setChannelType(ir::ChannelType::HealthAndStatus);
    CHECK(!fixture.control->attachChannel(unknown));
    fixture.attach();
    CHECK(!fixture.control->attachChannel(selected));
    CHECK(!fixture.control->attachChannel(fixture.config(ir::ChannelType::CommandAndControl)));
    CHECK(fixture.control->detachChannel({}) == ir::Return::BadPointer);
    const auto cap = fixture.image->getCapabilities();
    CHECK(cap.getWidth() == 64 && cap.getHeight() == 48);
    CHECK(cap.getBitDepth() == 8 && cap.getRowPitch() == 64);
    CHECK(cap.getBufferSize() == 3072 && cap.getImageSize() == 3072);
    CHECK(cap.getNumberOfBands() == 1 && cap.getFormat() == ir::PixelFormat::Mono);
    CHECK(*response(fixture.c2->sendKeepAliveRep()) == ir::Return::Success);
    CHECK(fixture.image->enable() == ir::Return::Fail);
    CHECK(fixture.c2->enable() == ir::Return::Success);
    CHECK(fixture.c2->disable() == ir::Return::Success);
}

void buffer_validation_affinity_and_mutation() {
    Fixture fixture;
    CHECK(fixture.image->registerBuffer({}) == ir::Return::BadPointer);
    auto empty = ir::getBuffer("synthetic", fixture.manager);
    CHECK(empty->init(nullptr, 3072, 0) == ir::Return::BadPointer);
    CHECK(fixture.image->registerBuffer(empty) == ir::Return::BadPointer);
    auto tiny = fixture.add_buffer(3071, false);
    CHECK(fixture.image->registerBuffer(tiny) == ir::Return::BadPointer);
    auto registered = fixture.add_buffer(6144);
    CHECK(registered->release() == ir::Return::Fail);
    CHECK(fixture.image->registerBuffer(registered) == ir::Return::Fail);
    CHECK(registered->init(fixture.storage.back().data(), 6144, 99) == ir::Return::Fail);
    registered->setFlags({ir::BufferFlag::GPU});
    registered->addFlag(ir::BufferFlag::RDMA);
    std::vector<ir::BufferFlag> flags;
    CHECK(registered->getFlags(flags) == ir::Return::Success);
    CHECK(flags == std::vector<ir::BufferFlag>{ir::BufferFlag::Host});

    auto overlapping = ir::getBuffer("synthetic", fixture.manager);
    CHECK(overlapping->init(fixture.storage.back().data() + 1, 3072, 0) == ir::Return::Success);
    CHECK(fixture.image->registerBuffer(overlapping) == ir::Return::Fail);
    auto other_manager = getAPI_Manager("synthetic");
    auto foreign = ir::getBuffer("synthetic", other_manager);
    CHECK(foreign->init(fixture.storage.back().data(), 6144, 0) == ir::Return::Success);
    CHECK(fixture.image->registerBuffer(foreign) == ir::Return::BadPointer);

    auto gpu = fixture.add_buffer(3072, false);
    gpu->setFlags({ir::BufferFlag::GPU});
    CHECK(fixture.image->registerBuffer(gpu) == ir::Return::NotSupported);
    gpu->setFlags({ir::BufferFlag::Host, ir::BufferFlag::RDMA});
    CHECK(fixture.image->registerBuffer(gpu) == ir::Return::NotSupported);
    gpu->setFlags({ir::BufferFlag::Host});
    CHECK(fixture.image->registerBuffer(gpu) == ir::Return::Success);
    CHECK(fixture.c2->registerBuffer(empty) == ir::Return::NotSupported);
    CHECK(fixture.image->unregisterBuffer(empty) == ir::Return::BadPointer);
    CHECK(fixture.image->unregisterBuffer(registered) == ir::Return::Success);
    CHECK(registered->init(fixture.storage[1].data(), 6144, 99) == ir::Return::Success);
    CHECK(registered->getContext() == 99);
}

void retained_buffers_starvation_and_release_recovery() {
    Fixture fixture;
    fixture.add_buffer();
    fixture.add_buffer();
    CHECK(fixture.image->enable() == ir::Return::Success);
    fixture.listener->wait_for(2);
    const auto first = fixture.listener->at(0);
    const auto second = fixture.listener->at(1);
    CHECK(first.buffer != second.buffer);
    const auto first_copy = copy_image(first);
    const auto second_copy = copy_image(second);
    eventually([&] { return gige_mel::provider_statistics(fixture.manager).dropped_no_buffer > 0; });
    CHECK(copy_image(first) == first_copy);
    CHECK(copy_image(second) == second_copy);
    CHECK(fixture.listener->count() == 2);
    CHECK(first.buffer->release() == ir::Return::Success);
    fixture.listener->wait_for(3);
    CHECK(fixture.listener->at(2).buffer == first.buffer);
    CHECK(copy_image(second) == second_copy);
    CHECK(fixture.image->disable() == ir::Return::Success);
    CHECK(fixture.image->unregisterBuffer(second.buffer) == ir::Return::Fail);
    CHECK(fixture.image->enable() == ir::Return::Fail);
    CHECK(second.buffer->release() == ir::Return::Success);
    CHECK(second.buffer->release() == ir::Return::Fail);
    CHECK(first.buffer->release() == ir::Return::Success);
    CHECK(fixture.image->enable() == ir::Return::Success);
    fixture.listener->wait_for(4);
    CHECK(fixture.image->disable() == ir::Return::Success);
    fixture.listener->require_quiet();
}

void disable_waits_for_callback_and_quiesces() {
    Fixture fixture;
    fixture.add_buffer();
    const auto gate = std::make_shared<CallbackGate>();
    fixture.listener->auto_release = true;
    fixture.listener->hook = [gate] { gate->enter_and_wait(); };
    CHECK(fixture.image->enable() == ir::Return::Success);
    gate->wait_for_entry();
    auto disabled = std::async(std::launch::async, [&] { return fixture.image->disable(); });
    const bool waited_for_callback = disabled.wait_for(20ms) == std::future_status::timeout;
    gate->open();
    CHECK(disabled.wait_for(750ms) == std::future_status::ready);
    CHECK(disabled.get() == ir::Return::Success);
    CHECK(waited_for_callback);
    CHECK(fixture.listener->count() == 1);
    fixture.listener->require_quiet();
}

void detach_preserves_delivered_buffer() {
    Fixture fixture;
    auto buffer = fixture.add_buffer();
    CHECK(fixture.image->enable() == ir::Return::Success);
    fixture.listener->wait_for(1);
    const auto held = fixture.listener->at(0);
    const auto snapshot = copy_image(held);
    CHECK(fixture.control->detachChannel(fixture.image) == ir::Return::Success);
    CHECK(fixture.control->detachChannel(fixture.image) == ir::Return::BadPointer);
    CHECK(fixture.image->enable() == ir::Return::Fail);
    expect_error(fixture.image->sendKeepAliveRep(), mel::ErrorCode::InvalidState);
    expect_error(fixture.image->send(camera_command()), mel::ErrorCode::InvalidState);
    CHECK(buffer->init(fixture.storage.front().data(), 3072, 5) == ir::Return::Fail);
    fixture.image.reset();
    fixture.c2.reset();
    fixture.control.reset();
    fixture.manager.reset();
    CHECK(copy_image(held) == snapshot);
    CHECK(buffer->release() == ir::Return::Success);
    CHECK(buffer->release() == ir::Return::Fail);
    CHECK(buffer->init(fixture.storage.front().data(), 3072, 5) == ir::Return::Success);
}

void camera_commands_validate_full_snapshots() {
    Fixture fixture;
    auto command = camera_command(101, 40, 24);
    command.setColumnOffset(8);
    command.setRowOffset(4);
    command.setIntegrationTime(2ms);
    const auto reply = response(fixture.c2->send(command));
    CHECK(reply->getCommandID() == 101 && reply->getCommandSuccess());
    CHECK(reply->getTimestamp().count() > 0);
    CHECK(fixture.image->getCapabilities().getWidth() == 40);
    CHECK(fixture.c2->getCapabilities().getHeight() == 24);

    auto invalid = command;
    invalid.setCommandID(102);
    invalid.setWidth(0);
    auto denied = response(fixture.image->send(invalid));
    CHECK(!denied->getCommandSuccess() && denied->getCommandID() == 102);
    invalid = command;
    invalid.setFrameRate(0);
    CHECK(!response(fixture.c2->send(invalid))->getCommandSuccess());
    invalid = command;
    invalid.setIntegrationTime(1s);
    CHECK(!response(fixture.image->send(invalid))->getCommandSuccess());
    invalid = command;
    invalid.setNumberOfStages(1);
    CHECK(!response(fixture.c2->send(invalid))->getCommandSuccess());
    CHECK(fixture.image->getCapabilities().getWidth() == 40);
    CHECK(fixture.image->getCapabilities().getHeight() == 24);
    fixture.add_buffer();
    CHECK(fixture.image->enable() == ir::Return::Success);
    fixture.listener->wait_for(1);
    expect_error(fixture.c2->send(camera_command()), mel::ErrorCode::InvalidState);
    expect_error(fixture.image->send(camera_command()), mel::ErrorCode::InvalidState);
    CHECK(fixture.image->disable() == ir::Return::Success);
    const auto header = fixture.listener->at(0).header;
    CHECK(header.getWidth() == 40 && header.getHeight() == 24);
    CHECK(header.getColumnOffset() == 8 && header.getRowOffset() == 4);
    CHECK(header.getIntegrationTime() == 2ms);
}

void larger_configuration_requires_larger_buffers() {
    Fixture fixture;
    auto old = fixture.add_buffer();
    const auto discovery_width = fixture.control->getCapabilities().front().getWidth();
    CHECK(response(fixture.image->send(camera_command(222, 128, 96)))->getCommandSuccess());
    CHECK(fixture.image->getCapabilities().getBufferSize() == 128 * 96);
    CHECK(fixture.control->getCapabilities().front().getWidth() == discovery_width);
    CHECK(fixture.image->enable() == ir::Return::Fail);
    CHECK(fixture.image->unregisterBuffer(old) == ir::Return::Success);
    fixture.add_buffer(128 * 96);
    CHECK(fixture.image->enable() == ir::Return::Success);
    fixture.listener->wait_for(1);
    CHECK(fixture.image->disable() == ir::Return::Success);
    CHECK(fixture.listener->at(0).header.getWidth() == 128);
    check_pattern(fixture.listener->at(0));
}

void metadata_callbacks_are_bounded_and_reentry_is_rejected() {
    Fixture fixture;
    using Comms = std::function<void(ir::Channel&, const ir::ChannelCommsTestRep*)>;
    using Camera = std::function<void(ir::Channel&, const ir::CameraCommandResp*)>;
    CHECK(fixture.image->registerMetadataCallback(Comms{}) == ir::Return::BadPointer);
    CHECK(fixture.image->registerMetadataCallback(Camera{}) == ir::Return::BadPointer);
    std::uint32_t comms_id = 0, request_id = 0, camera_id = 0;
    ir::Return reentrant_disable = ir::Return::Success;
    mel::ErrorCode reentrant_command = mel::ErrorCode::None;
    Comms comms = [&](ir::Channel& channel, const ir::ChannelCommsTestRep* reply) {
        comms_id = reply->getCommandID();
        request_id = reply->getRequestID();
        reentrant_disable = channel.disable();
        auto nested = fixture.c2->send(camera_command()).get();
        if (!nested) reentrant_command = nested.getError().getCode();
    };
    CHECK(fixture.image->registerMetadataCallback(comms) == ir::Return::Success);
    CHECK(fixture.image->registerMetadataCallback(comms) == ir::Return::Fail);
    ir::ChannelCommsTestReq request;
    request.setCommandID(51);
    request.setRequestID(93);
    const auto answer = response(fixture.image->send(request));
    CHECK(answer->getCommandID() == 51 && answer->getRequestID() == 93);
    CHECK(comms_id == 51 && request_id == 93);
    CHECK(reentrant_disable == ir::Return::Fail);
    CHECK(reentrant_command == mel::ErrorCode::InvalidState);
    Camera camera = [&](ir::Channel& channel, const ir::CameraCommandResp* reply) {
        camera_id = reply->getCommandID();
        reentrant_disable = channel.disable();
        auto nested = fixture.image->send(camera_command()).get();
        if (!nested) reentrant_command = nested.getError().getCode();
    };
    CHECK(fixture.image->registerMetadataCallback(camera) == ir::Return::Success);
    CHECK(fixture.image->registerMetadataCallback(camera) == ir::Return::Fail);
    CHECK(response(fixture.image->send(camera_command(919)))->getCommandSuccess());
    CHECK(camera_id == 919 && reentrant_disable == ir::Return::Fail);
    CHECK(reentrant_command == mel::ErrorCode::InvalidState);
    CHECK(response(fixture.c2->send(camera_command(920)))->getCommandSuccess());
    CHECK(camera_id == 920); // C2 response metadata uses the attached image channel.
}

void image_callback_mutations_fail_without_deadlock() {
    Fixture fixture;
    fixture.add_buffer();
    struct Results { std::atomic<int> disabled{-1}, command_error{-1}, initialized{-1}; };
    const auto results = std::make_shared<Results>();
    fixture.listener->hook = [&, results] {
        results->disabled = static_cast<int>(fixture.image->disable());
        results->initialized = static_cast<int>(fixture.control->init());
        auto nested = fixture.c2->send(camera_command()).get();
        if (!nested) results->command_error = static_cast<int>(nested.getError().getCode());
    };
    CHECK(fixture.image->enable() == ir::Return::Success);
    fixture.listener->wait_for(1);
    CHECK(fixture.image->disable() == ir::Return::Success);
    CHECK(results->disabled == static_cast<int>(ir::Return::Fail));
    CHECK(results->initialized == static_cast<int>(ir::Return::Fail));
    CHECK(results->command_error == static_cast<int>(mel::ErrorCode::InvalidState));
}

using CommsCallback = std::function<void(ir::Channel&, const ir::ChannelCommsTestRep*)>;

ir::ChannelCommsTestReq comms_request(std::uint32_t command, std::uint32_t request) {
    ir::ChannelCommsTestReq result;
    result.setCommandID(command);
    result.setRequestID(request);
    return result;
}

void nested_callback_mutation_cannot_deadlock_external_detach() {
    Fixture a, b;
    std::promise<void> nested_entered, resume_nested;
    auto entered = nested_entered.get_future();
    auto resume = resume_nested.get_future();
    ir::Return mutation = ir::Return::Success;
    unsigned outer_calls = 0, nested_calls = 0;
    CHECK(b.c2->registerMetadataCallback(CommsCallback{[&](auto&, auto* reply) {
        ++nested_calls;
        nested_entered.set_value();
        // The CTest process timeout bounds this gate and any operation deadlock.
        resume.wait();
        mutation = a.image->disable();
        CHECK(reply->getCommandID() == 202 && reply->getRequestID() == 22);
    }}) == ir::Return::Success);
    CHECK(a.image->registerMetadataCallback(CommsCallback{[&](auto&, auto* reply) {
        ++outer_calls;
        const auto nested = response(b.c2->send(comms_request(202, 22)));
        CHECK(nested->getCommandID() == 202 && nested->getRequestID() == 22);
        CHECK(reply->getCommandID() == 101 && reply->getRequestID() == 11);
    }}) == ir::Return::Success);
    auto sent = std::async(std::launch::async, [&] {
        return response(a.image->send(comms_request(101, 11)));
    });
    CHECK(entered.wait_for(2s) == std::future_status::ready);
    auto detached = std::async(std::launch::async, [&] {
        return a.control->detachChannel(a.image);
    });
    // detach_locked sets detached_ only after taking A's operation lock, before
    // draining admitted metadata callbacks. No other thread detaches A here.
    // Observing InvalidState therefore proves admission is closed while both
    // callbacks remain active at the gate, not merely that detach was launched.
    eventually([&] { return !a.image->sendKeepAliveRep().get(); });
    expect_error(a.image->sendKeepAliveRep(), mel::ErrorCode::InvalidState);
    CHECK(detached.wait_for(0ms) == std::future_status::timeout);
    resume_nested.set_value();
    CHECK(sent.wait_for(2s) == std::future_status::ready);
    const auto outer = sent.get();
    CHECK(outer->getCommandID() == 101 && outer->getRequestID() == 11);
    CHECK(detached.wait_for(2s) == std::future_status::ready);
    CHECK(detached.get() == ir::Return::Success);
    CHECK(mutation == ir::Return::Fail);
    CHECK(outer_calls == 1 && nested_calls == 1);
    CHECK(gige_mel::provider_statistics(a.manager).callback_failures == 0);
    CHECK(gige_mel::provider_statistics(b.manager).callback_failures == 0);
    CHECK(b.c2->enable() == ir::Return::Success); // No stale callback context.
    CHECK(b.c2->disable() == ir::Return::Success);
}

void check_callback_policy(Fixture& target, const std::shared_ptr<ir::Buffer>& candidate) {
    CHECK(target.image->enable() == ir::Return::Fail);
    CHECK(target.image->disable() == ir::Return::Fail);
    CHECK(target.image->registerBuffer(candidate) == ir::Return::Fail);
    CHECK(target.image->unregisterBuffer(target.buffers.front()) == ir::Return::Fail);
    CHECK(target.image->registerMetadataCallback(CommsCallback{[](auto&, auto*) {}}) == ir::Return::Fail);
    using CameraCallback = std::function<void(ir::Channel&, const ir::CameraCommandResp*)>;
    CHECK(target.image->registerMetadataCallback(CameraCallback{[](auto&, auto*) {}}) == ir::Return::Fail);
    expect_error(target.c2->send(camera_command()), mel::ErrorCode::InvalidState);
    CHECK(target.control->init() == ir::Return::Fail);
    CHECK(!target.control->attachChannel(target.config(ir::ChannelType::CommandAndControl)));
    CHECK(target.control->detachChannel(target.image) == ir::Return::Fail);
    CHECK(!ir::getControl("synthetic", target.manager));
    CHECK(target.image->getCapabilities().getWidth() == 64);
    CHECK(!target.control->getCapabilities().empty());
    CHECK(response(target.image->sendKeepAliveRep()) != nullptr);
    (void)gige_mel::provider_statistics(target.manager);
    const auto reply = response(target.c2->send(comms_request(303, 33)));
    CHECK(reply->getCommandID() == 303 && reply->getRequestID() == 33);
}

void image_and_metadata_callbacks_reject_cross_provider_mutations() {
    Fixture a, b, unattached(false);
    CHECK(unattached.control->init() == ir::Return::Success);
    const auto fresh_manager = getAPI_Manager("synthetic");
    CHECK(fresh_manager);
    a.add_buffer();
    b.add_buffer();
    auto a_candidate = a.add_buffer(64 * 48, false);
    auto b_candidate = b.add_buffer(64 * 48, false);
    auto exercise = [&] {
        check_callback_policy(a, a_candidate);
        check_callback_policy(b, b_candidate); // B has no active callback.
        // Exercise an actual attachment and control-creation opportunity.
        CHECK(!unattached.control->attachChannel(unattached.config(ir::ChannelType::CommandAndControl)));
        CHECK(!ir::getControl("synthetic", fresh_manager));
    };
    unsigned metadata_completed = 0;
    CHECK(a.image->registerMetadataCallback(CommsCallback{[&](auto&, auto*) {
        exercise();
        ++metadata_completed;
    }}) == ir::Return::Success);
    (void)response(a.image->send(comms_request(404, 44)));
    CHECK(metadata_completed == 1);
    a.listener->hook = exercise;
    a.listener->auto_release = true;
    CHECK(a.image->enable() == ir::Return::Success);
    a.listener->wait_for(1);
    CHECK(a.image->disable() == ir::Return::Success);
    CHECK(gige_mel::provider_statistics(a.manager).callback_failures == 0);
    CHECK(gige_mel::provider_statistics(b.manager).callback_failures == 0);
    CHECK(a.buffers.front()->release() == ir::Return::Fail); // Released in callback.
    CHECK(b.image->unregisterBuffer(b.buffers.front()) == ir::Return::Success);
    CHECK(b.image->registerBuffer(b_candidate) == ir::Return::Success);
    CHECK(b.control->init() == ir::Return::Success);
    CHECK(ir::getControl("synthetic", b.manager) == b.control);
    CHECK(unattached.control->attachChannel(unattached.config(ir::ChannelType::CommandAndControl)));
    CHECK(ir::getControl("synthetic", fresh_manager));
}

void nested_metadata_exception_restores_callback_context() {
    Fixture a, b;
    unsigned outer_completed = 0;
    CHECK(b.c2->registerMetadataCallback(CommsCallback{[](auto&, auto*) {
        throw std::runtime_error("Deliberate nested metadata exception");
    }}) == ir::Return::Success);
    CHECK(a.image->registerMetadataCallback(CommsCallback{[&](auto&, auto*) {
        const auto nested = response(b.c2->send(comms_request(505, 55)));
        CHECK(nested->getCommandID() == 505 && nested->getRequestID() == 55);
        CHECK(a.image->disable() == ir::Return::Fail);
        CHECK(b.c2->enable() == ir::Return::Fail);
        ++outer_completed;
    }}) == ir::Return::Success);
    (void)response(a.image->send(comms_request(606, 66)));
    CHECK(outer_completed == 1);
    CHECK(gige_mel::provider_statistics(a.manager).callback_failures == 0);
    CHECK(gige_mel::provider_statistics(b.manager).callback_failures == 1);
    CHECK(a.image->disable() == ir::Return::Success);
    CHECK(b.c2->enable() == ir::Return::Success);
    CHECK(b.c2->disable() == ir::Return::Success);
}

void unsupported_surfaces_return_real_errors() {
    Fixture fixture;
    constexpr auto unsupported = mel::ErrorCode::Unsupported;
    expect_error(fixture.c2->send(ir::BIT_Command{}), mel::ErrorCode::InvalidParameters);
    expect_error(fixture.c2->send(ir::ConfigSetCommand{}), mel::ErrorCode::InvalidParameters);
    expect_error(fixture.c2->send(ir::ModeCmd{}), mel::ErrorCode::InvalidParameters);
    expect_error(fixture.c2->send(ir::CalibrationConfigurationCmd{}), unsupported);
    expect_error(fixture.c2->send(ir::CalibrationStatusCmd{}), unsupported);
    expect_error(fixture.c2->send(ir::CameraProtectCmd{}), unsupported);
    expect_error(fixture.c2->send(ir::EraseCommand{}), unsupported);
    expect_error(fixture.c2->send(ir::SystemTrackDataResponse{}), unsupported);
    expect_error(fixture.image->send(mel::NavigationReport{}), mel::ErrorCode::InvalidParameters);
    CHECK(fixture.image->registerMetadataCallback(
        std::function<void(ir::Channel&, const ir::OpticalDistortionMap*)>{[](auto&, auto*) {}}) == ir::Return::NotSupported);
    CHECK(fixture.c2->registerMetadataCallback(
        std::function<void(ir::Channel&, const mel::CalibrationStatus*)>{[](auto&, auto*) {}}) == ir::Return::NotSupported);
}

void callback_exception_preserves_explicit_lease() {
    Fixture fixture;
    auto buffer = fixture.add_buffer();
    fixture.listener->throw_after_record = true;
    CHECK(fixture.image->enable() == ir::Return::Success);
    fixture.listener->wait_for(1);
    eventually([&] { return gige_mel::provider_statistics(fixture.manager).callback_failures == 1; });
    CHECK(fixture.image->disable() == ir::Return::Success);
    const auto stats = gige_mel::provider_statistics(fixture.manager);
    CHECK(stats.delivered_frames == 1 && !stats.last_error.empty());
    fixture.listener->require_quiet();
    CHECK(fixture.image->unregisterBuffer(buffer) == ir::Return::Fail);
    CHECK(fixture.image->enable() == ir::Return::Fail);
    CHECK(buffer->release() == ir::Return::Success);
    CHECK(buffer->release() == ir::Return::Fail);
    fixture.listener->throw_after_record = false;
    CHECK(fixture.image->enable() == ir::Return::Success);
    fixture.listener->wait_for(2);
    CHECK(fixture.image->disable() == ir::Return::Success);
}

void destroying_control_detaches_retained_channels() {
    Fixture fixture;
    fixture.add_buffer();
    fixture.listener->auto_release = true;
    CHECK(fixture.image->enable() == ir::Return::Success);
    fixture.listener->wait_for(2);
    fixture.control.reset();
    fixture.listener->require_quiet();
    CHECK(fixture.image->enable() == ir::Return::Fail);
    CHECK(fixture.c2->enable() == ir::Return::Fail);
    expect_error(fixture.image->sendKeepAliveRep(), mel::ErrorCode::InvalidState);
    CHECK(fixture.buffers.front()->release() == ir::Return::Fail);
}

void old_detached_handle_does_not_clear_replacement_state() {
    Fixture fixture;
    auto old_image = fixture.image;
    CHECK(fixture.control->detachChannel(old_image) == ir::Return::Success);
    fixture.image = std::dynamic_pointer_cast<ir::ImageChannel>(
        fixture.control->attachChannel(fixture.config(ir::ChannelType::IRSTImage)));
    CHECK(fixture.image);
    fixture.add_buffer();
    CHECK(fixture.image->enable() == ir::Return::Success);
    fixture.listener->wait_for(1);
    old_image.reset();
    expect_error(fixture.c2->send(camera_command()), mel::ErrorCode::InvalidState);
    CHECK(fixture.image->disable() == ir::Return::Success);
}

void dropping_control_in_callback_during_disable_finishes() {
    Fixture fixture;
    fixture.add_buffer();
    const auto gate = std::make_shared<CallbackGate>();
    fixture.listener->auto_release = true;
    fixture.listener->hook = [&, gate] {
        gate->enter_and_wait();
        fixture.control.reset();
    };
    CHECK(fixture.image->enable() == ir::Return::Success);
    gate->wait_for_entry();
    auto disabled = std::async(std::launch::async, [&] { return fixture.image->disable(); });
    const bool waited = disabled.wait_for(20ms) == std::future_status::timeout;
    gate->open();
    CHECK(disabled.wait_for(750ms) == std::future_status::ready);
    CHECK(disabled.get() == ir::Return::Success);
    CHECK(waited);
    CHECK(!fixture.control);
    CHECK(fixture.image->enable() == ir::Return::Fail);
    fixture.listener->require_quiet();
}

void detach_drains_metadata_callback_and_closes_admission() {
    Fixture fixture;
    const auto gate = std::make_shared<CallbackGate>();
    const auto count = std::make_shared<std::atomic<unsigned>>(0);
    using Callback = std::function<void(ir::Channel&, const ir::ChannelCommsTestRep*)>;
    CHECK(fixture.image->registerMetadataCallback(Callback{[gate, count](auto&, auto*) {
        ++*count;
        gate->enter_and_wait();
    }}) == ir::Return::Success);
    auto sent = std::async(std::launch::async, [image = fixture.image] {
        ir::ChannelCommsTestReq request;
        request.setCommandID(334);
        return response(image->send(request));
    });
    gate->wait_for_entry();
    auto detached = std::async(std::launch::async, [control = fixture.control, image = fixture.image] {
        return control->detachChannel(image);
    });
    const bool waited = detached.wait_for(20ms) == std::future_status::timeout;
    gate->open();
    CHECK(sent.wait_for(750ms) == std::future_status::ready);
    CHECK(sent.get()->getCommandID() == 334);
    CHECK(detached.wait_for(750ms) == std::future_status::ready);
    CHECK(detached.get() == ir::Return::Success);
    CHECK(waited);
    expect_error(fixture.image->send(ir::ChannelCommsTestReq{}), mel::ErrorCode::InvalidState);
    CHECK(*count == 1);
}

enum class Transform {
    none,
    padding,
    padding_without_last,
    wrong_format, wrong_storage, wrong_significance, wrong_order,
    wrong_width, wrong_height, short_stride, overflow_stride, short_span,
    invalid_timestamp, reception_timestamp,
    wrong_source, wrong_product,
    wrong_stream_after_one,
    impossible_geometry,
    incomplete,
    wrong_generation,
    wrong_clock,
    first_incomplete_bad_stream,
    clock_reset_after_one,
    clock_regression_after_one,
    partial_apply_failure,
    readback_failure_after_apply,
    readback_mismatch,
    invalid_readback
};

// Only the first created stream is scripted; later acquisitions use the real
// synthetic stream. All fault injection and synchronization stay in tests.
struct ReceivePlan {
    backend::Error terminal{backend::ErrorCode::stopped, "Injected unexpected stream stop"};
    std::size_t frames_before_error{0};
    std::size_t timeouts_before_frame{0};
    bool inject_terminal{true};
    std::atomic<unsigned> creations{0}, starts{0}, timeouts{0}, cancellations{0}, stops{0};
    std::atomic<std::uint64_t> last_generation{0};
    std::mutex mutex;
    std::condition_variable changed;
    bool entered{false}, proceed{false}, stop_requested{false}, gate_expired{false};
    std::promise<void> exited;
    std::future<void> worker_exit{exited.get_future()};
    std::shared_ptr<WatchdogGate> destruction;
    std::shared_ptr<WatchdogGate> starting;

    void wait_for(bool ReceivePlan::* flag) {
        std::unique_lock lock(mutex);
        CHECK(changed.wait_for(lock, 750ms, [&] { return this->*flag; }));
    }
    void open() {
        { std::lock_guard lock(mutex); proceed = true; }
        changed.notify_all();
    }
    void wait_for_exit() {
        CHECK(worker_exit.wait_for(750ms) == std::future_status::ready);
        CHECK(!gate_expired);
    }
};

class TransformStream final : public backend::IFrameStream {
public:
    TransformStream(std::unique_ptr<backend::IFrameStream> inner, Transform transform,
                    std::shared_ptr<ReceivePlan> plan = {}, bool scripted = false)
        : inner_(std::move(inner)), transform_(transform), plan_(std::move(plan)), scripted_(scripted) {}
    ~TransformStream() override {
        if (scripted_ && plan_->destruction) plan_->destruction->enter_and_wait();
    }
    backend::Status start(std::uint64_t generation) override {
        if (plan_ && plan_->starting) plan_->starting->enter_and_wait();
        if (plan_) ++plan_->starts;
        if (plan_) plan_->last_generation = generation;
        return inner_->start(generation);
    }
    void request_stop() noexcept override {
        if (plan_) ++plan_->cancellations;
        inner_->request_stop();
        if (plan_ && scripted_) {
            { std::lock_guard lock(plan_->mutex); plan_->stop_requested = true; }
            plan_->changed.notify_all();
        }
    }
    void stop() noexcept override {
        if (plan_) ++plan_->stops;
        inner_->stop();
        // The worker's final cleanup arms a one-shot thread-exit notification.
        // Unlike a signal before receive returns (or the failure counter), this
        // proves classification, diagnostic publication, and cleanup completed.
        if (scripted_ && worker_id_ == std::this_thread::get_id() && !exit_armed_) {
            exit_armed_ = true;
            plan_->exited.set_value_at_thread_exit();
        }
    }
    backend::StreamStatistics statistics() const override { return inner_->statistics(); }
    backend::Result<backend::FrameLease> receive(std::chrono::milliseconds timeout) override {
        worker_id_ = std::this_thread::get_id();
        if (scripted_) {
            if (plan_->timeouts.load() < plan_->timeouts_before_frame) {
                ++plan_->timeouts;
                return backend::Error{backend::ErrorCode::timeout, "Injected transient timeout"};
            }
            if (plan_->inject_terminal && received_ >= plan_->frames_before_error) {
                std::unique_lock lock(plan_->mutex);
                plan_->entered = true;
                plan_->changed.notify_all();
                if (!plan_->changed.wait_for(lock, 2s, [&] { return plan_->proceed; })) {
                    plan_->gate_expired = true;
                    return backend::Error{backend::ErrorCode::io_error, "Test receive gate expired"};
                }
                return plan_->terminal;
            }
        }
        auto result = inner_->receive(timeout);
        if (!result) return result.error();
        auto lease = std::make_shared<backend::FrameLease>(std::move(result).value());
        auto descriptor = lease->descriptor();
        const auto frame_number = received_++;
        if (transform_ == Transform::padding || transform_ == Transform::padding_without_last) {
            descriptor.row_stride_bytes += 7;
            auto storage = std::make_shared<std::vector<std::byte>>(
                descriptor.row_stride_bytes * descriptor.height -
                    (transform_ == Transform::padding_without_last ? 7 : 0), std::byte{0xee});
            for (std::size_t row = 0; row < descriptor.height; ++row) {
                std::memcpy(storage->data() + row * descriptor.row_stride_bytes,
                            lease->bytes().data() + row * lease->descriptor().row_stride_bytes,
                            static_cast<std::size_t>(descriptor.width) * descriptor.representation.sample.storage_bits / 8);
            }
            return backend::FrameLease(descriptor, std::span<const std::byte>{*storage}, storage);
        }
        if (transform_ == Transform::incomplete) descriptor.status = backend::FrameStatus::incomplete;
        if (transform_ == Transform::wrong_format) descriptor.representation = backend::mono8;
        if (transform_ == Transform::wrong_storage) descriptor.representation.sample.storage_bits = 12;
        if (transform_ == Transform::wrong_significance) descriptor.representation.sample.significant_bits = 16;
        if (transform_ == Transform::wrong_order) descriptor.representation.sample.byte_order = backend::ByteOrder::big_endian;
        if (transform_ == Transform::wrong_width) ++descriptor.width;
        if (transform_ == Transform::wrong_height) descriptor.height = 0;
        if (transform_ == Transform::impossible_geometry) descriptor.width = descriptor.height = UINT32_MAX;
        if (transform_ == Transform::short_stride) --descriptor.row_stride_bytes;
        if (transform_ == Transform::overflow_stride) descriptor.row_stride_bytes = std::numeric_limits<std::size_t>::max();
        if (transform_ == Transform::wrong_stream_after_one && frame_number > 0) ++descriptor.stream_generation;
        if (transform_ == Transform::wrong_source) descriptor.source = backend::StreamId{1};
        if (transform_ == Transform::wrong_product) descriptor.product = backend::ImageProductId{1};
        if (transform_ == Transform::invalid_timestamp) descriptor.timestamp.valid = false;
        if (transform_ == Transform::reception_timestamp) descriptor.timestamp.event = backend::TimestampEvent::reception;
        if (transform_ == Transform::short_span)
            return backend::FrameLease(descriptor, lease->bytes().first(lease->bytes().size() - 1), lease);
        if (transform_ == Transform::wrong_generation) ++descriptor.configuration_generation;
        if (transform_ == Transform::wrong_clock) descriptor.timestamp.domain = backend::ClockDomain::device;
        if (transform_ == Transform::first_incomplete_bad_stream && frame_number == 0) {
            descriptor.status = backend::FrameStatus::incomplete;
            descriptor.stream_generation += 1000;
        }
        if (transform_ == Transform::clock_reset_after_one && frame_number > 0) {
            ++descriptor.timestamp.clock_generation;
        }
        if (transform_ == Transform::clock_regression_after_one && frame_number > 0) {
            descriptor.timestamp.value = 0ns;
        }
        return backend::FrameLease(descriptor, lease->bytes(), lease);
    }

private:
    std::unique_ptr<backend::IFrameStream> inner_;
    Transform transform_;
    std::uint64_t received_{0};
    std::shared_ptr<ReceivePlan> plan_;
    bool scripted_{false}, exit_armed_{false};
    std::thread::id worker_id_;
};

struct ConfigurationProbe {
    unsigned applies{0};
    mutable unsigned reads{0};
    std::vector<backend::CameraConfiguration> requests;
    std::optional<backend::Error> apply_error;
    std::atomic<bool> fail_readback{false}, invalid_readback{false};
    std::shared_ptr<WatchdogGate> applying;
};

class TransformDevice final : public backend::ICameraDevice {
public:
    TransformDevice(std::shared_ptr<backend::ICameraDevice> inner, Transform transform,
                    std::shared_ptr<ReceivePlan> plan = {}, std::shared_ptr<ConfigurationProbe> probe = {})
        : inner_(std::move(inner)), transform_(transform), plan_(std::move(plan)), probe_(std::move(probe)) {}
    backend::CameraCapabilities capabilities() const override { return inner_->capabilities(); }
    backend::Result<backend::CameraConfiguration> configuration() const override {
        if (probe_) ++probe_->reads;
        if (readback_failed_.load() || (probe_ && probe_->fail_readback)) {
            return backend::Error{backend::ErrorCode::io_error, "Injected configuration readback failure after apply"};
        }
        auto actual = inner_->configuration();
        if (actual && probe_ && probe_->invalid_readback) actual.value().width = 0;
        if (actual && mutated_ && transform_ == Transform::invalid_readback) actual.value().width = 0;
        return actual;
    }
    backend::Result<backend::CameraConfiguration> apply(const backend::CameraConfiguration& config) override {
        if (probe_) {
            if (probe_->applying) probe_->applying->enter_and_wait();
            ++probe_->applies;
            probe_->requests.push_back(config);
            if (probe_->apply_error) return *probe_->apply_error;
        }
        mutated_ = true;
        if (transform_ == Transform::partial_apply_failure) {
            auto partial = config;
            partial.width = 96;
            partial.height = 72;
            auto actual = inner_->apply(partial);
            if (!actual) return actual.error();
            return backend::Error{backend::ErrorCode::io_error, "Injected failure after changing ROI to 96x72"};
        }
        auto request = config;
        if (transform_ == Transform::readback_mismatch) request.width = 32;
        auto actual = inner_->apply(request);
        if (actual && transform_ == Transform::readback_failure_after_apply) {
            readback_failed_ = true;
        }
        return actual;
    }
    backend::Status close() override { return inner_->close(); }
    backend::Result<std::unique_ptr<backend::IFrameStream>> create_stream() override {
        auto created = inner_->create_stream();
        if (!created) return created.error();
        const bool scripted = plan_ && plan_->creations.fetch_add(1) == 0;
        std::unique_ptr<backend::IFrameStream> stream =
            std::make_unique<TransformStream>(std::move(created).value(), transform_, plan_, scripted);
        return stream;
    }

private:
    std::shared_ptr<backend::ICameraDevice> inner_;
    Transform transform_;
    std::atomic<bool> readback_failed_{false};
    std::shared_ptr<ReceivePlan> plan_;
    std::shared_ptr<ConfigurationProbe> probe_;
    bool mutated_{false};
};

class TransformBackend final : public backend::ICameraBackend {
public:
    explicit TransformBackend(Transform transform, std::shared_ptr<ReceivePlan> plan = {}, std::shared_ptr<ConfigurationProbe> probe = {},
                              backend::PixelRepresentation format = backend::mono8)
        : transform_(transform), plan_(std::move(plan)), probe_(std::move(probe)) {
        backend::SyntheticOptions options;
        options.representation = format;
        inner_ = backend::make_synthetic_backend(options);
    }
    std::string_view id() const noexcept override { return "decorated-synthetic"; }
    backend::Result<std::vector<backend::DeviceInfo>> enumerate() override { return inner_->enumerate(); }
    backend::Result<std::shared_ptr<backend::ICameraDevice>> open(std::string_view id) override {
        auto opened = inner_->open(id);
        if (!opened) return opened.error();
        std::shared_ptr<backend::ICameraDevice> device =
            std::make_shared<TransformDevice>(std::move(opened).value(), transform_, plan_, probe_);
        return device;
    }

private:
    std::shared_ptr<backend::ICameraBackend> inner_;
    Transform transform_;
    std::shared_ptr<ReceivePlan> plan_;
    std::shared_ptr<ConfigurationProbe> probe_;
};

std::shared_ptr<backend::ICameraBackend> mono12_backend(Transform transform = Transform::none) {
    return std::make_shared<TransformBackend>(transform, nullptr, nullptr, backend::mono12);
}

std::vector<std::byte> mono12_bytes(const Delivered& frame) {
    const auto* data = static_cast<const std::byte*>(frame.buffer->getImageAddress());
    const auto size = static_cast<std::size_t>(frame.header.getWidth()) * frame.header.getHeight() * 2;
    return {data, data + size};
}

void check_mono12(const Delivered& frame) {
    CHECK(frame.header.getBitsPerPixel() == 16 && frame.header.getNumBands() == 1);
    CHECK(frame.header.getFormat() == ir::PixelFormat::Mono);
    const auto bytes = mono12_bytes(frame);
    for (std::size_t y = 0; y < frame.header.getHeight(); ++y)
        for (std::size_t x = 0; x < frame.header.getWidth(); ++x) {
            const auto i = (y * frame.header.getWidth() + x) * 2;
            const auto value = std::to_integer<unsigned>(bytes[i]) | (std::to_integer<unsigned>(bytes[i + 1]) << 8);
            CHECK(value == ((17 * x + 31 * y + frame.header.getFrameID()) & 4095));
        }
}

void mono12_delivery_and_lifecycle() {
    for (const auto transform : {Transform::none, Transform::padding, Transform::padding_without_last}) {
        Fixture f(true, mono12_backend(transform));
        const auto cap = f.image->getCapabilities();
        CHECK(cap.getBitDepth() == 12 && cap.getRowPitch() == 128);
        CHECK(cap.getBufferSize() == 6144 && cap.getImageSize() == 6144);
        CHECK(cap.getFormat() == ir::PixelFormat::Mono && cap.getNumberOfBands() == 1);
        auto first_buffer = f.add_buffer(6144);
        auto second_buffer = f.add_buffer(6144);
        CHECK(f.image->enable() == ir::Return::Success);
        f.listener->wait_for(2);
        eventually([&] { return gige_mel::provider_statistics(f.manager).dropped_no_buffer > 0; });
        const auto first = f.listener->at(0), second = f.listener->at(1);
        check_mono12(first); check_mono12(second);
        const auto held = mono12_bytes(first);
        CHECK(held != mono12_bytes(second));
        CHECK(second_buffer->release() == ir::Return::Success);
        f.listener->wait_for(3);
        CHECK(mono12_bytes(first) == held);
        // Same bounded ModeCmd contract as Mono8, without changing format.
        ir::ModeCmd standby;
        standby.setState(mel::MFA_State::Standby); standby.setMode(ir::MFA_Mode::Unused);
        CHECK(*response(f.c2->send(standby)) == ir::MFA_Mode::Unused);
        CHECK(mono12_bytes(first) == held);
        CHECK(f.image->enable() == ir::Return::Fail); // held buffers still owned
        f.release_buffers();
        CHECK(f.image->enable() == ir::Return::Success);
        f.listener->wait_for(4);
        CHECK(f.image->disable() == ir::Return::Success);
        check_mono12(f.listener->at(3));
        f.release_buffers();
        CHECK(response(f.c2->send(camera_command(81, 32, 16)))->getCommandSuccess());
        CHECK(f.image->getCapabilities().getBufferSize() == 1024);
        CHECK(f.image->getCapabilities().getRowPitch() == 64);
        CHECK(f.image->enable() == ir::Return::Success);
        f.listener->wait_for(5);
        CHECK(f.image->disable() == ir::Return::Success);
        check_mono12(f.listener->at(4));
        const auto retained = mono12_bytes(f.listener->at(4));
        CHECK(f.control->detachChannel(f.image) == ir::Return::Success);
        f.control.reset(); f.manager.reset();
        CHECK(mono12_bytes(f.listener->at(4)) == retained);
        CHECK(f.listener->at(4).buffer->release() == ir::Return::Success);
        (void)first_buffer;
    }
}

void mono12_negative_controls() {
    for (const auto transform : {Transform::wrong_format, Transform::wrong_storage, Transform::wrong_significance,
             Transform::wrong_order, Transform::wrong_width, Transform::wrong_height, Transform::short_stride,
             Transform::overflow_stride, Transform::short_span, Transform::incomplete,
             Transform::wrong_generation, Transform::wrong_clock, Transform::invalid_timestamp,
             Transform::reception_timestamp, Transform::impossible_geometry,
             Transform::wrong_source, Transform::wrong_product}) {
        Fixture f(true, mono12_backend(transform));
        f.add_buffer(6144);
        std::fill(f.storage.front().begin(), f.storage.front().end(), std::byte{0x5a});
        const auto untouched = f.storage.front();
        CHECK(f.image->enable() == ir::Return::Success);
        eventually([&] { return gige_mel::provider_statistics(f.manager).rejected_frames >= 2; });
        CHECK(f.image->disable() == ir::Return::Success);
        CHECK(f.listener->count() == 0 && f.storage.front() == untouched);
    }
    for (const auto transform : {Transform::clock_reset_after_one, Transform::clock_regression_after_one,
                                 Transform::wrong_stream_after_one}) {
        Fixture f(true, mono12_backend(transform)); f.add_buffer(6144);
        CHECK(f.image->enable() == ir::Return::Success); f.listener->wait_for(1);
        const auto held = mono12_bytes(f.listener->at(0));
        eventually([&] { const auto s = gige_mel::provider_statistics(f.manager);
            return s.stream_failures > 0 || s.rejected_frames >= 2; });
        CHECK(f.image->disable() == ir::Return::Success);
        CHECK(f.listener->count() == 1 && mono12_bytes(f.listener->at(0)) == held);
    }
    {
        Fixture f(true, mono12_backend());
        auto short_buffer = f.add_buffer(6143, false);
        CHECK(f.image->registerBuffer(short_buffer) == ir::Return::BadPointer);
        const auto unchanged = f.storage.front();
        CHECK(f.image->enable() == ir::Return::Fail);
        CHECK(f.storage.front() == unchanged && f.listener->count() == 0);
    }
    {
        Fixture f(true, mono12_backend()); f.add_buffer(6144);
        f.listener->throw_after_record = true;
        CHECK(f.image->enable() == ir::Return::Success); f.listener->wait_for(1);
        eventually([&] { return gige_mel::provider_statistics(f.manager).callback_failures == 1; });
        CHECK(f.image->disable() == ir::Return::Success);
        const auto held = mono12_bytes(f.listener->at(0));
        CHECK(f.control->detachChannel(f.image) == ir::Return::Success);
        f.control.reset(); f.manager.reset();
        CHECK(mono12_bytes(f.listener->at(0)) == held);
        CHECK(f.buffers.front()->release() == ir::Return::Success);
    }
}

void unexpected_stop_is_a_fault_and_explicit_disable_recovers() {
    auto plan = std::make_shared<ReceivePlan>();
    Fixture fixture(true, std::make_shared<TransformBackend>(Transform::none, plan));
    std::vector<ir::CommandStatus> statuses;
    CHECK(fixture.c2->registerMetadataCallback(StatusCallback{[&](auto&, auto* status) { statuses.push_back(*status); }}) == ir::Return::Success);
    fixture.add_buffer();
    CHECK(fixture.image->enable() == ir::Return::Success);
    plan->wait_for(&ReceivePlan::entered);
    plan->open();
    plan->wait_for_exit();
    CHECK(fixture.listener->count() == 0);
    CHECK(gige_mel::provider_statistics(fixture.manager).stream_failures == 1);
    CHECK(gige_mel::provider_statistics(fixture.manager).last_error == plan->terminal.message);
    for (int attempt = 0; attempt < 3; ++attempt) CHECK(fixture.image->enable() == ir::Return::Fail);
    CHECK(plan->creations == 1);
    CHECK(plan->starts == 1);
    expect_error(fixture.image->send(camera_command()), mel::ErrorCode::InvalidState);
    expect_error(fixture.c2->send(camera_command()), mel::ErrorCode::InvalidState);
    expect_error(fixture.c2->send(config_command()), mel::ErrorCode::InvalidState);
    CHECK(statuses.size() == 2);
    check_status(statuses.back(), 18, ir::CannotComply::StateOrSettings);

    CHECK(fixture.image->disable() == ir::Return::Success);
    CHECK(response(fixture.c2->send(camera_command(801, 32, 24)))->getCommandSuccess());
    CHECK(fixture.image->enable() == ir::Return::Success);
    fixture.listener->wait_for(1);
    CHECK(fixture.image->disable() == ir::Return::Success);
    CHECK(plan->creations == 2);
    CHECK(plan->starts == 2);
    const auto delivered = fixture.listener->at(0);
    CHECK(delivered.header.getWidth() == 32);
    CHECK(delivered.header.getHeight() == 24);
    check_pattern(delivered);
    const auto stats = gige_mel::provider_statistics(fixture.manager);
    CHECK(stats.stream_failures == 1);
    CHECK(stats.last_error == plan->terminal.message);
    CHECK(stats.callback_failures == 0);
}

void requested_cancellation_precedes_stopped_result() {
    auto plan = std::make_shared<ReceivePlan>();
    Fixture fixture(true, std::make_shared<TransformBackend>(Transform::none, plan));
    fixture.add_buffer();
    CHECK(fixture.image->enable() == ir::Return::Success);
    plan->wait_for(&ReceivePlan::entered);
    auto disabled = std::async(std::launch::async, [image = fixture.image] { return image->disable(); });
    // stop_locked publishes cancellation before calling request_stop. Only now
    // let receive return stopped, establishing the requested-shutdown ordering.
    plan->wait_for(&ReceivePlan::stop_requested);
    plan->open();
    CHECK(disabled.wait_for(750ms) == std::future_status::ready);
    CHECK(disabled.get() == ir::Return::Success);
    plan->wait_for_exit();
    const auto stats = gige_mel::provider_statistics(fixture.manager);
    CHECK(stats.stream_failures == 0);
    CHECK(stats.last_error.empty());
    CHECK(fixture.listener->count() == 0);
}

void transient_receive_timeouts_allow_delivery() {
    auto plan = std::make_shared<ReceivePlan>();
    plan->inject_terminal = false;
    plan->timeouts_before_frame = 3;
    Fixture fixture(true, std::make_shared<TransformBackend>(Transform::none, plan));
    fixture.add_buffer();
    CHECK(fixture.image->enable() == ir::Return::Success);
    fixture.listener->wait_for(1);
    CHECK(fixture.image->enable() == ir::Return::Success);
    CHECK(fixture.image->disable() == ir::Return::Success);
    plan->wait_for_exit();
    CHECK(plan->timeouts == 3);
    CHECK(plan->creations == 1);
    CHECK(plan->starts == 1);
    check_pattern(fixture.listener->at(0));
    const auto stats = gige_mel::provider_statistics(fixture.manager);
    CHECK(stats.stream_failures == 0);
    CHECK(stats.last_error.empty());
    CHECK(stats.callback_failures == 0);
}

void unexpected_stop_preserves_retained_buffer() {
    auto plan = std::make_shared<ReceivePlan>();
    plan->frames_before_error = 1;
    Fixture fixture(true, std::make_shared<TransformBackend>(Transform::none, plan));
    auto buffer = fixture.add_buffer();
    CHECK(fixture.image->enable() == ir::Return::Success);
    fixture.listener->wait_for(1);
    plan->wait_for(&ReceivePlan::entered);
    const auto delivered = fixture.listener->at(0);
    CHECK(delivered.buffer == buffer);
    check_pattern(delivered);
    const auto bytes = copy_image(delivered);
    plan->open();
    plan->wait_for_exit();
    CHECK(gige_mel::provider_statistics(fixture.manager).stream_failures == 1);
    CHECK(copy_image(delivered) == bytes);
    CHECK(fixture.image->enable() == ir::Return::Fail);
    CHECK(fixture.image->disable() == ir::Return::Success);
    CHECK(copy_image(delivered) == bytes);
    CHECK(fixture.image->unregisterBuffer(buffer) == ir::Return::Fail);
    CHECK(fixture.image->enable() == ir::Return::Fail);
    CHECK(plan->creations == 1);
    CHECK(plan->starts == 1);
    CHECK(copy_image(delivered) == bytes);
    CHECK(buffer->release() == ir::Return::Success);
    CHECK(fixture.image->enable() == ir::Return::Success);
    fixture.listener->wait_for(2);
    CHECK(fixture.image->disable() == ir::Return::Success);
    CHECK(plan->creations == 2);
    CHECK(plan->starts == 2);
    check_pattern(fixture.listener->at(1));
    const auto stats = gige_mel::provider_statistics(fixture.manager);
    CHECK(stats.stream_failures == 1);
    CHECK(stats.last_error == plan->terminal.message);
    CHECK(stats.callback_failures == 0);
}

void terminal_receive_diagnostics_and_existing_errors() {
    for (const auto code : {backend::ErrorCode::stopped, backend::ErrorCode::io_error}) {
        auto plan = std::make_shared<ReceivePlan>();
        plan->terminal = {code, code == backend::ErrorCode::stopped ? "" : "Injected receive I/O failure"};
        Fixture fixture(true, std::make_shared<TransformBackend>(Transform::none, plan));
        fixture.add_buffer();
        CHECK(fixture.image->enable() == ir::Return::Success);
        plan->wait_for(&ReceivePlan::entered);
        plan->open();
        plan->wait_for_exit();
        const auto stats = gige_mel::provider_statistics(fixture.manager);
        CHECK(stats.stream_failures == 1);
        CHECK(!stats.last_error.empty());
        if (!plan->terminal.message.empty()) CHECK(stats.last_error == plan->terminal.message);
        CHECK(fixture.image->enable() == ir::Return::Fail);
        CHECK(plan->creations == 1);
        CHECK(plan->starts == 1);
        CHECK(fixture.image->disable() == ir::Return::Success);
        CHECK(gige_mel::provider_statistics(fixture.manager).stream_failures == 1);
        CHECK(gige_mel::provider_statistics(fixture.manager).last_error == stats.last_error);
    }
}

void alternate_backend_padded_rows_are_repacked() {
    Fixture fixture(true, std::make_shared<TransformBackend>(Transform::padding));
    auto buffer = fixture.add_buffer();
    CHECK(fixture.image->enable() == ir::Return::Success);
    fixture.listener->wait_for(1);
    CHECK(fixture.image->disable() == ir::Return::Success);
    const auto delivered = fixture.listener->at(0);
    CHECK(delivered.buffer == buffer);
    CHECK(delivered.buffer->getImageAddress() == fixture.storage.front().data());
    CHECK(fixture.image->getCapabilities().getRowPitch() == 64);
    check_pattern(delivered);
    CHECK(gige_mel::provider_statistics(fixture.manager).rejected_frames == 0);
}

void incomplete_and_mismatched_frames_are_never_published() {
    for (const auto transform : {Transform::incomplete, Transform::wrong_generation, Transform::wrong_clock}) {
        Fixture fixture(true, std::make_shared<TransformBackend>(transform));
        fixture.add_buffer();
        CHECK(fixture.image->enable() == ir::Return::Success);
        eventually([&] { return gige_mel::provider_statistics(fixture.manager).rejected_frames >= 2; });
        CHECK(fixture.image->disable() == ir::Return::Success);
        const auto stats = gige_mel::provider_statistics(fixture.manager);
        CHECK(stats.delivered_frames == 0 && stats.rejected_frames >= 2);
        CHECK(fixture.listener->count() == 0);
        CHECK(fixture.buffers.front()->release() == ir::Return::Fail);
    }
}

void rejected_first_frame_does_not_poison_generation() {
    Fixture fixture(true, std::make_shared<TransformBackend>(Transform::first_incomplete_bad_stream));
    fixture.add_buffer();
    CHECK(fixture.image->enable() == ir::Return::Success);
    fixture.listener->wait_for(1);
    CHECK(fixture.image->disable() == ir::Return::Success);
    CHECK(fixture.listener->at(0).header.getFrameID() == 2);
    CHECK(gige_mel::provider_statistics(fixture.manager).rejected_frames == 1);
    check_pattern(fixture.listener->at(0));
}

void clock_reset_or_regression_stops_publication() {
    for (const auto transform : {Transform::clock_reset_after_one, Transform::clock_regression_after_one}) {
        Fixture fixture(true, std::make_shared<TransformBackend>(transform));
        fixture.add_buffer();
        fixture.listener->auto_release = true;
        CHECK(fixture.image->enable() == ir::Return::Success);
        fixture.listener->wait_for(1);
        eventually([&] { return gige_mel::provider_statistics(fixture.manager).stream_failures == 1; });
        CHECK(fixture.image->disable() == ir::Return::Success);
        const auto statistics = gige_mel::provider_statistics(fixture.manager);
        CHECK(statistics.delivered_frames == 1);
        CHECK(fixture.listener->count() == 1);
        CHECK(!statistics.last_error.empty());
    }
}

void partial_apply_failure_uses_actual_readback() {
    Fixture fixture(false, std::make_shared<TransformBackend>(Transform::partial_apply_failure));
    CHECK(fixture.control->init() == ir::Return::Success);
    fixture.attach();
    CHECK(fixture.image->getCapabilities().getWidth() == 64);
    // The backend changes the camera to 96x72, then reports an I/O failure
    // instead of satisfying this requested 128x96 configuration.
    expect_error(fixture.c2->send(camera_command(701, 128, 96)),
                 mel::ErrorCode::InsufficientRemoteResources);
    const auto actual = fixture.image->getCapabilities();
    CHECK(actual.getWidth() == 96 && actual.getHeight() == 72);
    CHECK(actual.getBufferSize() == 96 * 72 && actual.getRowPitch() == 96);
    CHECK(fixture.c2->getCapabilities().getWidth() == 96);
    fixture.add_buffer(96 * 72);
    CHECK(fixture.image->enable() == ir::Return::Success);
    fixture.listener->wait_for(1);
    CHECK(fixture.image->disable() == ir::Return::Success);
    const auto delivered = fixture.listener->at(0);
    CHECK(delivered.header.getWidth() == 96 && delivered.header.getHeight() == 72);
    check_pattern(delivered);
}

void failed_readback_blocks_enable_even_with_sufficient_buffers() {
    Fixture fixture(false, std::make_shared<TransformBackend>(Transform::readback_failure_after_apply));
    CHECK(fixture.control->init() == ir::Return::Success);
    fixture.attach();
    // Allocate enough for the requested geometry so capacity cannot explain the
    // enable failure. The device changes, but its actual state cannot be read.
    fixture.add_buffer(128 * 96);
    expect_error(fixture.image->send(camera_command(702, 128, 96)),
                 mel::ErrorCode::InsufficientRemoteResources);
    CHECK(fixture.image->getCapabilities().getWidth() == 64); // Last known state, not desired state.
    CHECK(fixture.image->enable() == ir::Return::Fail);
    CHECK(fixture.listener->count() == 0);
    const auto statistics = gige_mel::provider_statistics(fixture.manager);
    CHECK(statistics.delivered_frames == 0);
    CHECK(!statistics.last_error.empty());
    CHECK(fixture.buffers.front()->release() == ir::Return::Fail);
}

void config_schema_and_no_apply_on_rejection() {
    auto probe = std::make_shared<ConfigurationProbe>();
    auto plan = std::make_shared<ReceivePlan>();
    plan->inject_terminal = false;
    Fixture fixture(true, std::make_shared<TransformBackend>(Transform::none, plan, probe));
    std::vector<ir::CommandStatus> statuses;
    CHECK(fixture.c2->registerMetadataCallback(StatusCallback{[&](auto&, auto* status) { statuses.push_back(*status); }}) == ir::Return::Success);
    CHECK(*response(fixture.c2->send(config_command())) == ir::Return::Success);
    const std::string reordered = " \t\r\n" R"({"exposure_ns":1000000,"frame_rate_hz":120,"offset_y":0,"offset_x":0,"height":48,"width":64,"version":1,"schema":"gige-mel.camera-config"})" "\n ";
    CHECK(*response(fixture.c2->send(config_command(19, reordered))) == ir::Return::Success);
    CHECK(*response(fixture.c2->send(config_command(20, replace_once(config_payload, "width", R"(\u0077idth)")))) == ir::Return::Success);
    const auto applies = probe->applies;
    const auto reads = probe->reads;
    fixture.add_buffer();
    CHECK(fixture.image->enable() == ir::Return::Success);
    fixture.listener->wait_for(1);
    CHECK(fixture.image->disable() == ir::Return::Success);
    fixture.release_buffers();
    const auto generation = plan->last_generation.load();
    std::vector<std::string> invalid{
        "", "[]", "null", "64", "{}", "{", config_payload + "x", config_payload + " {}",
        replace_once(config_payload, R"("width":64,)", ""),
        replace_once(config_payload, "width", "unknown"),
        replace_once(config_payload, "{", R"({"width":64,)"),
        replace_once(config_payload, "{", R"({"\u0077idth":64,)"),
        replace_once(config_payload, "}", ",}"),
        replace_once(config_payload, "{", "{/* comment */"),
        replace_once(config_payload, "{", "{// comment\n"),
        replace_once(config_payload, R"("width":64)", R"("width":{})"),
        replace_once(config_payload, R"("width":64)", R"("width":[])"),
        replace_once(config_payload, "gige-mel.camera-config", R"(\uD800)"),
        replace_once(config_payload, "gige-mel.camera-config", std::string(1, static_cast<char>(0xff))),
        replace_once(config_payload, "width", R"(\x77idth)"),
        config_payload + std::string(1, '\0'),
        std::string(4097, ' '),
    };
    for (const auto& member : {"schema", "version", "width", "height", "offset_x", "offset_y", "frame_rate_hz", "exposure_ns"}) {
        const std::string key = std::string{"\""} + member + "\":";
        const auto begin = config_payload.find(key);
        const auto end = config_payload.find_first_of(",}", begin);
        auto missing = config_payload;
        if (config_payload[end] == ',') missing.erase(begin, end - begin + 1);
        else missing.erase(begin - 1, end - begin + 1);
        invalid.push_back(std::move(missing));
    }
    for (const auto& member : {"width", "height", "offset_x", "offset_y", "frame_rate_hz", "exposure_ns", "version"}) {
        const std::string key = std::string{"\""} + member + "\":";
        const auto begin = config_payload.find(key) + key.size();
        const auto end = config_payload.find_first_of(",}", begin);
        for (const auto& token : {"-1", "1.0", "1e0", "\"1\"", "true", "false", "null", "18446744073709551616", "1e999"}) {
            auto payload = config_payload;
            payload.replace(begin, end - begin, token);
            // Negative integer versions are well-formed but unsupported.
            if (std::string_view(member) == "version" && std::string_view(token) == "-1") continue;
            invalid.push_back(std::move(payload));
        }
        if (std::string_view(member) != "version") {
            auto payload = config_payload;
            payload.replace(begin, end - begin, std::string_view(member) == "exposure_ns" ? "9223372036854775808" : "4294967296");
            invalid.push_back(std::move(payload));
        }
    }
    for (const auto& member : {"width", "height", "frame_rate_hz", "exposure_ns"}) {
        const std::string key = std::string{"\""} + member + "\":";
        const auto begin = config_payload.find(key) + key.size();
        auto payload = config_payload;
        payload.replace(begin, config_payload.find_first_of(",}", begin) - begin, "0");
        invalid.push_back(std::move(payload));
    }
    invalid.push_back(replace_once(config_payload, R"("schema":"gige-mel.camera-config")", R"("schema":1)"));
    for (const auto& payload : invalid) {
        const auto count = statuses.size();
        expect_error(fixture.c2->send(config_command(0xffffffffU, payload)), mel::ErrorCode::InvalidParameters);
        CHECK(statuses.size() == count + 1);
        check_status(statuses.back(), 0xffffffffU, ir::CannotComply::InvalidInputParameter);
    }
    for (const auto& payload : {
        replace_once(config_payload, "gige-mel.camera-config", "other-schema"),
        replace_once(config_payload, R"("version":1)", R"("version":2)"),
        replace_once(config_payload, R"("version":1)", R"("version":-1)")}) {
        expect_error(fixture.c2->send(config_command(0, payload)), mel::ErrorCode::Unsupported);
        check_status(statuses.back(), 0, ir::CannotComply::CapabilityUnavailable);
    }
    CHECK(probe->applies == applies && probe->reads == reads);
    CHECK(fixture.image->getCapabilities().getWidth() == 64);
    CHECK(fixture.image->enable() == ir::Return::Success);
    fixture.listener->wait_for(2);
    CHECK(fixture.image->disable() == ir::Return::Success);
    CHECK(plan->last_generation == generation);
    fixture.release_buffers();
    auto boundary = config_payload + std::string(4096 - config_payload.size(), ' ');
    CHECK(*response(fixture.c2->send(config_command(21, boundary))) == ir::Return::Success);
    boundary += ' ';
    expect_error(fixture.c2->send(config_command(22, boundary)), mel::ErrorCode::InvalidParameters);
    CHECK(probe->applies == applies + 1);
    // Representation maxima reach the backend (rather than being rejected by
    // synthetic-only parser limits); the camera cannot satisfy these values.
    const auto before_maxima = probe->applies;
    for (const auto& payload : {
        replace_once(config_payload, R"("frame_rate_hz":120)", R"("frame_rate_hz":4294967295)"),
        replace_once(config_payload, R"("exposure_ns":1000000)", R"("exposure_ns":9223372036854775807)")}) {
        CHECK(*response(fixture.c2->send(config_command(23, payload))) == ir::Return::Fail);
        check_status(statuses.back(), 23, ir::CannotComply::InvalidInputParameter);
    }
    CHECK(probe->applies == before_maxima + 2);
}

void config_transaction_status_and_ordering() {
    auto probe = std::make_shared<ConfigurationProbe>();
    Fixture fixture(true, std::make_shared<TransformBackend>(Transform::none, nullptr, probe));
    CHECK(*response(fixture.c2->send(config_command())) == ir::Return::Success); // No status callback needed.
    CHECK(fixture.c2->getCapabilities().getChannelMetadataCapabilities().contains(ir::ChannelMetadataCapabilityType::CommandStatus));
    const auto& caps = fixture.control->getCapabilities();
    CHECK(std::any_of(caps.begin(), caps.end(), [](const auto& cap) {
        return cap.getChannelTypes().front() == ir::ChannelType::CommandAndControl &&
            cap.getChannelMetadataCapabilities().contains(ir::ChannelMetadataCapabilityType::CommandStatus);
    }));
    CHECK(fixture.c2->registerMetadataCallback(StatusCallback{}) == ir::Return::BadPointer);
    std::vector<ir::CommandStatus> statuses;
    std::vector<std::string> order;
    StatusCallback callback = [&](auto&, auto* status) { statuses.push_back(*status); order.push_back("status"); };
    CHECK(fixture.c2->registerMetadataCallback(callback) == ir::Return::Success);
    CHECK(fixture.c2->registerMetadataCallback(callback) == ir::Return::Fail);
    CHECK(fixture.image->registerMetadataCallback(ImageReplyCallback{[&](auto&, auto*) { order.push_back("image"); }}) == ir::Return::Success);
    auto payload = replace_once(replace_once(config_payload, R"("width":64)", R"("width":40)"), R"("height":48)", R"("height":24)");
    CHECK(*response(fixture.c2->send(config_command(51, payload))) == ir::Return::Success);
    CHECK(order == std::vector<std::string>{"status"});
    check_status(statuses.back(), 51);
    const auto requested = probe->requests.back();
    CHECK(response(fixture.c2->send(camera_command(52, 40, 24)))->getCommandSuccess());
    CHECK(probe->requests.back() == requested);
    CHECK((order == std::vector<std::string>{"status", "image", "status"}));
    check_status(statuses.back(), 52);
    CHECK(response(fixture.image->send(camera_command(53, 40, 24)))->getCommandSuccess());
    CHECK(statuses.size() == 2 && order.back() == "image");
    fixture.add_buffer(40 * 24);
    CHECK(fixture.image->enable() == ir::Return::Success);
    fixture.listener->wait_for(1);
    const auto applies = probe->applies;
    expect_error(fixture.c2->send(config_command(54)), mel::ErrorCode::InvalidState);
    check_status(statuses.back(), 54, ir::CannotComply::StateOrSettings);
    expect_error(fixture.c2->send(camera_command(55)), mel::ErrorCode::InvalidState);
    check_status(statuses.back(), 55, ir::CannotComply::StateOrSettings);
    CHECK(probe->applies == applies);
    CHECK(fixture.image->disable() == ir::Return::Success);
    const auto frame = fixture.listener->at(0);
    CHECK(frame.header.getWidth() == 40 && frame.header.getHeight() == 24);
    check_pattern(frame);
    const auto bytes = copy_image(frame);
    CHECK(*response(fixture.c2->send(config_command(56))) == ir::Return::Success);
    CHECK(copy_image(frame) == bytes);
    CHECK(fixture.image->enable() == ir::Return::Fail); // Outstanding, then undersized.
    fixture.release_buffers();
    CHECK(fixture.image->enable() == ir::Return::Fail);
    CHECK(*response(fixture.c2->send(config_command(57, replace_once(config_payload, R"("width":64)", R"("width":641)")))) == ir::Return::Fail);
    check_status(statuses.back(), 57, ir::CannotComply::InvalidInputParameter);
    CHECK(!response(fixture.c2->send(camera_command(58, 641)))->getCommandSuccess());
    check_status(statuses.back(), 58, ir::CannotComply::InvalidInputParameter);
    CHECK(statuses.size() == 7);
    expect_error(fixture.c2->send(ir::BIT_Command{}), mel::ErrorCode::InvalidParameters);
    CHECK(statuses.size() == 8);
    check_status(statuses.back(), 0, ir::CannotComply::InvalidInputParameter);
}

void config_failure_readback_and_error_mapping() {
    struct Mapping { backend::ErrorCode backend; mel::ErrorCode mel; ir::CannotComply reason; bool ordinary; };
    const std::vector<Mapping> mappings{
        {backend::ErrorCode::invalid_argument, mel::ErrorCode::InvalidParameters, ir::CannotComply::InvalidInputParameter, true},
        {backend::ErrorCode::unsupported, mel::ErrorCode::Unsupported, ir::CannotComply::CapabilityUnavailable, true},
        {backend::ErrorCode::invalid_state, mel::ErrorCode::InvalidState, ir::CannotComply::StateOrSettings, false},
        {backend::ErrorCode::busy, mel::ErrorCode::InvalidState, ir::CannotComply::StateOrSettings, false},
        {backend::ErrorCode::stopped, mel::ErrorCode::InvalidState, ir::CannotComply::StateOrSettings, false},
        {backend::ErrorCode::timeout, mel::ErrorCode::InvalidState, ir::CannotComply::StateOrSettings, false},
        {backend::ErrorCode::not_found, mel::ErrorCode::InvalidId, ir::CannotComply::UnknownID, false},
        {backend::ErrorCode::resource_exhausted, mel::ErrorCode::InsufficientLocalResources, ir::CannotComply::InsufficientResources, false},
        {backend::ErrorCode::disconnected, mel::ErrorCode::InsufficientRemoteResources, ir::CannotComply::SubsystemUnavailable, false},
        {backend::ErrorCode::io_error, mel::ErrorCode::InsufficientRemoteResources, ir::CannotComply::SubsystemFault, false},
    };
    for (const auto& mapping : mappings) {
        auto probe = std::make_shared<ConfigurationProbe>();
        Fixture fixture(true, std::make_shared<TransformBackend>(Transform::none, nullptr, probe));
        probe->apply_error = backend::Error{mapping.backend, "specific transaction failure"};
        std::vector<ir::CommandStatus> statuses;
        unsigned replies = 0;
        CHECK(fixture.c2->registerMetadataCallback(StatusCallback{[&](auto&, auto* s) { statuses.push_back(*s); }}) == ir::Return::Success);
        CHECK(fixture.image->registerMetadataCallback(ImageReplyCallback{[&](auto&, auto*) { ++replies; }}) == ir::Return::Success);
        const auto reads = probe->reads;
        if (mapping.ordinary) {
            CHECK(*response(fixture.c2->send(config_command(61))) == ir::Return::Fail);
            CHECK(!response(fixture.c2->send(camera_command(62)))->getCommandSuccess());
        } else {
            expect_error(fixture.c2->send(config_command(61)), mapping.mel);
            expect_error(fixture.c2->send(camera_command(62)), mapping.mel);
        }
        CHECK(probe->reads == reads + 2);
        CHECK(replies == (mapping.ordinary ? 1U : 0U));
        CHECK(statuses.size() == 2);
        check_status(statuses[0], 61, mapping.reason);
        check_status(statuses[1], 62, mapping.reason);
        CHECK(statuses[0].getReasonDescription() == "specific transaction failure");
    }
    for (auto transform : {Transform::partial_apply_failure, Transform::readback_failure_after_apply,
                           Transform::readback_mismatch, Transform::invalid_readback}) {
        auto probe = std::make_shared<ConfigurationProbe>();
        auto plan = std::make_shared<ReceivePlan>();
        plan->inject_terminal = false;
        Fixture fixture(false, std::make_shared<TransformBackend>(transform, plan, probe));
        CHECK(fixture.control->init() == ir::Return::Success);
        fixture.attach();
        fixture.add_buffer(128 * 96);
        std::vector<ir::CommandStatus> statuses;
        CHECK(fixture.c2->registerMetadataCallback(StatusCallback{[&](auto&, auto* s) { statuses.push_back(*s); }}) == ir::Return::Success);
        if (transform == Transform::partial_apply_failure || transform == Transform::readback_failure_after_apply)
            expect_error(fixture.c2->send(config_command(71)), mel::ErrorCode::InsufficientRemoteResources);
        else CHECK(*response(fixture.c2->send(config_command(71))) == ir::Return::Fail);
        CHECK(statuses.size() == 1);
        check_status(statuses[0], 71, transform == Transform::readback_mismatch || transform == Transform::invalid_readback
            ? ir::CannotComply::Other : ir::CannotComply::SubsystemFault);
        CHECK(probe->applies == 1 && probe->reads == 2);
        if (transform == Transform::readback_failure_after_apply || transform == Transform::invalid_readback) {
            CHECK(fixture.image->enable() == ir::Return::Fail);
        } else {
            CHECK(fixture.image->getCapabilities().getWidth() == (transform == Transform::partial_apply_failure ? 96U : 32U));
            CHECK(fixture.image->enable() == ir::Return::Success);
            fixture.listener->wait_for(1);
            CHECK(fixture.image->disable() == ir::Return::Success);
            CHECK(plan->last_generation == 2);
            check_pattern(fixture.listener->at(0));
        }
    }
}

void status_reentry_throw_and_detach() {
    auto probe = std::make_shared<ConfigurationProbe>();
    auto other_probe = std::make_shared<ConfigurationProbe>();
    Fixture fixture(true, std::make_shared<TransformBackend>(Transform::none, nullptr, probe));
    Fixture other(true, std::make_shared<TransformBackend>(Transform::none, nullptr, other_probe));
    unsigned calls = 0, completed = 0, other_calls = 0;
    CHECK(other.c2->registerMetadataCallback(StatusCallback{[&](auto&, auto*) { ++other_calls; }}) == ir::Return::Success);
    CHECK(fixture.c2->registerMetadataCallback(StatusCallback{[&](auto&, auto*) {
        ++calls;
        expect_error(fixture.c2->send(config_command(80, "not JSON")), mel::ErrorCode::InvalidState);
        expect_error(other.c2->send(config_command()), mel::ErrorCode::InvalidState);
        expect_error(fixture.c2->send(camera_command()), mel::ErrorCode::InvalidState);
        expect_error(other.c2->send(camera_command()), mel::ErrorCode::InvalidState);
        CHECK(other.c2->registerMetadataCallback(StatusCallback{[](auto&, auto*) {}}) == ir::Return::Fail);
        CHECK(fixture.c2->registerMetadataCallback(StatusCallback{[](auto&, auto*) {}}) == ir::Return::Fail);
        ++completed;
        throw std::runtime_error("status consumer failed");
    }}) == ir::Return::Success);
    const auto before = probe->applies;
    const auto other_before = other_probe->applies;
    CHECK(*response(fixture.c2->send(config_command())) == ir::Return::Success);
    CHECK(response(fixture.c2->send(camera_command()))->getCommandSuccess());
    CHECK(calls == 2 && completed == 2 && other_calls == 0);
    CHECK(probe->applies == before + 2 && other_probe->applies == other_before);
    CHECK(gige_mel::provider_statistics(fixture.manager).callback_failures == 2);
    CHECK(*response(other.c2->send(config_command())) == ir::Return::Success);
    CHECK(other_calls == 1);
    CHECK(fixture.control->detachChannel(fixture.c2) == ir::Return::Success);
    expect_error(fixture.c2->send(config_command()), mel::ErrorCode::InvalidState);
    expect_error(fixture.c2->send(camera_command()), mel::ErrorCode::InvalidState);
    CHECK(fixture.c2->registerMetadataCallback(StatusCallback{[](auto&, auto*) {}}) == ir::Return::Fail);
    CHECK(calls == 2 && probe->applies == before + 2);

    Fixture gated;
    CallbackGate gate;
    std::atomic<unsigned> drained{0};
    CHECK(gated.c2->registerMetadataCallback(StatusCallback{[&](auto&, auto*) {
        gate.enter_and_wait();
        ++drained;
    }}) == ir::Return::Success);
    auto sent = std::async(std::launch::async, [&] { return response(gated.c2->send(config_command())); });
    gate.wait_for_entry();
    auto detached = std::async(std::launch::async, [&] { return gated.control->detachChannel(gated.c2); });
    eventually([&] { return !gated.c2->sendKeepAliveRep().get(); });
    const bool waited = detached.wait_for(20ms) == std::future_status::timeout;
    gate.open();
    CHECK(sent.wait_for(750ms) == std::future_status::ready);
    CHECK(*sent.get() == ir::Return::Success);
    CHECK(detached.wait_for(750ms) == std::future_status::ready);
    CHECK(detached.get() == ir::Return::Success);
    CHECK(waited && drained == 1);
}

void status_suppression_and_lifetime_pins() {
    Fixture fixture;
    CallbackGate gate;
    unsigned statuses = 0, image_completed = 0;
    CHECK(fixture.c2->registerMetadataCallback(StatusCallback{[&](auto&, auto*) { ++statuses; }}) == ir::Return::Success);
    CHECK(fixture.image->registerMetadataCallback(ImageReplyCallback{[&](auto&, auto*) {
        gate.enter_and_wait();
        // No mutation/status recursion from an Image response callback either.
        expect_error(fixture.c2->send(config_command()), mel::ErrorCode::InvalidState);
        ++image_completed;
    }}) == ir::Return::Success);
    auto sent = std::async(std::launch::async, [&] { return response(fixture.c2->send(camera_command())); });
    gate.wait_for_entry();
    // The Image callback has been admitted, but the C2 status has not. Detach
    // must not wait for a prematurely reserved status admission.
    auto detached = std::async(std::launch::async, [&] { return fixture.control->detachChannel(fixture.c2); });
    const bool ready = detached.wait_for(100ms) == std::future_status::ready;
    gate.open();
    CHECK(sent.wait_for(750ms) == std::future_status::ready);
    CHECK(sent.get()->getCommandSuccess());
    CHECK(detached.wait_for(750ms) == std::future_status::ready);
    CHECK(detached.get() == ir::Return::Success);
    CHECK(ready && statuses == 0 && image_completed == 1);

    Fixture pinned;
    unsigned pinned_completed = 0;
    std::weak_ptr<ir::Control> weak_control = pinned.control;
    std::weak_ptr<ir::C2Channel> weak_channel = pinned.c2;
    CHECK(pinned.c2->registerMetadataCallback(StatusCallback{[&](auto& channel, auto*) {
        pinned.control.reset();
        pinned.c2.reset();
        CHECK(!weak_control.expired() && !weak_channel.expired());
        CHECK(*response(channel.sendKeepAliveRep()) == ir::Return::Success);
        ++pinned_completed;
    }}) == ir::Return::Success);
    auto* raw_channel = pinned.c2.get();
    CHECK(*response(raw_channel->send(config_command())) == ir::Return::Success);
    CHECK(pinned_completed == 1 && weak_control.expired() && weak_channel.expired());
    expect_error(pinned.image->send(camera_command()), mel::ErrorCode::InvalidState);
}

#include "provider_health_tests.inc"
#include "provider_bit_tests.inc"
#include "provider_subsystem_tests.inc"
#include "provider_required_metadata_tests.inc"
#include "provider_bad_pixel_tests.inc"

ir::ModeCmd standby_command(std::uint32_t id = 42) {
    ir::ModeCmd command;
    command.setCommandID(id);
    command.setState(mel::MFA_State::Standby);
    command.setMode(ir::MFA_Mode::Unused);
    return command;
}

void mode_acknowledgement_no_io() {
    // Collectors outlive Control teardown on assertion/unwind paths as well.
    std::vector<ir::CommandStatus> statuses;
    HealthReports before, after;
    mel::BIT_Status bit_before;
    BitReports bit_after;
    auto counted = std::make_shared<CountingBackend>();
    Fixture f(true, counted);
    f.add_buffer();
    // Preserve an actual diagnostic history and an actual completed BIT.
    CHECK(!response(f.c2->send(camera_command(8, 0)))->getCommandSuccess());
    CHECK(*response(f.c2->send(ir::BIT_Command{9, {1}, {}, {}})) == ir::Return::Success);
    CHECK(f.c2->registerMetadataCallback(StatusCallback{[&](auto&, auto* s) { statuses.push_back(*s); }}) == ir::Return::Success);
    auto health = attach_health(f);
    before.register_both(health);
    CHECK(health->enable() == ir::Return::Success);
    before.wait([&] { return !before.details.empty(); });
    CHECK(health->disable() == ir::Return::Success);
    CHECK(f.control->detachChannel(health) == ir::Return::Success);
    const auto calls = counted->calls->load();
    const auto history = gige_mel::provider_statistics(f.manager).last_error;
    CHECK(f.c2->registerMetadataCallback(BitCallback{[&](auto&, auto* s) { bit_before = *s; }}) == ir::Return::Success);
    for (const auto id : {0U, 42U, std::numeric_limits<std::uint32_t>::max(), 42U}) {
        CHECK(*response(f.c2->send(standby_command(id))) == ir::MFA_Mode::Unused);
        CHECK(statuses.size() <= 4);
        check_status(statuses.back(), id);
    }
    CHECK(statuses.size() == 4 && counted->calls->load() == calls);
    CHECK(f.listener->count() == 0);
    CHECK(gige_mel::provider_statistics(f.manager).last_error == history);
    health = attach_health(f);
    after.register_both(health);
    CHECK(health->registerMetadataCallback(bit_after.callback()) == ir::Return::Success);
    CHECK(health->enable() == ir::Return::Success);
    after.wait([&] { return !after.details.empty(); });
    bit_after.wait(1);
    CHECK(health->disable() == ir::Return::Success);
    CHECK(f.control->detachChannel(health) == ir::Return::Success);
    CHECK(before.statuses.back().getMFAState() == mel::MFA_State::Standby);
    CHECK(after.statuses.back().getMFAState() == mel::MFA_State::Standby);
    CHECK(HealthReports::values(before.details.back()) == HealthReports::values(after.details.back()));
    const auto retained = bit_after.last();
    CHECK(bit_before.getCompletedBITs().size() == 1 && retained.getCompletedBITs().size() == 1);
    CHECK(bit_before.getCompletedBITs().front().getTimeTag() == retained.getCompletedBITs().front().getTimeTag());
    CHECK(bit_before.getCompletedBITs().front().getResult() == retained.getCompletedBITs().front().getResult());
    CHECK(retained.getFaults().empty() && counted->calls->load() == calls);
    // Absence of a registered callback does not defer completion or queue status.
    Fixture silent;
    CHECK(*response(silent.c2->send(standby_command())) == ir::MFA_Mode::Unused);
    unsigned late = 0;
    CHECK(silent.c2->registerMetadataCallback(StatusCallback{[&](auto&, auto*) { ++late; }}) == ir::Return::Success);
    CHECK(late == 0);
    CHECK(*response(silent.c2->send(standby_command())) == ir::MFA_Mode::Unused);
    CHECK(late == 1);
}

void mode_validation_and_scan() {
    auto counted = std::make_shared<CountingBackend>();
    auto plan = std::make_shared<ReceivePlan>(); plan->frames_before_error = 1;
    counted->inner = std::make_shared<TransformBackend>(Transform::none, plan);
    Fixture f(true, counted);
    TestCleanup receive_cleanup{[&] { plan->open(); }};
    std::vector<ir::CommandStatus> statuses;
    CHECK(f.c2->registerMetadataCallback(StatusCallback{[&](auto&, auto* s) { statuses.push_back(*s); }}) == ir::Return::Success);
    f.add_buffer();
    CHECK(f.image->enable() == ir::Return::Success);
    f.listener->wait_for(1); // Run every rejected payload against actual ownership.
    plan->wait_for(&ReceivePlan::entered); // Exclude legitimate receive I/O from the count.
    const auto held = f.storage.front();
    const auto calls = counted->calls->load();
    const auto reject = [&](ir::ModeCmd command, mel::ErrorCode error, ir::CannotComply reason) {
        const auto count = statuses.size();
        expect_error(f.c2->send(command), error);
        CHECK(statuses.size() == count + 1);
        check_status(statuses.back(), command.getCommandID(), reason);
        CHECK(f.image->enable() == ir::Return::Success); // Still enabled, no new stream.
        CHECK(f.storage.front() == held);
    };
    for (std::uint32_t s = 1; s < static_cast<std::uint32_t>(mel::MFA_State::MaxExclusive); ++s) {
        const auto state = static_cast<mel::MFA_State>(s);
        for (auto mode : {ir::MFA_Mode::Unused, ir::MFA_Mode::TaskSched, ir::MFA_Mode::ScanVolumeSched, ir::MFA_Mode::ScanBarSched}) {
            auto command = standby_command(s);
            command.setState(state); command.setMode(mode);
            const bool operational = state == mel::MFA_State::Operate || state == mel::MFA_State::OperateRxOnly || state == mel::MFA_State::OperateTxOnly;
            if (state == mel::MFA_State::Standby && mode == ir::MFA_Mode::Unused) continue;
            const bool invalid = operational == (mode == ir::MFA_Mode::Unused);
            reject(command, invalid ? mel::ErrorCode::InvalidParameters : mel::ErrorCode::Unsupported,
                   invalid ? ir::CannotComply::InvalidInputParameter : ir::CannotComply::CapabilityUnavailable);
        }
    }
    for (auto state : {mel::MFA_State::NotSet, mel::MFA_State::MaxExclusive, static_cast<mel::MFA_State>(UINT32_MAX)}) {
        auto command = standby_command(0); command.setState(state);
        reject(command, mel::ErrorCode::InvalidParameters, ir::CannotComply::InvalidInputParameter);
    }
    auto invalid_mode = standby_command(UINT32_MAX); invalid_mode.setMode(static_cast<ir::MFA_Mode>(UINT32_MAX));
    reject(invalid_mode, mel::ErrorCode::InvalidParameters, ir::CannotComply::InvalidInputParameter);
    // Independently perturb every upstream field, including all nested flags.
    std::vector<std::function<void(ir::ScanParam&)>> changes{
        [](auto& s) { s.setIsDefinedWithRangeAndAltitude(true); },
        [](auto& s) { s.setCentFrameRefEl(ir::CoordFrameRef::Aircraft); },
        [](auto& s) { s.setCentFrameRefAz(ir::CoordFrameRef::Inertial); },
        [](auto& s) { s.setScanId(1); }, [](auto& s) { s.setMaxRangeOfInterest(1); },
        [](auto& s) { s.setMinRangeOfInterest(1); }, [](auto& s) { s.setElevationScanCenterAltitude(1); },
        [](auto& s) { s.setElevationScanCenterRange(1); },
        [](auto& s) { s.setDegredationType(ir::DegradationMethod::VOLUME_DEGRADATION); },
        [](auto& s) { s.setDegredationType(static_cast<ir::DegradationMethod>(UINT32_MAX)); },
        [](auto& s) { ir::ScanType t; t.setContinuousScan(1); s.setScanType(t); },
        [](auto& s) { ir::ScanType t; t.setReturning(1); s.setScanType(t); },
        [](auto& s) { ir::ScanType t; t.setAgileScan(1); s.setScanType(t); }
    };
    for (const double value : {1.0, -1.0, std::numeric_limits<double>::quiet_NaN(),
                               std::numeric_limits<double>::infinity(), -std::numeric_limits<double>::infinity()}) {
        changes.push_back([value](auto& s) { s.setCenter({value, 0}); });
        changes.push_back([value](auto& s) { s.setCenter({0, value}); });
        changes.push_back([value](auto& s) { s.setScanWidth(value); });
        changes.push_back([value](auto& s) { s.setScanHeight(value); });
        changes.push_back([value](auto& s) { s.setScanRate(value); });
        changes.push_back([value](auto& s) { s.setPreferredRevisitInterval(value); });
        changes.push_back([value](auto& s) { s.setRequiredRevisitInterval(value); });
    }
    for (const auto& change : changes) {
        ir::ScanParam scan; change(scan);
        auto command = standby_command(); command.setScanParameters(scan);
        reject(command, mel::ErrorCode::InvalidParameters, ir::CannotComply::InvalidInputParameter);
    }
    CHECK(counted->calls->load() == calls && f.listener->count() == 1);
    auto stop = std::async(std::launch::async, [&] { return f.c2->send(standby_command()); });
    TestCleanup stop_cleanup{[&] { plan->open(); }};
    plan->wait_for(&ReceivePlan::stop_requested); plan->open();
    CHECK(*response(stop.get()) == ir::MFA_Mode::Unused);
}

void mode_observed_state_and_recovery() {
    HealthReports reports;
    auto plan = std::make_shared<ReceivePlan>();
    Fixture f(true, std::make_shared<TransformBackend>(Transform::none, plan));
    auto health = attach_health(f); reports.register_both(health);
    CHECK(health->enable() == ir::Return::Success);
    TestCleanup cleanup{[&] { plan->open(); (void)health->disable(); (void)f.control->detachChannel(health); }};
    std::vector<ir::CommandStatus> statuses;
    CHECK(f.c2->registerMetadataCallback(StatusCallback{[&](auto&, auto* s) { statuses.push_back(*s); }}) == ir::Return::Success);
    reports.state(mel::MFA_State::Standby);
    f.add_buffer(); CHECK(f.image->enable() == ir::Return::Success);
    plan->wait_for(&ReceivePlan::entered);
    reports.state(mel::MFA_State::Operate);
    CHECK(plan->creations == 1 && plan->starts == 1);
    plan->open(); plan->wait_for_exit(); reports.state(mel::MFA_State::Degraded);
    CHECK(f.image->enable() == ir::Return::Fail && plan->creations == 1);
    const auto history = gige_mel::provider_statistics(f.manager);
    CHECK(history.stream_failures == 1);
    CHECK(*response(f.c2->send(standby_command())) == ir::MFA_Mode::Unused);
    CHECK(statuses.size() == 1); check_status(statuses.back(), 42);
    CHECK(gige_mel::provider_statistics(f.manager).stream_failures == history.stream_failures);
    CHECK(gige_mel::provider_statistics(f.manager).last_error == history.last_error);
    reports.state(mel::MFA_State::Standby);
    CHECK(f.image->enable() == ir::Return::Success); f.listener->wait_for(1);
    reports.state(mel::MFA_State::Operate);
    const auto held = f.storage.front();
    CHECK(*response(f.c2->send(standby_command(UINT32_MAX))) == ir::MFA_Mode::Unused);
    check_status(statuses.back(), UINT32_MAX);
    reports.state(mel::MFA_State::Standby);
    CHECK(f.storage.front() == held);
    CHECK(f.image->enable() == ir::Return::Fail); // Outstanding lease not implicitly released.
    CHECK(f.buffers.front()->release() == ir::Return::Success);
    CHECK(f.image->enable() == ir::Return::Success); f.listener->wait_for(2);
    CHECK(f.image->disable() == ir::Return::Success);

    auto probe = std::make_shared<ConfigurationProbe>();
    Fixture invalid(true, std::make_shared<TransformBackend>(Transform::none, nullptr, probe));
    probe->fail_readback = true;
    expect_error(invalid.c2->send(camera_command()), mel::ErrorCode::InsufficientRemoteResources);
    std::vector<ir::CommandStatus> invalid_statuses;
    CHECK(invalid.c2->registerMetadataCallback(StatusCallback{[&](auto&, auto* s) { invalid_statuses.push_back(*s); }}) == ir::Return::Success);
    const auto reads = probe->reads, applies = probe->applies;
    expect_error(invalid.c2->send(standby_command()), mel::ErrorCode::InvalidState);
    CHECK(invalid_statuses.size() == 1);
    check_status(invalid_statuses.back(), 42, ir::CannotComply::StateOrSettings);
    CHECK(probe->reads == reads && probe->applies == applies);
    invalid.add_buffer(); CHECK(invalid.image->enable() == ir::Return::Fail);
    probe->fail_readback = false;
    CHECK(response(invalid.c2->send(camera_command()))->getCommandSuccess());
    CHECK(*response(invalid.c2->send(standby_command())) == ir::MFA_Mode::Unused);
}

void mode_callbacks_and_lifetime() {
    Fixture f, other;
    unsigned calls = 0, completed = 0, other_calls = 0;
    CHECK(other.c2->registerMetadataCallback(StatusCallback{[&](auto&, auto*) { ++other_calls; }}) == ir::Return::Success);
    CHECK(f.c2->registerMetadataCallback(StatusCallback{[&](auto&, auto*) {
        ++calls;
        expect_error(f.c2->send(standby_command()), mel::ErrorCode::InvalidState);
        expect_error(other.c2->send(standby_command()), mel::ErrorCode::InvalidState);
        ++completed;
        throw std::runtime_error("ModeCmd consumer exception");
    }}) == ir::Return::Success);
    CHECK(*response(f.c2->send(standby_command())) == ir::MFA_Mode::Unused);
    CHECK(calls == 1 && completed == 1 && other_calls == 0);
    CHECK(gige_mel::provider_statistics(f.manager).callback_failures == 1);
    f.add_buffer();
    f.listener->hook = [&] {
        expect_error(f.c2->send(standby_command()), mel::ErrorCode::InvalidState);
        expect_error(other.c2->send(standby_command()), mel::ErrorCode::InvalidState);
    };
    CHECK(f.image->enable() == ir::Return::Success); f.listener->wait_for(1);
    CHECK(*response(f.c2->send(standby_command())) == ir::MFA_Mode::Unused);
    CHECK(calls == 2 && completed == 2);
    // A throwing Accepted consumer cannot undo completed shutdown or release.
    CHECK(f.image->enable() == ir::Return::Fail);
    f.release_buffers();
    CHECK(f.image->enable() == ir::Return::Success);
    CHECK(f.image->disable() == ir::Return::Success);
    CHECK(calls == 2 && gige_mel::provider_statistics(f.manager).callback_failures == 2);
    CHECK(f.control->detachChannel(f.c2) == ir::Return::Success);
    auto invalid = standby_command(); invalid.setState(mel::MFA_State::NotSet);
    expect_error(f.c2->send(invalid), mel::ErrorCode::InvalidState);
    other.control.reset();
    expect_error(other.c2->send(invalid), mel::ErrorCode::InvalidState);
    CHECK(other_calls == 0);
}

void mode_serialized_lifecycle_and_configuration() {
    auto plan = std::make_shared<ReceivePlan>(); plan->starting = std::make_shared<WatchdogGate>();
    Fixture f(true, std::make_shared<TransformBackend>(Transform::none, plan)); f.add_buffer();
    TestCleanup cleanup{[&] { plan->starting->open(); plan->open(); }};
    auto enabled = std::async(std::launch::async, [&] { return f.image->enable(); });
    TestCleanup enable_cleanup{[&] { plan->starting->open(); plan->open(); }};
    plan->starting->wait_for_entry(); // enable holds operations before publication
    std::promise<void> mode_started;
    auto mode = std::async(std::launch::async, [&] { mode_started.set_value(); return f.c2->send(standby_command()).get(); });
    TestCleanup mode_cleanup{[&] { plan->starting->open(); plan->open(); }};
    mode_started.get_future().wait();
    plan->starting->open();
    CHECK(enabled.get() == ir::Return::Success);
    plan->open();
    auto result = mode.get(); CHECK(result && *result.get() == ir::MFA_Mode::Unused);
    CHECK(f.image->enable() == ir::Return::Success);
    f.listener->wait_for(1);
    WatchdogGate delivery;
    TestCleanup delivery_cleanup{[&] { delivery.open(); (void)f.image->disable(); }};
    CHECK(f.image->disable() == ir::Return::Success);
    f.release_buffers();
    f.listener->hook = [&] { delivery.enter_and_wait(); };
    CHECK(f.image->enable() == ir::Return::Success);
    delivery.wait_for_entry();
    std::atomic<bool> joining{false};
    auto disabled = std::async(std::launch::async, [&] {
        test_join::Observe observe(joining); return f.image->disable();
    });
    TestCleanup disable_cleanup{[&] { delivery.open(); }};
    eventually([&] { return joining.load(); }); // disable holds operations until receive exits
    std::promise<void> idle_started;
    auto idle = std::async(std::launch::async, [&] { idle_started.set_value(); return f.c2->send(standby_command()).get(); });
    TestCleanup idle_cleanup{[&] { delivery.open(); }};
    idle_started.get_future().wait();
    delivery.open();
    CHECK(disabled.get() == ir::Return::Success);
    auto accepted = idle.get(); CHECK(accepted && *accepted.get() == ir::MFA_Mode::Unused);
    delivery.check();
    plan->starting->check();

    for (const auto& [config_set, valid] : {std::pair{false, false}, std::pair{false, true},
                                          std::pair{true, false}, std::pair{true, true}}) {
        auto probe = std::make_shared<ConfigurationProbe>();
        Fixture configured(true, std::make_shared<TransformBackend>(Transform::none, nullptr, probe));
        probe->applying = std::make_shared<WatchdogGate>(); probe->fail_readback = !valid;
        auto change = std::async(std::launch::async, [&] {
            if (config_set) return static_cast<bool>(configured.c2->send(config_command()).get());
            return static_cast<bool>(configured.c2->send(camera_command()).get());
        });
        TestCleanup change_cleanup{[&] { probe->applying->open(); }};
        probe->applying->wait_for_entry();
        std::promise<void> ack_started;
        auto ack = std::async(std::launch::async, [&] { ack_started.set_value(); return configured.c2->send(standby_command()).get(); });
        TestCleanup ack_cleanup{[&] { probe->applying->open(); }};
        ack_started.get_future().wait();
        probe->applying->open();
        CHECK(change.get() == valid);
        auto acknowledged = ack.get(); CHECK(static_cast<bool>(acknowledged) == valid);
        if (!valid) CHECK(acknowledged.getError().getCode() == mel::ErrorCode::InvalidState);
        probe->applying->check();
    }
}

void mode_detach_and_control_overlap() {
    Fixture f;
    f.add_buffer(); CHECK(f.image->enable() == ir::Return::Success); f.listener->wait_for(1);
    WatchdogGate gate;
    std::atomic<unsigned> calls{0};
    CHECK(f.c2->registerMetadataCallback(StatusCallback{[&](auto&, auto*) { ++calls; gate.enter_and_wait(); }}) == ir::Return::Success);
    auto sent = std::async(std::launch::async, [&] { return f.c2->send(standby_command()).get(); });
    TestCleanup sent_cleanup{[&] { gate.open(); }};
    gate.wait_for_entry();
    // The callback is still blocked. An independent runtime mutation completing
    // proves that ModeCmd does not hold operations/state locks across user code.
    auto configure = std::async(std::launch::async, [&] { return f.image->send(camera_command()).get(); });
    TestCleanup configure_cleanup{[&] { gate.open(); }};
    CHECK(configure.wait_for(2s) == std::future_status::ready);
    CHECK(configure.get());
    auto detached = std::async(std::launch::async, [&] { return f.control->detachChannel(f.c2); });
    TestCleanup cleanup{[&] { gate.open(); }};
    eventually([&] { return !f.c2->sendKeepAliveRep().get(); }); // detach owns operations and closed admission
    auto rejected = std::async(std::launch::async, [&] { return f.c2->send(standby_command()).get(); });
    TestCleanup rejected_cleanup{[&] { gate.open(); }};
    CHECK(detached.wait_for(0ms) == std::future_status::timeout);
    gate.open();
    auto result = sent.get(); CHECK(result && *result.get() == ir::MFA_Mode::Unused);
    CHECK(detached.get() == ir::Return::Success);
    auto failure = rejected.get(); CHECK(!failure && failure.getError().getCode() == mel::ErrorCode::InvalidState);
    CHECK(calls == 1); gate.check();

    Fixture pinned;
    pinned.add_buffer(); CHECK(pinned.image->enable() == ir::Return::Success); pinned.listener->wait_for(1);
    WatchdogGate held;
    CHECK(pinned.c2->registerMetadataCallback(StatusCallback{[&](auto&, auto*) { held.enter_and_wait(); }}) == ir::Return::Success);
    std::weak_ptr<ir::Control> weak = pinned.control;
    auto pending = std::async(std::launch::async, [&] { return pinned.c2->send(standby_command()).get(); });
    TestCleanup pending_cleanup{[&] { held.open(); }};
    held.wait_for_entry();
    pinned.control.reset(); CHECK(!weak.expired()); // admitted command pins Control through dispatch
    held.open();
    CHECK(pending.get()); CHECK(weak.expired()); held.check();
    expect_error(pinned.c2->send(standby_command()), mel::ErrorCode::InvalidState);
}

#include "provider_standby_tests.inc"

using NavigationCallback = std::function<void(ir::Channel&, const ir::NavigationReportResp*)>;

struct NavigationProbe {
    std::vector<backend::NavigationReport> reports;
    std::optional<backend::ErrorCode> error;
    bool throw_failure{false}, throw_allocation{false};
    std::shared_ptr<WatchdogGate> submitting;
    std::function<void()> reentry;
};

class NavigationDevice final : public backend::ICameraDevice, public backend::INavigationSink {
public:
    NavigationDevice(std::shared_ptr<backend::ICameraDevice> inner, std::shared_ptr<NavigationProbe> probe)
        : inner_(std::move(inner)), probe_(std::move(probe)) {}
    backend::CameraCapabilities capabilities() const override { return inner_->capabilities(); }
    backend::Result<backend::CameraConfiguration> configuration() const override { return inner_->configuration(); }
    backend::Result<backend::CameraConfiguration> apply(const backend::CameraConfiguration& value) override {
        return inner_->apply(value);
    }
    backend::Result<std::unique_ptr<backend::IFrameStream>> create_stream() override { return inner_->create_stream(); }
    backend::Status close() override { return inner_->close(); }
    backend::Status submit_navigation(backend::NavigationReport report) override {
        if (probe_->submitting) probe_->submitting->enter_and_wait();
        if (probe_->reentry) probe_->reentry();
        probe_->reports.push_back(report);
        if (probe_->throw_allocation) throw std::bad_alloc{};
        if (probe_->throw_failure) throw std::runtime_error("injected navigation submission exception");
        if (probe_->error) return backend::Error{*probe_->error, "injected navigation submission failure"};
        return {};
    }
private:
    std::shared_ptr<backend::ICameraDevice> inner_;
    std::shared_ptr<NavigationProbe> probe_;
};

class NavigationBackend final : public backend::ICameraBackend {
public:
    explicit NavigationBackend(std::shared_ptr<NavigationProbe> probe) : probe_(std::move(probe)) {}
    std::string_view id() const noexcept override { return "recording-navigation"; }
    backend::Result<std::vector<backend::DeviceInfo>> enumerate() override { return inner_->enumerate(); }
    backend::Result<std::shared_ptr<backend::ICameraDevice>> open(std::string_view id) override {
        auto opened = inner_->open(id);
        if (!opened) return opened.error();
        std::shared_ptr<backend::ICameraDevice> device =
            std::make_shared<NavigationDevice>(std::move(opened).value(), probe_);
        return device;
    }
private:
    std::shared_ptr<backend::ICameraBackend> inner_{backend::make_synthetic_backend()};
    std::shared_ptr<NavigationProbe> probe_;
};

void navigation_backend_forwarding() {
    auto probe = std::make_shared<NavigationProbe>();
    Fixture f{true, std::make_shared<NavigationBackend>(probe)};
    Fixture receipt_only;
    unsigned sink_reentry_checks = 0;
    probe->reentry = [&] {
        expect_error(f.image->send(navigation_test_data(100ns)), mel::ErrorCode::InvalidState);
        expect_error(receipt_only.image->send(navigation_test_data(100ns)), mel::ErrorCode::InvalidState);
        expect_error(f.image->send(ir::ChannelCommsTestReq{}), mel::ErrorCode::InvalidState);
        CHECK(f.image->disable() == ir::Return::Fail);
        CHECK(f.control->detachChannel(f.image) == ir::Return::Fail);
        ++sink_reentry_checks;
    };
    unsigned calls = 0;
    CHECK(f.image->registerMetadataCallback(NavigationCallback{[&](auto& channel, auto* reply) {
        CHECK(&channel == f.image.get() && reply && reply->getCommandID() == 0 && reply->getReqId() == 0);
        CHECK(reply->getSystemTime() == probe->reports.back().system_time);
        expect_error(f.image->send(navigation_test_data(100ns)), mel::ErrorCode::InvalidState);
        expect_error(receipt_only.image->send(navigation_test_data(100ns)), mel::ErrorCode::InvalidState);
        ++calls;
    }}) == ir::Return::Success);

    backend::NavigationReport expected;
    expected.latitude = 0.5; expected.longitude = -1.0; expected.altitude = 1234.5;
    expected.altitude_msl = 1200.25;
    expected.attitude = {0.1, -0.2, 0.3};
    expected.attitude_rate = {{0.01, -0.02, 0.03}, 7ns};
    expected.speed = {10, -20, 30}; expected.acceleration = {-1, 2, -3};
    expected.wander_angle = -0.1; expected.magnetic_heading = 0.7;
    expected.position_velocity_covariance_uncertainty = {
        1, -0.1, 0.2, 2, -0.3, 3, -0.4, 0.5, -0.6, 0.7, -0.8, 0.9, 4, -1, 1.1, 5, -1.2, 6};
    const std::pair<mel::PositionSolutionState, backend::NavigationSolutionState> states[]{
        {mel::PositionSolutionState::Aligning, backend::NavigationSolutionState::aligning},
        {mel::PositionSolutionState::FreeInertial, backend::NavigationSolutionState::free_inertial},
        {mel::PositionSolutionState::GPS, backend::NavigationSolutionState::gps},
        {mel::PositionSolutionState::Blended, backend::NavigationSolutionState::blended}};
    auto time = 123456789012345ns;
    for (const auto& [source, target] : states) {
        auto report = navigation_test_data(time);
        report.setState(source);
        expected.system_time = time;
        expected.state = target;
        CHECK(response(f.image->send(report))->getSystemTime() == time);
        CHECK(probe->reports.back() == expected);
        ++time;
    }
    CHECK(calls == 4 && probe->reports.size() == 4 && sink_reentry_checks == 4);
    expect_error(f.image->send(navigation_test_data(time - 1ns)), mel::ErrorCode::InvalidState);
    auto invalid = navigation_test_data(time);
    invalid.setLatitude(2);
    expect_error(f.image->send(invalid), mel::ErrorCode::InvalidParameters);
    CHECK(calls == 4 && probe->reports.size() == 4);
    CHECK(response(receipt_only.image->send(navigation_test_data(1ns)))->getSystemTime() == 1ns);

    auto maximum = navigation_test_data(std::chrono::nanoseconds::max());
    maximum.setAttitudeRate(mel::AttitudeRate{mel::Euler{0.01, -0.02, 0.03}, std::chrono::nanoseconds::max()});
    CHECK(response(f.image->send(maximum))->getSystemTime() == std::chrono::nanoseconds::max());
    CHECK(probe->reports.back().attitude_rate.attitude_rate_time == std::chrono::nanoseconds::max());
    CHECK(probe->reports.back().system_time == std::chrono::nanoseconds::max());
    auto old = f.image;
    CHECK(f.control->detachChannel(f.image) == ir::Return::Success);
    f.image = std::dynamic_pointer_cast<ir::ImageChannel>(f.control->attachChannel(f.config(ir::ChannelType::IRSTImage)));
    CHECK(f.image);
    expect_error(old->send(navigation_test_data(1ns)), mel::ErrorCode::InvalidState);
    CHECK(response(f.image->send(navigation_test_data(1ns)))->getSystemTime() == 1ns);
    CHECK(probe->reports.size() == 6 && calls == 5);

    f.add_buffer();
    CHECK(f.image->enable() == ir::Return::Success);
    f.listener->wait_for(1);
    const auto frame = f.listener->at(0);
    check_pattern(frame);
    const auto retained = copy_image(frame);
    eventually([&] { return gige_mel::provider_statistics(f.manager).dropped_no_buffer > 0; });
    CHECK(response(f.image->send(navigation_test_data(2ns)))->getSystemTime() == 2ns);
    CHECK(copy_image(frame) == retained);
    CHECK(frame.header.getSensorNavState().empty() && frame.header.getSensorInertialState().empty());
    CHECK(f.image->disable() == ir::Return::Success);
    CHECK(frame.buffer->release() == ir::Return::Success);
    CHECK(probe->reports.size() == 7);
}

void navigation_backend_failures() {
    auto probe = std::make_shared<NavigationProbe>();
    Fixture f{true, std::make_shared<NavigationBackend>(probe)};
    unsigned calls = 0;
    CHECK(f.image->registerMetadataCallback(NavigationCallback{[&](auto&, auto*) { ++calls; }}) == ir::Return::Success);
    CHECK(response(f.image->send(navigation_test_data(1ns)))->getSystemTime() == 1ns);
    const std::pair<backend::ErrorCode, mel::ErrorCode> errors[]{
        {backend::ErrorCode::unsupported, mel::ErrorCode::Unsupported},
        {backend::ErrorCode::invalid_argument, mel::ErrorCode::InvalidParameters},
        {backend::ErrorCode::not_found, mel::ErrorCode::InvalidId},
        {backend::ErrorCode::invalid_state, mel::ErrorCode::InvalidState},
        {backend::ErrorCode::busy, mel::ErrorCode::InvalidState},
        {backend::ErrorCode::timeout, mel::ErrorCode::InvalidState},
        {backend::ErrorCode::stopped, mel::ErrorCode::InvalidState},
        {backend::ErrorCode::resource_exhausted, mel::ErrorCode::InsufficientLocalResources},
        {backend::ErrorCode::disconnected, mel::ErrorCode::InsufficientRemoteResources},
        {backend::ErrorCode::io_error, mel::ErrorCode::InsufficientRemoteResources}};
    for (const auto& [source, target] : errors) {
        probe->error = source;
        auto result = f.image->send(navigation_test_data(100ns)).get();
        CHECK(!result && result.getError().getCode() == target);
        if (source == backend::ErrorCode::timeout)
            CHECK(result.getError().getDescription().find("uncertain") != std::string::npos);
        CHECK(calls == 1);
    }
    probe->error.reset();
    probe->throw_failure = true;
    expect_error(f.image->send(navigation_test_data(100ns)), mel::ErrorCode::InsufficientRemoteResources);
    probe->throw_failure = false;
    probe->throw_allocation = true;
    expect_error(f.image->send(navigation_test_data(100ns)), mel::ErrorCode::InsufficientLocalResources);
    probe->throw_allocation = false;
    CHECK(calls == 1);
    CHECK(response(f.image->send(navigation_test_data(2ns)))->getSystemTime() == 2ns);
    CHECK(response(f.image->send(navigation_test_data(100ns)))->getSystemTime() == 100ns);
    CHECK(calls == 3 && probe->reports.size() == 15);

    struct PreparationFailure {
        std::shared_ptr<bool> fail;
        explicit PreparationFailure(std::shared_ptr<bool> value) : fail(std::move(value)) {}
        PreparationFailure(const PreparationFailure& other) : fail(other.fail) { if (*fail) throw std::bad_alloc{}; }
        void operator()(ir::Channel&, const ir::NavigationReportResp*) const {}
    };
    auto preparation_probe = std::make_shared<NavigationProbe>();
    Fixture preparation{true, std::make_shared<NavigationBackend>(preparation_probe)};
    auto fail = std::make_shared<bool>(false);
    CHECK(preparation.image->registerMetadataCallback(NavigationCallback{PreparationFailure{fail}}) == ir::Return::Success);
    *fail = true;
    expect_error(preparation.image->send(navigation_test_data(1ns)), mel::ErrorCode::InsufficientLocalResources);
    CHECK(preparation_probe->reports.empty());
    *fail = false;
    CHECK(response(preparation.image->send(navigation_test_data(1ns)))->getSystemTime() == 1ns);
    CHECK(preparation_probe->reports.size() == 1);

    auto throwing_probe = std::make_shared<NavigationProbe>();
    Fixture throwing{true, std::make_shared<NavigationBackend>(throwing_probe)};
    CHECK(throwing.image->registerMetadataCallback(NavigationCallback{[](auto&, auto*) {
        throw std::runtime_error("injected navigation callback exception");
    }}) == ir::Return::Success);
    CHECK(response(throwing.image->send(navigation_test_data(1ns)))->getSystemTime() == 1ns);
    CHECK(gige_mel::provider_statistics(throwing.manager).callback_failures == 1);
    expect_error(throwing.image->send(navigation_test_data(1ns)), mel::ErrorCode::InvalidState);
    CHECK(throwing_probe->reports.size() == 1);
}

void navigation_backend_submission_and_detach() {
    auto probe = std::make_shared<NavigationProbe>();
    probe->submitting = std::make_shared<WatchdogGate>();
    Fixture f{true, std::make_shared<NavigationBackend>(probe)};
    WatchdogGate callback;
    std::atomic<unsigned> calls{0};
    CHECK(f.image->registerMetadataCallback(NavigationCallback{[&](auto&, auto*) {
        ++calls;
        callback.enter_and_wait();
    }}) == ir::Return::Success);
    auto sent = std::async(std::launch::async, [&] { return f.image->send(navigation_test_data(1ns)); });
    TestCleanup sent_cleanup{[&] { probe->submitting->open(); callback.open(); }};
    probe->submitting->wait_for_entry();
    CHECK(calls == 0 && sent.wait_for(0ns) == std::future_status::timeout);
    auto competing = std::async(std::launch::async, [&] { return f.image->send(navigation_test_data(1ns)); });
    TestCleanup competing_cleanup{[&] { probe->submitting->open(); callback.open(); }};
    CHECK(competing.wait_for(20ms) == std::future_status::timeout);
    std::promise<void> starting;
    auto started = starting.get_future();
    auto detached = std::async(std::launch::async, [&] {
        starting.set_value();
        return f.control->detachChannel(f.image);
    });
    TestCleanup detach_cleanup{[&] { probe->submitting->open(); callback.open(); }};
    started.wait();
    CHECK(detached.wait_for(20ms) == std::future_status::timeout);
    probe->submitting->open();
    callback.wait_for_entry();
    eventually([&] { return !f.image->sendKeepAliveRep().get(); });
    CHECK(detached.wait_for(0ns) == std::future_status::timeout);
    callback.open();
    CHECK(response(sent.get())->getSystemTime() == 1ns);
    CHECK(detached.get() == ir::Return::Success);
    expect_error(competing.get(), mel::ErrorCode::InvalidState);
    expect_error(f.image->send(navigation_test_data(2ns)), mel::ErrorCode::InvalidState);
    CHECK(calls == 1 && probe->reports.size() == 1);
    probe->submitting->check(); callback.check();

    auto ordered_probe = std::make_shared<NavigationProbe>();
    Fixture ordered{true, std::make_shared<NavigationBackend>(ordered_probe)};
    WatchdogGate first_callback;
    std::atomic<unsigned> ordered_calls{0};
    CHECK(ordered.image->registerMetadataCallback(NavigationCallback{[&](auto&, auto* reply) {
        ++ordered_calls;
        if (reply->getSystemTime() == 1ns) first_callback.enter_and_wait();
    }}) == ir::Return::Success);
    auto first = std::async(std::launch::async, [&] { return ordered.image->send(navigation_test_data(1ns)); });
    TestCleanup first_cleanup{[&] { first_callback.open(); }};
    first_callback.wait_for_entry();
    auto second = std::async(std::launch::async, [&] { return ordered.image->send(navigation_test_data(2ns)); });
    TestCleanup second_cleanup{[&] { first_callback.open(); }};
    CHECK(second.wait_for(2s) == std::future_status::ready);
    CHECK(response(second.get())->getSystemTime() == 2ns);
    CHECK(ordered_calls == 2 && ordered_probe->reports.size() == 2);
    CHECK(ordered_probe->reports[0].system_time == 1ns && ordered_probe->reports[1].system_time == 2ns);
    first_callback.open();
    CHECK(response(first.get())->getSystemTime() == 1ns);
    first_callback.check();

    auto pinned_probe = std::make_shared<NavigationProbe>();
    pinned_probe->submitting = std::make_shared<WatchdogGate>();
    Fixture pinned{true, std::make_shared<NavigationBackend>(pinned_probe)};
    std::weak_ptr<ir::Control> weak = pinned.control;
    auto pending = std::async(std::launch::async, [&] { return pinned.image->send(navigation_test_data(1ns)); });
    TestCleanup pending_cleanup{[&] { pinned_probe->submitting->open(); }};
    pinned_probe->submitting->wait_for_entry();
    pinned.control.reset();
    CHECK(!weak.expired());
    pinned_probe->submitting->open();
    CHECK(response(pending.get())->getSystemTime() == 1ns);
    CHECK(weak.expired() && pinned_probe->reports.size() == 1);
    expect_error(pinned.image->send(navigation_test_data(2ns)), mel::ErrorCode::InvalidState);
    pinned_probe->submitting->check();
}

void navigation_acceptance_and_sessions() {
    Fixture f, other;
    unsigned calls = 0, other_calls = 0, statuses = 0;
    CHECK(f.image->registerMetadataCallback(NavigationCallback{}) == ir::Return::BadPointer);
    CHECK(response(f.image->send(navigation_test_data(1ns)))->getSystemTime() == 1ns);
    CHECK(f.c2->registerMetadataCallback(StatusCallback{[&](auto&, auto*) { ++statuses; }}) == ir::Return::Success);
    ir::NavigationReportResp observed;
    bool correct = true;
    NavigationCallback callback = [&](auto& channel, auto* reply) {
        ++calls; correct = correct && &channel == f.image.get() && reply;
        if (reply) observed = *reply;
    };
    CHECK(f.image->registerMetadataCallback(callback) == ir::Return::Success);
    CHECK(calls == 0); // No historical replay.
    CHECK(f.image->registerMetadataCallback(callback) == ir::Return::Fail);
    CHECK(other.image->registerMetadataCallback(NavigationCallback{[&](auto&, auto*) { ++other_calls; }}) == ir::Return::Success);
    auto time = 2ns;
    for (auto state : {mel::PositionSolutionState::Aligning, mel::PositionSolutionState::FreeInertial,
                      mel::PositionSolutionState::GPS, mel::PositionSolutionState::Blended}) {
        auto report = navigation_test_data(time++); report.setState(state);
        const auto reply = response(f.image->send(report));
        CHECK(reply->getSystemTime() == report.getSystemTime() && reply->getCommandID() == 0 && reply->getReqId() == 0);
        CHECK(observed.getSystemTime() == reply->getSystemTime() && observed.getCommandID() == 0 && observed.getReqId() == 0);
    }
    CHECK(correct && calls == 4 && other_calls == 0 && statuses == 0);
    expect_error(f.image->send(navigation_test_data(5ns)), mel::ErrorCode::InvalidState);
    expect_error(f.image->send(navigation_test_data(1ns)), mel::ErrorCode::InvalidState);
    auto invalid = navigation_test_data(100ns); invalid.setLatitude(2);
    expect_error(f.image->send(invalid), mel::ErrorCode::InvalidParameters);
    CHECK(response(f.image->send(navigation_test_data(6ns)))->getSystemTime() == 6ns); // Rejection did not advance state.
    CHECK(response(other.image->send(navigation_test_data(1ns)))->getSystemTime() == 1ns);
    f.add_buffer();
    CHECK(f.image->enable() == ir::Return::Success);
    CHECK(response(f.image->send(navigation_test_data(7ns)))->getSystemTime() == 7ns);
    CHECK(f.image->disable() == ir::Return::Success);
    expect_error(f.image->send(navigation_test_data(6ns)), mel::ErrorCode::InvalidState);
    f.release_buffers();
    CHECK(f.image->enable() == ir::Return::Success);
    expect_error(f.image->send(navigation_test_data(7ns)), mel::ErrorCode::InvalidState);
    CHECK(f.image->disable() == ir::Return::Success);
    const auto old = f.image;
    CHECK(f.control->detachChannel(old) == ir::Return::Success);
    expect_error(old->send(navigation_test_data(8ns)), mel::ErrorCode::InvalidState);
    CHECK(old->registerMetadataCallback(NavigationCallback{}) == ir::Return::Fail);
    CHECK(old->registerMetadataCallback(callback) == ir::Return::Fail);
    f.image = std::dynamic_pointer_cast<ir::ImageChannel>(f.control->attachChannel(f.config(ir::ChannelType::IRSTImage)));
    CHECK(f.image && response(f.image->send(navigation_test_data(1ns)))->getSystemTime() == 1ns);
    CHECK(calls == 6 && other_calls == 1 && statuses == 0);
}

void navigation_numeric_validation() {
    Fixture f;
    unsigned calls = 0;
    CHECK(f.image->registerMetadataCallback(NavigationCallback{[&](auto&, auto*) { ++calls; }}) == ir::Return::Success);
    using Change = std::function<void(mel::NavigationReport&, double)>;
    struct Field { const char* name; Change change; bool variance = false; };
    const std::vector<Field> fields{
        {"latitude", [](auto& r, double v) { r.setLatitude(v); }},
        {"longitude", [](auto& r, double v) { r.setLongitude(v); }},
        {"altitude", [](auto& r, double v) { r.setAltitude(v); }},
        {"altitudeMSL", [](auto& r, double v) { r.setAltitudeMSL(v); }},
        {"attitude.roll", [](auto& r, double v) { auto a = r.getAttitude(); a.setRoll(v); r.setAttitude(a); }},
        {"attitude.pitch", [](auto& r, double v) { auto a = r.getAttitude(); a.setPitch(v); r.setAttitude(a); }},
        {"attitude.yaw", [](auto& r, double v) { auto a = r.getAttitude(); a.setYaw(v); r.setAttitude(a); }},
        {"attitudeRate.roll", [](auto& r, double v) { auto a = r.getAttitudeRate(); auto e = a.getAttitudeRate(); e.setRoll(v); a.setAttitudeRate(e); r.setAttitudeRate(a); }},
        {"attitudeRate.pitch", [](auto& r, double v) { auto a = r.getAttitudeRate(); auto e = a.getAttitudeRate(); e.setPitch(v); a.setAttitudeRate(e); r.setAttitudeRate(a); }},
        {"attitudeRate.yaw", [](auto& r, double v) { auto a = r.getAttitudeRate(); auto e = a.getAttitudeRate(); e.setYaw(v); a.setAttitudeRate(e); r.setAttitudeRate(a); }},
        {"speed.north", [](auto& r, double v) { auto a = r.getSpeed(); a.setNorth(v); r.setSpeed(a); }},
        {"speed.east", [](auto& r, double v) { auto a = r.getSpeed(); a.setEast(v); r.setSpeed(a); }},
        {"speed.down", [](auto& r, double v) { auto a = r.getSpeed(); a.setDown(v); r.setSpeed(a); }},
        {"acceleration.north", [](auto& r, double v) { auto a = r.getAcceleration(); a.setNorth(v); r.setAcceleration(a); }},
        {"acceleration.east", [](auto& r, double v) { auto a = r.getAcceleration(); a.setEast(v); r.setAcceleration(a); }},
        {"acceleration.down", [](auto& r, double v) { auto a = r.getAcceleration(); a.setDown(v); r.setAcceleration(a); }},
        {"wanderAngle", [](auto& r, double v) { r.setWanderAngle(v); }},
        {"magneticHeading", [](auto& r, double v) { r.setMagneticHeading(v); }},
        {"covariance.positionPositionPnPn", [](auto& r, double v) { auto c = r.getPositionVelocityCovarianceUncertainty(); c.setPositionPositionPnPn(v); r.setPositionVelocityCovarianceUncertainty(c); }, true},
        {"covariance.positionPositionPnPe", [](auto& r, double v) { auto c = r.getPositionVelocityCovarianceUncertainty(); c.setPositionPositionPnPe(v); r.setPositionVelocityCovarianceUncertainty(c); }},
        {"covariance.positionPositionPnPd", [](auto& r, double v) { auto c = r.getPositionVelocityCovarianceUncertainty(); c.setPositionPositionPnPd(v); r.setPositionVelocityCovarianceUncertainty(c); }},
        {"covariance.positionPositionPePe", [](auto& r, double v) { auto c = r.getPositionVelocityCovarianceUncertainty(); c.setPositionPositionPePe(v); r.setPositionVelocityCovarianceUncertainty(c); }, true},
        {"covariance.positionPositionPePd", [](auto& r, double v) { auto c = r.getPositionVelocityCovarianceUncertainty(); c.setPositionPositionPePd(v); r.setPositionVelocityCovarianceUncertainty(c); }},
        {"covariance.positionPositionPdPd", [](auto& r, double v) { auto c = r.getPositionVelocityCovarianceUncertainty(); c.setPositionPositionPdPd(v); r.setPositionVelocityCovarianceUncertainty(c); }, true},
        {"covariance.positionVelocityPnVn", [](auto& r, double v) { auto c = r.getPositionVelocityCovarianceUncertainty(); c.setPositionVelocityPnVn(v); r.setPositionVelocityCovarianceUncertainty(c); }},
        {"covariance.positionVelocityPnVe", [](auto& r, double v) { auto c = r.getPositionVelocityCovarianceUncertainty(); c.setPositionVelocityPnVe(v); r.setPositionVelocityCovarianceUncertainty(c); }},
        {"covariance.positionVelocityPnVd", [](auto& r, double v) { auto c = r.getPositionVelocityCovarianceUncertainty(); c.setPositionVelocityPnVd(v); r.setPositionVelocityCovarianceUncertainty(c); }},
        {"covariance.positionVelocityPeVe", [](auto& r, double v) { auto c = r.getPositionVelocityCovarianceUncertainty(); c.setPositionVelocityPeVe(v); r.setPositionVelocityCovarianceUncertainty(c); }},
        {"covariance.positionVelocityPeVd", [](auto& r, double v) { auto c = r.getPositionVelocityCovarianceUncertainty(); c.setPositionVelocityPeVd(v); r.setPositionVelocityCovarianceUncertainty(c); }},
        {"covariance.positionVelocityPdVd", [](auto& r, double v) { auto c = r.getPositionVelocityCovarianceUncertainty(); c.setPositionVelocityPdVd(v); r.setPositionVelocityCovarianceUncertainty(c); }},
        {"covariance.velocityVelocityVnVn", [](auto& r, double v) { auto c = r.getPositionVelocityCovarianceUncertainty(); c.setVelocityVelocityVnVn(v); r.setPositionVelocityCovarianceUncertainty(c); }, true},
        {"covariance.velocityVelocityVnVe", [](auto& r, double v) { auto c = r.getPositionVelocityCovarianceUncertainty(); c.setVelocityVelocityVnVe(v); r.setPositionVelocityCovarianceUncertainty(c); }},
        {"covariance.velocityVelocityVnVd", [](auto& r, double v) { auto c = r.getPositionVelocityCovarianceUncertainty(); c.setVelocityVelocityVnVd(v); r.setPositionVelocityCovarianceUncertainty(c); }},
        {"covariance.velocityVelocityVeVe", [](auto& r, double v) { auto c = r.getPositionVelocityCovarianceUncertainty(); c.setVelocityVelocityVeVe(v); r.setPositionVelocityCovarianceUncertainty(c); }, true},
        {"covariance.velocityVelocityVeVd", [](auto& r, double v) { auto c = r.getPositionVelocityCovarianceUncertainty(); c.setVelocityVelocityVeVd(v); r.setPositionVelocityCovarianceUncertainty(c); }},
        {"covariance.velocityVelocityVdVd", [](auto& r, double v) { auto c = r.getPositionVelocityCovarianceUncertainty(); c.setVelocityVelocityVdVd(v); r.setPositionVelocityCovarianceUncertainty(c); }, true},
    };
    CHECK(fields.size() == 36);
    auto time = 1ns;
    const auto reject = [&](const auto& report, const char* field) {
        auto future = f.image->send(report);
        CHECK(future.wait_for(0ns) == std::future_status::ready);
        auto result = future.get();
        CHECK(!result && result.getError().getCode() == mel::ErrorCode::InvalidParameters);
        CHECK(result.getError().getDescription().find(field) != std::string::npos);
    };
    for (const auto& field : fields) {
        for (double value : {std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity(),
                             -std::numeric_limits<double>::infinity()}) {
            auto report = navigation_test_data(time); field.change(report, value); reject(report, field.name);
            auto error = f.image->send(report).get();
            CHECK(!error);
            const std::string expected = std::string(field.name) + " must be finite";
            CHECK(error.getError().getDescription().starts_with(expected));
        }
        if (field.variance) { auto report = navigation_test_data(time); field.change(report, -0.001); reject(report, field.name); }
    }
    CHECK(calls == 0);
    for (auto state : {mel::PositionSolutionState::NotSet, mel::PositionSolutionState::MaxExclusive,
                       static_cast<mel::PositionSolutionState>(99), static_cast<mel::PositionSolutionState>(UINT32_MAX)}) {
        auto report = navigation_test_data(time); report.setState(state); reject(report, "state");
    }
    for (auto t : {0ns, -1ns, std::chrono::nanoseconds::min()}) reject(navigation_test_data(t), "systemTime");
    auto rate_bad = navigation_test_data(time);
    rate_bad.setAttitudeRate(mel::AttitudeRate{mel::Euler{}, -1ns}); reject(rate_bad, "attitudeRateTime");
    for (double latitude : {-std::numbers::pi / 2, std::numbers::pi / 2}) {
        for (double longitude : {-std::numbers::pi, std::numbers::pi}) {
            auto report = navigation_test_data(time++); report.setLatitude(latitude); report.setLongitude(longitude);
            report.setAttitudeRate(mel::AttitudeRate{mel::Euler{}, std::chrono::nanoseconds::max()});
            CHECK(response(f.image->send(report))->getSystemTime() == report.getSystemTime());
        }
    }
    for (double sign : {-1., 1.}) {
        auto report = navigation_test_data(time); report.setLatitude(sign * (std::numbers::pi / 2 + 0.001)); reject(report, "latitude");
        report = navigation_test_data(time); report.setLongitude(sign * (std::numbers::pi + 0.001)); reject(report, "longitude");
    }
    CHECK(response(f.image->send(navigation_test_data(time)))->getSystemTime() == time);
    auto zero_rate_time = navigation_test_data(++time);
    zero_rate_time.setAttitudeRate(mel::AttitudeRate{mel::Euler{}, 0ns});
    CHECK(response(f.image->send(zero_rate_time))->getSystemTime() == time);
    CHECK(response(f.image->send(navigation_test_data(std::chrono::nanoseconds::max())))->getSystemTime() == std::chrono::nanoseconds::max());
    expect_error(f.image->send(navigation_test_data(std::chrono::nanoseconds::max())), mel::ErrorCode::InvalidState);
    CHECK(calls == 7);
}

void navigation_callback_reentry_and_exceptions() {
    Fixture f, other;
    unsigned calls = 0, refused = 0;
    NavigationCallback empty;
    CHECK(f.image->registerMetadataCallback(NavigationCallback{[&](auto&, auto*) {
        ++calls;
        expect_error(f.image->send(navigation_test_data(100ns)), mel::ErrorCode::InvalidState);
        expect_error(other.image->send(navigation_test_data(100ns)), mel::ErrorCode::InvalidState);
        CHECK(other.image->registerMetadataCallback(empty) == ir::Return::Fail);
        CHECK(other.image->registerMetadataCallback(NavigationCallback{[](auto&, auto*) {}}) == ir::Return::Fail);
        CHECK(f.image->disable() == ir::Return::Fail && f.image->enable() == ir::Return::Fail);
        CHECK(other.control->detachChannel(other.image) == ir::Return::Fail);
        expect_error(other.c2->send(camera_command()), mel::ErrorCode::InvalidState);
        ++refused;
        throw std::runtime_error("TEST navigation consumer exception");
    }}) == ir::Return::Success);
    CHECK(response(f.image->send(navigation_test_data(1ns)))->getSystemTime() == 1ns);
    CHECK(calls == 1 && refused == 1 && gige_mel::provider_statistics(f.manager).callback_failures == 1);
    expect_error(f.image->send(navigation_test_data(1ns)), mel::ErrorCode::InvalidState);
    CHECK(calls == 1);
    CHECK(response(f.image->send(navigation_test_data(2ns)))->getSystemTime() == 2ns);
    CHECK(calls == 2 && refused == 2);
    CHECK(other.c2->registerMetadataCallback(StatusCallback{[&](auto&, auto*) {
        expect_error(f.image->send(navigation_test_data(3ns)), mel::ErrorCode::InvalidState);
        ++refused;
    }}) == ir::Return::Success);
    CHECK(response(other.c2->send(camera_command()))->getCommandSuccess()); CHECK(refused == 3);
    CHECK(response(other.image->send(navigation_test_data(1ns)))->getSystemTime() == 1ns);
    std::atomic<unsigned> image_refusals{0};
    other.listener->hook = [&] {
        expect_error(f.image->send(navigation_test_data(3ns)), mel::ErrorCode::InvalidState);
        CHECK(other.image->registerMetadataCallback(NavigationCallback{}) == ir::Return::Fail);
        ++image_refusals;
    };
    other.add_buffer(); CHECK(other.image->enable() == ir::Return::Success);
    other.listener->wait_for(1); CHECK(other.image->disable() == ir::Return::Success);
    CHECK(image_refusals == 1);

    // Force an ordinary allocation failure during acknowledgement preparation
    // (std::function snapshot), before the latest report is committed.
    struct AllocationFailure {
        std::shared_ptr<bool> fail;
        std::shared_ptr<unsigned> calls;
        AllocationFailure(std::shared_ptr<bool> f, std::shared_ptr<unsigned> c) : fail(f), calls(c) {}
        AllocationFailure(const AllocationFailure& other) : fail(other.fail), calls(other.calls) {
            if (*fail) throw std::bad_alloc{};
        }
        void operator()(ir::Channel&, const ir::NavigationReportResp*) const { ++*calls; }
    };
    Fixture allocation;
    auto fail = std::make_shared<bool>(false);
    auto allocated_calls = std::make_shared<unsigned>(0);
    CHECK(allocation.image->registerMetadataCallback(NavigationCallback{AllocationFailure{fail, allocated_calls}}) == ir::Return::Success);
    *fail = true;
    expect_error(allocation.image->send(navigation_test_data(1ns)), mel::ErrorCode::InsufficientLocalResources);
    CHECK(*allocated_calls == 0);
    *fail = false;
    CHECK(response(allocation.image->send(navigation_test_data(1ns)))->getSystemTime() == 1ns);
    CHECK(*allocated_calls == 1);
}

void navigation_detach_and_control_overlap() {
    Fixture f;
    WatchdogGate gate;
    std::atomic<unsigned> calls{0};
    CHECK(f.image->registerMetadataCallback(NavigationCallback{[&](auto&, auto*) { ++calls; gate.enter_and_wait(); }}) == ir::Return::Success);
    auto sent = std::async(std::launch::async, [&] { return f.image->send(navigation_test_data(1ns)); });
    TestCleanup sent_cleanup{[&] { gate.open(); }};
    gate.wait_for_entry();
    auto configure = std::async(std::launch::async, [&] { return f.c2->send(camera_command()).get(); });
    TestCleanup configure_cleanup{[&] { gate.open(); }};
    CHECK(configure.wait_for(2s) == std::future_status::ready && configure.get());
    auto detached = std::async(std::launch::async, [&] { return f.control->detachChannel(f.image); });
    TestCleanup detach_cleanup{[&] { gate.open(); }};
    eventually([&] { return !f.image->sendKeepAliveRep().get(); });
    CHECK(detached.wait_for(0ns) == std::future_status::timeout);
    auto rejected = std::async(std::launch::async, [&] { return f.image->send(navigation_test_data(2ns)); });
    TestCleanup reject_cleanup{[&] { gate.open(); }};
    gate.open();
    CHECK(response(sent.get())->getSystemTime() == 1ns);
    CHECK(detached.get() == ir::Return::Success);
    expect_error(rejected.get(), mel::ErrorCode::InvalidState);
    CHECK(calls == 1); gate.check();

    Fixture pinned;
    WatchdogGate held;
    CHECK(pinned.image->registerMetadataCallback(NavigationCallback{[&](auto&, auto*) { held.enter_and_wait(); }}) == ir::Return::Success);
    std::weak_ptr<ir::Control> weak = pinned.control;
    auto pending = std::async(std::launch::async, [&] { return pinned.image->send(navigation_test_data(1ns)); });
    TestCleanup pending_cleanup{[&] { held.open(); }};
    held.wait_for_entry(); pinned.control.reset(); CHECK(!weak.expired());
    held.open(); CHECK(response(pending.get())->getSystemTime() == 1ns); CHECK(weak.expired()); held.check();
    expect_error(pinned.image->send(navigation_test_data(2ns)), mel::ErrorCode::InvalidState);
    CHECK(pinned.image->registerMetadataCallback(NavigationCallback{}) == ir::Return::Fail);
}

void navigation_concurrent_reports_and_operations() {
    Fixture f;
    WatchdogGate first;
    std::mutex mutex;
    std::vector<std::chrono::nanoseconds> echoes;
    CHECK(f.image->registerMetadataCallback(NavigationCallback{[&](auto&, auto* r) {
        { std::lock_guard lock(mutex); echoes.push_back(r->getSystemTime()); }
        if (r->getSystemTime() == 1ns) first.enter_and_wait();
    }}) == ir::Return::Success);
    auto a = std::async(std::launch::async, [&] { return f.image->send(navigation_test_data(1ns)); });
    TestCleanup a_cleanup{[&] { first.open(); }};
    first.wait_for_entry();
    auto b = std::async(std::launch::async, [&] { return f.image->send(navigation_test_data(2ns)); });
    TestCleanup b_cleanup{[&] { first.open(); }};
    CHECK(b.wait_for(2s) == std::future_status::ready);
    CHECK(response(b.get())->getSystemTime() == 2ns);
    expect_error(f.image->send(navigation_test_data(2ns)), mel::ErrorCode::InvalidState);
    first.open(); CHECK(response(a.get())->getSystemTime() == 1ns); first.check();
    CHECK(echoes == (std::vector{1ns, 2ns}));

    Fixture contended;
    std::atomic<unsigned> contended_calls{0};
    CHECK(contended.image->registerMetadataCallback(NavigationCallback{[&](auto&, auto*) { ++contended_calls; }}) == ir::Return::Success);
    std::promise<void> release;
    auto start = release.get_future().share();
    std::vector<std::future<mel::RequestFor<ir::NavigationReportResp>>> submissions;
    for (unsigned i = 0; i != 8; ++i) submissions.push_back(std::async(std::launch::async, [&] {
        start.wait(); return contended.image->send(navigation_test_data(1ns));
    }));
    release.set_value();
    unsigned accepted = 0, stale = 0;
    for (auto& submission : submissions) {
        auto future = submission.get(); CHECK(future.wait_for(0ns) == std::future_status::ready);
        auto result = future.get();
        if (result) { ++accepted; CHECK(result.get() && result.get()->getSystemTime() == 1ns); }
        else { ++stale; CHECK(result.getError().getCode() == mel::ErrorCode::InvalidState); }
    }
    CHECK(accepted == 1 && stale == 7 && contended_calls == 1);

    auto plan = std::make_shared<ReceivePlan>(); plan->starting = std::make_shared<WatchdogGate>();
    Fixture active(true, std::make_shared<TransformBackend>(Transform::none, plan)); active.add_buffer();
    auto enabled = std::async(std::launch::async, [&] { return active.image->enable(); });
    TestCleanup enable_cleanup{[&] { plan->starting->open(); plan->open(); }};
    plan->starting->wait_for_entry();
    std::promise<void> nav_started;
    auto nav = std::async(std::launch::async, [&] { nav_started.set_value(); return active.image->send(navigation_test_data(1ns)); });
    TestCleanup nav_cleanup{[&] { plan->starting->open(); plan->open(); }};
    nav_started.get_future().wait(); CHECK(nav.wait_for(0ns) == std::future_status::timeout);
    plan->starting->open(); CHECK(enabled.get() == ir::Return::Success);
    CHECK(response(nav.get())->getSystemTime() == 1ns);
    plan->wait_for(&ReceivePlan::entered);
    std::atomic<bool> joining{false};
    auto disabled = std::async(std::launch::async, [&] { test_join::Observe observe(joining); return active.image->disable(); });
    TestCleanup disable_cleanup{[&] { plan->open(); }};
    eventually([&] { return joining.load(); });
    std::promise<void> idle_started;
    auto idle = std::async(std::launch::async, [&] { idle_started.set_value(); return active.image->send(navigation_test_data(2ns)); });
    TestCleanup idle_cleanup{[&] { plan->open(); }};
    idle_started.get_future().wait(); CHECK(idle.wait_for(0ns) == std::future_status::timeout);
    plan->open(); CHECK(disabled.get() == ir::Return::Success); CHECK(response(idle.get())->getSystemTime() == 2ns);
    plan->starting->check();

    auto probe = std::make_shared<ConfigurationProbe>();
    Fixture configured(true, std::make_shared<TransformBackend>(Transform::none, nullptr, probe));
    probe->applying = std::make_shared<WatchdogGate>();
    auto change = std::async(std::launch::async, [&] { return configured.c2->send(camera_command()).get(); });
    TestCleanup change_cleanup{[&] { probe->applying->open(); }};
    probe->applying->wait_for_entry();
    std::promise<void> ack_started;
    auto ack = std::async(std::launch::async, [&] { ack_started.set_value(); return configured.image->send(navigation_test_data(1ns)); });
    TestCleanup ack_cleanup{[&] { probe->applying->open(); }};
    ack_started.get_future().wait(); CHECK(ack.wait_for(0ns) == std::future_status::timeout);
    probe->applying->open(); CHECK(change.get()); CHECK(response(ack.get())->getSystemTime() == 1ns); probe->applying->check();
}

void navigation_noninterference() {
    HealthReports before, after;
    mel::BIT_Status bit_before;
    BitReports bit_reports;
    auto counted = std::make_shared<CountingBackend>();
    Fixture f(true, counted);
    f.add_buffer();
    CHECK(*response(f.c2->send(ir::BIT_Command{9, {1}, {}, {}})) == ir::Return::Success);
    CHECK(f.c2->registerMetadataCallback(BitCallback{[&](auto&, auto* r) { bit_before = *r; }}) == ir::Return::Success);
    auto health = attach_health(f); before.register_both(health);
    CHECK(health->enable() == ir::Return::Success); before.wait([&] { return !before.details.empty(); });
    CHECK(health->disable() == ir::Return::Success); CHECK(f.control->detachChannel(health) == ir::Return::Success);
    auto calls = counted->calls->load();
    const auto stats = gige_mel::provider_statistics(f.manager);
    CHECK(response(f.image->send(navigation_test_data(1ns)))->getSystemTime() == 1ns);
    auto bad = navigation_test_data(2ns); bad.setAltitude(std::numeric_limits<double>::infinity());
    expect_error(f.image->send(bad), mel::ErrorCode::InvalidParameters);
    CHECK(counted->calls->load() == calls);
    CHECK(gige_mel::provider_statistics(f.manager).last_error == stats.last_error);
    health = attach_health(f); after.register_both(health);
    CHECK(health->registerMetadataCallback(bit_reports.callback()) == ir::Return::Success);
    CHECK(health->enable() == ir::Return::Success); after.wait([&] { return !after.details.empty(); });
    bit_reports.wait(1);
    CHECK(health->disable() == ir::Return::Success); CHECK(f.control->detachChannel(health) == ir::Return::Success);
    const auto bit_after = bit_reports.last();
    CHECK(HealthReports::values(before.details.back()) == HealthReports::values(after.details.back()));
    CHECK(before.statuses.back().getMFAState() == after.statuses.back().getMFAState());
    CHECK(bit_before.getCompletedBITs().front().getTimeTag() == bit_after.getCompletedBITs().front().getTimeTag());
    CHECK(bit_before.getCompletedBITs().front().getResult() == bit_after.getCompletedBITs().front().getResult());
    CHECK(bit_after.getFaults().empty() && counted->calls->load() == calls);
    CHECK(f.image->enable() == ir::Return::Success); f.listener->wait_for(1);
    const auto frame = f.listener->at(0); const auto bytes = copy_image(frame);
    // Full pool: frame retained, receive may still run independently.
    CHECK(response(f.image->send(navigation_test_data(2ns)))->getSystemTime() == 2ns);
    CHECK(copy_image(frame) == bytes); check_pattern(frame);
    CHECK(frame.header.getSensorNavState().empty() && frame.header.getSensorInertialState().empty());
    CHECK(frame.header.getSystemTime() > 0ns && frame.header.getIntegrationTime() == 1ms);
    CHECK(frame.header.getWidth() == 64 && frame.header.getHeight() == 48 && frame.header.getBitsPerPixel() == 8);
    CHECK(f.image->disable() == ir::Return::Success); CHECK(frame.buffer->release() == ir::Return::Success);
    CHECK(f.image->enable() == ir::Return::Success); f.listener->wait_for(2);
    const auto next = f.listener->at(1); check_pattern(next);
    CHECK(next.header.getSensorNavState().empty() && next.header.getSensorInertialState().empty());
    CHECK(next.header.getSystemTime() > frame.header.getSystemTime() && next.header.getIntegrationTime() == 1ms);
    CHECK(f.image->disable() == ir::Return::Success);
}

#include "provider_c2_unsupported_tests.inc"

} // namespace

int main(int argc, char** argv) {
    test_join::prepare();
    const std::vector<std::pair<const char*, void (*)()>> tests{
        {"Mono12 delivery padded rows retention ModeCmd restart reconfiguration detach", mono12_delivery_and_lifecycle},
        {"Mono12 negative controls untouched bytes and throwing callback", mono12_negative_controls},
        {"BadPixelList one-shot sessions configuration and frame invariants", bad_pixels_sessions},
        {"BadPixelList callback reentry exception and independent workers", bad_pixels_reentry_and_throw},
        {"BadPixelList detach drain registration race and lifetime pins", bad_pixels_detach_and_lifetime},
        {"BadPixelList no backend Health BIT ModeCmd or generation interference", bad_pixels_noninterference},
        {"C2 unsupported correlation futures and registration", c2_unsupported_correlation_and_futures},
        {"C2 unsupported no backend configuration acquisition BIT navigation or Health effect", c2_unsupported_no_side_effects},
        {"C2 unsupported callback reentry exceptions and lifetime pins", c2_unsupported_callback_reentry_and_exceptions},
        {"C2 unsupported concurrent Image Health and submitters", c2_unsupported_concurrency},
        {"C2 unsupported disable detach drain and Control destruction", c2_unsupported_lifecycle},
        {"C2 unsupported supported-command regression", c2_unsupported_supported_regression},
        {"Navigation acceptance callbacks and attachment sessions", navigation_acceptance_and_sessions},
        {"Navigation backend exact forwarding and receipt-only fallback", navigation_backend_forwarding},
        {"Navigation backend errors exceptions retry and preparation", navigation_backend_failures},
        {"Navigation backend submission ordering and detach drain", navigation_backend_submission_and_detach},
        {"Navigation every numeric field and boundary validation", navigation_numeric_validation},
        {"Navigation callback reentry and exception containment", navigation_callback_reentry_and_exceptions},
        {"Navigation detach drain and Control lifetime overlap", navigation_detach_and_control_overlap},
        {"Navigation concurrent reports lifecycle and configuration", navigation_concurrent_reports_and_operations},
        {"Navigation no backend Health BIT or frame interference", navigation_noninterference},
        {"ModeCmd acknowledgement idempotency and no I/O", mode_acknowledgement_no_io},
        {"ModeCmd active cancellation join and repeated acknowledgement", mode_active_cancel_join_and_repeat},
        {"ModeCmd shutdown competing operation serializations", mode_shutdown_serializations},
        {"ModeCmd active lifetime and simultaneous requests", mode_active_lifetime_and_simultaneous},
        {"ModeCmd active navigation and defect registration noninterference", mode_active_noninterference},
        {"ModeCmd fault cleanup preserves BIT completion and retirement policy", mode_fault_bit_retirement},
        {"ModeCmd state mode and every scan field validation", mode_validation_and_scan},
        {"ModeCmd observed Health and explicit recovery", mode_observed_state_and_recovery},
        {"ModeCmd callback reentry exceptions and closed channels", mode_callbacks_and_lifetime},
        {"ModeCmd serialized enable disable and CameraCommand", mode_serialized_lifecycle_and_configuration},
        {"ModeCmd detach and Control destruction overlap", mode_detach_and_control_overlap},
        {"Required metadata DiscreteStatus/SecurityAudit blocked contract and advertisement", required_metadata_contract},
        {"Required metadata blocked across observed states and recovery", required_metadata_states},
        {"Required metadata blocked under concurrent Image and Health", required_metadata_concurrency},
        {"Required metadata blocked during callback reentry and exceptions", required_metadata_reentry},
        {"Required metadata blocked through disable detach and destruction", required_metadata_lifetime},
        {"Subsystem surface inventory and registration", subsystem_surface},
        {"Subsystem lifecycle and manager-lifetime counters", subsystem_lifecycle},
        {"Subsystem independent-manager unwind drains Health", subsystem_lifecycle_unwind},
        {"Subsystem current-state mapping and history", subsystem_state_mapping},
        {"Subsystem BIT revision and sequence semantics", subsystem_counters},
        {"Subsystem coherent held batch versus C2", subsystem_coherent_batch},
        {"Subsystem no device I/O and retained bytes", subsystem_no_io},
        {"Subsystem no-I/O gated receive failure cleanup", subsystem_no_io_unwind},
        {"Subsystem callback reentry and contained exceptions", subsystem_callbacks},
        {"Subsystem shutdown drain and suffix suppression", subsystem_shutdown},
        {"Subsystem final owner release", subsystem_owners},
        {"Subsystem clock failure preserves committed state", subsystem_clock_failure},
        {"BIT surface catalogue and registration", bit_surface},
        {"BIT command validation and precedence", bit_commands},
        {"BIT configuration faults recovery and UTC observations", bit_configuration},
        {"BIT acquisition terminal and callback failures", bit_acquisition},
        {"BIT no device I/O and retained bytes", bit_no_io},
        {"BIT no-I/O gated receive failure cleanup", bit_no_io_unwind},
        {"BIT callback reentry exceptions and ownership", bit_callbacks},
        {"BIT immutable concurrent payload and detach drain", bit_concurrent_detach},
        {"BIT Health lifecycle order and independent admission", bit_health},
        {"BIT Health stale captured batch and re-enable freshness", bit_health_stale_batch},
        {"BIT Health final owner release", bit_health_owners},
        {"BIT synchronous registration detach drain", bit_registration_drain},
        {"BIT Health coherent state and contained exceptions", bit_health_coherent},
        {"BIT ordinary rejection and pool pressure", bit_nonterminal},
        {"BIT clock failure preserves prior completion", bit_clock_failure},
        {"BIT initial faults without command execution", bit_initial_faults},
        {"BIT Health clock failure preserves existing reports", bit_health_clock_failure},
        {"Health failed acquisition teardown publication", health_teardown_publication},
        {"Health shutdown scheduler-delay counterexample", health_shutdown_scheduler_delay},
        {"Health discovery and supported surface", health_surface},
        {"Health periodic lifecycle and report ordering", health_lifecycle},
        {"Health observed faults and explicit recovery", health_fault_recovery},
        {"Health configuration validity and history", health_configuration},
        {"Health timeouts drops and frame rejection", health_nonterminal},
        {"Health independent sampling without device I/O", health_no_io},
        {"Health disable and detach drain gates", health_shutdown},
        {"Health reentry and contained exceptions", health_reentry},
        {"Health final owner release and dual-worker teardown", health_owner_lifetime},
        {"ConfigSet schema and rejection without apply", config_schema_and_no_apply_on_rejection},
        {"ConfigSet shared transaction and status ordering", config_transaction_status_and_ordering},
        {"configuration failures, readback and reason mapping", config_failure_readback_and_error_mapping},
        {"status reentry, exceptions and detach drain", status_reentry_throw_and_detach},
        {"status suppression race and lifetime pins", status_suppression_and_lifetime_pins},
        {"unexpected stream stop and explicit recovery", unexpected_stop_is_a_fault_and_explicit_disable_recovers},
        {"requested cancellation before stopped result", requested_cancellation_precedes_stopped_result},
        {"transient receive timeouts continue acquisition", transient_receive_timeouts_allow_delivery},
        {"unexpected stop preserves retained buffer", unexpected_stop_preserves_retained_buffer},
        {"empty stopped diagnostic and existing I/O fault", terminal_receive_diagnostics_and_existing_errors},
        {"nested callback mutation versus external detach", nested_callback_mutation_cannot_deadlock_external_detach},
        {"image and metadata cross-provider mutation policy", image_and_metadata_callbacks_reject_cross_provider_mutations},
        {"nested metadata exception restores context", nested_metadata_exception_restores_callback_context},
        {"factory initialization and channel identity", factory_initialization_and_channel_identity},
        {"registered memory validation and affinity", buffer_validation_affinity_and_mutation},
        {"retained buffers, starvation, release recovery", retained_buffers_starvation_and_release_recovery},
        {"disable waits for callback and quiesces", disable_waits_for_callback_and_quiesces},
        {"detach preserves explicit buffer lease", detach_preserves_delivered_buffer},
        {"camera commands validate full snapshots", camera_commands_validate_full_snapshots},
        {"larger configuration requires larger buffers", larger_configuration_requires_larger_buffers},
        {"metadata callbacks and reentry rejection", metadata_callbacks_are_bounded_and_reentry_is_rejected},
        {"image callback mutations fail without deadlock", image_callback_mutations_fail_without_deadlock},
        {"unsupported surfaces return real errors", unsupported_surfaces_return_real_errors},
        {"callback exception preserves explicit lease", callback_exception_preserves_explicit_lease},
        {"control teardown detaches retained channels", destroying_control_detaches_retained_channels},
        {"old handle cannot change replacement acquisition", old_detached_handle_does_not_clear_replacement_state},
        {"drop control in callback during disable", dropping_control_in_callback_during_disable_finishes},
        {"detach drains metadata callbacks", detach_drains_metadata_callback_and_closes_admission},
        {"alternate backend padded-row repacking", alternate_backend_padded_rows_are_repacked},
        {"reject incomplete and mismatched frames", incomplete_and_mismatched_frames_are_never_published},
        {"first rejected frame cannot poison generation", rejected_first_frame_does_not_poison_generation},
        {"clock reset and regression stop publication", clock_reset_or_regression_stops_publication},
        {"partial apply failure uses actual readback", partial_apply_failure_uses_actual_readback},
        {"failed readback blocks acquisition", failed_readback_blocks_enable_even_with_sufficient_buffers},
    };
    std::size_t passed = 0;
    for (const auto& [name, run] : tests) {
        if (argc == 2 && std::string(name).find(argv[1]) == std::string::npos) continue;
        try {
            run();
            ++passed;
            std::cout << "PASS " << name << std::endl;
        } catch (const std::exception& error) {
            std::cerr << "FAIL " << name << ": " << error.what() << '\n';
            return 1;
        }
    }
    std::cout << passed << " provider tests passed\n";
    return 0;
}
