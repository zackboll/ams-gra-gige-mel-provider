#include "aravis_private.hpp"
#include "aravis_virtual_clock.hpp"
#include "profiles/mono_free_running.hpp"
#include "support/aravis_multistream_wire.hpp"

#include <gige_mel/provider.hpp>
#include <irmel/library/c2/C2Channel.h>
#include <irmel/library/image/ImageChannel.h>
#include <irmel/library/irmel-types/FrameHeader.h>
#include <irmel/library/irmel-types/ImageListener.h>

#include <algorithm>
#include <future>
#include <iostream>
#include <latch>

namespace b = gige_mel::backend;
namespace ar = b::aravis;
namespace p = b::profiles;
namespace wire = aravis_multistream_wire;
namespace vc = aravis_virtual_clock;
namespace ir = ams::iface::irmel;
namespace mel = ams::iface::mel;
using namespace std::chrono_literals;
#define CHECK(e) do { if (!(e)) throw std::runtime_error(std::to_string(__LINE__) + ": " #e); } while (false)

namespace {
constexpr std::array mixed{wire::Image{}, wire::Image{9, 5, wire::mono16, 90, 0}};
constexpr std::array identical{wire::Image{}, wire::Image{}};
constexpr std::array both{b::StreamId{0}, b::StreamId{1}};
constexpr std::array first{both[0]}, second{both[1]};
constexpr std::string_view device_id = "ProjectFixture-TwoGvsp-MSTREAM003";

template<class T> T take(b::Result<T> result) {
    if (!result) throw std::runtime_error(result.error().message);
    return std::move(result).value();
}
void check(b::Status result) { if (!result) throw std::runtime_error(result.error().message); }
template<class T> void expect(const b::Result<T>& result, b::ErrorCode code, std::string_view text) {
    if (result || result.error().code != code || result.error().message.find(text) == std::string::npos)
        throw std::runtime_error(std::string("Expected ") + std::string(text) + "; got " +
                                 (result ? "success" : result.error().message));
}
template<class Predicate> void eventually(Predicate predicate, std::string_view why = "fixture progress",
                                          std::chrono::milliseconds timeout = 3s) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (!predicate()) {
        if (std::chrono::steady_clock::now() >= deadline) throw std::runtime_error("Timed out waiting for " + std::string(why));
        std::this_thread::sleep_for(2ms);
    }
}

class State final : public p::ICameraProfileState {
public:
    explicit State(p::NativeImagePlan plan) : plan_(std::move(plan)) {}
    b::CameraCapabilities capabilities() const override { return {}; }
    b::Result<b::CameraConfiguration> configuration(b::device_features::IDeviceFeatures&, const p::ConnectionCheck&) const override {
        return unsupported();
    }
    b::Result<b::CameraConfiguration> apply(b::device_features::IDeviceFeatures&, const b::CameraConfiguration&,
                                             const p::ConnectionCheck&, const p::BeforeWrite&) const override { return unsupported(); }
    b::Result<b::CameraConfiguration> preflight(b::device_features::IDeviceFeatures&) const override { return unsupported(); }
    p::FrameDecision validate_frame(const p::NativeFrameFacts& f, const b::CameraConfiguration& c, b::PixelRepresentation r) const override {
        return p::mono_free_running::validate_frame(f, c, r);
    }
    std::optional<p::NativeImagePlan> native_image_plan() const override { return plan_; }
    b::Status verify_native_image(b::device_features::IDeviceFeatures& f, const p::NativeImageTransport& entry) const override {
        const auto& c = entry.image.configuration;
        const auto r = entry.image.representation;
        const auto expected_pfnc = r == b::float32 ? p::pfnc_mono32f : p::pfnc_mono16;
        const std::pair<std::string_view, std::int64_t> settings[] = {
            {"Width", c.width}, {"Height", c.height}, {"OffsetX", c.offset_x}, {"OffsetY", c.offset_y},
            {"PayloadSize", entry.payload_bytes}};
        for (const auto& [feature, expected] : settings) {
            auto got = f.read_integer(feature);
            if (!got) return got.error();
            if (got.value() != expected) return mismatch(feature);
        }
        auto code = f.read_enum_value("PixelFormat");
        if (!code) return code.error();
        if (code.value() != expected_pfnc) return mismatch("PixelFormat PFNC");
        for (const auto& [feature, expected] : std::array<std::pair<std::string_view, std::string_view>, 3>{{
                 {"PixelFormat", r == b::float32 ? "Mono32f" : "Mono16"},
                 {"DeviceStreamChannelEndianness", "LittleEndian"}, {"AcquisitionMode", "Continuous"}}}) {
            auto got = f.read_string_or_enum(feature);
            if (!got) return got.error();
            if (got.value() != expected) return mismatch(feature);
        }
        auto exposure = f.read_float_feature("ExposureTime", b::device_features::ReadAccess::readable);
        if (!exposure) return exposure.error();
        auto rate = f.read_float_feature("AcquisitionFrameRate", b::device_features::ReadAccess::readable);
        if (!rate) return rate.error();
        if (exposure.value().value != std::chrono::duration<double, std::micro>(c.exposure).count()) return mismatch("ExposureTime");
        if (rate.value().value != c.frame_rate_hz) return mismatch("AcquisitionFrameRate");
        return {};
    }
private:
    static b::Error unsupported() { return {b::ErrorCode::unsupported, "Use fixed native products"}; }
    static b::Error mismatch(std::string_view feature) {
        return {b::ErrorCode::unsupported, "Controlled profile evidence mismatch: " + std::string(feature)};
    }
    const p::NativeImagePlan plan_;
};

class Profile final : public p::ICameraProfile {
public:
    Profile(const std::array<wire::Image, 2>& images, bool live_join, bool invalid) {
        plan_.select_while_acquiring = plan_.retire_while_acquiring = true;
        plan_.join_while_acquiring = live_join;
        for (unsigned i = 0; i < images.size(); ++i) {
            const auto& g = images[i];
            b::CameraConfiguration c;
            c.width = g.width; c.height = g.height; c.exposure = 1ms; c.frame_rate_hz = 50;
            plan_.transports.push_back({i, {{invalid ? 100u : 100u + i * 100u}, {i},
                g.format == wire::float32 ? b::float32 : b::mono16, c, {}, {}}, g.payload});
        }
    }
    std::string_view id() const noexcept override { return "controlled_two_gvsp_v1"; }
    b::Result<std::shared_ptr<const p::ICameraProfileState>> open(b::device_features::IDeviceFeatures& f) const override {
        for (const auto& [feature, expected] : std::array<std::pair<std::string_view, std::string_view>, 2>{{
                 {"DeviceVendorName", "ProjectFixture"}, {"DeviceModelName", "TwoGvsp"}}}) {
            auto got = f.read_string_or_enum(feature);
            if (!got) return got.error();
            if (got.value() != expected) return b::Error{b::ErrorCode::unsupported, "Not the controlled camera model"};
        }
        return std::shared_ptr<const p::ICameraProfileState>(std::make_shared<State>(plan_));
    }
private:
    p::NativeImagePlan plan_;
};

auto backend(const std::array<wire::Image, 2>& images = mixed, ar::TestHooks hooks = {}, bool join = true, bool invalid = false) {
    return ar::make_backend_for_interface({"GigEVision", []() -> ArvInterface* { return arv_gv_interface_get_instance(); }},
        std::move(hooks), std::make_shared<Profile>(images, join, invalid));
}

std::vector<unsigned> commands(const wire::Camera& camera) {
    std::vector<unsigned> values;
    for (const auto& w : camera.writes()) if (w.address == wire::acquisition && w.applied) values.push_back(w.value);
    return values;
}
void idle(const wire::Camera& camera) {
    CHECK(camera.reg(wire::selector) == 0);
    for (unsigned i = 0; i < 2; ++i) {
        CHECK(camera.reg(wire::port(i)) == 0);
        CHECK(camera.reg(wire::destination(i)) == wire::idle_destination(i));
    }
}
void history(std::string_view label, const wire::Camera& camera) {
    std::cout << label << ':';
    for (const auto& w : camera.writes()) {
        if (w.address == wire::selector) std::cout << " select=" << w.value;
        else if (w.address == wire::acquisition) std::cout << (w.value ? " Start" : " Stop");
        else if (w.address == wire::port(0) || w.address == wire::port(1))
            std::cout << " port" << (w.address == wire::port(0) ? 0 : 1) << (w.value ? "+" : "-");
        else continue;
        if (!w.applied) std::cout << "(not applied)";
    }
    std::cout << '\n';
}
void check_bytes(std::span<const std::byte> bytes, unsigned ch, std::uint64_t frame, const wire::Image& image) {
    const unsigned size = image.format == wire::mono16 ? 2u : 4u;
    CHECK(bytes.size() == image.width * image.height * size);
    for (std::size_t i = 0; i < bytes.size(); ++i)
        CHECK(bytes[i] == static_cast<std::byte>((wire::sample(ch, frame, i / size, image.format) >> (8 * (i % size))) & 0xff));
}
void frame(const b::FrameLease& lease, unsigned ch, const wire::Image& image, std::uint64_t generation) {
    const auto& d = lease.descriptor();
    CHECK(d.source == both[ch] && d.product.value == 100 + ch * 100);
    CHECK(d.configuration_generation == generation && d.stream_generation != 0 && !d.timestamp.valid);
    CHECK(d.width == image.width && d.height == image.height && d.native_frame_id != 0);
    CHECK(d.configuration.exposure == 1ms && d.configuration.frame_rate_hz == 50);
    CHECK(d.representation == (image.format == wire::mono16 ? b::mono16 : b::float32));
    CHECK(d.row_stride_bytes == image.width * (image.format == wire::mono16 ? 2 : 4));
    check_bytes(lease.bytes(), ch, d.native_frame_id, image);
}

void batch() {
    wire::Camera camera;
    std::atomic<unsigned> allocated{}, destroyed{};
    ar::TestHooks hooks;
    hooks.after_buffer_allocated = [&](ArvBuffer* buffer) {
        ++allocated;
        g_object_weak_ref(G_OBJECT(buffer), [](gpointer p, GObject*) { ++*static_cast<std::atomic<unsigned>*>(p); }, &destroyed);
    };
    hooks.before_command = [&](std::string_view command, ArvDevice*) {
        if (command == "AcquisitionStart") {
            CHECK(allocated - destroyed == 8);
            CHECK(camera.reg(wire::port(0)) && camera.reg(wire::port(1)) && !camera.reg(wire::selector));
        }
    };
    auto source = backend(mixed, hooks);
    auto device = take(source->open(device_id));
    const auto topology = take(device->stream_topology());
    CHECK(topology.streams.size() == 2 && topology.products.size() == 2);
    CHECK(topology.streams[0].id == both[0] && topology.streams[1].id == both[1]);
    CHECK(topology.products[0].id.value == 100 && topology.products[1].id.value == 200);
    CHECK(topology.products[0].representation == b::float32 && topology.products[1].representation == b::mono16);
    CHECK(commands(camera).empty() && allocated == 0);
    idle(camera);
    expect(device->start_acquisition(std::array{b::StreamId{9}}, 42), b::ErrorCode::invalid_argument, "Unknown");
    expect(device->start_acquisition(std::array{both[0], both[0]}, 42), b::ErrorCode::invalid_argument, "Duplicate");
    expect(device->create_stream(), b::ErrorCode::unsupported, "selected acquisition");
    expect(source->open(device_id), b::ErrorCode::busy, "already open");
    auto receivers = take(device->start_acquisition(std::array{both[1], both[0]}, 42));
    CHECK(receivers.size() == 2);
    auto pending = std::async(std::launch::async, [&] { return take(receivers[0]->receive(2s)); });
    auto a = take(receivers[1]->receive(2s)), z = pending.get();
    frame(a, 0, mixed[0], 42); frame(z, 1, mixed[1], 42);
    CHECK(a.descriptor().stream_generation != z.descriptor().stream_generation);
    CHECK(a.descriptor().native_frame_id < z.descriptor().native_frame_id);
    std::vector<b::FrameLease> held;
    for (unsigned i = 0; i < 3; ++i) held.push_back(take(receivers[1]->receive(2s)));
    expect(receivers[1]->receive(50ms), b::ErrorCode::timeout, "deadline");
    CHECK(receivers[1]->statistics().pool_starvation_events == 1);
    {
        auto peer = take(receivers[0]->receive(2s));
        frame(peer, 1, mixed[1], 42);
        CHECK(peer.descriptor().native_frame_id > z.descriptor().native_frame_id);
    }
    receivers[1]->request_stop(); receivers[1]->stop(); receivers[1].reset();
    CHECK(commands(camera) == std::vector<unsigned>{1});
    CHECK(!camera.reg(wire::port(0)) && camera.reg(wire::port(1)));
    auto joined = take(device->start_acquisition(first, 43));
    {
        auto new_frame = take(joined.front()->receive(2s));
        frame(new_frame, 0, mixed[0], 43);
        CHECK(new_frame.descriptor().stream_generation != a.descriptor().stream_generation);
        CHECK(new_frame.bytes().data() != a.bytes().data());
    }
    joined.clear();
    receivers.clear(); // final owner issues stop once
    check(device->close());
    CHECK((commands(camera) == std::vector<unsigned>{1, 0}));
    idle(camera);
    CHECK(allocated == 12 && destroyed == 7);
    auto reopened = take(source->open(device_id));
    check(reopened->close());
    frame(a, 0, mixed[0], 42); frame(z, 1, mixed[1], 42);
    for (auto& lease : held) frame(lease, 0, mixed[0], 42);
    held.clear();
    CHECK(destroyed == 10);
    { auto last_a = std::move(a); auto last_z = std::move(z); }
    CHECK(destroyed == allocated);
    history("batch, local retirement, live rejoin, final stop", camera);
}

void rollback() {
    wire::Camera camera;
    bool refuse_pool = false, fail_sdk = false;
    unsigned streams = 0;
    ar::TestHooks hooks;
    hooks.after_stream_created = [&](ArvStream*) {
        ++streams;
        if (fail_sdk) camera.set(0x904, 0); // second real SDK call refuses channel count
    };
    hooks.before_pool_allocation = [&](unsigned ch, std::size_t index) { return !refuse_pool || ch != 1 || index != 2; };
    auto source = backend(mixed, hooks);
    camera.fault(wire::Camera::Fault::ignore_select_one);
    expect(source->open(device_id), b::ErrorCode::io_error, "Selector readback mismatch");
    idle(camera);
    camera.fault(wire::Camera::Fault::none);
    expect(backend(mixed, {}, true, true)->open(device_id), b::ErrorCode::invalid_argument, "Duplicate image product");
    auto device = take(source->open(device_id));
    camera.fault(wire::Camera::Fault::ignore_port_one);
    expect(device->start_acquisition(both, 1), b::ErrorCode::io_error, "destination readback mismatch");
    CHECK(streams == 2 && commands(camera).empty()); idle(camera);
    camera.fault(wire::Camera::Fault::none);
    refuse_pool = true;
    expect(device->start_acquisition(both, 2), b::ErrorCode::resource_exhausted, "allocation refused");
    CHECK(streams == 4 && commands(camera).empty()); idle(camera);
    refuse_pool = false;
    fail_sdk = true;
    expect(device->start_acquisition(both, 3), b::ErrorCode::io_error, "No stream channel");
    fail_sdk = false;
    camera.set(0x904, 2);
    CHECK(streams == 5 && commands(camera).empty()); idle(camera);
    auto receivers = take(device->start_acquisition(both, 4));
    receivers.clear();
    CHECK((commands(camera) == std::vector<unsigned>{1, 0}));
    check(device->close()); idle(camera);
    history("rollback and explicit restart", camera);
}

void fenced() {
    wire::Camera camera;
    auto source = backend();
    auto device = take(source->open(device_id));
    camera.fault(wire::Camera::Fault::ignore_restore_zero);
    expect(device->start_acquisition(both, 1), b::ErrorCode::invalid_state, "selector restoration failed");
    CHECK(!camera.reg(wire::port(0)) && !camera.reg(wire::port(1)) && commands(camera).empty());
    expect(device->start_acquisition(first, 2), b::ErrorCode::invalid_state, "close explicitly");
    expect(device->close(), b::ErrorCode::io_error, "selector restoration failed");
    camera.fault(wire::Camera::Fault::none); camera.set(wire::selector, 0);
    device = take(source->open(device_id));
    auto receivers = take(device->start_acquisition(both, 3));
    camera.fault(wire::Camera::Fault::ignore_clear_one);
    receivers[1]->stop();
    frame(take(receivers[0]->receive(2s)), 0, mixed[0], 3);
    expect(device->start_acquisition(second, 4), b::ErrorCode::invalid_state, "destination cleanup");
    expect(device->close(), b::ErrorCode::io_error, "destination cleanup");
    CHECK((commands(camera) == std::vector<unsigned>{1, 0}));
    history("selector and destination fences", camera);
}

void admission_and_budget() {
    {
        wire::Camera camera;
        auto device = take(backend()->open(device_id));
        camera.set(wire::bank + wire::bank_stride + 16, 1);
        expect(device->start_acquisition(both, 1), b::ErrorCode::unsupported, "Endianness");
        camera.set(wire::bank + wire::bank_stride + 16, 0);
        CHECK(commands(camera).empty()); idle(camera);
        camera.traffic(1, wire::Camera::Traffic::wrong_format);
        auto receivers = take(device->start_acquisition(both, 2));
        expect(receivers[1]->receive(100ms), b::ErrorCode::timeout, "PFNC");
        frame(take(receivers[0]->receive(2s)), 0, mixed[0], 2);
        receivers[1]->stop();
        camera.traffic(1, wire::Camera::Traffic::short_payload);
        auto other = take(device->start_acquisition(second, 3));
        expect(other.front()->receive(100ms), b::ErrorCode::timeout, "last rejected buffer");
        other.clear();
        camera.traffic(1, wire::Camera::Traffic::incomplete);
        other = take(device->start_acquisition(second, 4));
        expect(other.front()->receive(150ms), b::ErrorCode::timeout, "deadline");
        CHECK(other.front()->statistics().incomplete_frames != 0);
        other.clear(); receivers.clear(); check(device->close()); idle(camera);
    }
    {
        auto big = mixed;
        for (auto& image : big) image.payload = 64u << 20;
        wire::Camera camera(big);
        auto device = take(backend(big)->open(device_id));
        expect(device->start_acquisition(both, 1), b::ErrorCode::resource_exhausted, "aggregate");
        CHECK(commands(camera).empty()); idle(camera);
        auto a = take(device->start_acquisition(first, 2));
        expect(device->start_acquisition(second, 3), b::ErrorCode::resource_exhausted, "aggregate");
        std::vector<b::FrameLease> held;
        for (int i = 0; i < 3; ++i) held.push_back(take(a.front()->receive(2s)));
        a.clear();
        expect(device->start_acquisition(second, 4), b::ErrorCode::resource_exhausted, "retained");
        held.pop_back();
        auto z = take(device->start_acquisition(second, 5)); // 128 + 256 MiB exactly
        frame(take(z.front()->receive(2s)), 1, big[1], 5);
        z.clear(); held.clear(); check(device->close()); idle(camera);
    }
}

void uncertainty_and_batch_only() {
    wire::Camera camera;
    bool fail_start = false, fail_stop = false;
    ar::TestHooks hooks;
    hooks.command_result = [&](std::string_view cmd, ArvDevice*) -> std::optional<b::Error> {
        if ((cmd == "AcquisitionStart" && fail_start) || (cmd == "AcquisitionStop" && fail_stop))
            return b::Error{b::ErrorCode::timeout, std::string(cmd) + " result deliberately uncertain after wire effect"};
        return {};
    };
    auto source = backend(mixed, hooks, false);
    auto device = take(source->open(device_id));
    expect(device->start_acquisition(first, 1), b::ErrorCode::unsupported, "complete native receiver batch");
    fail_start = fail_stop = true;
    expect(device->start_acquisition(both, 2), b::ErrorCode::timeout, "compensating AcquisitionStop failed");
    CHECK((commands(camera) == std::vector<unsigned>{1, 0})); idle(camera);
    expect(device->start_acquisition(both, 3), b::ErrorCode::invalid_state, "uncertain");
    fail_start = fail_stop = false;
    expect(device->close(), b::ErrorCode::timeout, "recovered");
    CHECK((commands(camera) == std::vector<unsigned>{1, 0, 0}));
    device = take(source->open(device_id));
    auto receivers = take(device->start_acquisition(both, 4));
    receivers[1]->stop();
    expect(device->start_acquisition(second, 5), b::ErrorCode::unsupported, "complete native receiver batch");
    frame(take(receivers[0]->receive(2s)), 0, mixed[0], 4);
    fail_stop = true;
    receivers[0]->stop();
    expect(device->start_acquisition(both, 6), b::ErrorCode::invalid_state, "AcquisitionStop");
    fail_stop = false;
    receivers[1]->stop(); // not the owner of the uncertain command
    CHECK((commands(camera) == std::vector<unsigned>{1, 0, 0, 1, 0}));
    receivers[0]->stop(); // worker/teardown repetition cannot retry an uncertain command
    CHECK((commands(camera) == std::vector<unsigned>{1, 0, 0, 1, 0}));
    expect(device->close(), b::ErrorCode::timeout, "recovered");
    CHECK((commands(camera) == std::vector<unsigned>{1, 0, 0, 1, 0, 0})); idle(camera);
    history("batch-only refusal and explicit recovery", camera);
}

void concurrency(bool repeat_only) {
    wire::Camera camera(identical);
    std::latch* waiting = nullptr;
    ar::TestHooks hooks;
    hooks.gvsp_receive_buffer_request_bytes = 65536;
    hooks.before_native_wait = [&] {
        thread_local bool entered = false;
        if (waiting && !entered) { entered = true; waiting->count_down(); }
    };
    auto source = backend(identical, hooks);
    auto device = take(source->open(device_id));
    constexpr unsigned runs = 12;
    for (unsigned i = 0; i < runs; ++i) {
        auto receivers = take(device->start_acquisition(both, i + 1));
        auto a = std::async(std::launch::async, [&] { return take(receivers[0]->receive(2s)); });
        auto z = take(receivers[1]->receive(2s));
        frame(a.get(), 0, identical[0], i + 1); frame(z, 1, identical[1], i + 1);
        std::latch go(1);
        std::jthread stop([&] { go.wait(); receivers[0]->request_stop(); receivers[0]->stop(); });
        std::jthread close_or_stop([&] {
            go.wait();
            if (i + 1 == runs) check(device->close());
            else { receivers[1]->request_stop(); receivers[1]->stop(); }
        });
        go.count_down();
        stop.join(); close_or_stop.join();
        idle(camera);
    }
    const auto observed = commands(camera);
    CHECK(observed.size() == runs * 2);
    for (std::size_t i = 0; i < observed.size(); ++i) CHECK(observed[i] == (i % 2 == 0 ? 1u : 0u));
    if (repeat_only) return;

    device = take(source->open(device_id));
    camera.traffic(0, wire::Camera::Traffic::paused); camera.traffic(1, wire::Camera::Traffic::paused);
    auto receivers = take(device->start_acquisition(both, 100));
    std::latch in_receive(2);
    waiting = &in_receive;
    auto a = std::async(std::launch::async, [&] { return receivers[0]->receive(8s); });
    auto z = std::async(std::launch::async, [&] { return receivers[1]->receive(8s); });
    in_receive.wait();
    camera.set(wire::ccp, 0); // genuine pinned heartbeat detects loss
    expect(a.get(), b::ErrorCode::disconnected, "control lost");
    expect(z.get(), b::ErrorCode::disconnected, "control lost");
    waiting = nullptr;
    const auto before = commands(camera);
    expect(device->close(), b::ErrorCode::disconnected, "control lost");
    receivers.clear();
    CHECK(commands(camera) == before && before.back() == 1);
    CHECK(camera.reg(wire::ccp) == 0);
}

struct MelListener final : ir::ImageListener {
    MelListener(unsigned ch, std::shared_ptr<vc::Ledger> ledger) : channel(ch), evidence(std::move(ledger)) {}
    void onImage(const ir::Channel&, const ir::FrameHeader& h, std::shared_ptr<ir::Buffer> buffer) override {
        try {
            const auto source = evidence->by_frame_id(h.getFrameID());
            CHECK(source && source->retired && source->substituted && !source->original.timestamp.valid);
            CHECK(source->original.product.value == 100 + channel * 100 && source->original.source == both[channel]);
            CHECK(h.getWidth() == 13 && h.getHeight() == 3 && h.getBitsPerPixel() == 32 && h.getNumBands() == 1);
            CHECK(h.getIntegrationTime() == 1ms && h.getSystemTime() == source->delivered.timestamp.value);
            CHECK(buffer->getImageAddress() == destination);
            const auto bytes = std::span(static_cast<const std::byte*>(buffer->getImageAddress()), 156u);
            CHECK(std::ranges::equal(bytes, *source->original_bytes));
            check_bytes(bytes, channel, h.getFrameID(), identical[channel]);
            std::lock_guard lock(mutex);
            worker = std::this_thread::get_id();
        } catch (...) { correct = false; }
        if (buffer->release() != ir::Return::Success) correct = false;
        ++seen;
    }
    std::thread::id worker_id() { std::lock_guard lock(mutex); return worker; }
    const unsigned channel;
    const std::shared_ptr<vc::Ledger> evidence;
    const void* destination{};
    std::atomic<unsigned> seen{};
    std::atomic<bool> correct{true};
    std::mutex mutex;
    std::thread::id worker;
};

void mel_delivery(bool virtual_time) {
    wire::Camera camera(identical);
    auto ledger = std::make_shared<vc::Ledger>();
    auto clock = virtual_time ? std::make_shared<vc::Clock>() : std::shared_ptr<vc::Clock>{};
    auto decorated = std::make_shared<vc::Backend>(backend(identical), clock, ledger);
    std::array<std::array<std::byte, 156>, 2> memory{};
    std::array listeners{std::make_shared<MelListener>(0, ledger), std::make_shared<MelListener>(1, ledger)};
    const gige_mel::ProviderSettings settings{.instance = "native-multi", .device_id = std::string(device_id),
        .timestamp_domain = b::ClockDomain::device};
    {
        auto denied = gige_mel::make_api_manager(settings, decorated, {{{100}, b::float32}});
        auto control = ir::getControl(settings.instance, denied);
        CHECK(control && control->init("") == ir::Return::Fail);
        CHECK(commands(camera).empty()); idle(camera);
    }
    auto manager = gige_mel::make_api_manager(settings, decorated, {{{100}, b::float32}, {{200}, b::float32}});
    auto control = ir::getControl(settings.instance, manager);
    CHECK(control && control->init("") == ir::Return::Success);
    std::array<std::shared_ptr<ir::ImageChannel>, 2> channels{};
    std::shared_ptr<ir::C2Channel> c2;
    for (const auto& cap : control->getCapabilities()) {
        ir::Config cfg;
        cfg.setChanID(cap.getChanID());
        if (cap.getChannelTypes() == std::vector{ir::ChannelType::CommandAndControl}) {
            cfg.setChannelType(ir::ChannelType::CommandAndControl);
            c2 = std::dynamic_pointer_cast<ir::C2Channel>(control->attachChannel(cfg));
        } else if (cap.getChannelTypes() == std::vector{ir::ChannelType::IRSTImage}) {
            const auto label = cap.getChanID().getDescriptiveLabel();
            CHECK(label == "native-multi/image/100" || label == "native-multi/image/200");
            const unsigned i = label.ends_with("100") ? 0u : 1u;
            CHECK(!channels[i] && cap.getBitDepth() == 32 && cap.getRowPitch() == 52 && cap.getBufferSize() == 156);
            cfg.setChannelType(ir::ChannelType::IRSTImage);
            cfg.setImgLstnr(listeners[i]);
            listeners[i]->destination = memory[i].data();
            channels[i] = std::dynamic_pointer_cast<ir::ImageChannel>(control->attachChannel(cfg));
            auto buffer = ir::getBuffer(settings.instance, manager);
            CHECK(buffer && buffer->init(memory[i].data(), memory[i].size(), 0) == ir::Return::Success);
            CHECK(channels[i] && channels[i]->registerBuffer(buffer) == ir::Return::Success);
        }
    }
    CHECK(c2 && channels[0] && channels[1]);
    CHECK(channels[0]->enable() == ir::Return::Success);
    if (virtual_time) eventually([&] { return listeners[0]->seen >= 2; }, "first MEL source");
    CHECK(listeners[1]->seen == 0 && !camera.reg(wire::port(1)));
    CHECK(channels[1]->enable() == ir::Return::Success);
    if (virtual_time) {
        eventually([&] { return listeners[1]->seen >= 3; }, "joined MEL source");
        CHECK(listeners[0]->worker_id() != listeners[1]->worker_id());
        CHECK(channels[0]->disable() == ir::Return::Success);
        const auto stopped = listeners[0]->seen.load(), peer = listeners[1]->seen.load();
        eventually([&] { return listeners[1]->seen > peer; }, "MEL peer after local retirement");
        CHECK(listeners[0]->seen == stopped && commands(camera) == std::vector<unsigned>{1});
        CHECK(channels[0]->enable() == ir::Return::Success);
        eventually([&] { return listeners[0]->seen > stopped; }, "rejoined MEL source");
    } else {
        eventually([&] { return gige_mel::provider_statistics(manager).rejected_frames >= 6; }, "production timestamp rejection");
        CHECK(!listeners[0]->seen && !listeners[1]->seen);
    }
    ir::ModeCmd standby;
    standby.setState(mel::MFA_State::Standby); standby.setMode(ir::MFA_Mode::Unused);
    CHECK(c2->send(standby).get());
    CHECK(listeners[0]->correct && listeners[1]->correct && ledger->outstanding() == 0);
    CHECK((commands(camera) == std::vector<unsigned>{1, 0})); idle(camera);
    history(virtual_time ? "standard sequential MEL enable and Standby" : "production invalid-time rejection", camera);
}
} // namespace

int main(int argc, char** argv) {
    arv_gv_interface_set_discovery_interface_name("lo");
    try {
        if (argc == 2 && std::string_view(argv[1]) == "concurrency") concurrency(true);
        else if (argc == 2 && std::string_view(argv[1]) == "mel") mel_delivery(true);
        else {
            batch(); rollback(); fenced(); admission_and_budget(); uncertainty_and_batch_only();
            concurrency(false); mel_delivery(true); mel_delivery(false);
        }
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}