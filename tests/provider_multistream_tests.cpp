#include <gige_mel/provider.hpp>
#include "../src/provider_test_seams.hpp"
#include "support/recording_multistream_backend.hpp"
#include "support/profile_fov_backend.hpp"
#include "selection/profile_loader.hpp"
#include "selection/session_manager.hpp"
#include "support/deployment_fixture.hpp"
#include "public_navigation_demo.hpp"
#include <irmel/library/c2/C2Channel.h>
#include <irmel/library/health-status/HealthStatusChannel.h>
#include <irmel/library/image/ImageChannel.h>
#include <irmel/library/irmel-types/FrameHeader.h>
#include <irmel/library/stacked-image/StackedImageListener.h>
#include <iostream>
#include <limits>
#include <map>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <fstream>
#include <variant>

namespace ir = ams::iface::irmel;
namespace mel = ams::iface::mel;
namespace b = gige_mel::backend;
namespace rm = recording_multistream;
using namespace std::chrono_literals;
#define CHECK(e) do { if (!(e)) throw std::runtime_error(std::to_string(__LINE__) + ": " #e); } while (false)

namespace {
template<class Predicate> void eventually(Predicate condition) {
    const auto deadline = std::chrono::steady_clock::now() + 3s;
    while (!condition()) {
        CHECK(std::chrono::steady_clock::now() < deadline);
        std::this_thread::sleep_for(1ms);
    }
}

struct Gate {
    std::promise<void> entered;
    std::promise<void> resume;
    std::future<void> waiting{entered.get_future()};
    std::future<void> resumed{resume.get_future()};
    void block() {
        entered.set_value();
        CHECK(resumed.wait_for(4s) == std::future_status::ready);
    }
    void wait() { CHECK(waiting.wait_for(3s) == std::future_status::ready); }
    void open() { try { resume.set_value(); } catch (const std::future_error&) {} }
};

struct Frame {
    ir::FrameHeader header;
    std::vector<std::byte> bytes;
    std::shared_ptr<ir::Buffer> held;
    std::thread::id worker;
};

struct Listener final : ir::ImageListener {
    std::mutex mutex;
    std::vector<Frame> frames;
    std::function<void()> hook; // set before enable, changed only while drained
    bool retain{};
    std::atomic<bool> release_ok{true};
    void onImage(const ir::Channel&, const ir::FrameHeader& header, std::shared_ptr<ir::Buffer> buffer) override {
        const auto* data = static_cast<const std::byte*>(buffer->getImageAddress());
        const auto size = header.getWidth() * header.getHeight() * (header.getBitsPerPixel() / 8);
        {
            std::lock_guard lock(mutex);
            // Bounded consumer recordings; keep the first few for verification.
            if (frames.size() < 32) frames.push_back({header, {data, data + size}, retain ? buffer : nullptr,
                std::this_thread::get_id()});
        }
        if (!retain && buffer->release() != ir::Return::Success) release_ok = false;
        if (hook) hook();
    }
    std::size_t count() { std::lock_guard lock(mutex); return frames.size(); }
    Frame at(std::size_t i) { std::lock_guard lock(mutex); return frames.at(i); }
    void wait(std::size_t count) { eventually([&] { return this->count() >= count; }); CHECK(release_ok); }
};

struct StackListener final : ir::StackedImageListener {
    void onImage(const ir::Channel&, const ir::FrameHeader&, std::shared_ptr<ir::Buffer>) override {}
    ir::Return onImageStack(ir::Channel&, const ir::StackFrameHeader&, std::shared_ptr<ir::Buffer>) override {
        return ir::Return::Fail;
    }
};

template<class T> void error(mel::RequestFor<T> request, mel::ErrorCode code) {
    auto result = request.get();
    CHECK(!result && result.getError().getCode() == code);
}

ir::ModeCmd mode(bool tasking) {
    ir::ModeCmd cmd;
    cmd.setState(tasking ? mel::MFA_State::Operate : mel::MFA_State::Standby);
    cmd.setMode(tasking ? ir::MFA_Mode::TaskSched : ir::MFA_Mode::Unused);
    return cmd;
}

struct Session {
    std::string instance{"routing"};
    std::shared_ptr<rm::Recording> recording;
    std::vector<std::vector<std::byte>> storage; // outlives Control on unwind
    std::shared_ptr<API_Manager> manager;
    std::shared_ptr<ir::Control> control;
    // GIGE-MEL-DEPLOY-003: adopt a manager composed by the deployment factory path.
    Session(std::string name, std::shared_ptr<rm::Recording> r, std::shared_ptr<API_Manager> m)
        : instance(std::move(name)), recording(std::move(r)), manager(std::move(m)),
          control(ir::getControl(instance, manager)) {
        CHECK(control);
    }
    explicit Session(std::shared_ptr<rm::Recording> r = std::make_shared<rm::Recording>(),
                     std::vector<gige_mel::ImageRepresentationAgreement> agreements = {},
                     double pitch = 0.001)
        : recording(std::move(r)), manager(gige_mel::make_api_manager(
              {.instance = "routing", .device_id = recording ? "recording" : "synthetic-multi-0",
               .horizontal_radians_per_pixel = pitch},
              recording ? std::shared_ptr<b::ICameraBackend>(std::make_shared<rm::Backend>(recording))
                        : b::make_synthetic_multi_stream_backend(), std::move(agreements))),
              control(ir::getControl("routing", manager)) {
        CHECK(control);
    }
    const ir::ChannelCapability& cap(ir::ChannelType type, unsigned id = 0) {
        for (const auto& entry : control->getCapabilities())
            if (entry.getChannelTypes() == std::vector{type} && (!id ||
                entry.getChanID().getDescriptiveLabel() == instance + "/image/" + std::to_string(id))) return entry;
        throw std::runtime_error("missing capability");
    }
    ir::Config config(ir::ChannelType type, unsigned id = 0, std::shared_ptr<ir::ImageListener> listener = {}) {
        ir::Config cfg;
        cfg.setChannelType(type); cfg.setChanID(cap(type, id).getChanID()); cfg.setImgLstnr(std::move(listener));
        return cfg;
    }
    std::shared_ptr<ir::Buffer> buffer(void* ptr, std::size_t size) {
        auto buffer = ir::getBuffer(instance, manager);
        CHECK(buffer && buffer->init(ptr, size, 0) == ir::Return::Success);
        return buffer;
    }
    std::shared_ptr<ir::Buffer> buffer(std::size_t size) {
        return buffer(storage.emplace_back(size).data(), size);
    }
    std::shared_ptr<ir::ImageChannel> image(unsigned id, const std::shared_ptr<Listener>& listener, bool bind = true) {
        auto ch = std::dynamic_pointer_cast<ir::ImageChannel>(control->attachChannel(config(ir::ChannelType::IRSTImage, id, listener)));
        CHECK(ch);
        if (bind) CHECK(ch->registerBuffer(buffer(ch->getCapabilities().getBufferSize())) == ir::Return::Success);
        return ch;
    }
    auto c2() { return std::dynamic_pointer_cast<ir::C2Channel>(control->attachChannel(config(ir::ChannelType::CommandAndControl))); }
    auto stats() { return gige_mel::provider_statistics(manager); }
};

struct Ownership { bool live; unsigned starts, retirements; std::thread::id worker; };
Ownership ownership(const Session& s, unsigned source) {
    auto& t = s.recording->sources[source];
    std::lock_guard lock(t.mutex);
    return {t.live, t.starts, t.retirements, t.receive_owner};
}

void check_cap(const ir::ChannelCapability& cap, unsigned width, unsigned height, unsigned depth, unsigned pitch) {
    CHECK(cap.getWidth() == width && cap.getHeight() == height && cap.getBitDepth() == depth);
    CHECK(cap.getRowPitch() == pitch && cap.getImageSize() == pitch * height && cap.getBufferSize() == pitch * height);
    CHECK(cap.getFormat() == ir::PixelFormat::Mono && cap.getNumberOfBands() == 1);
    using M = ir::ChannelMetadataCapabilityType;
    CHECK((cap.getChannelMetadataCapabilities() == std::set{M::ChannelCommsTestRep, M::NavigationReportResp}));
}

template<class Sample> void check_pixels(const Frame& frame, unsigned width, unsigned height, unsigned word, Sample sample) {
    CHECK(frame.header.getWidth() == width && frame.header.getHeight() == height);
    CHECK(frame.header.getFormat() == ir::PixelFormat::Mono && frame.header.getNumBands() == 1);
    CHECK(frame.header.getBitsPerPixel() == word * 8 && frame.bytes.size() == width * height * word);
    for (unsigned y = 0; y < height; ++y) for (unsigned x = 0; x < width; ++x) {
        const auto offset = (y * width + x) * word;
        const auto v = sample(x, y, frame.header.getFrameID());
        for (unsigned byte = 0; byte < word; ++byte)
            CHECK(frame.bytes[offset + byte] == static_cast<std::byte>((v >> (8 * byte)) & 0xff));
    }
}

namespace navigation_tests {
using Callback = std::function<void(ir::Channel&, const ir::NavigationReportResp*)>;
using M = ir::ChannelMetadataCapabilityType;
using CT = ir::ChannelType;

void check_reply(const ir::NavigationReportResp& reply, std::chrono::nanoseconds time) {
    CHECK(reply.getSystemTime() == time && reply.getCommandID() == 0 && reply.getReqId() == 0);
}

void accepted(mel::RequestFor<ir::NavigationReportResp> request, std::chrono::nanoseconds time) {
    CHECK(request.wait_for(0ns) == std::future_status::ready);
    auto reply = request.get();
    if (!reply) throw std::runtime_error("expected navigation acceptance: " + reply.getError().getDescription());
    CHECK(reply.get());
    check_reply(*reply.get(), time);
}

void check_discovery(Session& s, bool supported) {
    for (const auto& cap : s.control->getCapabilities()) {
        CHECK(cap.getChannelMetadataCapabilities().contains(M::NavigationReportResp) ==
              (supported && cap.getChannelTypes() == std::vector{CT::IRSTImage}));
    }
    const auto health = s.control->attachChannel(s.config(CT::HealthAndStatus));
    const auto scheduling = s.control->attachChannel(s.config(CT::Scheduling));
    const auto stack = s.control->attachChannel(s.config(CT::StackedImage, 0, std::make_shared<StackListener>()));
    for (const auto& ch : {std::shared_ptr<ir::Channel>(s.c2()), health, scheduling, stack}) {
        CHECK(ch && !ch->getCapabilities().getChannelMetadataCapabilities().contains(M::NavigationReportResp));
    }
}

void check_no_device_work(const Session& s) {
    const auto& r = *s.recording;
    CHECK(r.opens == 1 && r.closes == 0 && r.reads == 0 && r.applies == 0 && r.legacy_stream_creations == 0);
    CHECK(r.stack_opens == 0 && r.task_opens == 0 && r.legacy_optics_calls == 0 && r.navigation_submissions == 0);
    for (unsigned i : {0u, 1u}) {
        const auto source = ownership(s, i);
        CHECK(!source.live && source.starts == 0 && source.retirements == 0);
    }
}

void receipt() {
    const std::array ids{100u, 300u, 200u}; // shared source (100/300) and separate source (200)
    std::array<std::vector<ir::NavigationReportResp>, 3> observed;
    std::array<bool, 3> valid{true, true, true};
    bool reentry_ok = false;
    Session s;
    CHECK(s.control->init("") == ir::Return::Success);
    auto listener = std::make_shared<Listener>();
    std::array channels{s.image(100, listener, false), s.image(300, listener, false), s.image(200, listener, false)};

    // Check the actual send before advertised support, so the unchanged baseline
    // must fail at the missing receipt, not at a secondary capability assertion.
    constexpr auto time = 123456789012345ns;
    const auto report = navigation_test_data(time);
    accepted(channels[0]->send(report), time);
    check_discovery(s, true);
    for (std::size_t i = 0; i < channels.size(); ++i) {
        auto& ch = channels[i];
        const auto attached = ch->getCapabilities();
        const auto& discovered = s.cap(CT::IRSTImage, ids[i]);
        CHECK(attached.getChanID().getUUID() == discovered.getChanID().getUUID());
        CHECK(attached.getChannelMetadataCapabilities() == discovered.getChannelMetadataCapabilities());
        CHECK(ch->registerMetadataCallback(Callback{}) == ir::Return::BadPointer);
        CHECK(ch->registerMetadataCallback(Callback{[&, i, expected = ch.get()](auto& sender, auto* reply) {
            valid[i] = valid[i] && &sender == expected && reply;
            if (reply) observed[i].push_back(*reply);
            if (i == 0) {
                const auto nested = channels[1]->send(navigation_test_data(time + 100ns)).get();
                reentry_ok = !nested && nested.getError().getCode() == mel::ErrorCode::InvalidState &&
                             channels[1]->registerMetadataCallback(Callback{}) == ir::Return::Fail;
                throw std::runtime_error("test consumer exception");
            }
        }}) == ir::Return::Success);
        CHECK(observed[i].empty()); // including the earlier accepted report on 100
        CHECK(ch->registerMetadataCallback(Callback{[](auto&, auto*) {}}) == ir::Return::Fail);
    }

    const auto send = [&](std::size_t i, auto stamp) {
        const std::array counts{observed[0].size(), observed[1].size(), observed[2].size()};
        accepted(channels[i]->send(navigation_test_data(stamp)), stamp);
        for (std::size_t j = 0; j < counts.size(); ++j) CHECK(observed[j].size() == counts[j] + (i == j));
        CHECK(valid[i]);
        check_reply(observed[i].back(), stamp);
    };
    send(1, time); // same report on a sibling sharing the transport
    send(2, time); // same report on a sibling on another transport
    send(0, time + 50ns);
    CHECK(reentry_ok && s.stats().callback_failures == 1);
    error(channels[0]->send(report), mel::ErrorCode::InvalidState); // backwards only on 100
    error(channels[1]->send(report), mel::ErrorCode::InvalidState); // duplicate only on 300
    auto invalid = navigation_test_data(time + 99ns);
    invalid.setLatitude(std::numeric_limits<double>::infinity());
    error(channels[1]->send(invalid), mel::ErrorCode::InvalidParameters);
    invalid = navigation_test_data(time + 99ns);
    invalid.setState(mel::PositionSolutionState::NotSet);
    error(channels[2]->send(invalid), mel::ErrorCode::InvalidParameters);
    error(channels[2]->send(navigation_test_data(0ns)), mel::ErrorCode::InvalidParameters);
    CHECK(observed[0].size() == 1 && observed[1].size() == 1 && observed[2].size() == 1);
    send(1, time + 1ns); // neither sibling acceptance nor invalid report set its baseline
    send(2, time + 2ns);
    CHECK(listener->count() == 0);
    check_no_device_work(s);
}

void ambiguous_sink() {
    auto recording = std::make_shared<rm::Recording>();
    recording->device_navigation_sink = true;
    Session s(recording);
    CHECK(s.control->init("") == ir::Return::Success);
    check_discovery(s, false);
    auto listener = std::make_shared<Listener>();
    unsigned callbacks = 0;
    for (unsigned id : {100u, 300u, 200u}) {
        auto ch = s.image(id, listener, false);
        CHECK(!ch->getCapabilities().getChannelMetadataCapabilities().contains(M::NavigationReportResp));
        CHECK(ch->registerMetadataCallback(Callback{[&](auto&, auto*) { ++callbacks; }}) == ir::Return::NotSupported);
        for (auto time : {100ns, 1ns, 100ns}) { // unsupported regardless of prior attempts
            auto request = ch->send(navigation_test_data(time));
            CHECK(request.wait_for(0ns) == std::future_status::ready);
            error(std::move(request), mel::ErrorCode::Unsupported);
        }
        CHECK(s.control->detachChannel(ch) == ir::Return::Success);
        CHECK(ch->registerMetadataCallback(Callback{}) == ir::Return::Fail);
        error(ch->send(navigation_test_data()), mel::ErrorCode::InvalidState);
    }
    CHECK(callbacks == 0 && listener->count() == 0);
    check_no_device_work(s);
}

void delivery() {
    Session s;
    CHECK(s.control->init("") == ir::Return::Success);
    auto a = std::make_shared<Listener>(), b = std::make_shared<Listener>(), c = std::make_shared<Listener>();
    a->retain = true;
    const std::array ids{100u, 300u, 200u};
    const std::array listeners{a, b, c};
    const std::array channels{s.image(100, a), s.image(300, b), s.image(200, c)};
    const auto check_frame = [&](std::size_t i, const Frame& f, unsigned id) {
        const auto& product = s.recording->declaration.products[i];
        const auto& cfg = product.configuration;
        CHECK(f.header.getFrameID() == id && f.header.getSystemTime() == std::chrono::nanoseconds{ids[i] * 1000 + id});
        CHECK(f.header.getIntegrationTime() == cfg.exposure && f.header.getColumnOffset() == cfg.offset_x && f.header.getRowOffset() == cfg.offset_y);
        CHECK(f.header.getSensorNavState().empty() && f.header.getSensorInertialState().empty());
        check_pixels(f, cfg.width, cfg.height, i ? 2 : 1, [&, i](auto x, auto y, auto native) { return rm::sample({ids[i]}, native, x, y); });
    };
    for (const auto& ch : channels) CHECK(ch->enable() == ir::Return::Success);
    for (std::size_t i = 0; i < ids.size(); ++i) {
        rm::deliver(s.recording, {ids[i]}, 1); listeners[i]->wait(1);
        check_frame(i, listeners[i]->at(0), 1);
    }
    const auto held = a->at(0);
    const auto* bytes = static_cast<const std::byte*>(held.held->getImageAddress());
    constexpr auto stamp = 987654321123456ns;
    for (const auto& ch : channels) accepted(ch->send(navigation_test_data(stamp)), stamp);
    CHECK(s.recording->reads == 0 && s.recording->applies == 0 && s.recording->legacy_stream_creations == 0);
    for (unsigned i : {0u, 1u}) {
        const auto source = ownership(s, i);
        CHECK(source.live && source.starts == 1 && source.retirements == 0);
    }
    const auto dropped = s.stats().dropped_no_buffer;
    rm::deliver(s.recording, {100}, 2);
    eventually([&] { return s.stats().dropped_no_buffer == dropped + 1; });
    CHECK(a->count() == 1 && std::equal(held.bytes.begin(), held.bytes.end(), bytes));
    CHECK(held.held->release() == ir::Return::Success);
    const auto rejected = s.stats().rejected_frames;
    rm::deliver(s.recording, {100}, 2, [](auto& descriptor, auto&) { descriptor.timestamp.valid = false; });
    eventually([&] { return s.stats().rejected_frames == rejected + 1; });
    CHECK(a->count() == 1); // An accepted report cannot stand in for a missing frame time.
    for (std::size_t i = 0; i < ids.size(); ++i) {
        rm::deliver(s.recording, {ids[i]}, 3); listeners[i]->wait(2);
        const auto before = listeners[i]->at(0), after = listeners[i]->at(1);
        check_frame(i, after, 3);
        CHECK(after.worker == before.worker && after.header.getFlags() == before.header.getFlags());
        CHECK(after.header.getHorizontalFieldOfView() == before.header.getHorizontalFieldOfView());
        CHECK(after.header.getVerticalFieldOfView() == before.header.getVerticalFieldOfView());
    }
    CHECK(a->at(1).held == held.held && held.held->release() == ir::Return::Success);
    CHECK(channels[0]->disable() == ir::Return::Success && channels[0]->enable() == ir::Return::Success);
    error(channels[0]->send(navigation_test_data(stamp)), mel::ErrorCode::InvalidState);
    accepted(channels[0]->send(navigation_test_data(stamp + 1ns)), stamp + 1ns);
    CHECK(ownership(s, 0).starts == 1 && s.stats().stream_failures == 0);
}

void retirement() {
    Session s;
    CHECK(s.control->init("") == ir::Return::Success);
    auto listener = std::make_shared<Listener>();
    const auto report = navigation_test_data(11ns);
    auto old = s.image(100, listener, false);
    Gate callback;
    std::atomic<unsigned> old_calls{0};
    std::atomic<bool> correct{false};
    bool gate_failed = false;
    std::future<mel::RequestFor<ir::NavigationReportResp>> pending;
    std::future<ir::Return> detach;
    struct OpenOnExit { Gate& gate; ~OpenOnExit() { gate.open(); } } cleanup{callback};
    CHECK(old->registerMetadataCallback(Callback{[&](auto& sender, auto* reply) {
        correct = &sender == old.get() && reply && reply->getSystemTime() == 11ns;
        ++old_calls;
    }}) == ir::Return::Success);
    pending = std::async(std::launch::async, [&] {
        auto pause = std::pair{&callback, &gate_failed};
        gige_mel::test_seams::set_configuration_response_hook([](auto point, void* context) noexcept {
            if (point == gige_mel::test_seams::ConfigurationResponsePoint::navigation_before_dispatch) {
                const auto& [gate, failed] = *static_cast<std::pair<Gate*, bool*>*>(context);
                try { gate->block(); } catch (...) { *failed = true; }
            }
        }, &pause);
        auto reply = old->send(report);
        gige_mel::test_seams::set_configuration_response_hook(nullptr, nullptr);
        return reply;
    });
    callback.wait();
    // A sibling operation can complete after reservation and before dispatch.
    auto sibling = s.image(300, listener, false);
    accepted(sibling->send(report), 11ns);
    std::promise<void> waiting;
    auto draining = waiting.get_future();
    const auto control = s.control;
    detach = std::async(std::launch::async, [control, old, signal = std::move(waiting)]() mutable {
        gige_mel::test_seams::set_configuration_response_hook([](auto point, void* context) noexcept {
            if (point == gige_mel::test_seams::ConfigurationResponsePoint::detach_waiting)
                static_cast<std::promise<void>*>(context)->set_value();
        }, &signal);
        const auto result = control->detachChannel(old);
        gige_mel::test_seams::set_configuration_response_hook(nullptr, nullptr);
        return result;
    });
    CHECK(draining.wait_for(3s) == std::future_status::ready);
    CHECK(detach.wait_for(0ns) == std::future_status::timeout && old_calls == 0);
    callback.open();
    accepted(pending.get(), 11ns);
    CHECK(detach.get() == ir::Return::Success && !gate_failed && correct && old_calls == 1);

    auto replacement = s.image(100, listener, false);
    unsigned replacement_calls = 0;
    CHECK(replacement->registerMetadataCallback(Callback{[&](auto& sender, auto* reply) {
        CHECK(&sender == replacement.get() && reply);
        ++replacement_calls;
    }}) == ir::Return::Success);
    error(old->send(navigation_test_data(99ns)), mel::ErrorCode::InvalidState);
    CHECK(old->registerMetadataCallback(Callback{}) == ir::Return::Fail);
    accepted(replacement->send(navigation_test_data(1ns)), 1ns);
    CHECK(replacement_calls == 1 && old_calls == 1);
}

void control_retirement() {
    Session s;
    CHECK(s.control->init("") == ir::Return::Success);
    auto old = s.image(100, std::make_shared<Listener>(), false);
    std::weak_ptr<ir::Control> owner = s.control;
    Gate callback;
    bool alive_after_release = false;
    std::future<mel::RequestFor<ir::NavigationReportResp>> pending;
    struct OpenOnExit { Gate& gate; ~OpenOnExit() { gate.open(); } } cleanup{callback};
    CHECK(old->registerMetadataCallback(Callback{[&](auto&, auto*) {
        callback.block();
        alive_after_release = !owner.expired();
    }}) == ir::Return::Success);
    pending = std::async(std::launch::async, [&] { return old->send(navigation_test_data(10ns)); });
    callback.wait();
    s.control.reset();
    CHECK(!owner.expired() && pending.wait_for(0ns) == std::future_status::timeout);
    callback.open();
    accepted(pending.get(), 10ns);
    CHECK(alive_after_release && owner.expired());
    error(old->send(navigation_test_data(20ns)), mel::ErrorCode::InvalidState);
    CHECK(old->registerMetadataCallback(Callback{}) == ir::Return::Fail);
    s.control = ir::getControl(s.instance, s.manager);
    CHECK(s.control && s.control->init("") == ir::Return::Success);
    auto replacement = s.image(100, std::make_shared<Listener>(), false);
    accepted(replacement->send(navigation_test_data(1ns)), 1ns);
    error(old->send(navigation_test_data(20ns)), mel::ErrorCode::InvalidState);
}

int run() {
    const std::pair<const char*, void (*)()> tests[]{
        {"fixed navigation receipt and independent sibling ordering", receipt},
        {"ambiguous device-wide navigation sink is not used or advertised", ambiguous_sink},
        {"enabled receipt leaves Image delivery and buffer ownership unchanged", delivery},
        {"detach drains reserved response and ends only its attachment session", retirement},
        {"last Control owner cannot retire during a reserved response", control_retirement},
    };
    for (const auto& [name, test] : tests) {
        try { test(); std::cout << "PASS " << name << '\n'; }
        catch (const std::exception& e) { std::cerr << "FAIL " << name << ": " << e.what() << '\n'; return 1; }
    }
    return 0;
}
} // namespace navigation_tests

void synthetic_delivery() {
    Session s(nullptr);
    CHECK(s.control->init("") == ir::Return::Success && s.control->getCapabilities().size() == 4);
    check_cap(s.cap(ir::ChannelType::IRSTImage, 100), 64, 48, 8, 64);
    check_cap(s.cap(ir::ChannelType::IRSTImage, 200), 80, 60, 12, 160);
    auto a = std::make_shared<Listener>(); auto b = std::make_shared<Listener>();
    auto ca = s.image(100, a); auto cb = s.image(200, b);
    CHECK(ca->enable() == ir::Return::Success && cb->enable() == ir::Return::Success);
    a->wait(4); b->wait(3);
    const auto fa = a->at(0), fb = b->at(0);
    check_pixels(fa, 64, 48, 1, [](auto x, auto y, auto id) { return (x + y + id) & 0xffu; });
    check_pixels(fb, 80, 60, 2, [](auto x, auto y, auto id) { return (17 * x + 31 * y + id) & 0xfffu; });
    CHECK(fa.worker != fb.worker);
    const auto period = [](const Frame& x, const Frame& y) {
        return (y.header.getSystemTime() - x.header.getSystemTime()) /
            (y.header.getFrameID() - x.header.getFrameID());
    };
    CHECK(period(fa, a->at(3)) >= 90ms && period(fa, a->at(3)) < 180ms);
    CHECK(period(fb, b->at(2)) >= 180ms && period(fb, b->at(2)) < 360ms);
    CHECK(ca->disable() == ir::Return::Success);
    auto count = a->count(); b->wait(b->count() + 1);
    CHECK(a->count() == count && cb->disable() == ir::Return::Success);
}

void discovery() {
    using namespace gige_mel::test_seams;
    Session s;
    set_discovery_hook([](DiscoveryPoint point, void*) {
        if (point == DiscoveryPoint::after_first_entry) throw std::bad_alloc{};
    }, nullptr);
    const auto failed = s.control->init("");
    set_discovery_hook(nullptr, nullptr);
    CHECK(failed == ir::Return::Fail && s.control->getCapabilities().empty());
    CHECK(s.control->init("") == ir::Return::Success && s.recording->opens == 1 && s.recording->reads == 0);
    check_cap(s.cap(ir::ChannelType::IRSTImage, 100), 8, 5, 8, 8);
    check_cap(s.cap(ir::ChannelType::IRSTImage, 300), 9, 4, 16, 18);
    check_cap(s.cap(ir::ChannelType::IRSTImage, 200), 10, 3, 12, 20);
    using Uuid = std::array<std::uint8_t, mel::UUID_SIZE>;
    auto ids = [](Session& x) {
        std::map<std::string, Uuid> map;
        std::set<Uuid> unique;
        for (const auto& cap : x.control->getCapabilities()) {
            const auto id = cap.getChanID();
            CHECK(map.emplace(id.getDescriptiveLabel(), id.getUUID()).second);
            CHECK(unique.insert(id.getUUID()).second);
        }
        CHECK(unique.size() == 7);
        return map;
    };
    Session reversed;
    std::ranges::reverse(reversed.recording->declaration.products);
    std::ranges::reverse(reversed.recording->declaration.streams);
    CHECK(reversed.control->init("") == ir::Return::Success && ids(reversed) == ids(s));
    using CT = ir::ChannelType;
    auto listener = std::make_shared<Listener>();
    CHECK(!s.control->attachChannel(s.config(CT::IRSTImage, 100)));
    auto cfg = s.config(CT::IRSTImage, 100, listener);
    auto channel = s.control->attachChannel(cfg);
    CHECK(channel && !s.control->attachChannel(cfg));
    cfg.setChannelType(CT::CommandAndControl); CHECK(!s.control->attachChannel(cfg));
    cfg.setChannelType(CT::IRSTImage); cfg.setChanID({}); CHECK(!s.control->attachChannel(cfg));
    for (unsigned fault = 0; fault < 12; ++fault) {
        Session malformed;
        auto& t = malformed.recording->declaration;
        auto& p = t.products[0];
        switch (fault) {
        case 0: t.streams[1].id = t.streams[0].id; break;
        case 1: p.id = t.products[1].id; break;
        case 2: p.source = {42}; break;
        case 3: p.representation = b::PixelRepresentation{}; break;
        case 4: p.row_stride_bytes = 7; break;
        case 5: p.span_bytes = 39; break;
        case 6:
            p.representation = b::mono16; p.configuration.width = UINT32_MAX;
            p.row_stride_bytes.reset(); p.span_bytes.reset();
            CHECK(b::validate_stream_topology(t)); // valid storage, too large for MEL size fields
            break;
        case 7: p.configuration.exposure = 0ns; break;
        case 8:
            p.representation = {{b::SampleEncoding::ieee754_float, 32, {}, b::ByteOrder::little_endian}};
            p.row_stride_bytes.reset(); p.span_bytes.reset();
            CHECK(b::validate_stream_topology(t));
            break;
        case 9:
        case 10:
            p.representation.components_per_pixel = 2;
            p.representation.layout = fault == 9 ? b::ComponentLayout::pixel_interleaved : b::ComponentLayout::planar;
            p.row_stride_bytes.reset(); p.span_bytes.reset();
            CHECK(b::validate_stream_topology(t));
            break;
        case 11:
            p.representation.sample.encoding = b::SampleEncoding::signed_integer;
            CHECK(b::validate_stream_topology(t));
            break;
        }
        CHECK(malformed.control->init("") == ir::Return::Fail && malformed.control->getCapabilities().empty());
        CHECK(malformed.recording->closes == 1);
        t = rm::topology();
        CHECK(malformed.control->init("") == ir::Return::Success && malformed.recording->opens == 2);
    }
}

void routing_and_buffers() {
    Session s;
    CHECK(s.control->init("") == ir::Return::Success);
    auto a = std::make_shared<Listener>(), b = std::make_shared<Listener>(), c = std::make_shared<Listener>();
    a->retain = true;
    auto ca = s.image(100, a, false); auto cb = s.image(300, b); auto cc = s.image(200, c);
    auto held = s.buffer(80);
    CHECK(ca->registerBuffer(held) == ir::Return::Success);
    auto alias = s.buffer(held->getImageAddress(), 80);
    CHECK(cb->registerBuffer(alias) == ir::Return::Fail && cb->registerBuffer(held) == ir::Return::Fail);
    CHECK(cb->registerBuffer(s.buffer(71)) == ir::Return::BadPointer);
    CHECK(ca->enable() == ir::Return::Success && ca->enable() == ir::Return::Success);
    rm::deliver(s.recording, {300}, 9); // before subscribing; must be retired without a callback
    rm::deliver(s.recording, {100}, 1);
    a->wait(1);
    CHECK(b->count() == 0 && s.stats().rejected_frames == 0 && s.stats().dropped_no_buffer == 0);
    CHECK(cb->enable() == ir::Return::Success && cc->enable() == ir::Return::Success);
    CHECK(ownership(s, 0).starts == 1 && ownership(s, 1).starts == 1 && s.recording->opens == 1);
    const auto bad = [&](auto change) { rm::deliver(s.recording, {100}, 2, change); };
    bad([](auto& d, auto&) { d.source = {1}; });
    bad([](auto& d, auto&) { d.product = {456}; });
    bad([](auto& d, auto&) { d.product = {200}; });
    bad([](auto& d, auto&) { ++d.stream_generation; });
    bad([](auto& d, auto&) { --d.configuration_generation; });
    bad([](auto& d, auto&) { d.row_stride_bytes = 3; });
    bad([](auto&, auto& size) { --size; });
    bad([](auto& d, auto&) { d.timestamp.valid = false; });
    bad([](auto& d, auto&) { d.status = b::FrameStatus::incomplete; });
    rm::deliver(s.recording, {100}, 2); // no available registered destination
    rm::deliver(s.recording, {300}, 10);
    rm::deliver(s.recording, {200}, 1);
    b->wait(1); c->wait(1);
    CHECK(s.stats().rejected_frames == 9 && s.stats().dropped_no_buffer == 1 && a->count() == 1);
    const auto verify = [&](unsigned product, const Frame& frame) {
        const auto t = rm::topology();
        const auto& p = *std::ranges::find(t.products, b::ImageProductId{product}, &b::ImageProductDescriptor::id);
        check_pixels(frame, p.configuration.width, p.configuration.height, p.representation == b::mono8 ? 1 : 2,
            [=](auto x, auto y, auto id) { return rm::sample({product}, id, x, y); });
        CHECK(frame.header.getIntegrationTime() == p.configuration.exposure);
        CHECK(frame.header.getColumnOffset() == p.configuration.offset_x && frame.header.getRowOffset() == p.configuration.offset_y);
        CHECK(frame.header.getHorizontalFieldOfView() == p.configuration.offset_x / 100.);
        CHECK(frame.header.getVerticalFieldOfView() == p.configuration.offset_y / 100.);
        CHECK(frame.header.getSystemTime() == std::chrono::nanoseconds{product * 1000 + frame.header.getFrameID()});
    };
    verify(100, a->at(0)); verify(300, b->at(0)); verify(200, c->at(0));
    CHECK(a->at(0).worker == b->at(0).worker && b->at(0).worker != c->at(0).worker);
    CHECK(held == a->at(0).held && held->release() == ir::Return::Success);
    rm::deliver(s.recording, {100}, 3); a->wait(2); verify(100, a->at(1));
    CHECK(ca->disable() == ir::Return::Success && s.control->detachChannel(ca) == ir::Return::Success);
    CHECK(cb->disable() == ir::Return::Success && cb->registerBuffer(alias) == ir::Return::Fail);
    CHECK(!ownership(s, 0).live && ownership(s, 0).retirements == 1 && ownership(s, 1).live);
    CHECK(cb->enable() == ir::Return::Success);
    rm::deliver(s.recording, {300}, 11, [](auto& d, auto&) { --d.configuration_generation; });
    rm::deliver(s.recording, {300}, 12); b->wait(2);
    CHECK(b->at(1).header.getFrameID() == 12 && s.stats().rejected_frames == 10);
    s.control.reset();
    CHECK(!ownership(s, 0).live && !ownership(s, 1).live && ca->enable() == ir::Return::Fail);
    const auto last = a->at(1);
    CHECK(std::equal(last.bytes.begin(), last.bytes.end(), static_cast<const std::byte*>(held->getImageAddress())));
    CHECK(held->release() == ir::Return::Success && held->release() == ir::Return::Fail);
}

void shared_word_representations() {
    Session s;
    auto& products = s.recording->declaration.products;
    // Same transport, even identical geometry and extent: only the product key
    // and complete representation distinguish these two word images.
    products[0].source = {1};
    products[2].source = {0};
    products[2].configuration = products[1].configuration;
    products[2].row_stride_bytes = products[1].row_stride_bytes;
    products[2].span_bytes = products[1].span_bytes;
    CHECK(s.control->init("") == ir::Return::Success);
    auto full = std::make_shared<Listener>(), narrow = std::make_shared<Listener>();
    full->retain = true;
    std::atomic<bool> retired_at_callback{false};
    full->hook = [&] { retired_at_callback = s.recording->sources[0].held_leases == 0; };
    auto a = s.image(300, full), b12 = s.image(200, narrow);
    CHECK(a->enable() == ir::Return::Success && b12->enable() == ir::Return::Success);
    CHECK(ownership(s, 0).starts == 1);
    rm::deliver(s.recording, {300}, 1, [](auto& d, auto&) { d.representation = b::mono12; });
    rm::deliver(s.recording, {200}, 1, [](auto& d, auto&) { d.representation = b::mono16; });
    rm::deliver(s.recording, {300}, 2, [](auto& d, auto&) { d.representation.sample.encoding = b::SampleEncoding::signed_integer; });
    rm::deliver(s.recording, {300}, 3, [](auto& d, auto&) { d.representation.sample.byte_order = b::ByteOrder::big_endian; });
    rm::deliver(s.recording, {300}, 4);
    full->wait(1);
    eventually([&] { return retired_at_callback.load(); });
    CHECK(s.stats().rejected_frames == 4 && narrow->count() == 0 && full->at(0).header.getFrameID() == 4);
    const auto frame = full->at(0);
    check_pixels(frame, 9, 4, 2, [](auto x, auto y, auto id) { return rm::sample({300}, id, x, y); });
    rm::deliver(s.recording, {300}, 5); // held Mono16 destination cannot be reused
    rm::deliver(s.recording, {200}, 2);
    narrow->wait(1);
    CHECK(s.stats().dropped_no_buffer == 1 && full->count() == 1);
    CHECK(a->disable() == ir::Return::Success && s.control->detachChannel(a) == ir::Return::Success);
    const auto* retained = static_cast<const std::byte*>(frame.held->getImageAddress());
    CHECK(std::equal(frame.bytes.begin(), frame.bytes.end(), retained));
    CHECK(frame.held->release() == ir::Return::Success);
    a = s.image(300, full, false);
    CHECK(a->registerBuffer(frame.held) == ir::Return::Success && a->enable() == ir::Return::Success);
    rm::deliver(s.recording, {300}, 6);
    full->wait(2);
    CHECK(full->at(1).held == frame.held && full->at(1).header.getFrameID() == 6);
    CHECK(a->disable() == ir::Return::Success && b12->disable() == ir::Return::Success);
    CHECK(full->at(1).held->release() == ir::Return::Success);
}

void float32_agreement() {
    using Agreement = gige_mel::ImageRepresentationAgreement;
    auto wrong = b::float32;
    wrong.sample.byte_order = b::ByteOrder::big_endian;
    auto integer = b::float32;
    integer.sample.encoding = b::SampleEncoding::unsigned_integer;
    integer.sample.significant_bits = 32;
    const Agreement a{{100}, b::float32}, c{{200}, b::float32};
    for (const auto& declarations : std::vector<std::vector<Agreement>>{
             {}, {a}, {c}, {a, {{300}, b::float32}}, {a, c, {{400}, b::float32}},
             {a, {{200}, wrong}}, {a, {{200}, integer}}, {a, c, c}}) {
        Session s(std::make_shared<rm::Recording>(), declarations);
        s.recording->declaration = rm::mixed_topology();
        for (unsigned attempt = 1; attempt <= 2; ++attempt) {
            CHECK(s.control->init("") == ir::Return::Fail && s.control->getCapabilities().empty());
            CHECK(s.recording->opens == attempt && s.recording->closes == attempt);
            CHECK(s.stats().last_error.find("Float32 publication agreement") != std::string::npos);
        }
    }
    Session integer_only;
    CHECK(integer_only.control->init("") == ir::Return::Success);
    Session overflow(std::make_shared<rm::Recording>(), {a, c});
    overflow.recording->declaration = rm::mixed_topology();
    auto& p = overflow.recording->declaration.products.front();
    p.configuration.width = UINT32_MAX / 4 + 1;
    p.configuration.height = 1;
    p.row_stride_bytes.reset(); p.span_bytes.reset();
    CHECK(b::validate_stream_topology(overflow.recording->declaration));
    CHECK(overflow.control->init("") == ir::Return::Fail && overflow.control->getCapabilities().empty());
}

void mixed_float32_routing() {
    Session s(std::make_shared<rm::Recording>(), {{{100}, b::float32}, {{200}, b::float32}});
    s.recording->declaration = rm::mixed_topology();
    CHECK(s.control->init("") == ir::Return::Success && s.recording->opens == 1);
    const auto type = ir::ChannelType::IRSTImage;
    CHECK(std::ranges::count_if(s.control->getCapabilities(), [=](const auto& c) {
        return c.getChannelTypes() == std::vector{type}; }) == 3);
    check_cap(s.cap(type, 100), 13, 3, 32, 52);
    check_cap(s.cap(type, 200), 13, 3, 32, 52);
    check_cap(s.cap(type, 300), 9, 4, 16, 18);
    auto red = std::make_shared<Listener>(), blue = std::make_shared<Listener>(), raw = std::make_shared<Listener>();
    red->retain = true;
    std::atomic<bool> retired{false};
    red->hook = [&] { retired = s.recording->sources[0].held_leases == 0; };
    auto a = s.image(100, red), b2 = s.image(200, blue), aux = s.image(300, raw);
    CHECK(a->enable() == ir::Return::Success && aux->enable() == ir::Return::Success && b2->enable() == ir::Return::Success);
    CHECK(ownership(s, 0).starts == 1 && ownership(s, 1).starts == 1);

    for (unsigned i = 0; i < 15; ++i) rm::deliver(s.recording, {100}, i + 1, [=](auto& d, auto& size) {
        switch (i) {
        case 0: d.representation.sample.encoding = b::SampleEncoding::unsigned_integer; break;
        case 1: d.representation.sample.encoding = b::SampleEncoding::signed_integer; break;
        case 2: d.representation.sample.byte_order = b::ByteOrder::big_endian; break;
        case 3: d.representation.sample.byte_order = b::ByteOrder::unspecified; break;
        case 4: d.representation.sample.significant_bits = 24; break;
        case 5: d.representation.sample.storage_bits = 64; break;
        case 6: d.representation = b::mono16; break;
        case 7: --size; break;
        case 8: d.row_stride_bytes = 51; break;
        case 9: --d.width; break;
        case 10: d.status = b::FrameStatus::incomplete; break;
        case 11: d.source = {1}; break;
        case 12: d.product = {200}; break;
        case 13: ++d.configuration_generation; break;
        case 14: d.timestamp.valid = false; break;
        }
    });
    rm::deliver(s.recording, {100}, 20);
    red->wait(1);
    eventually([&] { return retired.load(); });
    CHECK(s.stats().rejected_frames == 15 && red->at(0).header.getFrameID() == 20);
    rm::deliver(s.recording, {100}, 21, [](auto& d, auto&) { ++d.stream_generation; });
    rm::deliver(s.recording, {100}, 22); // retained destination: only this product drops
    rm::deliver(s.recording, {300}, 20);
    rm::deliver(s.recording, {200}, 20);
    raw->wait(1); blue->wait(1);
    CHECK(s.stats().rejected_frames == 16 && s.stats().dropped_no_buffer == 1);
    const auto red_frame = red->at(0), blue_frame = blue->at(0), raw_frame = raw->at(0);
    CHECK(red_frame.worker == raw_frame.worker && red_frame.worker != blue_frame.worker);
    CHECK(red_frame.bytes != blue_frame.bytes);
    check_pixels(red_frame, 13, 3, 4, [](auto x, auto y, auto id) {
        return float32_fixture::bits[(x + 3 * y + id) % float32_fixture::bits.size()]; });
    check_pixels(blue_frame, 13, 3, 4, [](auto x, auto y, auto id) {
        return float32_fixture::bits[(x + 3 * y + id + 5) % float32_fixture::bits.size()]; });
    check_pixels(raw_frame, 9, 4, 2, [](auto x, auto y, auto id) { return rm::sample({300}, id, x, y); });

    CHECK(a->disable() == ir::Return::Success && s.control->detachChannel(a) == ir::Return::Success);
    CHECK(ownership(s, 0).live && ownership(s, 0).retirements == 0);
    const auto& held = red_frame.held;
    CHECK(std::equal(red_frame.bytes.begin(), red_frame.bytes.end(), static_cast<const std::byte*>(held->getImageAddress())));
    CHECK(held->release() == ir::Return::Success);
    red->hook = [] { throw std::runtime_error("fixture Float32 callback fault"); };
    a = s.image(100, red, false);
    CHECK(a->registerBuffer(held) == ir::Return::Success && a->enable() == ir::Return::Success);
    rm::deliver(s.recording, {100}, 23);
    eventually([&] { return s.stats().callback_failures == 1; });
    CHECK(red->at(1).held == held && held->release() == ir::Return::Success);
    rm::deliver(s.recording, {300}, 24);
    raw->wait(2); // callback fault is local to product 100
    {
        auto& source = s.recording->sources[1];
        std::lock_guard lock(source.mutex);
        source.fault = true;
        source.changed.notify_all();
    }
    eventually([&] { return s.stats().stream_failures == 1; });
    rm::deliver(s.recording, {300}, 25);
    raw->wait(3); // transport 1 fault cannot retire transport 0
    CHECK(b2->disable() == ir::Return::Success && b2->enable() == ir::Return::Success);
    CHECK(ownership(s, 1).starts == 2 && ownership(s, 0).starts == 1);
    rm::deliver(s.recording, {200}, 26);
    blue->wait(2);
    CHECK(s.control->detachChannel(a) == ir::Return::Success);
    CHECK(s.control->detachChannel(aux) == ir::Return::Success);
    CHECK(s.control->detachChannel(b2) == ir::Return::Success);
}

void fault_and_standby() {
    const auto retained = std::make_shared<Listener>(); retained->retain = true;
    const auto b = std::make_shared<Listener>(), c = std::make_shared<Listener>();
    Session s;
    CHECK(s.control->init("") == ir::Return::Success);
    auto ca = s.image(100, retained), cb = s.image(300, b), cc = s.image(200, c);
    auto c2 = s.c2(); CHECK(c2);
    using CT = ir::ChannelType;
    auto stack = s.control->attachChannel(s.config(CT::StackedImage, 0, std::make_shared<StackListener>()));
    CHECK(stack && stack->registerBuffer(s.buffer(24)) == ir::Return::Success);
    auto health = std::dynamic_pointer_cast<ir::HealthStatusChannel>(s.control->attachChannel(s.config(CT::HealthAndStatus)));
    auto state = std::make_shared<std::atomic<mel::MFA_State>>(mel::MFA_State::Standby);
    CHECK(health && health->registerMetadataCallback(std::function<void(ir::Channel&, const mel::MFA_Status*)>{
        [state](auto&, auto* msg) { *state = msg->getMFAState(); }}) == ir::Return::Success);
    CHECK(health->enable() == ir::Return::Success);
    CHECK(ca->enable() == ir::Return::Success);
    s.recording->refuse_join = true;
    CHECK(cc->enable() == ir::Return::Fail && ownership(s, 1).starts == 0);
    s.recording->refuse_join = false;
    s.recording->sources[1].fail_starts = 1;
    CHECK(cc->enable() == ir::Return::Fail && ownership(s, 0).starts == 1);
    s.recording->sources[1].invalid_return = true;
    CHECK(cc->enable() == ir::Return::Fail && !ownership(s, 1).live && ownership(s, 1).retirements == 1);
    s.recording->sources[1].invalid_return = false;
    gige_mel::test_seams::set_image_startup_hook([](auto) { throw std::bad_alloc{}; });
    const auto failed_worker = cc->enable();
    gige_mel::test_seams::set_image_startup_hook(nullptr);
    CHECK(failed_worker == ir::Return::Fail && !ownership(s, 1).live && ownership(s, 1).retirements == 2);
    CHECK(cb->enable() == ir::Return::Success && cc->enable() == ir::Return::Success);
    rm::deliver(s.recording, {100}, 1); retained->wait(1);
    eventually([&] { return *state == mel::MFA_State::Operate; });
    CHECK(stack->enable() == ir::Return::Fail && s.recording->stack_opens == 0);
    error(c2->send(mode(true)), mel::ErrorCode::InvalidState);
    CHECK(s.recording->task_opens == 0);
    error(ca->send(ir::CameraCommand{}), mel::ErrorCode::Unsupported);
    error(c2->send(ir::CameraCommand{}), mel::ErrorCode::Unsupported);
    error(c2->send(ir::ConfigSetCommand{}), mel::ErrorCode::Unsupported);
    error(ca->send(mel::NavigationReport{}), mel::ErrorCode::InvalidParameters);
    CHECK(s.recording->applies == 0 && s.recording->reads == 0);

    auto& transport = s.recording->sources[1];
    { std::lock_guard lock(transport.mutex); transport.fault = true; transport.changed.notify_all(); }
    eventually([&] { return *state == mel::MFA_State::Degraded; });
    CHECK(s.stats().stream_failures == 1 && cc->enable() == ir::Return::Fail);
    rm::deliver(s.recording, {300}, 1); b->wait(1);
    CHECK(cc->disable() == ir::Return::Success && ownership(s, 0).live);
    eventually([&] { return *state == mel::MFA_State::Operate; });
    CHECK(cc->enable() == ir::Return::Success);
    rm::deliver(s.recording, {200}, 1); c->wait(1);

    // Independent clocks on a shared transport. Regression faults only 300.
    rm::deliver(s.recording, {300}, 0);
    eventually([&] { return s.stats().stream_failures == 2 && *state == mel::MFA_State::Degraded; });
    CHECK(cb->enable() == ir::Return::Fail && ca->enable() == ir::Return::Success);
    CHECK(cb->disable() == ir::Return::Success && cb->enable() == ir::Return::Fail);
    const auto f = retained->at(0);
    CHECK(c2->send(mode(false)).get() && c2->send(mode(false)).get());
    CHECK(!ownership(s, 0).live && !ownership(s, 1).live);
    eventually([&] { return *state == mel::MFA_State::Standby; });
    CHECK(ca->enable() == ir::Return::Fail); // Cannot overwrite the held buffer.
    CHECK(std::equal(f.bytes.begin(), f.bytes.end(), static_cast<const std::byte*>(f.held->getImageAddress())));
    CHECK(f.held->release() == ir::Return::Success);
    CHECK(cb->enable() == ir::Return::Success && ca->enable() == ir::Return::Success);
    rm::deliver(s.recording, {300}, 1); b->wait(2);
    CHECK(health->disable() == ir::Return::Success);
}

void concurrent_drain() {
    for (bool detach : {false, true}) {
        Session s;
        CHECK(s.control->init("") == ir::Return::Success);
        const auto a = std::make_shared<Listener>(), b = std::make_shared<Listener>(), c = std::make_shared<Listener>();
        auto ca = s.image(100, a), cb = s.image(300, b), cc = s.image(200, c);
        auto gate = std::make_shared<Gate>();
        std::future<ir::Return> retire;
        struct OpenOnExit { Gate& gate; ~OpenOnExit() { gate.open(); } } cleanup{*gate};
        const auto reentry_ok = std::make_shared<std::atomic<bool>>(false);
        std::weak_ptr<ir::Channel> peer = cb;
        std::weak_ptr<ir::Control> control = s.control;
        a->hook = [peer, control, gate, reentry_ok, r = s.recording] {
            const auto other = peer.lock(); const auto owner = control.lock();
            *reentry_ok = other && owner && other->disable() == ir::Return::Fail && owner->detachChannel(other) == ir::Return::Fail &&
                r->sources[0].held_leases == 0;
            gate->block();
        };
        CHECK(ca->enable() == ir::Return::Success && cb->enable() == ir::Return::Success && cc->enable() == ir::Return::Success);
        rm::deliver(s.recording, {100}, 1); gate->wait(); CHECK(*reentry_ok);
        rm::deliver(s.recording, {200}, 1); c->wait(1); // different worker despite the blocked listener
        retire = std::async(std::launch::async, [&, ca] {
            return detach ? s.control->detachChannel(ca) : ca->disable();
        });
        CHECK(retire.wait_for(50ms) == std::future_status::timeout);
        if (detach) eventually([&] { return !ca->sendKeepAliveRep().get(); });
        CHECK(ownership(s, 0).live && ownership(s, 0).starts == 1);
        gate->open(); CHECK(retire.get() == ir::Return::Success);
        rm::deliver(s.recording, {100}, 2); rm::deliver(s.recording, {300}, 1); b->wait(1);
        CHECK(a->count() == 1 && ownership(s, 0).starts == 1);
        auto x = std::async(std::launch::async, [&] { return cb->disable(); });
        auto y = std::async(std::launch::async, [&] { return cb->disable(); });
        CHECK(x.get() == ir::Return::Success && y.get() == ir::Return::Success && ownership(s, 0).retirements == 1);
    }
}

void detach_before_admission() {
    Gate gate;
    bool first = true; // Only this transport's worker touches the seam context.
    auto pause = [&] { if (std::exchange(first, false)) gate.block(); };
    using Pause = decltype(pause);
    gige_mel::test_seams::set_image_admission_hook([](void* context) noexcept {
        try { (*static_cast<const Pause*>(context))(); } catch (...) {}
    }, &pause);
    struct ClearHook { ~ClearHook() { gige_mel::test_seams::set_image_admission_hook(nullptr, nullptr); } } clear;
    Session s;
    struct OpenOnExit { Gate& gate; ~OpenOnExit() { gate.open(); } } cleanup{gate};
    CHECK(s.control->init("") == ir::Return::Success);
    auto a = std::make_shared<Listener>(), b = std::make_shared<Listener>();
    auto ca = s.image(100, a), cb = s.image(300, b);
    CHECK(ca->enable() == ir::Return::Success && cb->enable() == ir::Return::Success);
    rm::deliver(s.recording, {100}, 1); gate.wait();
    CHECK(s.control->detachChannel(ca) == ir::Return::Success); // not admitted; need not wait
    auto replacement = s.image(100, a);
    CHECK(replacement->enable() == ir::Return::Success);
    gate.open();
    rm::deliver(s.recording, {300}, 1); b->wait(1);
    CHECK(a->count() == 0);
    rm::deliver(s.recording, {100}, 2); a->wait(1);
    CHECK(a->at(0).header.getFrameID() == 2 && ownership(s, 0).starts == 1);
}

std::shared_ptr<rm::Recording> prepared_recording(bool whole_group = false) {
    auto r = std::make_shared<rm::Recording>();
    r->batch = std::make_shared<rm::Batch>();
    if (whole_group) r->batch->policy = b::ImageReceiverCoordination::PreparedWholeGroup;
    return r;
}

void callback_fault_and_final_owner_cases(bool prepared, bool whole_group = false) {
    {
        Session s(prepared ? prepared_recording(whole_group) : std::make_shared<rm::Recording>());
        CHECK(s.control->init("") == ir::Return::Success);
        auto a = std::make_shared<Listener>(), b = std::make_shared<Listener>();
        a->retain = true;
        a->hook = [] { throw std::runtime_error("fixture callback fault"); };
        auto ca = s.image(100, a), cb = s.image(300, b);
        CHECK(ca->enable() == ir::Return::Success && cb->enable() == ir::Return::Success);
        rm::deliver(s.recording, {100}, 1); rm::deliver(s.recording, {300}, 1);
        b->wait(1);
        CHECK(s.stats().callback_failures == 1 && ca->enable() == ir::Return::Fail && ownership(s, 0).live);
        const auto f = a->at(0);
        CHECK(ca->disable() == ir::Return::Success && ca->enable() == ir::Return::Fail);
        CHECK(std::equal(f.bytes.begin(), f.bytes.end(), static_cast<const std::byte*>(f.held->getImageAddress())));
        CHECK(f.held->release() == ir::Return::Success);
        CHECK(ca->enable() == ir::Return::Success && ownership(s, 0).starts == 1);
    }
    for (unsigned i = 0; i != 12; ++i) {
        Session s(prepared ? prepared_recording(whole_group) : std::make_shared<rm::Recording>());
        CHECK(s.control->init("") == ir::Return::Success);
        auto a = std::make_shared<Listener>(), b = std::make_shared<Listener>();
        auto ca = s.image(100, a), cb = s.image(200, b);
        const auto first = std::make_shared<Gate>(), last = std::make_shared<Gate>();
        struct OpenOnExit { Gate& a; Gate& b; ~OpenOnExit() { a.open(); b.open(); } } cleanup{*first, *last};
        auto owner = std::make_shared<std::shared_ptr<ir::Control>>();
        a->hook = [first] { first->block(); };
        b->hook = [last, owner] { last->block(); owner->reset(); };
        CHECK(ca->enable() == ir::Return::Success && cb->enable() == ir::Return::Success);
        *owner = std::move(s.control);
        rm::deliver(s.recording, {100}, 1); first->wait();
        rm::deliver(s.recording, {200}, 1); last->wait();
        if (i % 2 == 0) { first->open(); last->open(); }
        else { last->open(); first->open(); }
        eventually([&] { return !ownership(s, 0).live && !ownership(s, 1).live; });
        eventually([&] { s.control = ir::getControl("routing", s.manager); return static_cast<bool>(s.control); });
        if (prepared) CHECK(s.recording->batch->stops == 1 && s.recording->batch->receivers == 0);
        CHECK(!ca->sendKeepAliveRep().get() && !cb->sendKeepAliveRep().get());
        CHECK(s.control->init("") == ir::Return::Success && s.recording->opens == 1);
        auto again = s.image(100, std::make_shared<Listener>());
        CHECK(again->enable() == ir::Return::Success && again->disable() == ir::Return::Success);
    }
}
void callback_fault_and_final_owner() { callback_fault_and_final_owner_cases(false); }

void wait_receives(rm::Source& source, unsigned count) {
    std::unique_lock lock(source.mutex);
    CHECK(source.changed.wait_for(lock, 3s, [&] { return source.receives >= count; }));
}

void prepared_lifecycle(bool whole_group) {
    auto r = prepared_recording(whole_group);
    // Reverse discovery order, and enable the transport that will be returned
    // second. Neither numeric order nor the initiating product controls setup.
    std::ranges::reverse(r->declaration.streams);
    Session s(r);
    CHECK(r->opens == 0 && r->batch->attempts == 0 && s.control->getCapabilities().empty());
    CHECK(s.control->init("") == ir::Return::Success && r->opens == 1 && r->batch->attempts == 0);
    auto a = std::make_shared<Listener>(), b = std::make_shared<Listener>(), c = std::make_shared<Listener>();
    a->retain = true;
    auto ca = s.image(100, a), cb = s.image(200, b, false);
    CHECK(!ownership(s, 0).live && !ownership(s, 1).live && r->batch->attempts == 0);
    CHECK(cb->enable() == ir::Return::Fail && r->batch->attempts == 0);
    auto dormant = s.buffer(cb->getCapabilities().getBufferSize());
    CHECK(cb->registerBuffer(dormant) == ir::Return::Success);
    CHECK(ca->enable() == ir::Return::Success && r->batch->attempts == 1 && r->batch->starts == 1);
    CHECK((r->batch->selected == std::vector<b::StreamId>{{1}, {0}}));
    CHECK(r->batch->tokens.size() == 1 && r->batch->tokens.front() != 0);
    wait_receives(r->sources[0], 1); wait_receives(r->sources[1], 1);
    const auto w0 = ownership(s, 0).worker, w1 = ownership(s, 1).worker;
    CHECK(w0 != w1 && w0 != std::thread::id{} && w1 != std::thread::id{});
    for (unsigned id = 1; id <= 12; ++id) {
        rm::deliver(r, {200}, id);
        rm::deliver(r, {300}, id);
    }
    eventually([&] { return r->sources[0].held_leases == 0 && r->sources[1].held_leases == 0; });
    CHECK(b->count() == 0 && s.stats().delivered_frames == 0 && s.stats().dropped_no_buffer == 0);
    CHECK(std::ranges::all_of(s.storage.back(), [](std::byte value) { return value == std::byte{}; }));
    CHECK(cb->enable() == ir::Return::Success);
    auto cc = s.image(300, c); // Attach during acquisition.
    CHECK(cc->enable() == ir::Return::Success);
    rm::deliver(r, {100}, 13); rm::deliver(r, {200}, 13); rm::deliver(r, {300}, 13);
    a->wait(1); b->wait(1); c->wait(1);
    CHECK(a->at(0).worker == w0 && b->at(0).worker == w1 && c->at(0).worker == w0);
    const auto retained = a->at(0);
    CHECK(ca->disable() == ir::Return::Success && cc->disable() == ir::Return::Success);
    CHECK(ca->enable() == ir::Return::Fail && r->batch->attempts == 1);
    CHECK(ownership(s, 0).live && ownership(s, 1).live && r->batch->stops == 0);
    rm::deliver(r, {100}, 14); rm::deliver(r, {300}, 14); rm::deliver(r, {200}, 14);
    b->wait(2);
    eventually([&] { return r->sources[0].held_leases == 0; });
    CHECK(a->count() == 1 && c->count() == 1 && s.stats().dropped_no_buffer == 0);
    CHECK(cc->enable() == ir::Return::Success);
    rm::deliver(r, {300}, 15); c->wait(2);
    CHECK(c->at(1).worker == w0 && r->batch->attempts == 1);
    CHECK(cb->disable() == ir::Return::Success && cb->unregisterBuffer(dormant) == ir::Return::Success);
    CHECK(s.control->detachChannel(cc) == ir::Return::Success); // remaining subscription
    for (auto& source : r->sources) {
        std::lock_guard lock(source.mutex);
        CHECK(!source.live && source.stop_calls == (whole_group ? 0u : 1u) && source.cancellations == 1 && source.retirements == 1);
    }
    CHECK(r->batch->stops == 1 && r->batch->receivers == 0);
    if (whole_group) {
        using enum rm::Batch::Operation;
        const auto& h = r->batch->history;
        CHECK(r->batch->group_calls == 1);
        CHECK(std::ranges::equal(h, std::array{prepare, prepare, start, group_retire, stop_attempt,
                                             stop_confirmed, finalize, finalize, restore, restore}, {}, &rm::Batch::Event::operation));
        CHECK(h.front().source == 1 && h[1].source == 0);
        CHECK(std::ranges::all_of(h, [&](const auto& e) { return e.token == r->batch->tokens.front(); }));
    }
    CHECK(std::ranges::equal(retained.bytes, std::span(static_cast<const std::byte*>(retained.held->getImageAddress()), retained.bytes.size())));
    CHECK(retained.held->release() == ir::Return::Success);
    CHECK(ca->enable() == ir::Return::Success && r->batch->tokens[1] > r->batch->tokens[0]);
    rm::deliver(r, {100}, 1, [&](auto& d, auto&) { d.configuration_generation = r->batch->tokens[0]; });
    rm::deliver(r, {100}, 2); a->wait(2);
    CHECK(a->at(1).header.getFrameID() == 2 && s.stats().rejected_frames == 1);
    auto c2 = s.c2(); CHECK(c2 && c2->send(mode(false)).get());
    CHECK(r->batch->starts == 2 && r->batch->stops == 2);
    CHECK(a->at(1).held->release() == ir::Return::Success);
    s.control.reset();
    s.control = ir::getControl("routing", s.manager);
    CHECK(s.control && s.control->init("") == ir::Return::Success && r->opens == 1 && r->batch->stops == 2);
}

void prepared_rollback(bool whole_group) {
    using Policy = b::ImageReceiverCoordination;
    for (const auto policy : {Policy::PreparedAllReceivers, static_cast<Policy>(99)}) {
        auto r = prepared_recording();
        r->batch->policy = policy;
        if (policy == Policy::PreparedAllReceivers) r->declaration = {};
        Session s(r);
        CHECK(s.control->init("") == ir::Return::Fail && s.control->getCapabilities().empty());
        CHECK(r->batch->attempts == 0 && r->closes == 1);
    }
    auto r = prepared_recording(whole_group);
    Session s(r);
    CHECK(s.control->init("") == ir::Return::Success);
    auto listener = std::make_shared<Listener>();
    auto channel = s.image(100, listener);
    using Reply = rm::Batch::Reply;
    for (const auto reply : {Reply::reject, Reply::missing, Reply::extra, Reply::null_receiver}) {
        r->batch->reply = reply;
        CHECK(channel->enable() == ir::Return::Fail);
        CHECK(!ownership(s, 0).live && !ownership(s, 1).live && r->batch->receivers == 0);
        CHECK(s.stats().last_error.find(reply == Reply::reject ? "rejected complete batch" : "invalid prepared receiver set") != std::string::npos);
    }
    CHECK(r->batch->attempts == 4 && r->batch->starts == 3 && r->batch->stops == 3);
    r->batch->reply = Reply::complete;
    using Point = gige_mel::test_seams::ImageStartupPoint;
    const auto fail_auxiliary = [](Point point) {
        if (point == Point::before_auxiliary) throw std::runtime_error("fixture auxiliary startup failure");
    };
    gige_mel::test_seams::set_image_startup_hook(fail_auxiliary);
    const auto failed_auxiliary = channel->enable();
    gige_mel::test_seams::set_image_startup_hook(nullptr);
    CHECK(failed_auxiliary == ir::Return::Fail && r->batch->stops == 4 && r->batch->receivers == 0);
    CHECK(s.stats().last_error.find("auxiliary startup failure") != std::string::npos);
    gige_mel::test_seams::set_image_startup_hook([](Point point) {
        if (point == Point::before_worker) throw std::runtime_error("first prepared worker failed");
    });
    const auto failed_first = channel->enable();
    gige_mel::test_seams::set_image_startup_hook(nullptr);
    CHECK(failed_first == ir::Return::Fail && r->batch->stops == 5 && r->batch->receivers == 0);
    CHECK(s.stats().last_error.find("first prepared worker failed") != std::string::npos);
    // Existing worker-start seam fires on this thread before each creation.
    // Queue data and pause at the second: the first worker already exists but
    // may neither receive nor callback while the transaction is uncommitted.
    Gate gate;
    static thread_local std::function<void()> before_worker;
    auto start = std::async(std::launch::async, [&] {
        unsigned worker = 0;
        before_worker = [&] { if (++worker == 2) { gate.block(); throw std::runtime_error("second prepared worker failed"); } };
        gige_mel::test_seams::set_image_startup_hook([](Point point) { if (point == Point::before_worker) before_worker(); });
        const auto result = channel->enable();
        gige_mel::test_seams::set_image_startup_hook(nullptr);
        before_worker = {};
        return result;
    });
    struct OpenOnExit { Gate& gate; ~OpenOnExit() { gate.open(); } } cleanup{gate};
    gate.wait();
    rm::deliver(r, {100}, 1); rm::deliver(r, {200}, 1);
    CHECK(ownership(s, 0).worker == std::thread::id{} && ownership(s, 1).worker == std::thread::id{});
    CHECK(listener->count() == 0);
    gate.open(); CHECK(start.get() == ir::Return::Fail);
    CHECK(r->batch->starts == 6 && r->batch->stops == 6 && r->batch->receivers == 0);
    CHECK(r->sources[0].held_leases == 0 && r->sources[1].held_leases == 0 && listener->count() == 0);
    CHECK(s.stats().last_error.find("second prepared worker failed") != std::string::npos);
    CHECK(channel->enable() == ir::Return::Success);
    auto peer = s.image(200, std::make_shared<Listener>());
    gige_mel::test_seams::set_image_startup_hook(fail_auxiliary);
    const auto failed_join = peer->enable();
    gige_mel::test_seams::set_image_startup_hook(nullptr);
    CHECK(failed_join == ir::Return::Fail && r->batch->starts == 7 && r->batch->stops == 6);
    rm::deliver(r, {100}, 2); listener->wait(1);
    CHECK(listener->at(0).header.getFrameID() == 2);
    CHECK(channel->disable() == ir::Return::Success && r->batch->starts == 7 && r->batch->stops == 7);
    CHECK(std::ranges::is_sorted(r->batch->tokens) &&
          std::adjacent_find(r->batch->tokens.begin(), r->batch->tokens.end()) == r->batch->tokens.end());
    if (whole_group) {
        CHECK(r->batch->group_calls == 7);
        CHECK(std::ranges::count(r->batch->history, rm::Batch::Operation::group_retire, &rm::Batch::Event::operation) == 7);
        CHECK(ownership(s, 0).retirements == 7 && ownership(s, 1).retirements == 7);
        for (auto& source : r->sources) { std::lock_guard lock(source.mutex); CHECK(source.stop_calls == 0); }
    }
}

void prepared_faults(bool whole_group) {
    auto r = prepared_recording(whole_group);
    r->product_optics = [](auto id, const auto&) -> b::Result<std::optional<b::ImageFieldOfView>> {
        if (id.value == 300) return b::Error{b::ErrorCode::invalid_argument, "fixture refuses product FOV"};
        return std::optional{b::ImageFieldOfView{0.125, 0.25}};
    };
    Session s(r);
    CHECK(s.control->init("") == ir::Return::Success);
    using CT = ir::ChannelType;
    auto stack = s.control->attachChannel(s.config(CT::StackedImage, 0, std::make_shared<StackListener>()));
    CHECK(stack && stack->registerBuffer(s.buffer(24)) == ir::Return::Success);
    auto c2 = s.c2(); CHECK(c2);
    auto listener = std::make_shared<Listener>();
    auto primary = s.image(100, listener), peer = s.image(200, std::make_shared<Listener>()),
         auxiliary = s.image(300, std::make_shared<Listener>());
    auto health = std::dynamic_pointer_cast<ir::HealthStatusChannel>(s.control->attachChannel(s.config(CT::HealthAndStatus)));
    std::mutex health_mutex;
    std::map<std::string, std::string> observed;
    CHECK(health && health->registerMetadataCallback(std::function<void(ir::Channel&, const mel::MFA_StatusDetailed*)>{
        [&](auto&, auto* msg) {
            std::lock_guard lock(health_mutex);
            for (const auto& pair : msg->getStatus()) observed[pair.getName()] = pair.getValue();
        }}) == ir::Return::Success);
    // Drain the callback before its borrowed test state is destroyed, even on assertion failure.
    struct DrainHealth { ir::HealthStatusChannel& channel; ~DrainHealth() { (void)channel.disable(); } } drain{*health};
    const auto wait_health = [&](const char* state, const char* receivers, const char* subs, const char* faulted, const char* clocks) {
        eventually([&] {
            std::lock_guard lock(health_mutex);
            return observed["gige_mel.acquisition_state"] == state && observed["gige_mel.prepared_receivers_owned"] == receivers &&
                observed["gige_mel.image_subscriptions_owned"] == subs && observed["gige_mel.image_subscriptions_faulted"] == faulted &&
                observed["gige_mel.image_route_clock_faults"] == clocks;
        });
    };
    CHECK(health->enable() == ir::Return::Success && primary->enable() == ir::Return::Success);
    wait_health("running", "2", "1", "0", "0");
    CHECK(auxiliary->enable() == ir::Return::Fail && r->batch->attempts == 1);
    CHECK(s.stats().last_error.find("refuses product FOV") != std::string::npos);
    CHECK(stack->enable() == ir::Return::Fail && r->stack_opens == 0);
    error(c2->send(mode(true)), mel::ErrorCode::InvalidState); CHECK(r->task_opens == 0);

    rm::deliver(r, {200}, 3, [](auto& d, auto&) { d.timestamp.valid = false; });
    rm::deliver(r, {200}, 2); // Invalid initial time does not establish a baseline.
    rm::deliver(r, {200}, 1); // Valid observations prove a dormant clock regression.
    eventually([&] { return s.stats().stream_failures == 1 && r->sources[1].held_leases == 0; });
    wait_health("faulted", "2", "1", "0", "1");
    CHECK(s.stats().rejected_frames == 1 && peer->enable() == ir::Return::Fail && r->batch->starts == 1);
    rm::deliver(r, {100}, 1); listener->wait(1);
    CHECK(listener->at(0).header.getHorizontalFieldOfView() == 0.125 && listener->at(0).header.getVerticalFieldOfView() == 0.25);
    {
        auto& dormant = r->sources[1];
        std::lock_guard lock(dormant.mutex);
        dormant.fault = true;
        dormant.changed.notify_all();
    }
    eventually([&] { return s.stats().stream_failures == 2; });
    wait_health("faulted", "2", "1", "1", "1");
    CHECK(primary->enable() == ir::Return::Fail && peer->enable() == ir::Return::Fail);
    CHECK(r->batch->stops == 0 && r->batch->receivers == 2);
    error(c2->send(mode(true)), mel::ErrorCode::InvalidState);
    CHECK(c2->send(mode(false)).get() && r->batch->stops == 1);
    wait_health("idle", "0", "0", "0", "0");
    if (whole_group) {
        std::lock_guard lock(health_mutex);
        CHECK(observed["gige_mel.prepared_retirement_outcome"] == "retired");
    }
    CHECK(peer->enable() == ir::Return::Success); // Fresh clock history.
    r->batch->unresolved = true;
    r->batch->next_outcome = b::PreparedRetirementState::acquisition_unresolved;
    CHECK(peer->disable() == ir::Return::Success && r->batch->stops == 2);
    wait_health("retirement_unresolved", "0", "0", "0", "0");
    CHECK(s.stats().last_error.find("fixture transport failure") != std::string::npos &&
          s.stats().last_error.find("fixture native outcome unresolved") != std::string::npos);
    CHECK(primary->enable() == ir::Return::Fail && r->batch->starts == 2);
    error(c2->send(mode(false)), mel::ErrorCode::InvalidState);
    if (whole_group) {
        {
            std::lock_guard lock(health_mutex);
            CHECK(observed["gige_mel.prepared_retirement_outcome"] == "acquisition_unresolved");
        }
        CHECK(peer->disable() == ir::Return::Success && r->batch->stops == 2);
        CHECK(stack->enable() == ir::Return::Fail && r->stack_opens == 0);
        error(c2->send(mode(true)), mel::ErrorCode::InvalidState);
        // Health pins Control during publication. Drain it before requiring
        // a new Control; otherwise getControl may correctly return the old
        // owner with product 100 still attached.
        CHECK(health->disable() == ir::Return::Success);
        const std::weak_ptr previous(s.control);
        s.control.reset();
        CHECK(previous.expired());
        s.control = ir::getControl("routing", s.manager);
        CHECK(s.control && s.control->init("") == ir::Return::Success && r->opens == 1);
        CHECK(s.image(100, std::make_shared<Listener>())->enable() == ir::Return::Fail);
        CHECK(r->batch->stops == 2 && s.stats().last_error.find("remote cleanup skipped") != std::string::npos);
    }
}

void prepared_callback_drain(bool whole_group) {
    auto r = prepared_recording(whole_group);
    Session s(r);
    CHECK(s.control->init("") == ir::Return::Success);
    auto a = std::make_shared<Listener>(), b = std::make_shared<Listener>();
    auto ca = s.image(100, a), cb = s.image(200, b);
    Gate gate;
    std::future<ir::Return> stop, start;
    struct OpenOnExit { Gate& gate; ~OpenOnExit() { gate.open(); } } cleanup{gate};
    a->hook = [&] { gate.block(); };
    CHECK(ca->enable() == ir::Return::Success);
    rm::deliver(r, {100}, 1); gate.wait();
    stop = std::async(std::launch::async, [&] { return ca->disable(); });
    {
        auto& dormant = r->sources[1];
        std::unique_lock lock(dormant.mutex);
        CHECK(dormant.changed.wait_for(lock, 3s, [&] { return dormant.cancelled; }));
    }
    CHECK(stop.wait_for(0s) == std::future_status::timeout && r->batch->stops == 0);
    start = std::async(std::launch::async, [&] { return cb->enable(); });
    gate.open();
    CHECK(stop.get() == ir::Return::Success && start.get() == ir::Return::Success);
    CHECK(r->batch->starts == 2 && r->batch->stops == 1 && r->batch->tokens[0] != r->batch->tokens[1]);
    rm::deliver(r, {200}, 1); b->wait(1);
    CHECK(cb->disable() == ir::Return::Success && r->batch->stops == 2);
    callback_fault_and_final_owner_cases(true, whole_group);
}

void whole_group_backend() {
    using enum rm::Batch::Operation;
    using State = b::PreparedRetirementState;
    using Code = b::ErrorCode;
    constexpr std::array both{b::StreamId{0}, b::StreamId{1}};
    {
        auto r = prepared_recording(true);
        r->batch->group_companion = false;
        Session s(r);
        CHECK(s.control->init("") == ir::Return::Fail && s.control->getCapabilities().empty());
        CHECK(r->closes == 1 && r->batch->attempts == 0);
        CHECK(s.stats().last_error.find("retirement companion") != std::string::npos);
    }
    auto r = prepared_recording(true);
    auto device = rm::Backend(r).open("fixture").value();
    auto& retirement = dynamic_cast<b::IPreparedAcquisitionRetirement&>(*device);
    CHECK(!device->start_acquisition(std::span{both}.first(1), 1));
    r->batch->reply = rm::Batch::Reply::partial_setup;
    CHECK(!device->start_acquisition(both, 2));
    CHECK(std::ranges::equal(r->batch->history, std::array{prepare, finalize, restore}, {}, &rm::Batch::Event::operation));
    CHECK(!retirement.retire_prepared_acquisition(2) && r->batch->stops == 0);
    r->batch->reply = rm::Batch::Reply::complete;
    auto receivers = std::move(device->start_acquisition(both, 3)).value();
    rm::deliver(r, {200}, 1);
    auto lease = std::move(receivers[1]->receive(1s)).value();
    const std::vector bytes(lease.bytes().begin(), lease.bytes().end());
    receivers[0]->request_stop(); receivers[0]->stop(); receivers[0].reset();
    CHECK(r->batch->receivers == 2 && r->batch->stops == 0);
    rm::deliver(r, {200}, 2);
    CHECK(receivers[1]->receive(1s));
    CHECK(!device->start_acquisition(both, 4));
    CHECK(retirement.retire_prepared_acquisition(3).value().state == State::retired);
    const auto count = r->batch->history.size();
    CHECK(retirement.retire_prepared_acquisition(3).value().state == State::retired);
    CHECK(r->batch->history.size() == count && r->batch->stops == 1);
    auto next = std::move(device->start_acquisition(both, 5)).value();
    CHECK(!retirement.retire_prepared_acquisition(3) && r->batch->stops == 1);
    CHECK(receivers[1]->receive(0ms).error().code == Code::stopped);
    receivers.clear();
    rm::deliver(r, {200}, 3);
    CHECK(next[1]->receive(1s));
    next.clear(); // device still owns even when every wrapper is gone
    CHECK(r->batch->receivers == 2 && device->close() && r->batch->stops == 2);
    CHECK(device->close() && r->closes == 1 && !retirement.retire_prepared_acquisition(5));
    device.reset();
    CHECK(std::ranges::equal(lease.bytes(), bytes));

    {
        auto pending = prepared_recording(true);
        auto dev = rm::Backend(pending).open("fixture").value();
        auto& retire = dynamic_cast<b::IPreparedAcquisitionRetirement&>(*dev);
        auto group = std::move(dev->start_acquisition(both, 1)).value();
        auto waiting = std::async(std::launch::async, [&] { return group[0]->receive(3s); });
        wait_receives(pending->sources[0], 1);
        CHECK(retire.retire_prepared_acquisition(1).value().state == State::retired);
        const auto received = waiting.get();
        CHECK(!received && received.error().code == Code::stopped);
        CHECK(pending->sources[0].waiting == 0);
    }

    for (auto state : {State::acquisition_unresolved, State::cleanup_unresolved, State::control_lost}) {
        auto failure = prepared_recording(true);
        auto dev = rm::Backend(failure).open("fixture").value();
        auto& retire = dynamic_cast<b::IPreparedAcquisitionRetirement&>(*dev);
        auto group = std::move(dev->start_acquisition(both, 1)).value();
        failure->batch->next_outcome = state;
        CHECK(retire.retire_prepared_acquisition(1).value().state == state);
        const auto& h = failure->batch->history;
        const auto n = h.size();
        CHECK(std::ranges::count(h, stop_attempt, &rm::Batch::Event::operation) == (state != State::control_lost));
        CHECK(std::ranges::count(h, restore, &rm::Batch::Event::operation) == (state == State::cleanup_unresolved ? 2 : 0));
        CHECK(retire.retire_prepared_acquisition(1).value().state == state && !dev->start_acquisition(both, 2));
        group.clear();
        CHECK(!dev->close() && h.size() == n);
    }
}

struct CallbackFovMismatch : std::runtime_error { using std::runtime_error::runtime_error; };

void product_optics(bool geometry_only = false) {
    namespace fx = profile_fov_fixture;
    auto r = std::make_shared<rm::Recording>();
    auto loaded = gige_mel::selection::load_profile_module(GIGE_MEL_TEST_PRODUCT_OPTICS_MODULE);
    if (!loaded) throw std::runtime_error(loaded.error().message);
    auto native = fx::features();
    auto opened = loaded.value().profile->open(native);
    CHECK(opened && native.writes().empty());
    auto model = fx::p::retain_product_image_field_of_view(opened.value());
    CHECK(model);
    opened.value().reset();
    loaded.value().profile.reset();
    for (auto& p : r->declaration.products) {
        p.configuration = fx::initial;
        p.representation = b::mono16;
        p.row_stride_bytes = 160;
        p.span_bytes = 9600;
    }
    // Additional routed products exercise explicit absence, unknown and missing.
    for (unsigned id : {400u, 500u, 999u}) {
        auto p = r->declaration.products.back();
        p.id = {id}; p.source = {0};
        r->declaration.products.push_back(p);
    }
    using Resolution = b::Result<std::optional<b::ImageFieldOfView>>;
    std::function<Resolution()> fail;
    unsigned generation{};
    std::vector<unsigned> requests;
    r->product_optics = [&](b::ImageProductId id, const b::CameraConfiguration& c) -> Resolution {
        CHECK(c == fx::initial);
        requests.push_back(id.value);
        if (id.value != 100 && fail) return fail();
        // Negative control: product 200 shares the full configuration of 100.
        // Replace its model by the geometry-only choice without changing routing.
        const auto model_id = geometry_only && id.value == 200 ? b::ImageProductId{100} : id;
        auto result = model->product_image_field_of_view(model_id, c);
        if (result && result.value() && id.value == 300 && generation)
            result.value()->vertical_radians += 0.125; // Test-only next-generation input.
        return result;
    };
    Session s(r);
    CHECK(s.control->init("") == ir::Return::Success && r->opens == 1);
    auto c2 = s.c2();
    CHECK(c2 && !s.c2());
    auto a = std::make_shared<Listener>(), z = std::make_shared<Listener>(), x = std::make_shared<Listener>();
    auto f = std::make_shared<Listener>();
    a->retain = true;
    auto gate = std::make_shared<Gate>();
    struct OpenOnExit { Gate& gate; ~OpenOnExit() { gate.open(); } } cleanup{*gate};
    a->hook = [gate, first = true]() mutable { if (std::exchange(first, false)) gate->block(); };
    auto ca = s.image(100, a), cz = s.image(200, z), cx = s.image(300, x, false), cf = s.image(400, f);
    CHECK(cx->enable() == ir::Return::Fail && requests.empty());
    CHECK(cx->registerBuffer(s.buffer(9600)) == ir::Return::Success);
    CHECK(ca->enable() == ir::Return::Success);
    rm::deliver(r, {100}, 1); gate->wait(); a->wait(1);
    const auto saved = a->at(0);
    const auto validate = [&](const Frame& frame, unsigned id, double h, double v) {
        check_pixels(frame, 80, 60, 2, [id](auto col, auto row, auto n) { return rm::sample({id}, n, col, row); });
        if (!(std::abs(frame.header.getHorizontalFieldOfView() - h) < 1e-12 &&
              std::abs(frame.header.getVerticalFieldOfView() - v) < 1e-12))
            throw CallbackFovMismatch("unexpected callback FOV for product " + std::to_string(id));
    };
    // Independent atan2(cross, dot) edge-vector oracle for all three lenses.
    validate(saved, 100, 0.27363323832149694, 0.33096297879202810);
    const auto reject = [&](const auto& ch, std::string_view diagnostic) {
        CHECK(ch->enable() == ir::Return::Fail);
        CHECK(s.stats().last_error.find(diagnostic) != std::string::npos);
        CHECK(ownership(s, 0).live && ownership(s, 0).starts == 1 && !ownership(s, 0).retirements);
        CHECK(!ownership(s, 1).live && !ownership(s, 1).starts);
    };
    reject(s.image(500, std::make_shared<Listener>()), "Required virtual optical model missing");
    reject(s.image(999, std::make_shared<Listener>()), "Unknown virtual optics product");
    fail = [] { return b::Error{b::ErrorCode::io_error, "scripted error"}; };
    reject(cx, "scripted error");
    reject(cz, "scripted error");
    fail = []() -> Resolution { throw std::runtime_error("scripted exception"); };
    reject(cz, "scripted exception");
    fail = []() -> Resolution { throw 42; };
    reject(cx, "unknown exception");
    for (double bad : {0., -1., std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity()}) {
        fail = [bad] { return std::optional{b::ImageFieldOfView{bad, 1.}}; };
        reject(cx, "horizontal angle must be finite and positive");
        fail = [bad] { return std::optional{b::ImageFieldOfView{1., bad}}; };
        reject(cz, "vertical angle must be finite and positive");
    }
    fail = {};
    CHECK(cx->enable() == ir::Return::Success); // Join while the sibling callback is still active.
    gate->open();
    CHECK(saved.held->release() == ir::Return::Success);
    rm::deliver(r, {100}, 2); a->wait(2); // Same sibling, no restart after failures.
    const auto retained = a->at(1);
    CHECK(cz->enable() == ir::Return::Success && cf->enable() == ir::Return::Success);
    CHECK(ownership(s, 0).starts == 1 && ownership(s, 1).starts == 1);
    auto count = requests.size();
    CHECK(cx->enable() == ir::Return::Success && requests.size() == count);
    generation = 1;
    rm::deliver(r, {300}, 1); rm::deliver(r, {200}, 1); rm::deliver(r, {400}, 1);
    x->wait(1); z->wait(1); f->wait(1);
    const auto original = x->at(0);
    validate(original, 300, 0.29953176373852824, 0.33455705395770174);
    validate(z->at(0), 200, 0.32055249558880955, 0.35747380168564996);
    validate(f->at(0), 400, 0.08, 0.06);
    CHECK(retained.worker == original.worker && original.worker != z->at(0).worker);
    CHECK(requests.size() == count && cx->disable() == ir::Return::Success && cx->enable() == ir::Return::Success);
    CHECK(requests.size() == ++count && requests.back() == 300);
    rm::deliver(r, {300}, 2); x->wait(2);
    validate(x->at(1), 300, 0.29953176373852824, 0.45955705395770174);
    validate(original, 300, 0.29953176373852824, 0.33455705395770174);
    CHECK(c2->send(mode(false)).get());
    CHECK(s.control->detachChannel(cx) == ir::Return::Success);
    c2.reset(); ca.reset(); cz.reset(); cx.reset(); cf.reset(); s.control.reset(); s.manager.reset();
    CHECK(r->closes == 1 && r->legacy_optics_calls == 0 && requests.size() == count);
    CHECK(std::equal(retained.bytes.begin(), retained.bytes.end(),
                     static_cast<const std::byte*>(retained.held->getImageAddress())));
    CHECK(retained.held->release() == ir::Return::Success);
    validate(retained, 100, 0.27363323832149694, 0.33096297879202810);
    std::cout << "Virtual callback radians 100=(0.27363323832149694,0.33096297879202810) "
                 "300=(0.29953176373852824,0.33455705395770174) 200=(0.32055249558880955,0.35747380168564996) "
                 "400=(0.08,0.06)\n";

    Session overflow(r, {}, std::numeric_limits<double>::max());
    CHECK(overflow.control->init("") == ir::Return::Success);
    CHECK(overflow.image(400, std::make_shared<Listener>())->enable() == ir::Return::Fail);
    CHECK(overflow.stats().last_error.find("session pitch: horizontal angle") != std::string::npos);
    CHECK(ownership(overflow, 0).starts == 1 && r->legacy_optics_calls == 0);
}
} // namespace
#include "provider_timing_tests.inc"
#include "provider_deployment_agreement_tests.inc"

#include "provider_static_optical_tests.inc"
#include "provider_optional_metadata_tests.inc"

int main(int argc, char** argv) {
    if (argc == 2 && std::string_view(argv[1]) == "optional-metadata") return optional_tests::run();
    if (argc == 2 && std::string_view(argv[1]) == "optical-lifecycle") return optical_tests::run_lifecycle();
    if (argc == 2 && std::string_view(argv[1]) == "static-defects") return optical_tests::run_static_defects();
    if (argc == 2 && std::string_view(argv[1]) == "navigation") return navigation_tests::run();
    if (argc == 2 && std::string_view(argv[1]) == "timing") {
        const std::pair<const char*, void (*)()> tests[]{
            {"timing admission, strict schema, scopes and no native effects on rejection", timing_tests::admission_and_validation},
            {"timing stopped transaction, authoritative readback, correlation and Health", timing_tests::stopped_transaction},
            {"timing partial failures, quantization, invalid readback and explicit recovery", timing_tests::failures_and_recovery},
            {"timing prepared ownership, Stack/task exclusion, restart freeze and fence",
             [] { timing_tests::acquisition_integration(false); }},
            {"timing whole-group ownership, restart freeze and unresolved fence",
             [] { timing_tests::acquisition_integration(true); }},
            {"timing independent restart and native drift refusal", timing_tests::independent_restart_and_drift},
            {"timing concurrency, Health during apply/readback and callback reentry", timing_tests::concurrency},
            {"timing rejected recovery: first setter", [] { timing_tests::rejected_recovery(timing_tests::Fault::first_setter, true); }},
            {"timing rejected recovery: later setter", [] { timing_tests::rejected_recovery(timing_tests::Fault::later_setter); }},
            {"timing rejected recovery: valid quantization", [] { timing_tests::rejected_recovery(timing_tests::Fault::quantize); }},
            {"timing rejected recovery: apply exception", [] { timing_tests::rejected_recovery(timing_tests::Fault::apply_throw_after_write); }},
            {"timing rejected recovery: repeated invalid readback", [] { timing_tests::rejected_recovery(timing_tests::Fault::missing_readback); }},
            {"timing fixed-field baseline and retirement authority ordering", timing_tests::recovery_authority_order},
        };
        bool passed = true;
        for (const auto& [name, test] : tests) {
            try { test(); std::cout << "PASS " << name << '\n'; }
            catch (const std::exception& e) { std::cerr << "FAIL " << name << ": " << e.what() << '\n'; passed = false; }
        }
        if (!passed) return 1;
        std::cout << "MSTREAM007_TIMING_COMPLETE 13 scenarios\n";
        return 0;
    }
    // GIGE-MEL-DEPLOY-003-R1: focused Health observation and cleanup regression.
    if (argc == 2 && std::string_view(argv[1]) == "timing-health-r1") {
        const std::pair<const char*, void (*)()> tests[]{
            {"timing Health observer and barrier cleanup after a failed assertion", timing_tests::failure_cleanup},
            {"timing concurrency with a forced in-flight Health sample", timing_tests::concurrency},
        };
        for (const auto& [name, test] : tests) {
            try { test(); std::cout << "PASS " << name << '\n'; }
            catch (const std::exception& e) { std::cerr << "FAIL " << name << ": " << e.what() << '\n'; return 1; }
        }
        std::cout << "DEPLOY003R1_TIMING_HEALTH_COMPLETE 2 scenarios\n";
        return 0;
    }
    if (argc == 2 && std::string_view(argv[1]) == "prepared") {
        try {
            for (bool whole_group : {false, true}) {
                prepared_lifecycle(whole_group); std::cout << "PASS prepared batch, dormancy, independent subscriptions and final retirement\n";
                prepared_rollback(whole_group); std::cout << "PASS prepared declaration, malformed returns and staged worker rollback\n";
                prepared_faults(whole_group); std::cout << "PASS prepared dormant clock/transport faults, Health and uncertainty fence\n";
                prepared_callback_drain(whole_group); std::cout << "PASS prepared callback drain, concurrent enable and final Control release\n";
            }
            whole_group_backend(); std::cout << "PASS explicit whole-group token ownership, ordering, leases and failure outcomes\n";
            return 0;
        } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
    }
    if (argc == 2 && std::string_view(argv[1]) == "deployment") return deployment_agreements::run();
    if (argc == 2 && std::string_view(argv[1]) == "optics") {
        try { product_optics(); return 0; }
        catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
    }
    if (argc == 2 && std::string_view(argv[1]) == "optics-geometry-only") {
        try { product_optics(true); }
        catch (const CallbackFovMismatch& e) {
            std::cout << "Expected negative control: " << e.what() << '\n';
            return std::string_view(e.what()) == "unexpected callback FOV for product 200" ? 0 : 1;
        } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
        std::cerr << "Geometry-only optics unexpectedly passed the product callback oracle\n";
        return 1;
    }
    const std::pair<const char*, void (*)()> tests[]{
        {"synthetic MEL delivery, Mono8/Mono12 bytes and cadence", synthetic_delivery},
        {"atomic product discovery, UUIDs and attachment admission", discovery},
        {"shared receiver, frame admission, buffer isolation and retained bytes", routing_and_buffers},
        {"shared transport Mono12/Mono16 descriptor integrity and buffer reuse", shared_word_representations},
        {"Float32 publication requires a complete, exact per-product agreement", float32_agreement},
        {"Float32/Mono16 byte-exact shared receiver routing, independent pools and faults", mixed_float32_routing},
        {"partial startup, transport and clock faults, Health and Standby", fault_and_standby},
        {"concurrent transport workers and independent callback drain", concurrent_drain},
        {"detach before callback admission rejects old enable generation", detach_before_admission},
        {"callback exceptions and final Control pin retirement", callback_fault_and_final_owner},
    };
    for (const auto& [name, test] : tests) {
        try { test(); std::cout << "PASS " << name << '\n'; }
        catch (const std::exception& e) { std::cerr << "FAIL " << name << ": " << e.what() << '\n'; return 1; }
    }
}