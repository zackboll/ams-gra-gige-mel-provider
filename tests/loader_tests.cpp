// This executable deliberately includes only the published MEL declarations.
// It must not link against the provider or include its implementation headers.
#include <irmel/library/irmel-types/Control.h>
#include <irmel/library/irmel-types/FrameHeader.h>
#include <irmel/library/irmel-types/ImageListener.h>
#include "public_health_demo.hpp"
#include "public_bit_demo.hpp"
#include "public_subsystem_demo.hpp"
#include "public_mode_demo.hpp"
#include "public_navigation_demo.hpp"
#include "public_bad_pixel_demo.hpp"
#include "public_required_metadata_demo.hpp"
#include "public_c2_unsupported_demo.hpp"
#include "public_los_demo.hpp"
#include "support/deployment_fixture.hpp"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <dlfcn.h>
#include <iostream>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace ir = ams::iface::irmel;
using namespace std::chrono_literals;

namespace {

void require(bool condition, const std::string& message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

class SharedLibrary final {
public:
    explicit SharedLibrary(const char* path) : handle_(::dlopen(path, RTLD_NOW | RTLD_LOCAL)) {
        if (!handle_) {
            const char* error = ::dlerror();
            throw std::runtime_error(error ? error : "dlopen failed");
        }
    }
    ~SharedLibrary() { if (handle_) { ::dlclose(handle_); } }
    SharedLibrary(const SharedLibrary&) = delete;
    SharedLibrary& operator=(const SharedLibrary&) = delete;

    template <class Function>
    Function symbol(const char* name) const {
        ::dlerror();
        void* address = ::dlsym(handle_, name);
        const char* error = ::dlerror();
        if (error || !address) {
            throw std::runtime_error(std::string("Missing factory ") + name + ": " + (error ? error : "null symbol"));
        }
        // POSIX permits conversion of dlsym's result to the function pointer.
        return reinterpret_cast<Function>(address);
    }

private:
    void* handle_{};
};

// Keep the caller-owned allocations until stop, unregister, detach, and object
// destruction have completed, including on exceptions and acquisition timeout.
struct Session final {
    std::vector<std::vector<std::byte>> storage;
    std::shared_ptr<API_Manager> manager;
    std::shared_ptr<ir::Control> control;
    std::vector<std::shared_ptr<ir::Buffer>> buffers;
    std::shared_ptr<ir::Channel> channel;

    ~Session() {
        if (channel) {
            try { (void)channel->disable(); } catch (...) {}
            for (const auto& buffer : buffers) {
                try { (void)channel->unregisterBuffer(buffer); } catch (...) {}
            }
            if (control) {
                try { (void)control->detachChannel(channel); } catch (...) {}
            }
        }
        channel.reset();
        buffers.clear();
        control.reset();
        manager.reset();
    }

    void close_checked() {
        require(channel->disable() == ir::Return::Success, "disable failed");
        for (const auto& buffer : buffers) {
            require(channel->unregisterBuffer(buffer) == ir::Return::Success, "unregisterBuffer failed");
        }
        require(control->detachChannel(channel) == ir::Return::Success, "detachChannel failed");
        channel.reset();
        buffers.clear();
        control.reset();
        manager.reset();
    }
};

class CheckingListener final : public ir::ImageListener {
public:
    explicit CheckingListener(double horizontal_pitch = 0.001) : horizontal_pitch_(horizontal_pitch) {}
    // Filled before enable(), then immutable while delivery is possible.
    std::vector<void*> registered_addresses;

    void onImage(const ir::Channel&, const ir::FrameHeader& header,
                 std::shared_ptr<ir::Buffer> buffer) override {
        std::string failure;
        try {
            require(buffer != nullptr, "callback supplied a null buffer");
            require(header.getWidth() == 64 && header.getHeight() == 48, "unexpected default frame dimensions");
            require(header.getHorizontalFieldOfView() == 64 * horizontal_pitch_, "incorrect session angular pitch");
            require(header.getBitsPerPixel() == 8 && header.getNumBands() == 1 &&
                        header.getFormat() == ir::PixelFormat::Mono,
                    "frame is not single-band Mono8");
            require(buffer->getSize() >= 64 * 48, "delivered buffer is too small");
            require(buffer->getImageAddress() == buffer->getBufferAddress(), "initial profile requires tightly packed base-address images");
            const auto found = std::find(registered_addresses.begin(), registered_addresses.end(), buffer->getBufferAddress());
            require(found != registered_addresses.end(), "callback did not use registered caller storage");
            const auto index = static_cast<std::size_t>(found - registered_addresses.begin());
            require(buffer->getContext() == static_cast<std::int64_t>(index), "buffer context was not preserved");
            const auto* pixels = static_cast<const std::byte*>(buffer->getImageAddress());
            require(pixels != nullptr, "null image address");
            for (std::uint32_t y = 0; y < 48; ++y) {
                for (std::uint32_t x = 0; x < 64; ++x) {
                    const auto expected = (static_cast<std::uint64_t>(x) + y + header.getFrameID()) & 0xffU;
                    require(std::to_integer<unsigned>(pixels[static_cast<std::size_t>(y) * 64 + x]) == expected,
                            "synthetic pixel pattern does not match frame metadata");
                }
            }
            require(header.getIntegrationTime().count() > 0, "missing integration time");
            require(header.getSystemTime().count() > 0, "missing synthetic integration-start timestamp");
            {
                std::lock_guard lock(mutex_);
                if (!headers_.empty()) {
                    require(header.getFrameID() > headers_.back().getFrameID(), "frame IDs did not advance");
                    require(header.getSystemTime() > headers_.back().getSystemTime(), "frame timestamps did not advance");
                }
                if (headers_.size() < 3) {
                    headers_.push_back(header); // Copy metadata; callback references are transient.
                }
            }
        } catch (const std::exception& error) {
            failure = error.what();
        } catch (...) {
            failure = "nonstandard exception in image validation";
        }

        // Always return the lease, including when validation fails. A shared_ptr
        // going out of scope is not a substitute for Buffer::release().
        if (buffer) {
            try {
                if (buffer->release() != ir::Return::Success && failure.empty()) {
                    failure = "Buffer::release failed";
                }
            } catch (...) {
                failure = "Buffer::release threw";
            }
        }
        {
            std::lock_guard lock(mutex_);
            if (!failure.empty() && error_.empty()) {
                error_ = std::move(failure);
            }
            if (error_.empty()) {
                ++completed_frames_;
            }
        }
        cv_.notify_all();
    }

    void wait_for_three_frames() {
        std::unique_lock lock(mutex_);
        require(cv_.wait_for(lock, 3s, [&] { return completed_frames_ >= 3 || !error_.empty(); }),
                "timed out waiting for three synthetic frames");
        require(error_.empty(), error_);
        require(headers_.size() == 3, "metadata snapshots were not retained");
    }

    void check_no_error() const {
        std::lock_guard lock(mutex_);
        require(error_.empty(), error_);
    }

    void wait_for_next_frame() {
        std::unique_lock lock(mutex_);
        const auto current = completed_frames_;
        require(cv_.wait_for(lock, 3s, [&] { return completed_frames_ > current || !error_.empty(); }),
                "peer session stopped delivering frames");
        require(error_.empty(), error_);
    }

private:
    double horizontal_pitch_;
    mutable std::mutex mutex_;
    std::condition_variable cv_;
    std::size_t completed_frames_{};
    std::vector<ir::FrameHeader> headers_;
    std::string error_;
};

std::shared_ptr<CheckingListener> prepare_image(Session& session, decltype(&ir::getBuffer) buffer_factory,
                                                 const std::string& instance, std::size_t slots,
                                                 double horizontal_pitch = 0.001) {
    const auto& capabilities = session.control->getCapabilities();
    const auto selected = std::find_if(capabilities.begin(), capabilities.end(), [](const auto& capability) {
        const auto& types = capability.getChannelTypes();
        return std::find(types.begin(), types.end(), ir::ChannelType::IRSTImage) != types.end();
    });
    require(selected != capabilities.end(), "no advertised image channel");
    require(selected->getWidth() == 64 && selected->getHeight() == 48 &&
                selected->getRowPitch() == 64 && selected->getBitDepth() == 8 &&
                selected->getNumberOfBands() == 1 && selected->getFormat() == ir::PixelFormat::Mono &&
                selected->getImageSize() == 3072 && selected->getBufferSize() == 3072,
            "default capability does not describe tightly packed 64x48 Mono8");

    auto listener = std::make_shared<CheckingListener>(horizontal_pitch);
    ir::Config config;
    config.setChanID(selected->getChanID());
    config.setChannelType(ir::ChannelType::IRSTImage);
    config.setPlatform(selected->getPlatform());
    config.setSensorLocation(selected->getSensorLocation());
    config.setImgLstnr(listener);
    session.channel = session.control->attachChannel(config);
    require(session.channel != nullptr, "attachChannel failed");

    session.storage.resize(slots);
    for (std::size_t i = 0; i < session.storage.size(); ++i) {
        auto& memory = session.storage[i];
        memory.resize(selected->getBufferSize());
        auto buffer = buffer_factory(instance, session.manager);
        require(buffer != nullptr, "buffer factory returned null");
        require(buffer->init(memory.data(), memory.size(), static_cast<std::int64_t>(i)) == ir::Return::Success,
                "Buffer::init failed");
        session.buffers.push_back(buffer);
        require(session.channel->registerBuffer(buffer) == ir::Return::Success, "registerBuffer failed");
        listener->registered_addresses.push_back(memory.data());
    }
    return listener;
}

void run_named(decltype(&getAPI_Manager) manager, decltype(&ir::getControl) control,
               decltype(&ir::getBuffer) buffer, std::string_view mode) {
    using namespace deployment_fixture;
    constexpr auto env = "GIGE_MEL_DEPLOYMENT_CONFIG";
    File file;
    require(::unsetenv(env) == 0, "unsetenv failed");
    require(manager("synthetic") && !manager("camera-test-a"), "incorrect no-config behavior");
    require(::setenv(env, file.path().c_str(), 1) == 0, "setenv failed");
    require(!manager("camera-test-a"), "missing file accepted");
    file.replace(document(row("synthetic", "synthetic", "mono_free_running_v1", "not-the-legacy-device") + ',' + row()));
    auto legacy = manager("synthetic");
    auto legacy_control = control("synthetic", legacy);
    require(legacy_control && legacy_control->init("") == ir::Return::Success && !manager("camera-test-a"),
            "reserved instance not protected");

    file.replace(document(row() + ',' + row("native-aravis", "aravis", "mono_free_running_v1", "NOT_A_CAMERA") + ',' +
                          row("native-pleora", "pleora", "mono_free_running_v1", "NOT_A_CAMERA") + ',' +
                          row("bad-profile", "aravis", "bad", "NOT_A_CAMERA")));
    for (const auto& [name, enabled] : {std::pair{"native-aravis", mode.find("+aravis") != mode.npos},
                                       std::pair{"native-pleora", mode.find("+pleora") != mode.npos}}) {
        auto native = manager(name);
        require(static_cast<bool>(native) == enabled, "wrong compiled backend availability");
        if (native) {
            const auto selected = control(name, native);
            require(selected && selected->getCapabilities().empty() && buffer(name, native), "native session not offline");
        }
    }
    require(!manager("bad-profile"), "incompatible deployment profile accepted");

    constexpr auto a = "camera-test-a";
    constexpr auto b = "camera-test-b";
    file.replace(document(row(a, "synthetic", "mono_free_running_v1", "synthetic-0",
                              ",\"maximum_registered_buffers\":1,\"horizontal_radians_per_pixel\":0.002") + ',' + row(b)));
    auto foreign = std::make_shared<API_Manager>();
    require(!control(a, foreign) && !buffer(a, foreign), "foreign manager accepted");
    require(!manager("Camera-test-a") && !manager("camera-test-a "), "factory normalized a name");

    std::vector<std::shared_ptr<API_Manager>> concurrent(12);
    std::vector<std::jthread> threads;
    for (std::size_t i = 0; i < concurrent.size(); ++i)
        threads.emplace_back([&, i] { concurrent[i] = manager(a); });
    threads.clear(); // Join before reading the results or replacing the file.
    for (std::size_t i = 0; i < concurrent.size(); ++i) {
        require(concurrent[i] != nullptr, "concurrent factory lookup failed");
        for (std::size_t j = 0; j < i; ++j) require(concurrent[i] != concurrent[j], "manager sessions were shared");
    }

    Session first, second;
    first.manager = concurrent.front();
    second.manager = manager(b);
    require(!control(b, first.manager) && !buffer(a, second.manager), "configured instance mismatch accepted");
    first.control = control(a, first.manager);
    second.control = control(b, second.manager);
    require(first.control && second.control && first.control == control(a, first.manager) &&
                first.control != control(a, concurrent.back()), "incorrect Control affinity");

    // Replace the file before opening either existing session. A new session
    // binds the new (absent) device, with no fallback to synthetic-0.
    file.replace(document(row(a, "synthetic", "mono_free_running_v1", "synthetic-absent")));
    require(!manager(b), "factory reused a stale configuration snapshot");
    auto replacement = manager(a);
    auto replacement_control = control(a, replacement);
    require(replacement_control && replacement_control->init("") == ir::Return::Fail, "unexpected fallback at init");
    require(first.control->init("") == ir::Return::Success && second.control->init("") == ir::Return::Success,
            "existing session changed with file replacement");

    auto first_listener = prepare_image(first, buffer, a, 1, 0.002);
    auto second_listener = prepare_image(second, buffer, b, 2);
    std::vector<std::byte> extra_memory(3072);
    const auto extra = buffer(a, first.manager);
    require(extra && extra->init(extra_memory.data(), extra_memory.size(), 1) == ir::Return::Success,
            "could not initialize extra buffer");
    require(first.channel->registerBuffer(extra) != ir::Return::Success, "configured buffer limit ignored");
    require(first.channel->unregisterBuffer(first.buffers[0]) == ir::Return::Success, "unregister failed");
    require(first.channel->registerBuffer(second.buffers[0]) != ir::Return::Success, "other manager buffer accepted");
    require(first.channel->registerBuffer(first.buffers[0]) == ir::Return::Success, "re-registration failed");
    require(first.channel->enable() == ir::Return::Success && second.channel->enable() == ir::Return::Success,
            "named enable failed");
    first_listener->wait_for_three_frames();
    second_listener->wait_for_three_frames();
    first.close_checked();
    second_listener->wait_for_next_frame();
    second.close_checked();
    first_listener->check_no_error();
    second_listener->check_no_error();
}

void run_modules(decltype(&getAPI_Manager) manager, decltype(&ir::getControl) control,
                 decltype(&ir::getBuffer) buffer, const std::filesystem::path& modules,
                 std::string_view backend) {
    using namespace deployment_fixture;
    File config, events;
    require(::setenv("GIGE_MEL_DEPLOYMENT_CONFIG", config.path().c_str(), 1) == 0 &&
            ::setenv("GIGE_MEL_TEST_DEPLOYMENT_LOG", events.path().c_str(), 1) == 0, "setenv failed");
    const auto observed = [&] {
        std::ifstream input(events.path());
        return std::string(std::istreambuf_iterator<char>(input), {});
    };
    constexpr auto id = "test_rate_limited_v1";
    constexpr auto name = "module";
    const auto entry = [&](std::string_view adapter, std::string_view profile = "test_rate_limited_v1",
                           std::string_view library = "librate_limited_profile.so") {
        return row(name, adapter, profile, "OFFLINE_ONLY",
                   ",\"profile_module\":\"" + (modules / library).string() + "\"");
    };
    const auto available = backend != "common";
    const auto native = available ? backend : "aravis";
    config.replace(document(row() + ',' + entry(native), "2"));
    require(manager("camera-test-a") && observed().empty(), "nonselected module was loaded");
    config.replace(document(entry(native) + ',' + row("other", "aravis", id, "unused",
                   ",\"profile_module\":\"relative.so\""), "2"));
    require(!manager(name) && observed().empty(), "module loaded before validation of the last row");
    for (const auto adapter : {std::string_view{"synthetic"}, std::string_view{"uncompiled"}}) {
        config.replace(document(entry(adapter), "2"));
        require(!manager(name) && observed().empty(), "module loaded for synthetic or unavailable backend");
    }
    if (!available) {
        config.replace(document(entry(native), "2"));
        require(!manager(name) && observed().empty(), "common factory loaded a native module");
        return;
    }
    config.replace(document(entry(native, "mono_free_running_v1"), "2"));
    require(!manager(name) && observed().empty(), "external path accepted for a built-in profile");
    for (const auto* library : {"missing.so", "libinvalid_profile_1.so", "libinvalid_profile_3.so",
                                "libinvalid_profile_4.so", "libinvalid_profile_13.so", "libinvalid_profile_16.so"}) {
        config.replace(document(entry(native, id, library), "2"));
        require(!manager(name), "bad module admitted or fallback occurred");
    }
    events.replace("");
    config.replace(document(entry(native, "different_profile"), "2"));
    require(!manager(name) && observed() == "load\ncreate\ndestroy\nunload\n", "module ID mismatch not retired");
    events.replace("");
    config.replace(document(entry(native, id, native == "aravis" ? "libpleora_only_profile.so" : "libinvalid_profile_17.so"), "2"));
    require(!manager(name) && observed() == "load\ncreate\ndestroy\nunload\n", "compatibility mismatch not retired");

    events.replace("");
    config.replace(document(entry(native), "2"));
    auto first = manager(name);
    auto second = manager(name);
    require(first && second && first != second, "matching module did not produce independent managers");
    const std::string created = "load\ncreate\ncreate\ndestroy\ncreate\ncreate\ndestroy\n";
    require(observed() == created, "each lookup must create and retire a probe and select a fresh profile");
    config.replace(document(entry(native, id, "missing.so"), "2"));
    require(!manager(name) && observed() == created, "new lookup reused stale configuration/module");
    first.reset();
    require(observed() == created + "destroy\n", "destroying one manager must not unload its peer's code");
    auto peer_control = control(name, second);
    require(peer_control && peer_control->getCapabilities().empty() && buffer(name, second) &&
            !control("other", second) && !buffer("other", second), "existing manager lost offline factory affinity");
    peer_control.reset();
    second.reset();
    require(observed() == created + "destroy\ndestroy\nunload\n", "profile destruction must precede module unload");
}

void run(const char* library_path, const std::string& mode) {
    // First declared, last destroyed: no MEL object or deleter may outlive DSO.
    SharedLibrary library(library_path);
    const auto manager_factory = library.symbol<decltype(&getAPI_Manager)>("getAPI_Manager");
    const auto control_factory = library.symbol<decltype(&ir::getControl)>("getControl");
    const auto buffer_factory = library.symbol<decltype(&ir::getBuffer)>("getBuffer");
    Dl_info loaded{};
    require(::dladdr(reinterpret_cast<void*>(manager_factory), &loaded) != 0 && loaded.dli_fname,
            "could not identify loaded provider factory library");
    if (mode.starts_with("--named")) {
        require(std::filesystem::equivalent(library_path, loaded.dli_fname), "manager factory belongs to a different DSO");
        for (const auto address : {reinterpret_cast<void*>(control_factory), reinterpret_cast<void*>(buffer_factory)}) {
            Dl_info other{};
            require(::dladdr(address, &other) != 0 && other.dli_fbase == loaded.dli_fbase,
                    "Control or Buffer factory belongs to a different DSO");
        }
    }
    std::cout << "Resolved getAPI_Manager in: " << loaded.dli_fname << '\n';

    if (mode.starts_with("--named")) {
        run_named(manager_factory, control_factory, buffer_factory, mode);
        return;
    }

    require(!manager_factory("unknown-backend"), "unknown instance unexpectedly created a manager");
    Session session;
    session.manager = manager_factory("synthetic");
    require(session.manager != nullptr, "synthetic manager factory returned null");
    require(!control_factory("unknown-backend", session.manager), "control accepted a mismatched instance");
    require(!buffer_factory("unknown-backend", session.manager), "buffer accepted a mismatched instance");
    require(!control_factory("synthetic", nullptr), "control accepted a null manager");
    session.control = control_factory("synthetic", session.manager);
    require(session.control != nullptr, "control factory returned null");
    require(session.control->init("") == ir::Return::Success, "Control::init failed");
    if (mode == "--expect-no-bad-pixels" || mode == "--bad-pixels-only") {
        demonstrate_bad_pixels(session.control, mode == "--expect-no-bad-pixels"); return;
    }
    if (mode == "--expect-no-navigation") { demonstrate_navigation(session.control, true); return; }
    if (mode == "--navigation-only") { demonstrate_navigation(session.control); return; }
    std::cout << "Loaded provider: " << library_path << '\n';
    if (mode == "--mode-only" || mode == "--expect-no-mode") {
        demonstrate_mode(session.control, buffer_factory("synthetic", session.manager), mode == "--expect-no-mode"); return;
    }
    if (mode == "--bit-only" || mode == "--expect-no-bit") {
        demonstrate_bit(session.control, mode == "--expect-no-bit"); return;
    }
    if (mode == "--required-metadata-only") { demonstrate_required_metadata_blocked(session.control); return; }
    if (mode == "--c2-unsupported-only" || mode == "--expect-no-c2-unsupported-status") {
        demonstrate_c2_unsupported(session.control, mode == "--expect-no-c2-unsupported-status"); return;
    }
    if (mode == "--subsystem-only" || mode == "--expect-no-subsystem") {
        demonstrate_subsystem(session.control, mode == "--expect-no-subsystem"); return;
    }
    demonstrate_health(session.control, mode == "--expect-no-health");
    if (!mode.empty()) return;
    demonstrate_bit(session.control);
    demonstrate_subsystem(session.control);
    demonstrate_required_metadata_blocked(session.control);
    demonstrate_c2_unsupported(session.control);
    demonstrate_mode(session.control, buffer_factory("synthetic", session.manager));
    demonstrate_navigation(session.control);
    demonstrate_bad_pixels(session.control);
    demonstrate_no_los(session.control);

    auto listener = prepare_image(session, buffer_factory, "synthetic", 4);
    require(session.channel->enable() == ir::Return::Success, "enable failed");
    listener->wait_for_three_frames();
    session.close_checked();
    listener->check_no_error();
    // config/listener contain only client-owned state now; they are destroyed
    // before library at scope exit, alongside all other C++ MEL values.
}

} // namespace

int main(int argc, char** argv) {
    if (argc == 5 && std::string_view(argv[2]) == "--deployment-modules") {
        try {
            SharedLibrary library(argv[1]);
            run_modules(library.symbol<decltype(&getAPI_Manager)>("getAPI_Manager"),
                        library.symbol<decltype(&ir::getControl)>("getControl"),
                        library.symbol<decltype(&ir::getBuffer)>("getBuffer"), argv[3], argv[4]);
            std::cout << "PASS: deployment module admission and offline manager lifetime\n";
            return 0;
        } catch (const std::exception& error) { std::cerr << "FAIL: " << error.what() << '\n'; return 1; }
    }
    if (argc < 2 || argc > 3) {
        std::cerr << "Usage: " << argv[0] << " /path/to/libams_gige_mel.so\n";
        return 2;
    }
    try {
        const std::string mode = argc == 3 ? argv[2] : "";
        run(argv[1], mode);
        std::cout << (mode.starts_with("--named") ? "PASS: named factory selection, independent registered Image lifecycle and offline availability\n" :
            mode == "--expect-no-health" ? "PASS: baseline Health absent and not attachable\n" :
            mode == "--expect-no-bad-pixels" ? "PASS: unchanged baseline BadPixelList unadvertised, NotSupported, no callback\n" :
            mode == "--bad-pixels-only" ? "PASS: public MEL Image BadPixelList one-shot zero-byte zero-entry payload without acquisition\n" :
            mode == "--expect-no-navigation" ? "PASS: unchanged baseline navigation Unsupported; no Image acquisition\n" :
            mode == "--navigation-only" ? "PASS: TEST DATA navigation ready echo, zero IDs, matching callback and typed stale rejection; no Image acquisition\n" :
            mode == "--expect-no-mode" ? "PASS: unchanged starting main rejects active Standby; explicit disable/release/restart\n" :
            mode == "--mode-only" ? "PASS: public MEL active Standby, correlated Accepted, retained buffer, stopped stream and restart\n" :
            mode == "--health-only" ? "PASS: public MEL Health discovery, attachment and both current reports\n" :
            mode == "--expect-no-bit" ? "PASS: baseline BIT metadata/registrations absent; valid initiation Unsupported\n" :
            mode == "--bit-only" ? "PASS: public MEL BIT catalogue, acceptance, completed result and Health faults\n" :
            mode == "--expect-no-subsystem" ? "PASS: baseline SubsystemStatusResp unadvertised; valid registration NotSupported\n" :
            mode == "--required-metadata-only" ? "PASS: public MEL DiscreteStatus/MFA_SecurityAuditRecord NotSupported and unadvertised; reserved values unused\n" :
            mode == "--c2-unsupported-only" ? "PASS: public MEL five unsupported C2 commands: ready typed Unsupported futures, correlated Rejected/CapabilityUnavailable CommandStatus, unadvertised\n" :
            mode == "--expect-no-c2-unsupported-status" ? "PASS: unchanged baseline five unsupported C2 commands return Unsupported without CommandStatus\n" :
            mode == "--subsystem-only" ? "PASS: public MEL SubsystemStatusResp inventory, stable BIT_report and updated revision\n" :
            "PASS: native factory loading, BIT, Health snapshots, SubsystemStatusResp, unsupported C2 rejection status, navigation receipt/echo/callback/stale rejection, one-shot zero-entry BadPixelList, registered Mono8 delivery, and teardown\n");
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "FAIL: " << error.what() << '\n';
        return 1;
    }
}
