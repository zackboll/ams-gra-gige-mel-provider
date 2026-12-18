// GIGE-MEL-DEPLOY-003 native exported-factory qualification. A standalone MEL
// consumer: it includes only the pinned MEL declarations plus SDK-free test
// fixtures, links neither the provider nor Aravis, and reaches the provider
// solely through dlopen and getAPI_Manager/getControl/getBuffer. The
// controlled loopback wire camera runs in this process. ADMISSION ONLY: no
// Image channel is enabled, so no receiver, AcquisitionStart, frame or
// timestamp is exercised or claimed.
#include <irmel/library/irmel-types/Buffer.h>
#include <irmel/library/irmel-types/Control.h>
#include <irmel/library/irmel-types/ImageListener.h>

#include "aravis_multistream_wire.hpp"
#include "deployment_fixture.hpp"

#include <array>
#include <atomic>
#include <cstdlib>
#include <dlfcn.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace ir = ams::iface::irmel;
namespace wire = aravis_multistream_wire;
namespace df = deployment_fixture;

namespace {
void require(bool ok, const std::string& what) { if (!ok) throw std::runtime_error(what); }

constexpr char aux_id[] = "ProjectFixture-AuxGvsp-MSTREAM003";
constexpr char two_id[] = "ProjectFixture-TwoGvsp-MSTREAM003";

class Library {
public:
    explicit Library(const std::filesystem::path& path, int flags = RTLD_NOW | RTLD_LOCAL) {
        handle_ = ::dlopen(path.c_str(), flags);
        if (!handle_) throw std::runtime_error(std::string("dlopen: ") + ::dlerror());
    }
    ~Library() { ::dlclose(handle_); }
    Library(const Library&) = delete;
    Library& operator=(const Library&) = delete;
    template<class F> F symbol(const char* name, const std::filesystem::path& expected = {}) const {
        ::dlerror();
        auto* address = ::dlsym(handle_, name);
        require(!::dlerror() && address, std::string("missing symbol ") + name);
        if (!expected.empty()) {
            Dl_info info{};
            require(::dladdr(address, &info) && info.dli_fname && std::filesystem::equivalent(expected, info.dli_fname),
                    std::string("symbol did not resolve to the requested object: ") + name);
        }
        return reinterpret_cast<F>(address);
    }
private:
    void* handle_{};
};

// Test process only: pin the Aravis copy loaded by the provider. Tear its
// discovery/GenICam globals down after all fixtures and MEL objects retire,
// but before either ELF handle closes (including on assertion failure).
struct SdkShutdown {
    void (*call)();
    ~SdkShutdown() { call(); }
};

std::filesystem::path discovery_library(const Library& sdk) {
    const auto set = sdk.symbol<void (*)(const char*)>("arv_gv_interface_set_discovery_interface_name");
    Dl_info info{};
    require(::dladdr(reinterpret_cast<void*>(set), &info) && info.dli_fname, "cannot identify loaded Aravis");
    return std::filesystem::canonical(info.dli_fname);
}

struct Factories {
    decltype(&getAPI_Manager) manager;
    decltype(&ir::getControl) control;
    decltype(&ir::getBuffer) buffer;
};

std::string read_events(const df::File& log) {
    std::ifstream input(log.path());
    return {std::istreambuf_iterator<char>(input), {}};
}

// No receiver or acquisition side effect: no AcquisitionStart/Stop and no
// GVSP port or destination write was attempted; selection was restored.
void quiescent(const wire::Camera& camera, const std::string& name) {
    require(camera.reg(wire::selector) == 0 && camera.reg(wire::acquisition) == 0, name + ": selector/acquisition state");
    for (unsigned i = 0; i < 2; ++i)
        require(camera.reg(wire::port(i)) == 0 && camera.reg(wire::destination(i)) == wire::idle_destination(i),
                name + ": a GVSP receiver destination was configured");
    for (const auto& w : camera.writes())
        require(w.address != wire::acquisition && w.address != wire::port(0) && w.address != wire::port(1) &&
                w.address != wire::destination(0) && w.address != wire::destination(1),
                name + ": acquisition or receiver write observed");
}

// Loaded-object evidence while a manager pins its module.
std::vector<std::string> mapped(std::string_view fragment) {
    std::ifstream maps("/proc/self/maps");
    std::vector<std::string> paths;
    for (std::string line; std::getline(maps, line);) {
        const auto slash = line.find('/');
        if (slash == std::string::npos) continue;
        auto path = line.substr(slash);
        if (path.find(fragment) != std::string::npos && (paths.empty() || paths.back() != path)) paths.push_back(path);
    }
    return paths;
}

struct Expected { unsigned product, depth, pitch, size; };

// Attachment requires a listener. Nothing is enabled, so any callback is a failure.
struct NoDelivery final : ir::ImageListener {
    std::atomic<unsigned> calls{0};
    void onImage(const ir::Channel&, const ir::FrameHeader&, std::shared_ptr<ir::Buffer> buffer) override {
        ++calls;
        if (buffer) (void)buffer->release();
    }
};

// Positive admission: exact product identities, depth and packed geometry.
// The first product is attached, given a registered caller buffer and
// detached without enable: an admission check, not a delivery check.
void admitted(const Factories& f, const std::string& name, const std::vector<Expected>& products,
              std::string_view module, std::string_view role = "") {
    auto manager = f.manager(name);
    require(manager != nullptr, name + ": manager");
    for (const auto& path : mapped(module)) std::cout << "Mapped profile module: " << path << '\n';
    require(!mapped(module).empty(), name + ": selected profile module is not loaded");
    auto control = f.control(name, manager);
    require(control && control->getCapabilities().empty(), name + ": pre-init Control");
    require(control->init("") == ir::Return::Success, name + ": init must admit the topology");
    std::map<unsigned, ir::ChannelCapability> images;
    const auto prefix = name + "/image/";
    for (const auto& cap : control->getCapabilities()) {
        if (cap.getChannelTypes() != std::vector{ir::ChannelType::IRSTImage}) continue;
        const auto label = cap.getChanID().getDescriptiveLabel();
        require(label.starts_with(prefix), name + ": unexpected Image label " + label);
        const auto id = static_cast<unsigned>(std::stoul(label.substr(prefix.size())));
        std::array<std::uint8_t, 16> uuid{0x49};
        for (unsigned i = 0; i < 4; ++i) uuid[15 - i] = static_cast<std::uint8_t>(id >> (8 * i));
        require(cap.getChanID().getUUID() == uuid && images.emplace(id, cap).second, name + ": product identity");
    }
    require(images.size() == products.size(), name + ": Image product count");
    for (const auto& e : products) {
        const auto found = images.find(e.product);
        require(found != images.end(), name + ": missing product " + std::to_string(e.product));
        const auto& c = found->second;
        require(c.getFormat() == ir::PixelFormat::Mono && c.getNumberOfBands() == 1 && c.getBitDepth() == e.depth &&
                c.getRowPitch() == e.pitch && c.getImageSize() == e.size && c.getBufferSize() == e.size,
                name + ": geometry of product " + std::to_string(e.product));
        std::cout << "  " << prefix << e.product << ": Mono, " << e.depth << " bits, " << c.getWidth() << 'x'
                  << c.getHeight() << ", pitch " << e.pitch << ", buffer " << e.size << '\n';
    }
    const auto& first = images.at(products.front().product);
    std::vector<std::byte> storage(first.getBufferSize());
    auto listener = std::make_shared<NoDelivery>();
    ir::Config config;
    config.setChannelType(ir::ChannelType::IRSTImage);
    config.setChanID(first.getChanID());
    config.setImgLstnr(listener);
    auto channel = control->attachChannel(config);
    auto buffer = f.buffer(name, manager);
    require(channel && buffer && buffer->init(storage.data(), storage.size(), 0) == ir::Return::Success &&
            channel->registerBuffer(buffer) == ir::Return::Success &&
            channel->unregisterBuffer(buffer) == ir::Return::Success &&
            control->detachChannel(channel) == ir::Return::Success && listener->calls == 0,
            name + ": attach/register/detach without delivery");
    std::cout << "PASS " << name << role << ": exported factory admitted " << products.size() << " Image products\n";
}

void rejected(const Factories& f, const std::string& name) {
    auto manager = f.manager(name);
    require(manager != nullptr, name + ": a structurally valid deployment must still compose");
    auto control = f.control(name, manager);
    require(control != nullptr, name + ": Control");
    for (unsigned attempt = 0; attempt < 2; ++attempt)
        require(control->init("") == ir::Return::Fail && control->getCapabilities().empty(),
                name + ": init must reject and publish nothing");
    std::cout << "PASS " << name << ": exported factory composed; init rejected with no capabilities\n";
}

std::string native_row(std::string_view name, std::string_view device, std::string_view profile,
                       const std::filesystem::path& module, std::string_view extra = "") {
    return df::row(name, "aravis", profile, device, ",\"timestamp_domain\":\"device\",\"profile_module\":\"" +
                   module.string() + "\"" + std::string(extra));
}
} // namespace

int main(int argc, char** argv) {
    if (argc != 3) {
        std::cerr << "Usage: " << argv[0] << " /absolute/libgige_mel_provider_native.so /absolute/controlled-module-dir\n";
        return 2;
    }
    try {
        const std::filesystem::path provider(argv[1]);
        require(provider.is_absolute(), "use an absolute provider path");
        const Library library(provider); // first ELF handle opened, last closed
        const Factories f{library.symbol<decltype(&getAPI_Manager)>("getAPI_Manager", provider),
                          library.symbol<decltype(&ir::getControl)>("getControl", provider),
                          library.symbol<decltype(&ir::getBuffer)>("getBuffer", provider)};
        std::cout << "Resolved MEL factories in " << std::filesystem::canonical(provider).string() << '\n';
        const Library sdk("libaravis-0.8.so.0", RTLD_NOW | RTLD_NOLOAD);
        const auto aravis = discovery_library(sdk);
        const SdkShutdown shutdown{sdk.symbol<void (*)()>("arv_shutdown", aravis)};
        sdk.symbol<void (*)(const char*)>("arv_gv_interface_set_discovery_interface_name", aravis)("lo");
        std::cout << "Loaded Aravis: " << aravis.string() << '\n';
        const std::filesystem::path dir(argv[2]);
        const auto two = dir / "libcontrolled_two_gvsp_profile.so", mono = dir / "libcontrolled_mono16_gvsp_profile.so";
        df::File config, log;
        require(::setenv("GIGE_MEL_DEPLOYMENT_CONFIG", config.path().c_str(), 1) == 0 &&
                ::setenv("GIGE_MEL_TEST_DEPLOYMENT_LOG", log.path().c_str(), 1) == 0, "setenv");
        const auto aux = [&](std::string_view name, std::string_view extra, std::string_view device = aux_id) {
            return native_row(name, device, "controlled_two_gvsp_v1", two, extra);
        };
        const auto integer = native_row("integer", two_id, "controlled_mono16_gvsp_v1", mono);

        // Structural validation precedes module loading: a malformed
        // nonselected row prevents the selected module from being loaded.
        log.replace("");
        config.replace(df::document(aux("two-color", df::agreements({"100", "200"})) + ',' +
                                    aux("other", df::agreements({"300", "300"})), "3"));
        require(!f.manager("two-color") && read_events(log).empty(), "module loaded before snapshot validation");
        config.replace(df::document(aux("other", ",\"image_agreements\":[{\"product_id\":1.5,"
                                    "\"representation\":\"ieee754_binary32_le\"}]") + ',' + integer, "3"));
        require(!f.manager("integer") && read_events(log).empty(), "module loaded before snapshot validation");
        std::cout << "PASS malformed nonselected version 3 rows: no manager, no module load\n";

        // Controlled AuxGvsp topology: stream 0 Float32 100 + Mono16 300,
        // stream 1 Float32 200 (illustrative IDs, controlled fixture only).
        {
            wire::Camera camera(wire::auxiliary_images, true);
            config.replace(df::document(
                aux("two-color", df::agreements({"100", "200"})) + ',' +
                aux("reordered", ",\"image_agreements\":[{\"representation\":\"ieee754_binary32_le\",\"product_id\":200},"
                                 "{\"product_id\":100,\"representation\":\"ieee754_binary32_le\"}]") + ',' +
                aux("missing-100", df::agreements({"200"})) + ',' + aux("missing-200", df::agreements({"100"})) + ',' +
                aux("none", "") + ',' + aux("empty", ",\"image_agreements\":[]") + ',' +
                aux("mono16", df::agreements({"100", "200", "300"})) + ',' +
                aux("unknown", df::agreements({"100", "200", "400"})) + ',' +
                aux("singleton", df::agreements({"100", "200", "0"})) + ',' +
                aux("wrong-device", df::agreements({"100", "200"}), two_id) + ',' + integer, "3"));
            const std::vector<Expected> topology{{100, 32, 52, 156}, {200, 32, 52, 156}, {300, 16, 10, 20}};
            log.replace("");
            admitted(f, "two-color", topology, "libcontrolled_two_gvsp_profile.so");
            require(read_events(log).find("controlled_mono16_gvsp_v1") == std::string::npos, "unselected module loaded");
            admitted(f, "reordered", topology, "libcontrolled_two_gvsp_profile.so");
            for (const auto* name : {"missing-100", "missing-200", "none", "empty", "mono16", "unknown", "singleton"})
                rejected(f, name);
            // Exact device binding is unchanged: a row naming a device that is
            // not discovered fails init; there is no fallback to the camera
            // that is present, and agreements cannot alter the binding.
            rejected(f, "wrong-device");
            // Differential control: the same camera, module and file still
            // admit the complete set, so each rejection above is attributable
            // to its agreements (or device binding), not to fixture state.
            // Distinct output line: the instrumented matrix requires every
            // marker once, in declared order (GIGE-MEL-DEPLOY-003-R1).
            admitted(f, "two-color", topology, "libcontrolled_two_gvsp_profile.so", " (differential control)");
            quiescent(camera, "AuxGvsp fixture");
            // Version 2 cannot admit the same Float32 topology.
            config.replace(df::document(aux("two-color", ""), "2"));
            rejected(f, "two-color");
            config.replace(df::document(aux("two-color", df::agreements({"100", "200"})), "2"));
            require(!f.manager("two-color"), "version 2 accepted image_agreements");
            quiescent(camera, "AuxGvsp fixture");
            std::cout << "PASS version 2: Float32 topology rejected at init; image_agreements rejected at composition\n";
        }
        // An existing version 2 integer-only module still initializes normally.
        {
            wire::Camera camera(std::array{wire::Image{9, 5, wire::mono16, 90, 0}, wire::Image{9, 5, wire::mono16, 90, 0}});
            const std::vector<Expected> mono16{{100, 16, 18, 90}, {200, 16, 18, 90}};
            config.replace(df::document(integer, "2"));
            admitted(f, "integer", mono16, "libcontrolled_mono16_gvsp_profile.so", " (version 2)");
            config.replace(df::document(integer, "3"));
            admitted(f, "integer", mono16, "libcontrolled_mono16_gvsp_profile.so", " (version 3)");
            config.replace(df::document(native_row("integer", two_id, "controlled_mono16_gvsp_v1", mono,
                                                   df::agreements({"100"})), "3"));
            rejected(f, "integer");
            quiescent(camera, "TwoGvsp fixture");
        }
        const auto events = read_events(log);
        require(events.find("controlled_two_gvsp_v1:unload\n") != std::string::npos &&
                events.find("controlled_mono16_gvsp_v1:unload\n") != std::string::npos, "modules were not retired");
    } catch (const std::exception& e) {
        std::cerr << "FAIL: " << e.what() << '\n';
        return 1;
    }
    std::cout << "DEPLOY003_NATIVE_FACTORY_ADMISSION_COMPLETE (admission only; no Image delivery or timestamp claim)\n";
    return 0;
}
