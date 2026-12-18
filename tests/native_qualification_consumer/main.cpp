#include <gige_mel/provider.hpp>
#include <irmel/library/irmel-types/Buffer.h>
#include <irmel/library/irmel-types/ImageListener.h>

#include "aravis_multistream_wire.hpp"
#include "deployment_fixture.hpp"
#include "float32_bits.hpp"
#include "native_qualification_time.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <dlfcn.h>
#include <filesystem>
#include <iostream>
#include <mutex>
#include <span>
#include <stdexcept>
#include <thread>
#include <vector>

namespace {
namespace ir = ams::iface::irmel;
namespace wire = aravis_multistream_wire;
namespace df = deployment_fixture;
namespace fs = std::filesystem;
using namespace std::chrono_literals;
using native_qualification::Mode;

void check(bool ok, std::string_view message) { if (!ok) throw std::runtime_error(std::string(message)); }

class Library {
public:
    explicit Library(const fs::path& path, int flags = RTLD_NOW | RTLD_LOCAL) : handle_(dlopen(path.c_str(), flags)) {
        if (!handle_) throw std::runtime_error(dlerror());
    }
    ~Library() { dlclose(handle_); }
    Library(const Library&) = delete;
    Library& operator=(const Library&) = delete;
    template<class F> F symbol(const char* name, const fs::path& expected = {}) const {
        auto* address = dlsym(handle_, name);
        check(address, name);
        Dl_info info{};
        check(dladdr(address, &info) && info.dli_fname && (expected.empty() || fs::equivalent(expected, info.dli_fname)), name);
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
    decltype(&gige_mel_select_qualification_time) select;
};

struct Product {
    unsigned id, source, width, height, depth;
    unsigned pitch() const { return width * depth / 8; }
    unsigned bytes() const { return pitch() * height; }
};
constexpr std::array mixed{Product{100, 0, 13, 3, 32}, Product{300, 0, 5, 2, 16}, Product{200, 1, 13, 3, 32}};
constexpr std::array integer{Product{100, 0, 9, 5, 16}, Product{200, 1, 9, 5, 16}};
constexpr auto name = "qualification";
constexpr auto sentinel = std::byte{0xa5};
constexpr std::size_t minimum = 3;

std::string label(unsigned id) { return std::string(name) + "/image/" + std::to_string(id); }

// Independent packed oracle: do not read the SDK lease or call the wire
// encoder's sample() function. The fixture publishes raw binary32 test words.
std::vector<std::byte> expected(const Product& product, unsigned id) {
    std::vector<std::byte> bytes;
    bytes.reserve(product.bytes());
    constexpr std::array<std::uint16_t, 10> auxiliary{0, 1, 255, 256, 4095, 4096, 32767, 32768, 65534, 65535};
    for (unsigned i = 0; i < product.width * product.height; ++i) {
        const auto word = product.depth == 32
            ? float32_fixture::bits.at((id + i) % float32_fixture::bits.size()) ^ (product.source << 31)
            : product.id == 300 ? auxiliary.at(i) : static_cast<std::uint16_t>(37392 + 83 * i + 13 * id);
        for (unsigned shift = 0; shift < product.depth; shift += 8)
            bytes.push_back(static_cast<std::byte>((word >> shift) & 255));
    }
    return bytes;
}

struct Sample {
    ir::FrameHeader header;
    std::string product_label;
    std::vector<std::byte> pixels;
    bool returned{};
};

void verify_sample(const Product& p, const Sample& sample, std::chrono::nanoseconds prior) {
    const auto& h = sample.header;
    check(sample.product_label == label(p.id), "incorrect product identity");
    check(h.getWidth() == p.width && h.getHeight() == p.height && h.getBitsPerPixel() == p.depth &&
          h.getNumBands() == 1 && h.getFormat() == ir::PixelFormat::Mono && h.getImageType() == ir::ImageType::Staring &&
          h.getIntegrationTime() == 1ms, "incorrect delivered layout or frozen exposure");
    // FrameHeader carries the nanoseconds, not the provenance/domain/event.
    // The selected mode, exact model, and rejection controls establish those.
    constexpr std::chrono::nanoseconds first = 1000s + 7ms;
    check(h.getSystemTime() == (prior == 0ns ? first : prior + 7ms), "incorrect test timestamp evidence");
    const auto id = h.getFrameID();
    check(p.source ? id >= 1001 && id < 2000 : id >= 101 && id < 1001, "incorrect native block identity");
    check(sample.pixels == expected(p, id), "incorrect packed payload bytes");
    check(sample.returned, "destination was not returned");
}

struct Observations {
    std::mutex mutex;
    std::condition_variable changed;
    std::array<std::vector<Sample>, 3> samples;
    bool error{};

    bool await(std::span<const Product> products, unsigned source, std::chrono::milliseconds bound) {
        std::unique_lock lock(mutex);
        return changed.wait_for(lock, bound, [&] {
            if (error) return true; // wake for failure as well as completion
            for (std::size_t i = 0; i < products.size(); ++i)
                if (products[i].source == source && samples[i].size() < minimum) return false;
            return true;
        });
    }
};

struct Listener final : ir::ImageListener {
    Listener(Observations& observed, std::size_t slot, unsigned id, const std::byte* destination)
        : observations(observed), index(slot), product(id), memory(destination) {}

    void onImage(const ir::Channel& channel, const ir::FrameHeader& header, std::shared_ptr<ir::Buffer> buffer) override {
        bool released = false;
        try {
            check(buffer && buffer->getContext() == product && buffer->getBufferAddress() == memory &&
                  buffer->getImageAddress() == memory && buffer->getSize() > 0 && buffer->getSize() <= 156,
                  "wrong destination buffer");
            Sample sample{header, channel.getCapabilities().getChanID().getDescriptiveLabel(),
                          {memory, memory + buffer->getSize()}};
            released = true;
            sample.returned = buffer->release() == ir::Return::Success;
            std::lock_guard lock(observations.mutex);
            observations.samples[index].push_back(std::move(sample));
        } catch (...) {
            if (buffer && !released) (void)buffer->release();
            std::lock_guard lock(observations.mutex);
            observations.error = true;
        }
        observations.changed.notify_all();
    }

    Observations& observations;
    std::size_t index;
    unsigned product;
    const std::byte* memory;
};

struct Slot {
    std::array<std::byte, 156> memory{};
    std::shared_ptr<ir::Buffer> buffer;
    std::shared_ptr<ir::Channel> channel;
};

struct Attachments {
    ir::Control& control;
    Observations observed;
    std::array<Slot, 3> slots{};
    ~Attachments() {
        for (auto& slot : slots) if (slot.channel) {
            (void)slot.channel->disable();
            (void)control.detachChannel(slot.channel);
        }
    }
};

void require_retired(wire::Camera& camera, std::size_t from, std::span<const unsigned> expected_commands) {
    check(camera.reg(wire::acquisition) == 0 && camera.reg(wire::selector) == 0 && camera.reg(wire::ccp) == 0,
          "acquisition, selector or device control not retired");
    for (unsigned i = 0; i < 2; ++i)
        check(camera.reg(wire::port(i)) == 0 && camera.reg(wire::destination(i)) == wire::idle_destination(i),
              "receiver destination not restored");
    const auto writes = camera.writes();
    std::vector<unsigned> commands;
    for (const auto& w : std::span(writes).subspan(from)) if (w.address == wire::acquisition) {
        check(w.applied && w.ack_sent, "unacknowledged acquisition command");
        commands.push_back(w.value);
    }
    check(std::ranges::equal(commands, expected_commands), "incorrect native Start/Stop history");
}

template<class F> void detects(std::string_view message, F&& verify) {
    try { verify(); }
    catch (const std::runtime_error& error) { check(error.what() == message, "wrong negative-control diagnostic"); return; }
    throw std::runtime_error("negative-control error escaped detection");
}

void run(const Factories& f, wire::Camera& camera, const fs::path& modules, std::span<const Product> products,
         unsigned source, Mode mode, std::string_view scenario, bool restart = false, bool activation_failure = false,
         bool admission_failure = false, std::string agreements = df::agreements({"100", "200"})) {
    const bool aux = products.size() == 3;
    const unsigned peer = 1 - source;
    const auto module = modules / (aux ? "libcontrolled_two_gvsp_profile.so" : "libcontrolled_mono16_gvsp_profile.so");
    const auto profile = aux ? "controlled_two_gvsp_v1" : "controlled_mono16_gvsp_v1";
    const auto device = aux ? "ProjectFixture-AuxGvsp-MSTREAM003" : "ProjectFixture-TwoGvsp-MSTREAM003";
    const auto write_start = camera.writes().size();
    const auto emitted = camera.emitted(source), peer_emitted = camera.emitted(peer);
    check(f.select(static_cast<unsigned>(mode)), "select qualification time mode");
    df::File config;
    config.replace(df::document(df::row(name, "aravis", profile, device,
        ",\"timestamp_domain\":\"device\",\"profile_module\":\"" + module.string() + "\"" + (aux ? agreements : "")),
        aux ? "3" : "2"));
    check(setenv("GIGE_MEL_DEPLOYMENT_CONFIG", config.path().c_str(), 1) == 0, "set deployment file");
    std::vector<unsigned> commands;
    {
        const auto manager = f.manager(name);
        check(manager != nullptr, "create exported native manager");
        {
            const Library loaded(module, RTLD_NOW | RTLD_NOLOAD);
            (void)loaded.symbol<const void* (*)()>("gige_mel_camera_profile_module_v1", module);
        }
        const auto control = f.control(name, manager);
        check(control != nullptr, "create exported native Control");
        const auto init = control->init("");
        if (admission_failure) {
            check(init != ir::Return::Success && control->getCapabilities().empty() &&
                  f.statistics(manager).last_error.find("agreement") != std::string::npos, "Float32 admitted without its agreements");
        } else {
            check(init == ir::Return::Success, "initialize native topology");
            Attachments attached{*control, {}, {}};
            unsigned found = 0;
            for (const auto& cap : control->getCapabilities()) {
                if (cap.getChannelTypes() != std::vector{ir::ChannelType::IRSTImage}) continue;
                const auto p = std::ranges::find_if(products, [&](auto& product) {
                    return cap.getChanID().getDescriptiveLabel() == label(product.id);
                });
                check(p != products.end(), "unexpected Image route");
                const auto i = static_cast<std::size_t>(p - products.begin());
                auto& slot = attached.slots[i];
                check(!slot.channel && cap.getWidth() == p->width && cap.getHeight() == p->height &&
                      cap.getFormat() == ir::PixelFormat::Mono && cap.getNumberOfBands() == 1 &&
                      cap.getBitDepth() == p->depth && cap.getRowPitch() == p->pitch() &&
                      cap.getImageSize() == p->bytes() && cap.getBufferSize() == p->bytes(), "incorrect discovered Image layout");
                ir::Config cfg;
                cfg.setChannelType(ir::ChannelType::IRSTImage);
                cfg.setChanID(cap.getChanID());
                cfg.setImgLstnr(std::make_shared<Listener>(attached.observed, i, p->id, slot.memory.data()));
                slot.channel = control->attachChannel(cfg);
                slot.buffer = f.buffer(name, manager);
                slot.memory.fill(sentinel);
                check(slot.channel && slot.buffer && slot.buffer->init(slot.memory.data(), p->bytes(), p->id) == ir::Return::Success &&
                      slot.channel->registerBuffer(slot.buffer) == ir::Return::Success, "attach and register Image destination");
                ++found;
            }
            check(found == products.size(), "missing Image capabilities");
            for (unsigned run_index = 0; run_index < (restart ? 2u : 1u); ++run_index) {
                camera.traffic(source, wire::Camera::Traffic::paused);
                if (activation_failure) camera.fault(wire::Camera::Fault::ignore_port_one);
                for (std::size_t i = 0; i < products.size(); ++i) if (products[i].source == source) {
                    const auto status = attached.slots[i].channel->enable();
                    check((status == ir::Return::Success) != activation_failure, "unexpected receiver activation result");
                }
                const auto before = f.statistics(manager);
                if (!activation_failure) {
                    check(camera.reg(wire::acquisition) == 1 && camera.reg(wire::port(source)) && !camera.reg(wire::port(peer)),
                          "incorrect receiver activation");
                    camera.traffic(source, wire::Camera::Traffic::normal);
                    if (mode == Mode::nominal) {
                        check(attached.observed.await(products, source, 5s), "missing publication");
                    } else {
                        const auto deadline = std::chrono::steady_clock::now() + 5s;
                        while (std::chrono::steady_clock::now() < deadline) {
                            const auto stat = f.statistics(manager);
                            if (stat.rejected_frames >= before.rejected_frames + 6 || stat.delivered_frames || stat.stream_failures) break;
                            std::this_thread::sleep_for(2ms);
                        }
                    }
                    for (std::size_t i = 0; i < products.size(); ++i) if (products[i].source == source)
                        check(attached.slots[i].channel->disable() == ir::Return::Success, "disable Image and drain callbacks");
                    commands.insert(commands.end(), {1, 0});
                }
                const auto stat = f.statistics(manager);
                check(!attached.observed.error, "Image callback failed");
                std::size_t accepted = 0;
                for (std::size_t i = 0; i < products.size(); ++i) {
                    const auto& p = products[i];
                    auto& samples = attached.observed.samples[i];
                    const auto positive = mode == Mode::nominal && !activation_failure && p.source == source;
                    if (positive) {
                        check(samples.size() >= minimum, "missing publication");
                        check(std::ranges::all_of(std::span(attached.slots[i].memory).subspan(p.bytes()),
                              [](auto byte) { return byte == sentinel; }), "write beyond packed destination");
                        std::chrono::nanoseconds last{};
                        for (const auto& frame : samples) {
                            verify_sample(p, frame, last);
                            last = frame.header.getSystemTime();
                        }
                        accepted += samples.size();
                        std::cout << "  product " << p.id << " verified " << samples.size() << " accepted frames\n";
                    } else {
                        check(samples.empty() && std::ranges::all_of(attached.slots[i].memory, [](auto byte) { return byte == sentinel; }),
                              "unselected or unqualified Image reached registered storage");
                    }
                }
                check(stat.delivered_frames - before.delivered_frames == accepted && !stat.stream_failures,
                      "unexpected provider delivery or stream failure counters");
                if (mode != Mode::nominal && !activation_failure) {
                    check(stat.rejected_frames >= before.rejected_frames + 6 && camera.emitted(source) > emitted &&
                          stat.last_error.find("timestamp contract") != std::string::npos, "no native lease rejection progression");
                    detects("missing publication", [&] {
                        check(attached.observed.await(products, source, 0ms), "missing publication");
                    });
                }
                if (aux && source == 0 && mode == Mode::nominal) {
                    const auto& a = attached.observed.samples[0];
                    const auto& b = attached.observed.samples[1];
                    const auto common = std::min(a.size(), b.size()); // end of dispatch may race with disable
                    check(common >= minimum && std::ranges::equal(std::span(a).first(common), std::span(b).first(common), [](const Sample& x, const Sample& y) {
                        return x.header.getFrameID() == y.header.getFrameID() && x.header.getSystemTime() == y.header.getSystemTime();
                    }), "multipart time evidence not coherent");
                    auto wrong = a.front();
                    wrong.header.setSystemTime(0ns);
                    detects("incorrect test timestamp evidence", [&] { verify_sample(products[0], wrong, 0ns); });
                    wrong = a.front();
                    wrong.pixels.back() ^= std::byte{1};
                    detects("incorrect packed payload bytes", [&] { verify_sample(products[0], wrong, 0ns); });
                    wrong = a.front();
                    wrong.product_label = label(300);
                    detects("incorrect product identity", [&] { verify_sample(products[0], wrong, 0ns); });
                }
                for (auto& samples : attached.observed.samples) samples.clear();
            }
            for (std::size_t i = 0; i < products.size(); ++i) {
                auto& slot = attached.slots[i];
                check(slot.channel->unregisterBuffer(slot.buffer) == ir::Return::Success &&
                      control->detachChannel(slot.channel) == ir::Return::Success, "unregister and detach Image");
                slot.channel.reset();
            }
        }
    }
    check(camera.emitted(peer) == peer_emitted && ((!admission_failure && !activation_failure) || camera.emitted(source) == emitted),
          "unexpected wire emission");
    require_retired(camera, write_start, commands);
    std::cout << "PASS " << scenario << '\n';
}
} // namespace

int main(int argc, char** argv) {
    if (argc != 3) return 2;
    try {
        const fs::path provider(argv[1]), modules(argv[2]);
        check(provider.is_absolute() && modules.is_absolute(), "use absolute artifact paths");
        const Library library(provider);
        const Factories f{library.symbol<decltype(&getAPI_Manager)>("getAPI_Manager", provider),
            library.symbol<decltype(&ir::getControl)>("getControl", provider),
            library.symbol<decltype(&ir::getBuffer)>("getBuffer", provider),
            library.symbol<decltype(&gige_mel::provider_statistics)>(
                "_ZN8gige_mel19provider_statisticsERKSt10shared_ptrI11API_ManagerE", provider),
            library.symbol<decltype(&gige_mel_select_qualification_time)>("gige_mel_select_qualification_time", provider)};
        std::cout << "Qualification factory: " << fs::canonical(provider) << '\n';
        const Library sdk("libaravis-0.8.so.0", RTLD_NOW | RTLD_NOLOAD);
        struct Shutdown { void (*call)(); ~Shutdown() { call(); } } shutdown{sdk.symbol<void (*)()>("arv_shutdown")};
        sdk.symbol<void (*)(const char*)>("arv_gv_interface_set_discovery_interface_name")("lo");
        check(!f.select(42), "unsupported qualification mode selected");
        {
            wire::Camera camera(wire::auxiliary_images, true);
            {
                df::File config;
                config.replace(df::document(df::row(name, "aravis", "controlled_two_gvsp_v1",
                    "ProjectFixture-AuxGvsp-MSTREAM003", ",\"qualification_time\":true"), "3"));
                check(setenv("GIGE_MEL_DEPLOYMENT_CONFIG", config.path().c_str(), 1) == 0, "set negative deployment file");
                check(!f.manager(name) && camera.writes().empty(), "deployment accepted qualification clock selection");
                std::cout << "PASS deployment cannot select test time\n";
            }
            run(f, camera, modules, mixed, 0, Mode::nominal, "multipart 100/300 timestamp, bytes and retirement");
            run(f, camera, modules, mixed, 1, Mode::nominal, "plain 200 timestamp, bytes, restart and retirement", true);
            run(f, camera, modules, mixed, 0, Mode::absent, "absent source rejected native multipart leases");
            run(f, camera, modules, mixed, 1, Mode::invalid, "invalid time rejected native plain leases");
            run(f, camera, modules, mixed, 0, Mode::wrong_domain, "wrong domain rejected native multipart leases");
            run(f, camera, modules, mixed, 1, Mode::reception, "reception event rejected native plain leases");
            run(f, camera, modules, mixed, 0, Mode::nominal, "missing agreements rejected before acquisition", false, false, true, "");
            run(f, camera, modules, mixed, 0, Mode::nominal, "incompatible agreements rejected before acquisition", false, false, true,
                df::agreements({"100", "300"}));
            run(f, camera, modules, mixed, 1, Mode::nominal, "failed receiver activation retired", false, true);
        }
        {
            constexpr wire::Image mono{9, 5, wire::mono16, 90, 0};
            wire::Camera camera({mono, mono});
            run(f, camera, modules, integer, 0, Mode::nominal, "integer 100 timestamp, bytes and retirement");
            run(f, camera, modules, integer, 1, Mode::nominal, "integer 200 timestamp, bytes and retirement");
        }
        { const wire::Camera rebound; }
    } catch (const std::exception& error) {
        std::cerr << "FAIL native qualification: " << error.what() << '\n';
        return 1;
    }
    std::cout << "DEPLOY005_QUALIFICATION_COMPLETE (test-generated integration start, exact Image bytes, fixtures retired)\n";
    return 0;
}