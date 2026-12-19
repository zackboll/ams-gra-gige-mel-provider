// SDK-free configuration response admission against an independent device.
#include <gige_mel/provider.hpp>
#include "provider_test_seams.hpp"
#include "support/contract_fixture_camera.hpp"

#include <irmel/library/c2/C2Channel.h>
#include <irmel/library/image/ImageChannel.h>
#include <irmel/library/irmel-types/Control.h>
#include <irmel/library/irmel-types/ImageListener.h>

#include <chrono>
#include <cstdint>
#include <functional>
#include <future>
#include <iostream>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace ir = ams::iface::irmel;
namespace mel = ams::iface::mel;
namespace b = gige_mel::backend;
namespace seams = gige_mel::test_seams;
using namespace std::chrono_literals;

namespace {

#define CHECK(expr) do { if (!(expr)) throw std::runtime_error(std::string(__func__) + ": " #expr); } while (false)
constexpr auto watchdog = 5s;
using Point = seams::ConfigurationResponsePoint;
using StatusCallback = std::function<void(ir::Channel&, const ir::CommandStatus*)>;
using CameraCallback = std::function<void(ir::Channel&, const ir::CameraCommandResp*)>;

template<class T> auto settle(mel::RequestFor<T> result) {
    CHECK(result.wait_for(0s) == std::future_status::ready);
    return result.get();
}

struct Gate {
    std::promise<void> entered, release;
    std::future<void> arrival{entered.get_future()}, resume{release.get_future()};
    bool expired{}; // Written by the held thread, read after joining.
    void hold() noexcept {
        entered.set_value();
        expired = resume.wait_for(watchdog) != std::future_status::ready;
    }
    void wait() { CHECK(arrival.wait_for(watchdog) == std::future_status::ready); }
};

struct GateRelease {
    Gate& gate;
    bool opened{};
    void open() { if (!opened) { gate.release.set_value(); opened = true; } }
    ~GateRelease() { open(); }
};

struct SubmissionHook {
    Point point;
    Gate& gate;
    explicit SubmissionHook(Point target, Gate& held) : point(target), gate(held) {
        seams::set_configuration_response_hook([](Point reached, void* self) noexcept {
            auto& hook = *static_cast<SubmissionHook*>(self);
            if (reached == hook.point) hook.gate.hold();
        }, this);
    }
    ~SubmissionHook() { seams::set_configuration_response_hook(nullptr, nullptr); }
};

// First event must be the drain reaching a nonzero reservation, not detach
// returning. Do not infer progress from a sleep or from detach being scheduled.
struct DetachObservation {
    std::promise<bool> first;
    bool draining{};
    ir::Return run(ir::Control& control, const std::shared_ptr<ir::Channel>& channel) {
        seams::set_configuration_response_hook([](Point reached, void* self) noexcept {
            if (reached != Point::detach_waiting) return;
            auto& observer = *static_cast<DetachObservation*>(self);
            observer.draining = true;
            observer.first.set_value(true);
        }, this);
        const auto result = control.detachChannel(channel);
        seams::set_configuration_response_hook(nullptr, nullptr);
        if (!draining) first.set_value(false);
        return result;
    }
};

class Listener final : public ir::ImageListener {
    void onImage(const ir::Channel&, const ir::FrameHeader&, std::shared_ptr<ir::Buffer>) override {}
};

struct Fixture {
    std::shared_ptr<contract_fixture::Observation> observed{std::make_shared<contract_fixture::Observation>()};
    std::shared_ptr<API_Manager> manager;
    std::shared_ptr<ir::Control> control;
    std::shared_ptr<ir::C2Channel> c2;
    std::shared_ptr<ir::ImageChannel> image;
    unsigned initial_reads{};

    Fixture() {
        gige_mel::ProviderSettings settings;
        settings.instance = "configuration-response";
        settings.device_id = contract_fixture::device_id;
        settings.timestamp_domain = b::ClockDomain::device;
        manager = gige_mel::make_api_manager(settings, contract_fixture::make_backend({}, observed));
        control = ir::getControl(settings.instance, manager);
        CHECK(control && control->init() == ir::Return::Success);
        c2 = attach<ir::C2Channel>(ir::ChannelType::CommandAndControl);
        image = attach<ir::ImageChannel>(ir::ChannelType::IRSTImage);
        initial_reads = observed->readbacks;
    }
    template<class T> std::shared_ptr<T> attach(ir::ChannelType type) {
        for (const auto& capability : control->getCapabilities()) {
            if (capability.getChannelTypes() != std::vector{type}) continue;
            ir::Config config;
            config.setChanID(capability.getChanID());
            config.setChannelType(type);
            if (type == ir::ChannelType::IRSTImage) config.setImgLstnr(std::make_shared<Listener>());
            auto channel = std::dynamic_pointer_cast<T>(control->attachChannel(config));
            CHECK(channel);
            return channel;
        }
        throw std::runtime_error("missing advertised channel");
    }
    void retire() {
        control.reset();
        image.reset();
        c2.reset();
        manager.reset();
        CHECK(observed->devices_retired == 1 && observed->backends_retired == 1);
    }
    void check_io(unsigned attempts) {
        CHECK(observed->applies == attempts && observed->readbacks == initial_reads + attempts);
    }
};

ir::CameraCommand camera(std::uint32_t id, std::uint32_t width = 96) {
    ir::CameraCommand command;
    command.setCommandID(id);
    command.setWidth(width);
    command.setHeight(64);
    command.setFrameRate(30);
    command.setIntegrationTime(1ms);
    return command;
}

ir::ConfigSetCommand config(std::uint32_t id, std::uint32_t width = 96) {
    ir::ConfigSetCommand command;
    command.setCommandID(id);
    command.setConfig(R"({"schema":"gige-mel.camera-config","version":1,"width":)" + std::to_string(width) +
        R"(,"height":64,"offset_x":0,"offset_y":0,"frame_rate_hz":30,"exposure_ns":1000000})");
    return command;
}

enum class Request { config_set, c2_camera, image_camera };

void check_invalid_state(const auto& result) {
    CHECK(!result && result.getError().getCode() == mel::ErrorCode::InvalidState);
}

void check_camera(const ir::CameraCommandResp& reply, std::uint32_t id, bool success) {
    CHECK(reply.getCommandID() == id && reply.getCommandSuccess() == success && reply.getSize() == 0);
}

void send(Fixture& f, Request request, std::uint32_t id, bool detached = false) {
    if (request == Request::config_set) {
        auto result = settle(f.c2->send(config(id)));
        if (detached) check_invalid_state(result);
        else CHECK(result && *result.get() == ir::Return::Success);
    } else {
        auto result = settle(request == Request::c2_camera ? f.c2->send(camera(id)) : f.image->send(camera(id)));
        if (detached) check_invalid_state(result);
        else { CHECK(result); check_camera(*result.get(), id, true); }
    }
}

void detach_before_submission(Request request) {
    Fixture f;
    unsigned responses = 0;
    CHECK(f.c2->registerMetadataCallback(StatusCallback{[&](auto&, auto*) { ++responses; }}) == ir::Return::Success);
    CHECK(f.image->registerMetadataCallback(CameraCallback{[&](auto&, auto*) { ++responses; }}) == ir::Return::Success);
    Gate held;
    auto sender = std::async(std::launch::async, [&] {
        SubmissionHook hook(Point::before_admission, held);
        send(f, request, 42, true);
    });
    GateRelease release{held};
    held.wait();
    std::shared_ptr<ir::Channel> target = request == Request::image_camera
        ? std::static_pointer_cast<ir::Channel>(f.image) : f.c2;
    CHECK(f.control->detachChannel(target) == ir::Return::Success);
    release.open();
    sender.get();
    CHECK(!held.expired && responses == 0);
    CHECK(f.image->getCapabilities().getWidth() == 80); // No config mutation.
    f.check_io(0);
    target.reset();
    f.retire();
}

// Run once per response recipient. For C2 CameraCommand there can be two
// independent detach obligations, both of which must exist before Image entry.
bool detach_before_dispatch(Request request, bool retire_image, bool registered) {
    Fixture f;
    constexpr auto id = std::numeric_limits<std::uint32_t>::max();
    std::vector<std::pair<ir::Channel*, std::uint32_t>> responses;
    if (registered) {
        CHECK(f.c2->registerMetadataCallback(StatusCallback{[&](auto& channel, auto* response) {
            responses.emplace_back(&channel, response->getCommandID());
        }}) == ir::Return::Success);
        CHECK(f.image->registerMetadataCallback(CameraCallback{[&](auto& channel, auto* response) {
            responses.emplace_back(&channel, response->getCommandID());
        }}) == ir::Return::Success);
    }
    Gate held;
    DetachObservation observer;
    auto sender = std::async(std::launch::async, [&] {
        SubmissionHook hook(Point::before_dispatch, held);
        send(f, request, id);
    });
    std::future<ir::Return> detach;
    GateRelease release{held};
    held.wait();
    CHECK(f.image->getCapabilities().getWidth() == 96); // Apply/readback already committed.
    std::shared_ptr<ir::Channel> target = retire_image ? std::static_pointer_cast<ir::Channel>(f.image) : f.c2;
    auto first = observer.first.get_future();
    detach = std::async(std::launch::async, [&] { return observer.run(*f.control, target); });
    CHECK(first.wait_for(watchdog) == std::future_status::ready);
    const bool drained = first.get();
    CHECK(!settle(target->sendKeepAliveRep())); // Admission closed, even during drain.
    release.open();
    sender.get();
    CHECK(detach.get() == ir::Return::Success && !held.expired);
    send(f, request, id - 1, request != Request::c2_camera || !retire_image);
    std::vector<std::pair<ir::Channel*, std::uint32_t>> expected;
    if (registered && request != Request::config_set) expected.emplace_back(f.image.get(), id);
    if (registered && request != Request::image_camera) expected.emplace_back(f.c2.get(), id);
    if (request == Request::c2_camera && retire_image && registered) expected.emplace_back(f.c2.get(), id - 1);
    f.check_io(request == Request::c2_camera && retire_image ? 2 : 1);
    const bool passed = drained == registered && responses == expected;
    if (!passed) std::cerr << "request=" << static_cast<int>(request) << " retire_image=" << retire_image
                           << " drain=" << drained << " responses=" << responses.size() << '/' << expected.size() << '\n';
    target.reset();
    f.retire();
    return passed;
}

void overlap_and_retire() {
    Fixture f;
    Gate held;
    ir::CommandStatus overlapping_status, first_status;
    ir::CameraCommandResp overlapping_reply, first_reply;
    unsigned image_calls = 0, status_calls = 0;
    bool reentry_ok = false;
    CHECK(f.c2->registerMetadataCallback(StatusCallback{[&](auto&, auto* status) {
        ++status_calls;
        (status->getCommandID() == 0 ? first_status : overlapping_status) = *status;
    }}) == ir::Return::Success);
    CHECK(f.image->registerMetadataCallback(CameraCallback{[&](auto& image, auto* reply) {
        ++image_calls;
        if (reply->getCommandID() == 0) {
            first_reply = *reply;
            const auto keepalive = settle(image.sendKeepAliveRep());
            const auto rejected = settle(f.c2->send(config(61)));
            reentry_ok = &image == f.image.get() && keepalive && !rejected &&
                rejected.getError().getCode() == mel::ErrorCode::InvalidState &&
                f.control->detachChannel(f.image) == ir::Return::Fail;
            held.hold();
            throw std::runtime_error("consumer exception during camera response");
        }
        overlapping_reply = *reply;
    }}) == ir::Return::Success);
    const auto failures = gige_mel::provider_statistics(f.manager).callback_failures;
    auto sender = std::async(std::launch::async, [&] { send(f, Request::c2_camera, 0); });
    GateRelease release{held};
    held.wait();
    CHECK(f.c2->registerMetadataCallback(StatusCallback{}) == ir::Return::BadPointer);
    CHECK(f.image->registerMetadataCallback(CameraCallback{[](auto&, auto*) {}}) == ir::Return::Fail);
    // The independent requests finish while the earlier Image callback is held.
    // The fixture writes ROI/rate before rejecting its too-long exposure.
    auto partial = camera(11, 100);
    partial.setIntegrationTime(40ms);
    auto reply = settle(f.image->send(partial));
    CHECK(reply);
    check_camera(*reply.get(), 11, false);
    check_camera(overlapping_reply, 11, false);
    CHECK(f.image->getCapabilities().getWidth() == 100); // Actual, not rollback.
    const auto observed_width = f.image->getCapabilities().getWidth();
    const auto invalid = settle(f.c2->send(config(12, 0)));
    CHECK(!invalid && invalid.getError().getCode() == mel::ErrorCode::InvalidParameters);
    CHECK(overlapping_status.getCommandID() == 12 && overlapping_status.getState() == ir::CommandState::Rejected);
    CHECK(f.image->getCapabilities().getWidth() == observed_width && image_calls == 2 && status_calls == 1);
    f.check_io(2);

    std::weak_ptr<ir::Control> retired = f.control;
    f.control.reset(); // The synchronous sender must still hold its pin.
    CHECK(!retired.expired());
    release.open();
    sender.get();
    CHECK(retired.expired() && !settle(f.image->sendKeepAliveRep()) && !settle(f.c2->sendKeepAliveRep()));
    CHECK(!held.expired && reentry_ok && image_calls == 2 && status_calls == 2);
    check_camera(first_reply, 0, true);
    CHECK(first_status.getCommandID() == 0 && first_status.getState() == ir::CommandState::Accepted);
    CHECK(gige_mel::provider_statistics(f.manager).callback_failures == failures + 1);
    f.retire();
}

void late_registration_has_no_replay() {
    Fixture f;
    Gate held;
    unsigned statuses = 0;
    std::uint32_t seen = 0;
    auto sender = std::async(std::launch::async, [&] {
        SubmissionHook hook(Point::before_dispatch, held);
        send(f, Request::config_set, 1);
    });
    GateRelease release{held};
    held.wait();
    CHECK(f.c2->registerMetadataCallback(StatusCallback{[&](auto&, auto* status) {
        ++statuses;
        seen = status->getCommandID();
    }}) == ir::Return::Success);
    release.open();
    sender.get();
    CHECK(!held.expired && statuses == 0);
    send(f, Request::config_set, 2);
    CHECK(statuses == 1 && seen == 2);
    f.check_io(2);
    f.retire();
}

void detach_during_first_response() {
    Fixture f;
    Gate held;
    bool saw_image = false;
    unsigned statuses = 0;
    CHECK(f.image->registerMetadataCallback(CameraCallback{[&](auto&, auto*) {
        held.hold();
        saw_image = true;
        throw std::runtime_error("intentional Image callback failure");
    }}) == ir::Return::Success);
    CHECK(f.c2->registerMetadataCallback(StatusCallback{[&](auto&, auto* status) {
        if (saw_image && status->getCommandID() == 90 && status->getState() == ir::CommandState::Accepted) ++statuses;
    }}) == ir::Return::Success);
    auto sender = std::async(std::launch::async, [&] { send(f, Request::c2_camera, 90); });
    DetachObservation observer;
    auto first = observer.first.get_future();
    std::future<ir::Return> detach;
    GateRelease release{held};
    held.wait();
    detach = std::async(std::launch::async, [&] { return observer.run(*f.control, f.c2); });
    CHECK(first.wait_for(watchdog) == std::future_status::ready && first.get());
    release.open();
    sender.get();
    CHECK(detach.get() == ir::Return::Success && !held.expired && statuses == 1);
    CHECK(gige_mel::provider_statistics(f.manager).callback_failures == 1);
    f.check_io(1);
    f.retire();
}

} // namespace

int main() try {
    for (const auto request : {Request::config_set, Request::c2_camera, Request::image_camera}) detach_before_submission(request);
    bool passed = detach_before_dispatch(Request::config_set, false, true);
    passed &= detach_before_dispatch(Request::c2_camera, false, true);
    passed &= detach_before_dispatch(Request::c2_camera, true, true);
    passed &= detach_before_dispatch(Request::image_camera, true, true);
    passed &= detach_before_dispatch(Request::config_set, false, false);
    CHECK(passed);
    overlap_and_retire();
    late_registration_has_no_replay();
    detach_during_first_response();
    std::cout << "PASS configuration response admission, correlation and retirement\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}