// DEPLOY-004: observe the unmodified native factory, not a backend decorator.
// provider_statistics is read-only diagnostic evidence; all acquisition and
// retirement use the pinned MEL interfaces.
#include <gige_mel/provider.hpp>
#include <irmel/library/irmel-types/Buffer.h>
#include <irmel/library/irmel-types/ImageListener.h>

#include "aravis_multistream_wire.hpp"
#include "deployment_fixture.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <dlfcn.h>
#include <filesystem>
#include <iostream>
#include <span>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {
namespace ir = ams::iface::irmel;
namespace wire = aravis_multistream_wire;
namespace df = deployment_fixture;
namespace fs = std::filesystem;
using namespace std::chrono_literals;

void require(bool ok, std::string_view message) { if (!ok) throw std::runtime_error(std::string(message)); }

class Library final {
public:
    explicit Library(const fs::path& name, int flags = RTLD_NOW | RTLD_LOCAL) : handle_(::dlopen(name.c_str(), flags)) {
        if (!handle_) throw std::runtime_error(::dlerror());
    }
    ~Library() { ::dlclose(handle_); }
    Library(const Library&) = delete;
    Library& operator=(const Library&) = delete;

    template<class F> F symbol(const char* name, const fs::path& expected = {}) const {
        ::dlerror();
        auto* address = ::dlsym(handle_, name);
        require(!::dlerror() && address, name);
        if (!expected.empty()) {
            Dl_info info{};
            require(::dladdr(address, &info) && info.dli_fname && fs::equivalent(expected, info.dli_fname), name);
        }
        return reinterpret_cast<F>(address);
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

// This standalone process owns the SDK discovery singleton. Free its global
// allocations while the SDK is still mapped and only after all MEL objects,
// native workers and fixtures have retired. The provider never calls shutdown.
struct SdkShutdown {
    void (*run)();
    ~SdkShutdown() { run(); }
};

struct Listener final : ir::ImageListener {
    std::atomic<unsigned> calls{};
    void onImage(const ir::Channel&, const ir::FrameHeader&, std::shared_ptr<ir::Buffer> buffer) override {
        ++calls;
        if (buffer) (void)buffer->release();
    }
};

constexpr auto sentinel = std::byte{0xa5};
struct Slot {
    std::array<std::byte, 156> memory;
    std::shared_ptr<Listener> listener{std::make_shared<Listener>()};
    std::shared_ptr<ir::Buffer> buffer;
    std::shared_ptr<ir::Channel> channel;
};

// Drain publication before dropping any listener or its destination, even if
// an assertion fails after enable or an unexpected frame is delivered.
struct Attachments {
    ir::Control& control;
    std::array<Slot, 3> slots{};
    ~Attachments() {
        for (auto& slot : slots) if (slot.channel) {
            (void)slot.channel->disable();
            (void)control.detachChannel(slot.channel);
        }
    }
};

struct Product { unsigned id, source, width, height, depth; };
constexpr std::array mixed{Product{100, 0, 13, 3, 32}, Product{200, 1, 13, 3, 32}, Product{300, 0, 5, 2, 16}};
constexpr std::array integer{Product{100, 0, 9, 5, 16}, Product{200, 1, 9, 5, 16}};

void observe(const Factories& f, wire::Camera& camera, unsigned source, std::span<const Product> products,
             const fs::path& module, const char* profile, const char* device, const std::string& agreements,
             std::string_view version) {
    constexpr auto name = "timestamp-repro";
    const auto peer = 1u - source;
    df::File config;
    config.replace(df::document(df::row(name, "aravis", profile, device,
        ",\"timestamp_domain\":\"device\",\"profile_module\":\"" + module.string() + "\"" + agreements), version));
    require(::setenv("GIGE_MEL_DEPLOYMENT_CONFIG", config.path().c_str(), 1) == 0, "deployment environment");
    const auto write_start = camera.writes().size();
    const auto emitted = camera.emitted(source), peer_emitted = camera.emitted(peer);
    gige_mel::ProviderStatistics result;
    {
        auto manager = f.manager(name);
        require(manager != nullptr, "create native manager");
        {
            const Library loaded(module, RTLD_NOW | RTLD_NOLOAD);
            (void)loaded.symbol<const void* (*)()>("gige_mel_camera_profile_module_v1", module);
            std::cout << "Matched module: " << fs::canonical(module) << '\n';
        }
        auto control = f.control(name, manager);
        require(control && control->init("") == ir::Return::Success, "initialize admitted topology");
        Attachments attached{*control};
        unsigned discovered = 0;
        for (const auto& cap : control->getCapabilities()) {
            if (cap.getChannelTypes() != std::vector{ir::ChannelType::IRSTImage}) continue;
            const auto label = cap.getChanID().getDescriptiveLabel();
            const auto p = std::ranges::find_if(products, [&](const auto& x) {
                return label == std::string(name) + "/image/" + std::to_string(x.id);
            });
            require(p != products.end(), "unknown Image product");
            auto& slot = attached.slots.at(static_cast<std::size_t>(p - products.begin()));
            const auto row_bytes = p->width * p->depth / 8;
            const auto bytes = row_bytes * p->height;
            require(!slot.channel && cap.getWidth() == p->width && cap.getHeight() == p->height &&
                    cap.getFormat() == ir::PixelFormat::Mono && cap.getNumberOfBands() == 1 &&
                    cap.getBitDepth() == p->depth && cap.getRowPitch() == row_bytes &&
                    cap.getImageSize() == bytes && cap.getBufferSize() == bytes, "Image capability layout");
            ir::Config cfg;
            cfg.setChannelType(ir::ChannelType::IRSTImage);
            cfg.setChanID(cap.getChanID());
            cfg.setImgLstnr(slot.listener);
            slot.channel = control->attachChannel(cfg);
            slot.buffer = f.buffer(name, manager);
            slot.memory.fill(sentinel);
            require(slot.channel && slot.buffer && slot.buffer->init(slot.memory.data(), bytes, p->id) == ir::Return::Success &&
                    slot.channel->registerBuffer(slot.buffer) == ir::Return::Success, "attach and register destination");
            ++discovered;
        }
        require(discovered == products.size(), "missing Image product");
        for (std::size_t i = 0; i < products.size(); ++i) if (products[i].source == source)
            require(attached.slots[i].channel->enable() == ir::Return::Success, "enable selected transport's products");
        require(camera.reg(wire::acquisition) == 1 && camera.reg(wire::port(source)) != 0 &&
                camera.reg(wire::port(peer)) == 0, "wrong native receiver activation");

        // Rejection intentionally produces no event callback. Wait for positive
        // native sender and provider counter progression, not a quiet interval.
        const auto deadline = std::chrono::steady_clock::now() + 5s;
        do {
            result = f.statistics(manager);
            if ((camera.emitted(source) >= emitted + 4 && result.rejected_frames >= 8) ||
                result.delivered_frames || result.stream_failures) break;
            std::this_thread::sleep_for(2ms);
        } while (std::chrono::steady_clock::now() < deadline);
        require(!result.delivered_frames && !result.stream_failures, "Image published or acquisition faulted");
        require(camera.emitted(source) >= emitted + 4 && result.rejected_frames >= 8,
                "no native traffic and MEL rejection progression");
        require(camera.emitted(peer) == peer_emitted, "inactive receiver emitted traffic");
        require(result.last_error == "rejected incomplete frame or mismatched source, product, layout, generation, or timestamp contract",
                "unexpected rejection diagnostic");

        for (std::size_t i = 0; i < products.size(); ++i)
            require(attached.slots[i].channel->disable() == ir::Return::Success, "disable and drain Image");
        result = f.statistics(manager);
        require(!result.delivered_frames && !result.dropped_no_buffer && !result.stream_failures &&
                !result.callback_failures, "unexpected delivery, buffer drop or stream failure");
        for (std::size_t i = 0; i < products.size(); ++i) {
            auto& slot = attached.slots[i];
            require(slot.listener->calls == 0 && std::ranges::all_of(slot.memory, [](auto b) { return b == sentinel; }),
                    "listener called or destination bytes changed");
            require(slot.channel->unregisterBuffer(slot.buffer) == ir::Return::Success &&
                    control->detachChannel(slot.channel) == ir::Return::Success, "unregister and detach Image");
            slot.channel.reset();
            slot.buffer.reset();
        }
    }
    require(camera.reg(wire::acquisition) == 0 && camera.reg(wire::selector) == 0 && camera.reg(wire::ccp) == 0,
            "did not retire acquisition/selector/control ownership");
    for (unsigned i = 0; i < 2; ++i)
        require(camera.reg(wire::port(i)) == 0 && camera.reg(wire::destination(i)) == wire::idle_destination(i),
                "native destination not restored");
    const auto writes = camera.writes();
    std::vector<unsigned> commands;
    for (const auto& w : std::span(writes).subspan(write_start)) if (w.address == wire::acquisition) {
        require(w.applied && w.ack_sent, "acquisition command failed");
        commands.push_back(w.value);
    }
    require(commands == std::vector<unsigned>{1, 0}, "expected exactly one Start and one Stop");
    std::cout << "BLOCKER OBSERVED " << profile << " transport " << source << ": " << camera.emitted(source) - emitted
              << " wire blocks, " << result.rejected_frames << " rejected leases, 0 Image callbacks, Start/Stop restored\n";
}
} // namespace

int main(int argc, char** argv) {
    if (argc != 4) {
        std::cerr << "Usage: " << argv[0] << " /absolute/provider.so /absolute/controlled-profile-dir /absolute/libaravis.so\n";
        return 2;
    }
    try {
        const fs::path provider(argv[1]), modules(argv[2]), aravis(argv[3]);
        require(provider.is_absolute() && modules.is_absolute() && aravis.is_absolute(), "use absolute paths");
        const Library library(provider);
        const Factories f{library.symbol<decltype(&getAPI_Manager)>("getAPI_Manager", provider),
                          library.symbol<decltype(&ir::getControl)>("getControl", provider),
                          library.symbol<decltype(&ir::getBuffer)>("getBuffer", provider),
                          library.symbol<decltype(&gige_mel::provider_statistics)>(
                              "_ZN8gige_mel19provider_statisticsERKSt10shared_ptrI11API_ManagerE", provider)};
        // Extra isolation even in a loopback-only network namespace. The SDK
        // is already loaded by the native provider, not by the consumer.
        const Library sdk("libaravis-0.8.so.0", RTLD_NOW | RTLD_NOLOAD);
        const SdkShutdown shutdown{sdk.symbol<void (*)()>("arv_shutdown", aravis)};
        sdk.symbol<void (*)(const char*)>("arv_gv_interface_set_discovery_interface_name", aravis)("lo");
        std::cout << "Provider: " << fs::canonical(provider) << "\nAravis: " << fs::canonical(aravis) << '\n';
        {
            wire::Camera camera(wire::auxiliary_images, true);
            for (unsigned source = 0; source < 2; ++source)
                observe(f, camera, source, mixed, modules / "libcontrolled_two_gvsp_profile.so", "controlled_two_gvsp_v1",
                        "ProjectFixture-AuxGvsp-MSTREAM003", df::agreements({"100", "200"}), "3");
        }
        {
            constexpr wire::Image mono{9, 5, wire::mono16, 90, 0};
            wire::Camera camera({mono, mono});
            for (unsigned source = 0; source < 2; ++source)
                observe(f, camera, source, integer, modules / "libcontrolled_mono16_gvsp_profile.so",
                        "controlled_mono16_gvsp_v1", "ProjectFixture-TwoGvsp-MSTREAM003", "", "2");
        }
        // Rebind all fixture sockets after the preceding camera has joined and
        // closed them; no publication or acquisition in this rebound fixture.
        { const wire::Camera rebound; }
    } catch (const std::exception& error) {
        std::cerr << "FAIL: " << error.what() << '\n';
        return 1;
    }
    std::cout << "DEPLOY004_TIMESTAMP_BLOCKER_CONFIRMED (no Image delivery)\n";
    return 0;
}