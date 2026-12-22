#include <gige_mel/provider.hpp>
#include "support/recording_multistream_backend.hpp"
#include <irmel/library/stacked-image/StackedImageChannel.h>
#include <irmel/library/stacked-image/StackedImageListener.h>
#include <algorithm>
#include <array>
#include <iostream>
#include <string_view>

namespace ir = ams::iface::irmel;
namespace b = gige_mel::backend;
namespace multi = recording_multistream;
namespace stack = recording_stack;
using namespace std::chrono_literals;
#define CHECK(e) do { if (!(e)) throw std::runtime_error(std::string{__FILE__} + ":" + std::to_string(__LINE__) + ": " #e); } while(false)

namespace {
using Type = ir::ChannelType;
using Return = ir::Return;
using Metadata = ir::ChannelMetadataCapabilityType;
using Buffer = std::shared_ptr<ir::Buffer>;
using Los = std::function<void(ir::Channel&, const ir::LOS3D_KinematicsType*)>;
using Comms = std::function<void(ir::Channel&, const ir::ChannelCommsTestRep*)>;

struct Listener final : ir::StackedImageListener {
    void onImage(const ir::Channel&, const ir::FrameHeader&, Buffer buffer) override {
        std::lock_guard lock(mutex);
        ++images;
        latest = std::move(buffer);
        changed.notify_all();
    }
    Return onImageStack(ir::Channel&, const ir::StackFrameHeader&, Buffer) override {
        ++stacks;
        return Return::Fail;
    }
    Buffer wait(unsigned count) {
        std::unique_lock lock(mutex);
        CHECK(changed.wait_for(lock, 3s, [&] { return images >= count; }));
        CHECK(images == count);
        return latest;
    }
    std::mutex mutex;
    std::condition_variable changed;
    unsigned images{};
    Buffer latest;
    std::atomic<unsigned> stacks{};
};

struct Session {
    std::shared_ptr<API_Manager> manager;
    std::shared_ptr<ir::Control> control;
    Session(std::shared_ptr<b::ICameraBackend> backend, std::string instance = "synthetic")
        : manager(gige_mel::make_api_manager({.instance = instance}, std::move(backend))),
          control(ir::getControl(instance, manager)) {
        CHECK(control && control->init() == Return::Success);
    }
    ir::Config config(Type type, std::shared_ptr<ir::ImageListener> listener = {}) const {
        for (const auto& cap : control->getCapabilities()) if (cap.getChannelTypes() == std::vector{type}) {
            ir::Config cfg;
            cfg.setChannelType(type);
            cfg.setChanID(cap.getChanID());
            cfg.setImgLstnr(std::move(listener));
            return cfg;
        }
        throw std::runtime_error("missing fixture channel");
    }
};

void no_mission_capabilities(const ir::ChannelCapability& cap) {
    for (const auto type : cap.getChannelTypes()) CHECK(type != Type::IRSTTrack && type != Type::StackedImage);
    const auto& metadata = cap.getChannelMetadataCapabilities();
    for (const auto value : {Metadata::IRSTTrackReport, Metadata::CandidateObjectMessage,
                             Metadata::CandidateObjectPreProcMessage, Metadata::RequestSystemTrackData,
                             Metadata::LOS3DKinematicsType}) CHECK(!metadata.contains(value));
}

void reject_mission(const Session& session, const std::shared_ptr<Listener>& listener, const ir::Config& foreign) {
    for (const auto& cap : session.control->getCapabilities()) no_mission_capabilities(cap);
    for (const auto type : {Type::IRSTTrack, Type::StackedImage}) {
        ir::Config cfg;
        cfg.setChannelType(type);
        CHECK(!session.control->attachChannel(cfg));
        cfg.setImgLstnr(listener);
        const auto refs = listener.use_count();
        auto id = session.config(Type::IRSTImage).getChanID();
        id.setDescriptiveLabel("fabricated mission channel");
        cfg.setChanID(id);
        CHECK(!session.control->attachChannel(cfg));
        cfg.setChanID(foreign.getChanID());
        CHECK(!session.control->attachChannel(cfg));
        for (const auto& cap : session.control->getCapabilities()) {
            cfg.setChanID(cap.getChanID());
            CHECK(!session.control->attachChannel(cfg));
        }
        CHECK(listener.use_count() == refs && listener->stacks == 0);
    }
}

// The fixed receiver fixture has a Stack companion in other tests. Here its
// descriptor explicitly disables Stack, without changing any Image route.
struct NoStackDevice final : multi::Device {
    NoStackDevice(const std::shared_ptr<multi::Recording>& r, unsigned& queries)
        : Device(r), queries_(queries) {}
    b::StackSupport stacked_image_support() const override { ++queries_; return {}; }
private:
    unsigned& queries_;
};
struct FixedBackend final : b::ICameraBackend {
    std::shared_ptr<multi::Recording> recording{std::make_shared<multi::Recording>()};
    unsigned queries{};
    std::string_view id() const noexcept override { return "recording-mission-boundary"; }
    b::Result<std::vector<b::DeviceInfo>> enumerate() override { return multi::Backend(recording).enumerate(); }
    b::Result<std::shared_ptr<b::ICameraDevice>> open(std::string_view) override {
        return std::shared_ptr<b::ICameraDevice>{std::make_shared<NoStackDevice>(recording, queries)};
    }
};

void mission_admission() {
    auto listener = std::make_shared<Listener>();
    Session foreign(std::make_shared<stack::Backend>(std::make_shared<stack::Recording>()), "foreign");
    const auto foreign_cfg = foreign.config(Type::StackedImage, listener);
    auto foreign_stack = foreign.control->attachChannel(foreign_cfg);
    CHECK(foreign_stack);
    Session absent(b::make_synthetic_backend());
    reject_mission(absent, listener, foreign_cfg);
    auto tasks = std::make_shared<recording_task::Recording>();
    Session legacy(std::make_shared<recording_task::Backend>(tasks, b::make_synthetic_backend()));
    reject_mission(legacy, listener, foreign_cfg);
    CHECK(legacy.control->detachChannel(foreign_stack) == Return::BadPointer);
    CHECK(tasks->calls.configure == 0 && tasks->calls.image == 0 && tasks->calls.stack == 0 && tasks->calls.open == 0);

    std::array<std::byte, 40> bytes{}, next{};
    auto backend = std::make_shared<FixedBackend>();
    const auto& rec = backend->recording;
    Session fixed(backend, "fixed");
    CHECK(std::ranges::count_if(fixed.control->getCapabilities(), [](const auto& cap) {
        return cap.getChannelTypes() == std::vector{Type::IRSTImage};
    }) == 3);
    const auto cfg = fixed.config(Type::IRSTImage, listener);
    CHECK(cfg.getChanID().getDescriptiveLabel() == "fixed/image/100");
    auto image = fixed.control->attachChannel(cfg);
    CHECK(image);
    const auto make_buffer = [&](auto& storage) {
        auto buffer = ir::getBuffer("fixed", fixed.manager);
        CHECK(buffer && buffer->init(storage.data(), storage.size(), 12) == Return::Success);
        CHECK(image->registerBuffer(buffer) == Return::Success);
        return buffer;
    };
    auto buffer = make_buffer(bytes);
    auto second = make_buffer(next);
    const auto queries = backend->queries;
    CHECK(queries == 1);
    const auto check_activity = [&](unsigned starts) {
        CHECK(backend->queries == queries && rec->stack_opens == 0 && rec->task_opens == 0 &&
              rec->legacy_stream_creations == 0 && rec->applies == 0);
        std::scoped_lock lock(rec->sources[0].mutex, rec->sources[1].mutex);
        CHECK(rec->sources[0].starts == starts && rec->sources[0].cancellations == 0 && rec->sources[1].starts == 0);
    };
    reject_mission(fixed, listener, foreign_cfg);
    CHECK(fixed.control->detachChannel(foreign_stack) == Return::BadPointer);
    check_activity(0);
    auto c2 = fixed.control->attachChannel(fixed.config(Type::CommandAndControl));
    auto health = fixed.control->attachChannel(fixed.config(Type::HealthAndStatus));
    auto scheduling = fixed.control->attachChannel(fixed.config(Type::Scheduling));
    CHECK(c2 && health && scheduling);
    CHECK(image->enable() == Return::Success);
    multi::deliver(rec, {100}, 101);
    CHECK(listener->wait(1) == buffer);
    const auto held = bytes;
    CHECK(std::ranges::any_of(held, [](auto byte) { return byte != std::byte{}; }));
    reject_mission(fixed, listener, foreign_cfg);
    for (const auto& channel : {image, c2, health, scheduling}) {
        no_mission_capabilities(channel->getCapabilities());
        CHECK(channel->send(ir::ChannelCommsTestReq{}).get());
    }
    multi::deliver(rec, {100}, 202);
    CHECK(listener->wait(2) == second);
    check_activity(1);
    CHECK(image->disable() == Return::Success);
    CHECK(bytes == held && next != held);
    CHECK(image->unregisterBuffer(buffer) == Return::Fail);
    CHECK(buffer->release() == Return::Success && buffer->release() == Return::Fail);
    CHECK(second->release() == Return::Success);
    CHECK(image->unregisterBuffer(buffer) == Return::Success);
    CHECK(foreign.control->detachChannel(foreign_stack) == Return::Success);
}

void stack_metadata_boundary() {
    auto rec = std::make_shared<stack::Recording>();
    auto listener = std::make_shared<Listener>();
    Session local(std::make_shared<stack::Backend>(rec));
    const auto cfg = local.config(Type::StackedImage, listener);
    auto channel = std::dynamic_pointer_cast<ir::StackedImageChannel>(local.control->attachChannel(cfg));
    CHECK(channel);
    auto token = std::make_shared<int>(17);
    Los callback = [token](auto&, auto*) { throw std::runtime_error("unexpected LOS3D dispatch"); };
    const std::weak_ptr<int> captured = token;
    token.reset();
    for (const auto& cap : local.control->getCapabilities())
        CHECK(!cap.getChannelMetadataCapabilities().contains(Metadata::LOS3DKinematicsType));
    CHECK(!channel->getCapabilities().getChannelMetadataCapabilities().contains(Metadata::LOS3DKinematicsType));
    CHECK(channel->registerMetadataCallback(callback) == Return::NotSupported);
    CHECK(channel->registerMetadataCallback(Los{}) == Return::NotSupported);
    // A sibling Control has Stack too, but this Config's full identity is foreign.
    Session foreign(std::make_shared<stack::Backend>(std::make_shared<stack::Recording>()), "foreign");
    CHECK(!foreign.control->attachChannel(cfg));
    auto c2 = foreign.control->attachChannel(foreign.config(Type::CommandAndControl));
    CHECK(c2);
    std::array<Return, 2> reentry{};
    unsigned calls{};
    auto check_reentry = [&](ir::Channel&, const ir::ChannelCommsTestRep*) {
        reentry.at(calls++) = channel->registerMetadataCallback(callback);
    };
    CHECK(channel->registerMetadataCallback(Comms{check_reentry}) == Return::Success);
    CHECK(c2->registerMetadataCallback(Comms{check_reentry}) == Return::Success);
    CHECK(channel->send(ir::ChannelCommsTestReq{}).get());
    CHECK(c2->send(ir::ChannelCommsTestReq{}).get());
    CHECK(calls == 2);
    CHECK((reentry == std::array{Return::Fail, Return::Fail}));
    CHECK(local.control->detachChannel(channel) == Return::Success);
    CHECK(channel->registerMetadataCallback(callback) == Return::Fail);
    auto replacement = std::dynamic_pointer_cast<ir::StackedImageChannel>(local.control->attachChannel(cfg));
    CHECK(replacement && replacement != channel);
    CHECK(local.control->detachChannel(channel) == Return::BadPointer);
    CHECK(replacement->registerMetadataCallback(callback) == Return::NotSupported);
    local.control.reset();
    CHECK(replacement->registerMetadataCallback(callback) == Return::Fail);
    callback = {};
    CHECK(captured.expired());
    CHECK(rec->opens == 0 && rec->image_streams == 0 && rec->applies == 0);
}
} // namespace

int main(int argc, char** argv) {
    try {
        CHECK(argc == 2);
        const std::string_view mode = argv[1];
        if (mode == "admission") mission_admission();
        else if (mode == "metadata") stack_metadata_boundary();
        else throw std::runtime_error("unknown mission test mode");
        std::cout << mode << " mission contract passed\n";
    } catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
