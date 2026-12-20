// Installed qualification only. Uses pinned MEL interfaces and independent
// wire observations, never provider internals, adapter hooks or test time.
#include <gige_mel/provider.hpp>
#include <irmel/library/c2/C2Channel.h>
#include <irmel/library/irmel-types/Buffer.h>
#include <irmel/library/irmel-types/ImageListener.h>

#include "aravis_multistream_wire.hpp"
#include "deployment_fixture.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <dlfcn.h>
#include <iostream>
#include <thread>

namespace {
namespace ir = ams::iface::irmel;
namespace wire = aravis_multistream_wire;
namespace df = deployment_fixture;
namespace fs = std::filesystem;
using namespace std::chrono_literals;

void require(bool ok, std::string_view message) { if (!ok) throw std::runtime_error(std::string(message)); }

class Library final {
public:
    explicit Library(const fs::path& path, int flags = RTLD_NOW | RTLD_LOCAL) : handle_(dlopen(path.c_str(), flags)) {
        if (!handle_) throw std::runtime_error(dlerror());
    }
    ~Library() { dlclose(handle_); }
    Library(const Library&) = delete;
    Library& operator=(const Library&) = delete;
    template<class T> T symbol(const char* name) const {
        auto* address = dlsym(handle_, name);
        require(address != nullptr, name);
        return reinterpret_cast<T>(address);
    }
private:
    void* handle_;
};

struct Factories {
    decltype(&getAPI_Manager) manager;
    decltype(&ir::getControl) control;
    decltype(&ir::getBuffer) buffer;
    decltype(&gige_mel::provider_statistics) statistics;
};
struct Shutdown { void (*run)(); ~Shutdown() { run(); } };

constexpr auto instance = "demo-camera";
constexpr auto profile = "demo_mono_profile_v1";
constexpr auto device = "ProjectFixture-InstalledProfileDemo-MSTREAM003";

void bind(const df::File& file, const fs::path& module, const char* id = profile, const char* dev = device) {
    file.replace(df::document(df::row(instance, "aravis", id, dev,
        ",\"profile_module\":\"" + module.string() + "\""), "2"));
}

ir::ChannelCapability capability(ir::Control& control, ir::ChannelType type) {
    for (const auto& cap : control.getCapabilities())
        if (std::ranges::find(cap.getChannelTypes(), type) != cap.getChannelTypes().end()) return cap;
    throw std::runtime_error("channel capability unavailable");
}

std::shared_ptr<ir::Channel> attach(ir::Control& control, ir::ChannelType type,
                                    const std::shared_ptr<ir::ImageListener>& listener = {}) {
    ir::Config cfg;
    cfg.setChannelType(type);
    cfg.setChanID(capability(control, type).getChanID());
    if (listener) cfg.setImgLstnr(listener);
    auto channel = control.attachChannel(cfg);
    require(static_cast<bool>(channel), "attach channel");
    return channel;
}

void request(ir::C2Channel& c2, std::uint32_t id, std::uint32_t rate, std::chrono::nanoseconds exposure,
             bool success, std::uint32_t width = 12) {
    ir::CameraCommand cmd;
    cmd.setCommandID(id);
    cmd.setWidth(width);
    cmd.setHeight(4);
    cmd.setColumnOffset(1);
    cmd.setRowOffset(2);
    cmd.setIntegrationTime(exposure);
    cmd.setFrameRate(rate);
    cmd.setImageType(ir::ImageType::Staring);
    cmd.setNumberOfStages(0);
    auto reply = c2.send(cmd);
    require(reply.wait_for(2s) == std::future_status::ready, "CameraCommand completion");
    auto result = reply.get();
    require(result && result.get() && result.get()->getCommandID() == id && result.get()->getCommandSuccess() == success,
            "unexpected CameraCommand response: " + std::to_string(id));
}

struct Listener final : ir::ImageListener {
    std::atomic<unsigned> calls{};
    void onImage(const ir::Channel&, const ir::FrameHeader&, std::shared_ptr<ir::Buffer> buffer) override {
        ++calls;
        if (buffer) (void)buffer->release();
    }
};

std::array<wire::Image, 2> images() { return {wire::Image{16, 8, wire::mono8, 128, 0}, wire::Image{}}; }

void reject_admission(const Factories& f, const df::File& config, const fs::path& module, wire::Camera::ProfileNodes nodes,
                      const char* dev, std::string_view diagnostic) {
    wire::Camera camera(images(), false, {}, wire::Camera::Sequencing::live, nodes);
    bind(config, module, profile, dev);
    auto manager = f.manager(instance);
    require(static_cast<bool>(manager), "module selection must precede admission");
    auto control = f.control(instance, manager);
    require(control && control->init("") != ir::Return::Success && control->getCapabilities().empty(),
            "incompatible camera admitted");
    const auto actual = f.statistics(manager).last_error;
    require(actual.find(diagnostic) != std::string::npos, "unexpected admission failure: " + actual);
    std::cout << "PASS: admission rejected: " << actual << '\n';
    require(!camera.reg(wire::acquisition), "rejected device started native acquisition");
}

void accepted(const Factories& f, const df::File& config, const fs::path& module) {
    wire::Camera camera(images(), false, {}, wire::Camera::Sequencing::live, wire::Camera::ProfileNodes::installed_demo);
    bind(config, module);
    {
        // Ensure buffer storage and the listener outlive the provider objects,
        // including if an assertion fails after enable.
        std::array<std::byte, 48> memory;
        constexpr auto sentinel = std::byte{0xa5};
        memory.fill(sentinel);
        auto listener = std::make_shared<Listener>();
        auto manager = f.manager(instance);
        require(static_cast<bool>(manager), "select independently built module");
        { const Library mapped(module, RTLD_NOW | RTLD_NOLOAD); }
        auto control = f.control(instance, manager);
        require(control && control->init("") == ir::Return::Success, "admit fixture with only legacy timing aliases");
        auto c2 = std::dynamic_pointer_cast<ir::C2Channel>(attach(*control, ir::ChannelType::CommandAndControl));
        require(static_cast<bool>(c2), "admit C2");
        require(camera.reg(wire::rate_register) == 50, "admission changed the initial native rate");

        // Native bounds permit 40 Hz; only the selected policy rejects it.
        // A changed ROI and exposure make accidental partial writes visible.
        const auto before = camera.writes().size();
        request(*c2, 1, 40, 1230us, false, 13);
        require(camera.writes().size() == before && f.statistics(manager).last_error == "Demo profile permits at most 25 Hz",
                "policy rejection did not precede all native writes");

        request(*c2, 2, 20, 1230us, true);
        const auto cap = c2->getCapabilities();
        require(cap.getWidth() == 12 && cap.getHeight() == 4 && cap.getBufferSize() == memory.size() &&
                camera.reg(wire::bank) == 12 && camera.reg(wire::bank + 4) == 4 &&
                camera.reg(wire::bank + 20) == 1 && camera.reg(wire::bank + 24) == 2 &&
                camera.reg(wire::rate_register) == 20 && camera.reg(wire::exposure_register) == 1230000,
                "complete configuration/readback did not agree with wire values");
        camera.fault(wire::Camera::Fault::quantize_exposure);
        request(*c2, 3, 20, 1247us, false);
        require(camera.reg(wire::exposure_register) == 1240000 &&
                f.statistics(manager).last_error == "camera readback differs from requested configuration or violates the supported layout",
                "configuration echoed the request instead of using fresh quantized readback");
        request(*c2, 4, 20, 1240us, true);
        require(control->detachChannel(c2) == ir::Return::Success, "retire C2");

        auto channel = attach(*control, ir::ChannelType::IRSTImage, listener);
        auto buffer = f.buffer(instance, manager);
        require(buffer && buffer->init(memory.data(), memory.size(), 1) == ir::Return::Success &&
                channel->registerBuffer(buffer) == ir::Return::Success && channel->enable() == ir::Return::Success,
                "enable ordinary native Image acquisition");
        const auto deadline = std::chrono::steady_clock::now() + 5s;
        while (f.statistics(manager).rejected_frames < 4 && std::chrono::steady_clock::now() < deadline)
            std::this_thread::sleep_for(5ms);
        const auto stats = f.statistics(manager);
        require(camera.emitted(0) >= 4 && stats.rejected_frames >= 4 && !stats.stream_failures && !stats.delivered_frames &&
                stats.last_error == "rejected incomplete frame or mismatched source, product, layout, generation, or timestamp contract",
                "native frames or production publication gate not observed");
        require(channel->disable() == ir::Return::Success && channel->unregisterBuffer(buffer) == ir::Return::Success &&
                control->detachChannel(channel) == ir::Return::Success, "retire native Image");
        require(listener->calls == 0 && std::ranges::all_of(memory, [=](auto b) { return b == sentinel; }),
                "unqualified Image touched consumer storage");
        manager.reset();
        control.reset();
        // A retained detached channel still owns its runtime; it must not
        // lose the device state or mapped profile when the factories retire.
        { const Library pinned(module, RTLD_NOW | RTLD_NOLOAD); }
        require(camera.reg(wire::ccp) != 0 && channel->enable() != ir::Return::Success,
                "retained detached channel lost its runtime or allowed acquisition");
    }
    require(!camera.reg(wire::ccp) && !camera.reg(wire::acquisition) && !camera.reg(wire::port(0)),
            "native acquisition/receiver/control leaked through retirement");
    if (auto* handle = dlopen(module.c_str(), RTLD_NOW | RTLD_NOLOAD)) {
        dlclose(handle);
        throw std::runtime_error("demo module still mapped after retirement");
    }
    std::cout << "PASS: alias-only native admission, policy rejection before writes, quantized readback, acquisition and retirement\n";
}
} // namespace

int main(int argc, char** argv) try {
    require(argc == 5, "expected provider, matching module, flag mismatch and closure mismatch paths");
    const Library provider(argv[1]);
    const Factories f{provider.symbol<decltype(&getAPI_Manager)>("getAPI_Manager"),
        provider.symbol<decltype(&ir::getControl)>("getControl"), provider.symbol<decltype(&ir::getBuffer)>("getBuffer"),
        provider.symbol<decltype(&gige_mel::provider_statistics)>("_ZN8gige_mel19provider_statisticsERKSt10shared_ptrI11API_ManagerE")};
    const Library sdk("libaravis-0.8.so.0", RTLD_NOW | RTLD_NOLOAD);
    const Shutdown shutdown{sdk.symbol<void (*)()>("arv_shutdown")};
    sdk.symbol<void (*)(const char*)>("arv_gv_interface_set_discovery_interface_name")("lo");
    const df::File config;
    require(setenv("GIGE_MEL_DEPLOYMENT_CONFIG", config.path().c_str(), 1) == 0, "deployment environment");
    for (const auto& module : {fs::path(argv[2]).parent_path() / "missing.so", fs::path(argv[3]), fs::path(argv[4])}) {
        bind(config, module);
        require(!f.manager(instance), "module failure fell back to another profile");
    }
    bind(config, argv[2], "different_external_profile");
    require(!f.manager(instance), "mismatched descriptor profile ID admitted");
    bind(config, argv[2], "mono_free_running_v1");
    require(!f.manager(instance), "unexpected fallback to builtin for mismatched profile ID");
    reject_admission(f, config, argv[2], wire::Camera::ProfileNodes::multistream, "ProjectFixture-TwoGvsp-MSTREAM003",
                     "Expected the InstalledProfileDemo model");
    reject_admission(f, config, argv[2], wire::Camera::ProfileNodes::installed_demo_triggered, device, "TriggerMode is 'On'");
    accepted(f, config, argv[2]);
    std::cout << "INTEGRATE001_INSTALLED_FACTORY_COMPLETE\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << "FAIL: " << e.what() << '\n';
    return 1;
}