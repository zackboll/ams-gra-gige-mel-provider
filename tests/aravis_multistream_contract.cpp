#include "aravis_private.hpp"
#include "aravis_native.hpp"
#include "aravis_selected_time_probe.hpp"
#include "aravis_virtual_clock.hpp"
#include <gige_mel/profile/mono_free_running.hpp>
#include "support/aravis_multistream_wire.hpp"
#include "support/native_image_test_profile.hpp"
#include "support/native_optics_oracle.hpp"
#include "device_registers.hpp"

#include <gige_mel/provider.hpp>
#include <irmel/library/c2/C2Channel.h>
#include <irmel/library/image/ImageChannel.h>
#include <irmel/library/irmel-types/FrameHeader.h>
#include <irmel/library/irmel-types/ImageListener.h>
#include <nlohmann/json.hpp>

#include <sys/resource.h>

#include <algorithm>
#include <csignal>
#include <filesystem>
#include <fstream>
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


auto backend(const std::array<wire::Image, 2>& images = mixed, ar::TestHooks hooks = {}, bool join = true, bool invalid = false) {
    return ar::make_backend_for_interface({"GigEVision", []() -> ArvInterface* { return arv_gv_interface_get_instance(); }},
        std::move(hooks), std::make_shared<native_image_test_profile::Profile>(images, join, invalid));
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

bool channel_write(const wire::Camera::Write& write) {
    return write.address == wire::selector || write.address == wire::port(0) || write.address == wire::port(1) ||
           write.address == wire::destination(0) || write.address == wire::destination(1);
}

void strict_history(std::string_view label, const wire::Camera& camera) {
    std::cout << "Wire retirement " << label << ':';
    for (const auto& w : camera.writes()) {
        std::cout << " [0x" << std::hex << w.address << "=0x" << w.value << std::dec << ' '
                  << (w.acquiring ? "active" : "idle") << ' ' << (w.applied ? "applied" : "rejected")
                  << (w.ack_sent ? " replied" : " no-ack") << ']';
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

void stopped_only_sdk_boundary() {
    using Camera = wire::Camera;
    {
        Camera camera(wire::auxiliary_images, true, {}, Camera::Sequencing::stopped_only);
        for (bool invalid_join : {false, true}) {
            auto plan = native_image_test_profile::stopped_only_auxiliary_plan();
            plan.join_while_acquiring = invalid_join;
            auto source = ar::make_backend_for_interface({"GigEVision", &arv_gv_interface_get_instance}, {},
                std::make_shared<native_image_test_profile::Profile>(std::move(plan), "AuxGvsp"));
            expect(source->open("ProjectFixture-AuxGvsp-MSTREAM003"), b::ErrorCode::unsupported,
                   invalid_join ? "live join requires" : "GVSP finalizer writes the destination port");
        }
        const auto attempts = camera.writes();
        CHECK(std::ranges::none_of(attempts, [](const auto& w) { return channel_write(w) || w.address == wire::acquisition; }));
        idle(camera);
        strict_history("strict plan refused", camera);
    }

    // Isolate the pinned SDK effect, not an alternate adapter ownership path.
    // Direct SDK access uses only the controlled 127.0.0.1 endpoint. No profile
    // admission is bypassed to deliver MEL frames in this experiment.
    for (auto fault : {Camera::Fault::none, Camera::Fault::reject_stop, Camera::Fault::drop_stop_ack}) {
        Camera camera(wire::auxiliary_images, true, {}, Camera::Sequencing::stopped_only);
        using ar::detail::GObjectPtr;
        using ar::detail::ErrorSlot;
        GObjectPtr<GInetAddress> loopback(g_inet_address_new_from_string("127.0.0.1"));
        ErrorSlot open_error;
        GObjectPtr<ArvDevice> dev(arv_gv_device_new(loopback.get(), loopback.get(), open_error.out()));
        CHECK(dev && !open_error.failed());
        arv_gv_device_set_packet_size_adjustment(ARV_GV_DEVICE(dev.get()), ARV_GV_PACKET_SIZE_ADJUSTMENT_NEVER);
        const auto set = [&](const char* name, gint64 value) {
            ErrorSlot error;
            arv_device_set_integer_feature_value(dev.get(), name, value, error.out());
            CHECK(!error.failed());
        };
        std::array<GObjectPtr<ArvStream>, 2> streams;
        for (unsigned i = 0; i < streams.size(); ++i) {
            set("ArvGevStreamChannelSelector", i);
            ErrorSlot error;
            streams[i].reset(arv_device_create_stream(dev.get(), nullptr, nullptr, error.out()));
            CHECK(streams[i] && !error.failed());
            CHECK(camera.reg(wire::destination(i)) == 0x7f000001 && camera.reg(wire::port(i)) != 0);
        }
        set("ArvGevStreamChannelSelector", 0);
        ErrorSlot start_error;
        arv_device_execute_command(dev.get(), "AcquisitionStart", start_error.out());
        CHECK(!start_error.failed() && camera.reg(wire::acquisition) == 1);
        camera.fault(fault);
        ErrorSlot stop_error;
        arv_device_execute_command(dev.get(), "AcquisitionStop", stop_error.out());
        CHECK(stop_error.failed() == (fault != Camera::Fault::none));
        const auto after_stop = camera.writes().size();
        CHECK(camera.reg(wire::acquisition) == (fault == Camera::Fault::reject_stop ? 1u : 0u));
        streams = {};
        const auto attempts = camera.writes();
        CHECK(after_stop < attempts.size());
        CHECK(std::ranges::count_if(attempts, [](const auto& w) { return w.address == wire::acquisition && w.value == 1 && w.applied; }) == 1);
        CHECK(std::ranges::any_of(attempts, [&](const auto& w) {
            return w.address == wire::acquisition && w.value == 0 &&
                   w.applied == (fault != Camera::Fault::reject_stop) && w.ack_sent == (fault != Camera::Fault::drop_stop_ack);
        }));
        const auto cleanup = std::span(attempts).subspan(after_stop);
        CHECK(std::ranges::all_of(cleanup, [&](const auto& w) {
            return (w.address == wire::port(0) || w.address == wire::port(1)) && w.value == 0 &&
                   w.acquiring == (fault == Camera::Fault::reject_stop) && w.applied == !w.acquiring;
        }));
        for (unsigned i = 0; i < streams.size(); ++i)
            CHECK(std::ranges::any_of(cleanup, [&](const auto& w) { return w.address == wire::port(i); }));
        dev.reset();
        CHECK(std::ranges::count_if(camera.writes(), [](const auto& w) { return w.address == wire::acquisition; }) ==
              std::ranges::count_if(attempts, [](const auto& w) { return w.address == wire::acquisition; }));
        strict_history(fault == Camera::Fault::none ? "confirmed Stop" :
                       fault == Camera::Fault::reject_stop ? "rejected Stop" : "lost Stop ACK", camera);
    }

    {
        // Use the previously qualified prepared class to observe real heartbeat
        // loss and distinguish adapter cleanup from mandatory SDK finalization.
        Camera camera(wire::auxiliary_images, true, {}, Camera::Sequencing::stopped_only);
        auto source = ar::make_backend_for_interface({"GigEVision", &arv_gv_interface_get_instance}, {},
            std::make_shared<native_image_test_profile::Profile>(native_image_test_profile::auxiliary_plan(false), "AuxGvsp"));
        auto device = take(source->open("ProjectFixture-AuxGvsp-MSTREAM003"));
        auto streams = take(device->start_acquisition(both, 1));
        camera.set(wire::ccp, 0);
        eventually([&] {
            const auto result = device->configuration();
            return !result && result.error().code == b::ErrorCode::disconnected;
        }, "pinned heartbeat reports loss", 5s);
        const auto before_close = camera.writes().size();
        expect(device->close(), b::ErrorCode::disconnected, "control lost");
        streams.clear();
        const auto attempts = camera.writes();
        const auto cleanup = std::span(attempts).subspan(before_close);
        CHECK(std::ranges::all_of(cleanup, [](const auto& w) {
            return w.address == wire::ccp || ((w.address == wire::port(0) || w.address == wire::port(1)) &&
                   w.value == 0 && !w.applied && w.acquiring);
        }));
        for (unsigned i = 0; i < 2; ++i)
            CHECK(std::ranges::any_of(cleanup, [&](const auto& w) { return w.address == wire::port(i); }));
        strict_history("confirmed control loss", camera);
    }
    std::cout << "PASS strict Aravis admission refused and pinned finalizer attempted writes verified\n";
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

constexpr std::string_view auxiliary_device_id = "ProjectFixture-AuxGvsp-MSTREAM003";
auto auxiliary_backend(ar::TestHooks hooks = {}, std::string_view id = "controlled_two_gvsp_v1",
                       std::shared_ptr<std::atomic<unsigned>> optics = {}, bool join = true) {
    return ar::make_backend_for_interface({"GigEVision", []() -> ArvInterface* { return arv_gv_interface_get_instance(); }},
        std::move(hooks), std::make_shared<native_image_test_profile::Profile>(
            native_image_test_profile::auxiliary_plan(join), "AuxGvsp", id, std::move(optics)));
}

void auxiliary_bytes(std::span<const std::byte> bytes, bool aux, std::uint32_t id, std::size_t stride) {
    constexpr std::array<std::uint32_t, 10> raw{0, 1, 0xff, 0x100, 0xfff, 0x1000, 0x7fff, 0x8000, 0xfffe, 0xffff};
    const unsigned width = aux ? 5 : 13, height = aux ? 2 : 3, word = aux ? 2 : 4;
    CHECK(bytes.size() == (height - 1) * stride + width * word);
    for (unsigned y = 0; y < height; ++y) for (unsigned x = 0; x < width; ++x) {
        const auto sample = aux ? raw[y * width + x] : wire::sample(0, id, y * width + x, wire::float32);
        for (unsigned i = 0; i < word; ++i)
            CHECK(bytes[y * stride + x * word + i] == static_cast<std::byte>((sample >> (8 * i)) & 0xff));
    }
}

void auxiliary_ownership() {
    wire::Camera camera(wire::auxiliary_images, true);
    std::atomic<unsigned> allocated{}, destroyed{};
    ar::TestHooks hooks;
    hooks.after_buffer_allocated = [&](ArvBuffer* buffer) {
        ++allocated;
        g_object_weak_ref(G_OBJECT(buffer), [](gpointer p, GObject*) { ++*static_cast<std::atomic<unsigned>*>(p); }, &destroyed);
    };
    const auto source = auxiliary_backend(hooks);
    auto dev = take(source->open(auxiliary_device_id));
    const auto topology = take(dev->stream_topology());
    CHECK(topology.products.size() == 3 && topology.streams.size() == 2);
    auto streams = take(dev->start_acquisition(both, 19));
    auto& a = *streams[0]; auto& z = *streams[1];
    for (unsigned i = 0; i < 6; ++i) {
        auto primary_seen = take(ar::receive_with_native_timestamps(a, 1s));
        auto aux_seen = take(ar::receive_with_native_timestamps(a, 0ms));
        auto& primary = primary_seen.frame;
        auto& aux = aux_seen.frame;
        const auto& parent = primary_seen.native.payload;
        CHECK(parent == aux_seen.native.payload && parent.occurrence == i + 1 && parent.native_channel == 0);
        CHECK(parent.sdk_buffer_timestamp_ns == parent.native_frame_id * 10000 && parent.sdk_system_timestamp_ns);
        CHECK(primary_seen.native.native_component.value == wire::primary_purpose && aux_seen.native.native_component.value == wire::auxiliary_purpose);
        CHECK(primary_seen.native.source_row_stride == 56 && aux_seen.native.source_row_stride == 14);
        const auto& d = primary.descriptor(); const auto& e = aux.descriptor();
        CHECK(d.product.value == 100 && e.product.value == 300 && d.source == e.source && d.source == both[0]);
        CHECK(d.stream_generation == e.stream_generation && d.native_frame_id == e.native_frame_id);
        CHECK(d.configuration_generation == 19 && e.configuration_generation == 19);
        CHECK(!d.timestamp.valid && !e.timestamp.valid);
        CHECK(d.row_stride_bytes == 56 && e.row_stride_bytes == 14);
        CHECK(aux.bytes().data() == primary.bytes().data() + 168);
        if (i % 2 == 0) primary = b::FrameLease({}, {}, {});
        else aux = b::FrameLease({}, {}, {});
        const auto& survivor = i % 2 == 0 ? aux : primary;
        auxiliary_bytes(survivor.bytes(), i % 2 == 0, static_cast<std::uint32_t>(survivor.descriptor().native_frame_id),
                        survivor.descriptor().row_stride_bytes);
    }
    // A plain receive still stages the same observation for an observed sibling.
    auto ordinary = take(a.receive(1s));
    auto sibling = take(ar::receive_with_native_timestamps(a, 0ms));
    CHECK(sibling.native.payload.native_frame_id == ordinary.descriptor().native_frame_id);
    ordinary = b::FrameLease({}, {}, {});
    sibling.frame = b::FrameLease({}, {}, {});
    auto pending = take(ar::receive_with_native_timestamps(a, 1s)).frame;
    a.request_stop();
    expect(ar::receive_with_native_timestamps(a, 0ms), b::ErrorCode::stopped, "stopped");
    a.stop();
    CHECK(destroyed == 3 && allocated == 8);
    frame(take(z.receive(1s)), 1, wire::auxiliary_images[1], 19);
    auto restart = take(dev->start_acquisition(first, 20));
    auto primary = take(restart[0]->receive(1s));
    auto aux = take(restart[0]->receive(0ms));
    CHECK(primary.descriptor().stream_generation != pending.descriptor().stream_generation);
    CHECK(primary.descriptor().configuration_generation == 20 && primary.bytes().data() != pending.bytes().data());
    // Leave a sibling undispatched on this generation and race close with the
    // single receive owner. An already committed receive may win the race.
    { auto unused = take(restart[0]->receive(1s)); }
    auto receiving = std::async(std::launch::async, [&] { return ar::receive_with_native_timestamps(*restart[0], 1s); });
    check(dev->close());
    { auto result = receiving.get(); if (!result) CHECK(result.error().code == b::ErrorCode::disconnected); }
    expect(restart[0]->receive(0ms), b::ErrorCode::disconnected, "closed");
    streams.clear(); restart.clear(); dev.reset();
    CHECK(allocated == 12 && destroyed == 10);
    auxiliary_bytes(primary.bytes(), false, static_cast<std::uint32_t>(primary.descriptor().native_frame_id), 56);
    auxiliary_bytes(aux.bytes(), true, static_cast<std::uint32_t>(aux.descriptor().native_frame_id), 14);
    primary = b::FrameLease({}, {}, {});
    CHECK(destroyed == 10);
    aux = b::FrameLease({}, {}, {});
    CHECK(destroyed == 11);
    pending = b::FrameLease({}, {}, {});
    CHECK(destroyed == 12);
    idle(camera);
}

void observed_receiver_stop() {
    wire::Camera camera(mixed);
    camera.traffic(0, wire::Camera::Traffic::paused);
    std::latch waiting(1);
    std::atomic<bool> first_wait{true};
    ar::TestHooks hooks;
    hooks.before_native_wait = [&] {
        if (first_wait.exchange(false)) waiting.count_down();
    };
    auto dev = take(backend(mixed, hooks)->open(device_id));
    auto streams = take(dev->start_acquisition(both, 63));
    auto receiving = std::async(std::launch::async, [&] { return ar::receive_with_native_timestamps(*streams[0], 2s); });
    waiting.wait();
    streams[0]->stop();
    expect(receiving.get(), b::ErrorCode::stopped, "stopped");
    CHECK((commands(camera) == std::vector<unsigned>{1}));
    auto peer = take(ar::receive_with_native_timestamps(*streams[1], 1s));
    CHECK(peer.native.payload.source == both[1] && peer.native.configuration_generation == 63);
    check(dev->close());
    CHECK((commands(camera) == std::vector<unsigned>{1, 0})); idle(camera);
    frame(peer.frame, 1, mixed[1], 63);
}

void auxiliary_negatives() {
    wire::Camera camera(wire::auxiliary_images, true);
    auto dev = take(auxiliary_backend()->open(auxiliary_device_id));
    for (const auto mode : {wire::Camera::Traffic::wrong_format, wire::Camera::Traffic::wrong_purpose,
                            wire::Camera::Traffic::duplicate_purpose, wire::Camera::Traffic::short_payload,
                            wire::Camera::Traffic::incomplete}) {
        camera.traffic(0, mode);
        auto streams = take(dev->start_acquisition(first, 3));
        expect(streams[0]->receive(120ms), b::ErrorCode::timeout, "deadline");
        CHECK(!streams[0]->statistics().delivered_frames);
    }
    check(dev->close());
}

using Json = nlohmann::json;

struct TimingDirectory {
    std::filesystem::path path;
    TimingDirectory() {
        auto pattern = (std::filesystem::temp_directory_path() / "gige-selected-timing-XXXXXX").string();
        if (!mkdtemp(pattern.data())) throw std::runtime_error("mkdtemp failed");
        path = std::move(pattern);
    }
    ~TimingDirectory() { std::error_code ignored; std::filesystem::remove_all(path, ignored); }
};

std::vector<Json> timing_records(const std::string& path) {
    std::ifstream input(path, std::ios::binary);
    CHECK(input);
    std::vector<Json> records;
    for (std::string line; std::getline(input, line);) {
        CHECK(line.size() < ar::time_probe_max_line_bytes);
        records.push_back(Json::parse(line));
        if (records.back().contains("timestamp_qualified")) CHECK(records.back().at("timestamp_qualified") == false);
    }
    return records;
}

void selected_timing_success(const std::string& path) {
    // Channel 1 wraps its independently paced 16-bit ID. Channel 0 repeats
    // and then decreases its SDK timestamp, starting above INT64_MAX.
    constexpr auto high = UINT64_MAX - 9;
    wire::Camera camera(wire::auxiliary_images, true, {{101, 65535}, +[](unsigned ch, std::uint16_t id) -> std::uint64_t {
        return ch ? std::uint64_t{id} * 73 : id < 103 ? high : 0;
    }});
    unsigned allocated{}, opens{};
    std::atomic<unsigned> retired{};
    ar::TestHooks hooks;
    hooks.after_native_open = [&](ArvDevice*) { ++opens; };
    hooks.after_buffer_allocated = [&](ArvBuffer* buffer) {
        ++allocated;
        g_object_weak_ref(G_OBJECT(buffer), [](gpointer data, GObject*) { ++*static_cast<std::atomic<unsigned>*>(data); }, &retired);
    };
    auto plan = native_image_test_profile::auxiliary_plan();
    plan.join_while_acquiring = false;
    auto source = ar::make_backend_for_interface({"GigEVision", []() -> ArvInterface* { return arv_gv_interface_get_instance(); }},
        std::move(hooks), std::make_shared<native_image_test_profile::Profile>(plan, "AuxGvsp"));
    const std::array reversed{both[1], both[0]};
    const auto result = ar::observe_selected_timing(*source, {auxiliary_device_id, reversed, 3, 2s, 47, "fixture-source"}, path);
    if (!result.ok()) throw std::runtime_error(result.error ? result.error->message : result.cleanup_error->message);
    CHECK(opens == 1 && allocated == 8 && retired == allocated);
    CHECK((commands(camera) == std::vector<unsigned>{1, 0})); idle(camera);
    CHECK(std::filesystem::file_size(path) == result.output_bytes);
    const auto records = timing_records(path);
    CHECK(records.size() == 1 + 3 + 6 + 9 + 1);
    const auto& session = records.front();
    CHECK(session.at("schema_version") == 1 && session.at("selected_transports") == Json({1, 0}));
    CHECK(session.at("device_id") == auxiliary_device_id && session.at("profile_id") == "controlled_two_gvsp_v1");
    CHECK(session.at("provider_source_revision") == "fixture-source");
    CHECK(session.at("identity").contains("GenICamXmlSha256") && session.at("diagnostic_tick_frequency_hz") == 1000000000);
    std::array<std::uint64_t, 2> generation{};
    std::array<std::vector<Json>, 2> parents;
    for (const auto& r : records) {
        if (r.at("record") == "payload") {
            const auto id = r.at("transport_id").get<unsigned>();
            CHECK(id < parents.size() && r.at("native_channel") == id);
            CHECK(r.at("actual_stream_timestamp_path") == "unverified" && r.at("sdk_system_timestamp_ns").is_number_unsigned());
            CHECK(r.at("product_ids") == (id == 0 ? Json({100, 300}) : Json({200})));
            generation[id] = r.at("receiver_generation").get<std::uint64_t>();
            parents[id].push_back(r);
        } else if (r.at("record") == "component") {
            const auto id = r.at("transport_id").get<unsigned>();
            CHECK(id < parents.size() && !parents[id].empty());
            CHECK(r.at("receiver_generation") == generation[id] && r.at("payload_occurrence") == parents[id].back().at("payload_occurrence"));
            CHECK(r.at("configuration_generation") == 47 && r.at("descriptor_timestamp_valid") == false);
            const auto product = r.at("product_id").get<unsigned>();
            CHECK(r.at("native_component_id") == (product == 100 ? wire::primary_purpose : product == 300 ? wire::auxiliary_purpose : 0));
            CHECK(r.at("configuration").at("width") == (product == 300 ? 5 : 13));
            CHECK(r.at("configuration").at("exposure_ns") == 1000000 && r.at("configuration").at("frame_rate_hz") == 50);
            CHECK(r.at("source_row_stride") == (product == 300 ? 14 : product == 100 ? 56 : 52));
        }
    }
    CHECK(generation[0] && generation[1] && generation[0] != generation[1]);
    CHECK(parents[0].size() == 3 && parents[1].size() == 3);
    CHECK(parents[0][0].at("sdk_buffer_timestamp_ns").get<std::uint64_t>() == high);
    CHECK(parents[0][1].at("sdk_buffer_timestamp_ns").get<std::uint64_t>() == high);
    CHECK(parents[0][2].at("sdk_buffer_timestamp_ns") == 0);
    CHECK(parents[1][0].at("native_block_id") == 65535 && parents[1][1].at("native_block_id") == 1);
    CHECK(parents[1][1].at("sdk_buffer_timestamp_ns") == 73);
    const auto& summary = records.back();
    CHECK(summary.at("cleanup_outcome") == "succeeded" && summary.at("deadline_outcome") == "completed");
    CHECK(summary.at("transports")[1].at("payloads") == 3 && summary.at("transports")[1].at("delivered_frames") == 6);
    CHECK(summary.at("missing_logical_images") == 0);
}

void selected_timing_fallback(const std::string& path, bool read_failed) {
    wire::Camera camera(mixed);
    if (read_failed) camera.deny_frequency_read();
    else camera.set(0x940, 0);
    const auto result = ar::observe_selected_timing(*backend(), {device_id, both, 1, 2s}, path);
    if (!result.ok()) throw std::runtime_error(result.error ? result.error->message : result.cleanup_error->message);
    const auto records = timing_records(path);
    CHECK(records.front().at("diagnostic_tick_frequency_hz") == (read_failed ? Json(nullptr) : Json(0)));
    CHECK(records.front().at("diagnostic_tick_frequency_status") == (read_failed ? "read_failed" : "observed"));
    for (const auto& r : records) if (r.at("record") == "payload") {
        // Independent fixture evidence forces the SDK fallback. The report
        // itself cannot establish which path the stream took.
        CHECK(r.at("actual_stream_timestamp_path") == "unverified");
        CHECK(r.at("sdk_buffer_timestamp_ns") == r.at("sdk_system_timestamp_ns"));
    }
    CHECK((commands(camera) == std::vector<unsigned>{1, 0})); idle(camera);
}

void selected_timing_failures(const std::string& path) {
    wire::Camera camera(wire::auxiliary_images, true);
    unsigned opens{}, allocated{}, mode{};
    std::atomic<unsigned> retired{};
    ar::TestHooks hooks;
    hooks.after_native_open = [&](ArvDevice*) { ++opens; };
    hooks.after_buffer_allocated = [&](ArvBuffer* buffer) {
        ++allocated;
        g_object_weak_ref(G_OBJECT(buffer), [](gpointer data, GObject*) { ++*static_cast<std::atomic<unsigned>*>(data); }, &retired);
    };
    hooks.before_pool_allocation = [&](unsigned ch, std::size_t index) { return !(mode == 1 && ch == 1 && index == 0); };
    hooks.command_result = [&](std::string_view command, ArvDevice*) -> std::optional<b::Error> {
        if ((mode == 2 && command == "AcquisitionStop") || mode == 3)
            return b::Error{b::ErrorCode::timeout, "fixture uncertain " + std::string(command)};
        return {};
    };
    auto source = auxiliary_backend(hooks);
    const ar::SelectedTimeProbeRequest req{auxiliary_device_id, both, 2, 250ms};
    const std::array duplicate{both[0], both[0]};
    const auto invalid = ar::observe_selected_timing(*source, {auxiliary_device_id, duplicate, 2, 250ms}, path);
    CHECK(!invalid.ok() && invalid.error->code == b::ErrorCode::invalid_argument && opens == 0);
    CHECK(!std::filesystem::exists(path));
    { std::ofstream out(path); out << "keep this file"; }
    const auto occupied = ar::observe_selected_timing(*source, req, path);
    CHECK(!occupied.ok() && occupied.error->message.find("exclusively") != std::string::npos && opens == 0);
    { std::ifstream in(path); std::string text; std::getline(in, text); CHECK(text == "keep this file"); }
    std::filesystem::remove(path);

    const auto verify_failure = [&](const ar::SelectedTimeProbeOutcome& result) {
        CHECK(!result.ok() && (result.error || result.cleanup_error));
        CHECK(!std::filesystem::exists(path) && retired == allocated); idle(camera);
    };
    mode = 1;
    auto failed = ar::observe_selected_timing(*source, req, path);
    verify_failure(failed);
    CHECK(failed.error->code == b::ErrorCode::resource_exhausted && !failed.cleanup_error && commands(camera).empty());
    CHECK(allocated == 4);
    mode = 0;
    for (auto traffic : {wire::Camera::Traffic::paused, wire::Camera::Traffic::incomplete, wire::Camera::Traffic::wrong_purpose}) {
        // The first (stalled) receiver must not prevent the peer from being observed.
        camera.traffic(0, traffic);
        const auto before = std::chrono::steady_clock::now();
        failed = ar::observe_selected_timing(*source, req, path);
        CHECK(std::chrono::steady_clock::now() - before < 2s);
        verify_failure(failed);
        CHECK(failed.error->code == b::ErrorCode::timeout && !failed.cleanup_error);
        CHECK(failed.error->message.find("product 300 images=2") != std::string::npos);
        CHECK(failed.error->message.find("transport 1") == std::string::npos && failed.error->message.find("product 200") == std::string::npos);
    }
    camera.traffic(0, wire::Camera::Traffic::normal);

    // Exceptions at three ownership phases, including allocation failure while
    // rendering. The exclusive output must disappear even after a line write.
    for (std::string_view stage : {"opened", "started", "render", "written"}) {
        failed = ar::observe_selected_timing_with_faults_for_testing(*source, req, path,
            {[stage](auto checkpoint) { if (checkpoint == stage) throw std::bad_alloc{}; }});
        verify_failure(failed);
        CHECK(failed.error && !failed.cleanup_error);
    }
    failed = ar::observe_selected_timing(*auxiliary_backend(hooks, "invalid-\xc0\x80"), req, path);
    verify_failure(failed);
    CHECK(failed.error && failed.error->message.find("session.profile_id") != std::string::npos && !failed.cleanup_error);
    // Real stdio failure on flush/close; no test seam substitutes the write.
    struct FileLimit {
        rlimit old{};
        using Signal = void (*)(int);
        Signal handler;
        FileLimit() : handler(std::signal(SIGXFSZ, SIG_IGN)) {
            CHECK(handler != SIG_ERR && getrlimit(RLIMIT_FSIZE, &old) == 0);
            const rlimit limit{256, old.rlim_max};
            CHECK(setrlimit(RLIMIT_FSIZE, &limit) == 0);
        }
        ~FileLimit() { (void)setrlimit(RLIMIT_FSIZE, &old); std::signal(SIGXFSZ, handler); }
    };
    {
        FileLimit limit;
        failed = ar::observe_selected_timing(*source, req, path);
    }
    verify_failure(failed);
    CHECK(failed.error && failed.error->message.find("Writing selected timing report failed") != std::string::npos);

    auto count = commands(camera).size();
    mode = 2;
    failed = ar::observe_selected_timing(*source, req, path);
    verify_failure(failed);
    CHECK(!failed.error && failed.cleanup_error && failed.cleanup_error->message.find("AcquisitionStop") != std::string::npos);
    CHECK(commands(camera).size() == count + 2);
    count += 2;
    mode = 3;
    failed = ar::observe_selected_timing(*source, req, path);
    verify_failure(failed);
    CHECK(failed.error && failed.cleanup_error);
    CHECK(failed.error->message.find("compensating AcquisitionStop failed") != std::string::npos);
    CHECK(failed.cleanup_error->message.find("no diagnostic retry") != std::string::npos);
    CHECK(commands(camera).size() == count + 2); // one start plus the coordinator's one compensation
}

void selected_timing(const std::filesystem::path* evidence = nullptr) {
    TimingDirectory output;
    const auto& reports = evidence ? *evidence : output.path;
    selected_timing_success((reports / "selected.jsonl").string());
    selected_timing_fallback((reports / "zero.jsonl").string(), false);
    selected_timing_fallback((reports / "missing.jsonl").string(), true);
    selected_timing_failures((output.path / "failed.jsonl").string());
    observed_receiver_stop();
}

struct AuxiliaryListener final : ir::ImageListener {
    AuxiliaryListener(unsigned p, std::shared_ptr<vc::Ledger> ledger, bool check_optics)
        : product(p), evidence(std::move(ledger)), optics(check_optics) {}
    void onImage(const ir::Channel&, const ir::FrameHeader& h, std::shared_ptr<ir::Buffer> buffer) override {
        try {
            const bool aux = product == 300;
            CHECK(buffer->getImageAddress() == destination && h.getNumBands() == 1 && h.getFormat() == ir::PixelFormat::Mono);
            CHECK(h.getWidth() == (aux ? 5 : 13) && h.getHeight() == (aux ? 2 : 3));
            CHECK(h.getBitsPerPixel() == (aux ? 16u : 32u) && h.getIntegrationTime() == 1ms && h.getSystemTime() > 0ns);
            if (optics) CHECK(native_optics_oracle::matches(product, h.getHorizontalFieldOfView(), h.getVerticalFieldOfView()));
            const auto source = evidence->by_frame_id(h.getFrameID());
            CHECK(source && source->retired && source->substituted && !source->original.timestamp.valid);
            CHECK(source->original.product.value == product && source->original.source == both[product == 200 ? 1 : 0]);
            CHECK(h.getSystemTime() == source->delivered.timestamp.value);
            const auto bytes = std::span(static_cast<const std::byte*>(buffer->getImageAddress()), aux ? 20u : 156u);
            if (product == 200) check_bytes(bytes, 1, h.getFrameID(), wire::auxiliary_images[1]);
            else auxiliary_bytes(bytes, aux, h.getFrameID(), aux ? 10u : 52u);
        } catch (const std::exception& e) { std::cerr << e.what() << '\n'; correct = false; }
        // Bounded gate so test failures cannot strand the worker in teardown.
        if (slow.exchange(false)) {
            blocked = true;
            const auto deadline = std::chrono::steady_clock::now() + 2s;
            while (!resume && std::chrono::steady_clock::now() < deadline) std::this_thread::sleep_for(1ms);
        }
        if (!hold.exchange(false) && buffer->release() != ir::Return::Success) correct = false;
        ++seen;
    }
    const unsigned product;
    const std::shared_ptr<vc::Ledger> evidence;
    const bool optics;
    const void* destination{};
    std::atomic<unsigned> seen{};
    std::atomic<bool> correct{true}, hold{}, slow{}, blocked{}, resume{};
};

void auxiliary_mel(bool optics = false, bool prepared = false) {
    wire::Camera camera(wire::auxiliary_images, true);
    auto ledger = std::make_shared<vc::Ledger>();
    auto calls = optics ? std::make_shared<std::atomic<unsigned>>() : nullptr;
    unsigned start_checks = 0;
    ar::TestHooks hooks;
    if (prepared) hooks.before_command = [&](std::string_view command, ArvDevice*) {
        if (command != "AcquisitionStart") return;
        ++start_checks;
        CHECK(camera.reg(wire::port(0)) && camera.reg(wire::port(1)) && camera.reg(wire::selector) == 0);
        CHECK(camera.reg(wire::destination(0)) == 0x7f000001 && camera.reg(wire::destination(1)) == 0x7f000001);
    };
    auto decorated = std::make_shared<vc::Backend>(auxiliary_backend(hooks, "controlled_two_gvsp_v1", calls, !prepared),
                                                    std::make_shared<vc::Clock>(), ledger);
    const gige_mel::ProviderSettings settings{.instance = "auxiliary", .device_id = std::string(auxiliary_device_id),
        .timestamp_domain = b::ClockDomain::device};
    std::array<std::array<std::byte, 156>, 3> memory{};
    auto manager = gige_mel::make_api_manager(settings, decorated, {{{100}, b::float32}, {{200}, b::float32}});
    auto control = ir::getControl(settings.instance, manager);
    CHECK(control && control->init("") == ir::Return::Success);
    {
        auto native = decorated->last_opened_inner();
        CHECK(native && dynamic_cast<b::device_registers::IRegisterDevice*>(native.get()));
        CHECK((dynamic_cast<b::IProductImageFieldOfViewSource*>(native.get()) != nullptr) == optics);
        CHECK(!dynamic_cast<b::IImageFieldOfViewSource*>(native.get()));
        const auto* coordination = dynamic_cast<b::IImageReceiverCoordination*>(native.get());
        CHECK(coordination && coordination->image_receiver_coordination() == (prepared
            ? b::ImageReceiverCoordination::PreparedAllReceivers : b::ImageReceiverCoordination::IndependentReceivers));
        CHECK(ar::with_native_device_for_testing(*native, [](ArvDevice* d) { CHECK(ARV_IS_GV_DEVICE(d)); }));
        CHECK(ar::read_timing_context(*native));
        if (optics) CHECK(ar::detail::read_selected_timing_context(*native));
    }
    std::array<std::shared_ptr<ir::ImageChannel>, 3> channels;
    std::array<std::shared_ptr<ir::Buffer>, 3> buffers;
    std::array listeners{std::make_shared<AuxiliaryListener>(100, ledger, optics), std::make_shared<AuxiliaryListener>(200, ledger, optics),
                         std::make_shared<AuxiliaryListener>(300, ledger, optics)};
    std::set<std::array<std::uint8_t, 16>> ids;
    for (const auto& cap : control->getCapabilities()) {
        if (cap.getChannelTypes() != std::vector{ir::ChannelType::IRSTImage}) continue;
        const auto label = cap.getChanID().getDescriptiveLabel();
        CHECK(label == "auxiliary/image/100" || label == "auxiliary/image/200" || label == "auxiliary/image/300");
        CHECK(ids.insert(cap.getChanID().getUUID()).second);
        const auto i = label.ends_with("100") ? 0u : label.ends_with("200") ? 1u : 2u;
        std::array<std::uint8_t, 16> expected{0x49};
        expected[14] = static_cast<std::uint8_t>(listeners[i]->product >> 8);
        expected[15] = static_cast<std::uint8_t>(listeners[i]->product & 0xff);
        CHECK(cap.getChanID().getUUID() == expected);
        CHECK(!channels[i] && cap.getBitDepth() == (i == 2 ? 16 : 32) && cap.getRowPitch() == (i == 2 ? 10 : 52));
        CHECK(cap.getBufferSize() == (i == 2 ? 20 : 156) && cap.getFormat() == ir::PixelFormat::Mono);
        ir::Config cfg;
        cfg.setChanID(cap.getChanID()); cfg.setChannelType(ir::ChannelType::IRSTImage); cfg.setImgLstnr(listeners[i]);
        listeners[i]->destination = memory[i].data();
        channels[i] = std::dynamic_pointer_cast<ir::ImageChannel>(control->attachChannel(cfg));
        buffers[i] = ir::getBuffer(settings.instance, manager);
        CHECK(buffers[i] && buffers[i]->init(memory[i].data(), cap.getBufferSize(), 0) == ir::Return::Success);
        CHECK(channels[i] && channels[i]->registerBuffer(buffers[i]) == ir::Return::Success);
    }
    CHECK(ids.size() == 3);
    auto& a = *listeners[0]; auto& z = *listeners[1]; auto& aux = *listeners[2];
    const auto receiver_writes = [&] {
        std::vector<std::pair<std::uint32_t, std::uint32_t>> result;
        for (const auto& w : camera.writes()) if (w.address == wire::selector || w.address == wire::port(0) ||
            w.address == wire::port(1) || w.address == wire::destination(0) || w.address == wire::destination(1))
            result.emplace_back(w.address, w.value);
        return result;
    };
    const auto released = [&](unsigned product) {
        const auto records = ledger->all();
        return std::ranges::count_if(records, [&](const auto& record) { return record.retired && record.original.product.value == product; });
    };
    std::vector<std::pair<std::uint32_t, std::uint32_t>> active_writes;
    if (prepared) {
        CHECK(ledger->runs() == 0 && commands(camera).empty()); idle(camera);
        const auto before_writes = receiver_writes().size();
        CHECK(channels[0]->enable() == ir::Return::Success);
        CHECK(start_checks == 1 && ledger->runs() == 2 && commands(camera) == std::vector<unsigned>{1});
        active_writes = receiver_writes();
        for (unsigned ch = 0; ch < 2; ++ch) {
            CHECK(std::count_if(active_writes.begin() + static_cast<std::ptrdiff_t>(before_writes), active_writes.end(), [&](const auto& write) {
                return write.first == wire::port(ch) && write.second != 0;
            }) == 1);
        }
        eventually([&] { return a.seen >= 2 && released(200) >= 8 && released(300) >= 8; }, "dormant native leases to drain");
        CHECK(!z.seen && !aux.seen && gige_mel::provider_statistics(manager).dropped_no_buffer == 0);
        for (const auto i : {1u, 2u}) CHECK(std::ranges::all_of(memory[i], [](auto byte) { return byte == std::byte{}; }));
        CHECK(channels[1]->enable() == ir::Return::Success && channels[2]->enable() == ir::Return::Success);
        CHECK(receiver_writes() == active_writes && ledger->runs() == 2);
    } else {
        for (const auto& c : channels) CHECK(c->enable() == ir::Return::Success);
    }
    eventually([&] { return a.seen >= 2 && z.seen >= 2 && aux.seen >= 2; });
    if (optics) CHECK(*calls == 3 && ledger->runs() == 2);
    CHECK(camera.reg(wire::port(0)) && camera.reg(wire::port(1)) && commands(camera) == std::vector<unsigned>{1});
    a.slow = true;
    eventually([&] { return a.blocked.load(); });
    const auto sibling = aux.seen.load(), peer = z.seen.load();
    eventually([&] { return z.seen >= peer + 2; });
    CHECK(aux.seen == sibling);
    a.resume = true;
    eventually([&] { return aux.seen > sibling; });
    for (const auto i : {0u, 2u}) {
        auto& held = *listeners[i]; auto& other = *listeners[2 - i];
        const auto original = held.seen.load();
        held.hold = true;
        eventually([&] { return !held.hold && held.seen > original; });
        const auto bytes = memory[i];
        const auto other_before = other.seen.load();
        const auto drops = gige_mel::provider_statistics(manager).dropped_no_buffer;
        eventually([&] { return other.seen > other_before && gige_mel::provider_statistics(manager).dropped_no_buffer > drops; });
        CHECK(memory[i] == bytes && buffers[i]->release() == ir::Return::Success);
    }
    CHECK(channels[2]->disable() == ir::Return::Success);
    const auto ac = a.seen.load(), uc = aux.seen.load();
    eventually([&] { return a.seen > ac; });
    CHECK(aux.seen == uc && camera.reg(wire::port(0)));
    CHECK(channels[2]->enable() == ir::Return::Success && channels[0]->disable() == ir::Return::Success);
    const auto next = aux.seen.load();
    eventually([&] { return aux.seen > next; });
    CHECK(camera.reg(wire::port(0)) && channels[2]->disable() == ir::Return::Success);
    CHECK(static_cast<bool>(camera.reg(wire::port(0))) == prepared && camera.reg(wire::port(1)));
    const auto zc = z.seen.load();
    eventually([&] { return z.seen > zc; });
    if (prepared) {
        const auto before_dormant = released(300);
        const auto before_aux = aux.seen.load(), before_primary = a.seen.load();
        eventually([&] { return released(300) >= before_dormant + 8; }, "entire dormant transport to continue draining");
        CHECK(aux.seen == before_aux && a.seen == before_primary);
        CHECK(channels[2]->enable() == ir::Return::Success);
        eventually([&] { return aux.seen > before_aux; }, "re-enabled multipart product");
        CHECK(channels[2]->disable() == ir::Return::Success);
        CHECK(receiver_writes() == active_writes && ledger->runs() == 2 && commands(camera) == std::vector<unsigned>{1});
    }
    CHECK(channels[1]->disable() == ir::Return::Success && a.correct && z.correct && aux.correct);
    CHECK((commands(camera) == std::vector<unsigned>{1, 0})); idle(camera);
    CHECK(ledger->outstanding() == 0);
    if (optics) CHECK(*calls == 4);
    if (prepared) {
        const auto frames = ledger->all();
        CHECK(!frames.empty());
        const auto generation = frames.front().original.configuration_generation;
        CHECK(generation != 0 && std::ranges::all_of(frames, [&](const auto& frame) {
            return frame.original.configuration_generation == generation && frame.retired;
        }));
        control.reset();
        for (auto& channel : channels) channel.reset();
        manager.reset();
        idle(camera);
        CHECK((commands(camera) == std::vector<unsigned>{1, 0}));
        const auto attempts = camera.writes();
        CHECK(std::ranges::count_if(attempts, [](const auto& w) { return w.address == wire::acquisition; }) == 2);
        const auto stop = std::ranges::find_if(attempts, [](const auto& w) { return w.address == wire::acquisition && w.value == 0; });
        for (unsigned i = 0; i < 2; ++i) {
            const auto clear = std::ranges::find_if(attempts, [&](const auto& w) { return w.address == wire::port(i) && w.value == 0 && w.applied; });
            // MSTREAM-005 requires independent retirement: channel 0 can
            // retire live. It is deliberately not whole-group wire evidence.
            CHECK(clear != attempts.end() && (clear < stop) == (i == 0));
            CHECK(std::any_of(clear, attempts.end(), [&](const auto& w) { return w.address == wire::destination(i) && w.value == wire::idle_destination(i) && w.applied; }));
        }
        strict_history("prepared MEL", camera);
        std::cout << "PASS prepared MEL batch: 2 receivers, 3 products, 1 Start, 1 Stop, dormant leases retired\n";
    }
}

void auxiliary_paced_measurement() {
    using Clock = std::chrono::steady_clock;
    for (const bool multipart : {false, true}) {
        wire::Camera camera(multipart ? wire::auxiliary_images : mixed, multipart);
        auto source = multipart ? auxiliary_backend() : backend();
        auto dev = take(source->open(multipart ? auxiliary_device_id : device_id));
        auto streams = take(dev->start_acquisition(first, 11));
        auto& input = *streams.front();
        constexpr unsigned frames = 60;
        std::chrono::nanoseconds pending_time{};
        const auto begin = Clock::now();
        for (unsigned i = 0; i < frames; ++i) {
            auto primary = take(input.receive(1s));
            if (multipart) {
                const auto start = Clock::now();
                auto aux = take(input.receive(0ms));
                pending_time += Clock::now() - start;
                CHECK(primary.descriptor().native_frame_id == aux.descriptor().native_frame_id);
            }
        }
        std::cout << (multipart ? "multipart" : "plain") << ": " << frames << " paced blocks, "
                  << input.statistics().delivered_frames << " logical leases in "
                  << std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - begin).count()
                  << " ms; sibling receive total " << pending_time.count() << " ns\n";
        check(dev->close());
    }
}

// GIGE-MEL-MSTREAM-007: controlled native timing configuration through the
// standard MEL C2 ConfigSet. The fixture implements ONE device-wide rate and
// ONE device-wide exposure register (no selector scope). Fixture facts only.
struct TimingListener final : ir::ImageListener {
    void onImage(const ir::Channel&, const ir::FrameHeader& h, std::shared_ptr<ir::Buffer> buffer) override {
        { std::lock_guard lock(mutex); integration.push_back(h.getIntegrationTime()); frame_ids.push_back(h.getFrameID()); }
        if (buffer->release() != ir::Return::Success) ok = false;
        ++seen;
    }
    std::vector<std::chrono::nanoseconds> times() { std::lock_guard lock(mutex); return integration; }
    std::mutex mutex;
    std::vector<std::chrono::nanoseconds> integration;
    std::vector<std::uint64_t> frame_ids;
    std::atomic<unsigned> seen{};
    std::atomic<bool> ok{true};
};

std::string timing_payload(std::uint32_t rate, std::int64_t exposure) {
    std::string s = R"({"schema":"gige-mel.multi-image-timing","version":1,"products":[)";
    for (const unsigned id : {100u, 200u, 300u})
        s += (id == 100 ? "" : ",") + std::string(R"({"product_id":)") + std::to_string(id) + R"(,"frame_rate_hz":)" +
             std::to_string(rate) + R"(,"exposure_ns":)" + std::to_string(exposure) + "}";
    return s + "]}";
}

void native_timing_configuration() {
    wire::Camera camera(wire::auxiliary_images, true);
    auto ledger = std::make_shared<vc::Ledger>();
    std::vector<std::string> attempted;
    unsigned receivers_created = 0;
    ar::TestHooks hooks;
    hooks.before_write = [&](std::string_view feature, ArvDevice*) { attempted.emplace_back(feature); };
    hooks.after_stream_created = [&](ArvStream*) { ++receivers_created; };
    auto native = ar::make_backend_for_interface({"GigEVision", []() -> ArvInterface* { return arv_gv_interface_get_instance(); }},
        std::move(hooks), std::make_shared<native_image_test_profile::Profile>(
            native_image_test_profile::auxiliary_plan(false), "AuxGvsp", "controlled_timing_v1", nullptr, true));
    auto decorated = std::make_shared<vc::Backend>(native, std::make_shared<vc::Clock>(), ledger);
    const gige_mel::ProviderSettings settings{.instance = "timing", .device_id = std::string(auxiliary_device_id),
        .timestamp_domain = b::ClockDomain::device};
    auto manager = gige_mel::make_api_manager(settings, decorated, {{{100}, b::float32}, {{200}, b::float32}});
    auto control = ir::getControl(settings.instance, manager);
    CHECK(control);
    // The same native authority check applies at admission, not only after
    // applying a request. No capabilities or receivers can escape failure.
    camera.set(wire::rate_register, 201);
    CHECK(control->init("") == ir::Return::Fail && control->getCapabilities().empty());
    CHECK(gige_mel::provider_statistics(manager).last_error.find("native bounds") != std::string::npos);
    CHECK(commands(camera).empty() && receivers_created == 0 && attempted.empty());
    camera.set(wire::rate_register, 50);
    if (!control || control->init("") != ir::Return::Success)
        throw std::runtime_error("timing init: " + gige_mel::provider_statistics(manager).last_error);
    const auto writes_after_open = camera.writes().size();
    {
        auto inner = decorated->last_opened_inner();
        CHECK(dynamic_cast<b::IMultiImageTimingConfiguration*>(inner.get()));
        // Admission read only: no timing write during open/discovery.
        for (const auto& w : camera.writes()) CHECK(w.address != wire::rate_register && w.address != wire::exposure_register);
    }
    std::array<std::shared_ptr<ir::ImageChannel>, 3> channels;
    std::array<std::shared_ptr<TimingListener>, 3> listeners;
    std::array<std::array<std::byte, 156>, 3> memory{};
    std::shared_ptr<ir::C2Channel> c2;
    std::vector<ir::CommandStatus> statuses;
    for (const auto& cap : control->getCapabilities()) {
        ir::Config cfg;
        cfg.setChanID(cap.getChanID());
        if (cap.getChannelTypes() == std::vector{ir::ChannelType::CommandAndControl}) {
            cfg.setChannelType(ir::ChannelType::CommandAndControl);
            c2 = std::dynamic_pointer_cast<ir::C2Channel>(control->attachChannel(cfg));
            continue;
        }
        if (cap.getChannelTypes() != std::vector{ir::ChannelType::IRSTImage}) continue;
        const auto label = cap.getChanID().getDescriptiveLabel();
        const auto i = label.ends_with("100") ? 0u : label.ends_with("200") ? 1u : 2u;
        listeners[i] = std::make_shared<TimingListener>();
        cfg.setChannelType(ir::ChannelType::IRSTImage); cfg.setImgLstnr(listeners[i]);
        channels[i] = std::dynamic_pointer_cast<ir::ImageChannel>(control->attachChannel(cfg));
        auto buffer = ir::getBuffer(settings.instance, manager);
        CHECK(buffer && buffer->init(memory[i].data(), cap.getBufferSize(), 0) == ir::Return::Success);
        CHECK(channels[i] && channels[i]->registerBuffer(buffer) == ir::Return::Success);
    }
    CHECK(c2 && c2->registerMetadataCallback(std::function<void(ir::Channel&, const ir::CommandStatus*)>{
        [&](auto&, const ir::CommandStatus* s) { statuses.push_back(*s); }}) == ir::Return::Success);
    const auto send = [&](std::uint32_t id, std::string text) {
        ir::ConfigSetCommand c; c.setCommandID(id); c.setConfig(std::move(text));
        return c2->send(c).get();
    };
    // Prepared acquisition at the original 50 Hz / 1 ms; configuration refused while owned.
    for (const auto& c : channels) CHECK(c->enable() == ir::Return::Success);
    eventually([&] { return listeners[0]->seen >= 2 && listeners[1]->seen >= 2 && listeners[2]->seen >= 2; });
    for (const auto& l : listeners) for (const auto t : l->times()) CHECK(t == 1ms);
    const auto before_owned = camera.writes().size();
    auto refused = send(1, timing_payload(25, 4'000'000));
    CHECK(!refused && refused.getError().getCode() == mel::ErrorCode::InvalidState);
    CHECK(camera.writes().size() == before_owned);
    CHECK(channels[2]->disable() == ir::Return::Success); // dormant products still own the group
    refused = send(2, timing_payload(25, 4'000'000));
    CHECK(!refused && refused.getError().getCode() == mel::ErrorCode::InvalidState && camera.writes().size() == before_owned);
    for (const auto i : {0u, 1u}) CHECK(channels[i]->disable() == ir::Return::Success);
    CHECK((commands(camera) == std::vector<unsigned>{1, 0})); idle(camera);
    const auto runs_before = ledger->runs();

    // Stopped: ordered, checked device-wide writes; no selector or destination,
    // no receiver creation and no AcquisitionStart/Stop during configuration.
    const auto config_begin = camera.writes().size();
    attempted.clear();
    auto applied = send(3, timing_payload(25, 4'000'000));
    CHECK(applied && *applied.get() == ir::Return::Success);
    CHECK(statuses.back().getCommandID() == 3 && statuses.back().getState() == ir::CommandState::Accepted);
    const auto all = camera.writes();
    std::vector<wire::Camera::Write> configuration(all.begin() + static_cast<std::ptrdiff_t>(config_begin), all.end());
    CHECK(configuration.size() == 2);
    // Rate lengthens the period, so it is written first; exposure second.
    CHECK(configuration[0].address == wire::rate_register && configuration[0].value == 25 && configuration[0].applied);
    CHECK(configuration[1].address == wire::exposure_register && configuration[1].value == 4'000'000 && configuration[1].applied);
    CHECK(!configuration[0].acquiring && !configuration[1].acquiring);
    CHECK((attempted == std::vector<std::string>{"AcquisitionFrameRate", "ExposureTime"}));
    CHECK(ledger->runs() == runs_before && (commands(camera) == std::vector<unsigned>{1, 0}));
    CHECK(camera.reg(wire::rate_register) == 25 && camera.reg(wire::exposure_register) == 4'000'000);
    idle(camera);
    std::cout << "Native timing writes:";
    for (const auto& w : configuration)
        std::cout << " [0x" << std::hex << w.address << std::dec << "=" << w.value << (w.applied ? " applied" : " rejected") << ']';
    std::cout << " attempted:"; for (const auto& a : attempted) std::cout << ' ' << a;
    std::cout << '\n';

    // Restart freezes the new timing; FrameHeader integration time follows it.
    for (auto& l : listeners) { std::lock_guard lock(l->mutex); l->integration.clear(); l->seen = 0; }
    for (const auto& c : channels) CHECK(c->enable() == ir::Return::Success);
    eventually([&] { return listeners[0]->seen >= 2 && listeners[1]->seen >= 2 && listeners[2]->seen >= 2; });
    for (const auto& l : listeners) { CHECK(l->ok); for (const auto t : l->times()) CHECK(t == 4ms); }
    for (const auto& c : channels) CHECK(c->disable() == ir::Return::Success);
    idle(camera);

    // Quantized native exposure: actual retained, exact-request failure.
    camera.fault(wire::Camera::Fault::quantize_exposure);
    auto quantized = send(4, timing_payload(25, 4'005'000));
    CHECK(quantized && *quantized.get() == ir::Return::Fail && statuses.back().getState() == ir::CommandState::Rejected);
    CHECK(camera.reg(wire::exposure_register) == 4'000'000);
    // Partial native failure: rate write succeeds, exposure write rejected.
    camera.fault(wire::Camera::Fault::reject_exposure);
    const auto partial_begin = camera.writes().size();
    attempted.clear();
    auto partial = send(5, timing_payload(20, 2'000'000));
    CHECK(!partial && statuses.back().getState() == ir::CommandState::Rejected && statuses.back().getCommandID() == 5);
    const auto after = camera.writes();
    CHECK(after.size() == partial_begin + 2 && after[partial_begin].applied && !after[partial_begin + 1].applied);
    CHECK(camera.reg(wire::rate_register) == 20 && camera.reg(wire::exposure_register) == 4'000'000);
    CHECK((attempted == std::vector<std::string>{"ExposureTime", "AcquisitionFrameRate"}) ||
          (attempted == std::vector<std::string>{"AcquisitionFrameRate", "ExposureTime"}));
    camera.fault(wire::Camera::Fault::none);
    // Actual partial state is valid and complete: acquisition uses it.
    for (auto& l : listeners) { std::lock_guard lock(l->mutex); l->integration.clear(); l->seen = 0; }
    CHECK(channels[1]->enable() == ir::Return::Success);
    eventually([&] { return listeners[1]->seen >= 2; });
    for (const auto t : listeners[1]->times()) CHECK(t == 4ms);
    CHECK(channels[1]->disable() == ir::Return::Success);
    // Unexpected native change after configuration: preflight refuses, never adopts.
    camera.set(wire::exposure_register, 3'000'000);
    const auto starts = commands(camera).size();
    CHECK(channels[0]->enable() == ir::Return::Fail && commands(camera).size() == starts);
    CHECK(gige_mel::provider_statistics(manager).last_error.find("Native timing changed") != std::string::npos);
    camera.set(wire::exposure_register, 4'000'000);
    // Explicit stopped-state recovery with a complete valid transaction.
    auto recovered = send(6, timing_payload(50, 1'000'000));
    CHECK(recovered && *recovered.get() == ir::Return::Success);
    CHECK(channels[0]->enable() == ir::Return::Success);
    eventually([&] { return listeners[0]->seen >= 2; });
    CHECK(listeners[0]->times().back() == 1ms);
    CHECK(channels[0]->disable() == ir::Return::Success);
    idle(camera);
    // Recovery from an unrepresentable actual value, rather than from drift
    // that is still representable. Capture native attempts independently.
    camera.fault(wire::Camera::Fault::quantize_exposure);
    const auto zero = send(7, timing_payload(25, 5'000));
    CHECK(!zero && statuses.back().getState() == ir::CommandState::Rejected);
    CHECK(camera.reg(wire::exposure_register) == 0 && camera.reg(wire::rate_register) == 25);
    const auto config_writes = camera.writes().size();
    const auto config_runs = ledger->runs();
    const auto config_commands = commands(camera);
    const auto config_receivers = receivers_created;
    CHECK(channels[0]->enable() == ir::Return::Fail && camera.writes().size() == config_writes);
    camera.fault(wire::Camera::Fault::none);
    attempted.clear();
    auto repaired = send(8, timing_payload(50, 1'000'000));
    const auto repair_history = camera.writes();
    std::cout << "Native zero-exposure repair: accepted=" << (repaired && *repaired.get() == ir::Return::Success)
              << " setters=" << attempted.size() << " writes=" << repair_history.size() - config_writes
              << " exposure_ns=" << camera.reg(wire::exposure_register) << '\n';
    CHECK(repaired && *repaired.get() == ir::Return::Success);
    CHECK((attempted == std::vector<std::string>{"ExposureTime", "AcquisitionFrameRate"}));
    CHECK(repair_history.size() == config_writes + 2 && repair_history[config_writes].address == wire::exposure_register &&
          repair_history[config_writes + 1].address == wire::rate_register && repair_history[config_writes].applied &&
          repair_history[config_writes + 1].applied && !repair_history[config_writes].acquiring &&
          !repair_history[config_writes + 1].acquiring);
    CHECK(camera.reg(wire::exposure_register) == 1'000'000 && camera.reg(wire::rate_register) == 50);
    CHECK(ledger->runs() == config_runs && receivers_created == config_receivers && commands(camera) == config_commands);
    camera.set(wire::exposure_register, 30'000'000); // 50 Hz period is 20 ms
    CHECK(channels[0]->enable() == ir::Return::Fail);
    CHECK(gige_mel::provider_statistics(manager).last_error.find("Observed exposure exceeds") != std::string::npos);
    CHECK(ledger->runs() == config_runs && receivers_created == config_receivers && commands(camera) == config_commands);
    camera.set(wire::exposure_register, 1'000'000);
    // Timing-only transactions make no layout/selector probes. The fixed
    // native layout must still be verified before receiver setup/publication.
    const auto width = camera.reg(wire::bank);
    camera.set(wire::bank, width + 1);
    const auto rejected_frames = listeners[0]->seen.load();
    CHECK(channels[0]->enable() == ir::Return::Fail);
    CHECK(ledger->runs() == config_runs && receivers_created == config_receivers && commands(camera) == config_commands &&
          listeners[0]->seen == rejected_frames);
    CHECK(gige_mel::provider_statistics(manager).last_error.find("Width") != std::string::npos);
    camera.set(wire::bank, width);
    CHECK(channels[0]->enable() == ir::Return::Success);
    eventually([&] { return listeners[0]->seen > rejected_frames; });
    CHECK(listeners[0]->times().back() == 1ms && channels[0]->disable() == ir::Return::Success);
    idle(camera);
    // Unrelated mode, selector and destination state unchanged by timing writes.
    const auto final_writes = camera.writes();
    for (std::size_t i = writes_after_open; i < final_writes.size(); ++i) {
        const auto& w = final_writes[i];
        if (w.address == wire::rate_register || w.address == wire::exposure_register) CHECK(!w.acquiring);
    }
    for (const auto& c : channels) CHECK(control->detachChannel(c) == ir::Return::Success);
    c2.reset(); channels = {}; control.reset(); manager.reset();
    CHECK(ledger->outstanding() == 0);
    std::cout << "PASS native multi-image timing: ConfigSet, ordered device-wide writes, restart freeze, partial failure and drift refusal\n";
    std::cout << "PASS native timing recovery: zero exposure repaired without acquisition activity; layout drift refused\n";
}

void native_timing_unsupported_profiles() {
    // Profiles without the timing companion retain existing rejection.
    wire::Camera camera(wire::auxiliary_images, true);
    auto dev = take(auxiliary_backend()->open(auxiliary_device_id));
    CHECK(!dynamic_cast<b::IMultiImageTimingConfiguration*>(dev.get()));
    expect(dev->apply({}), b::ErrorCode::unsupported, "fixed");
    for (const auto& w : camera.writes()) CHECK(w.address != wire::rate_register && w.address != wire::exposure_register);
    check(dev->close());
}
} // namespace

int main(int argc, char** argv) {
    arv_gv_interface_set_discovery_interface_name("lo");
    // GIGE-MEL-QA-003: one exact completion line per mode, printed only after
    // every check of that mode passed (bound by scripts/instrumented_tsan_lane.py).
    std::string_view mode = argc >= 2 ? std::string_view(argv[1]) : std::string_view("default");
    try {
        if (argc == 2 && std::string_view(argv[1]) == "concurrency") concurrency(true);
        else if (argc == 2 && std::string_view(argv[1]) == "mel") mel_delivery(true);
        else if (argc == 2 && std::string_view(argv[1]) == "timing") selected_timing();
        else if (argc == 3 && std::string_view(argv[1]) == "timing") {
            const std::filesystem::path evidence(argv[2]);
            selected_timing(&evidence);
        }
        else if (argc == 2 && std::string_view(argv[1]) == "optics") auxiliary_mel(true);
        else if (argc == 2 && std::string_view(argv[1]) == "auxiliary") {
            auxiliary_ownership(); auxiliary_negatives(); auxiliary_mel();
            auxiliary_mel(false, true);
            stopped_only_sdk_boundary();
            // GIGE-MEL-MSTREAM-007: in the same fixed target; explicit marker.
            native_timing_unsupported_profiles();
            native_timing_configuration();
        } else if (argc == 2 && std::string_view(argv[1]) == "native-timing") {
            native_timing_unsupported_profiles();
            native_timing_configuration();
        } else if (argc == 2 && std::string_view(argv[1]) == "auxiliary-measure") auxiliary_paced_measurement();
        else {
            if (argc != 1) mode = "default (unrecognized arguments ignored)";
            batch(); rollback(); fenced(); admission_and_budget(); uncertainty_and_batch_only();
            concurrency(false); mel_delivery(true); mel_delivery(false);
        }
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
    std::cout << "ARAVIS_MULTISTREAM_COMPLETE " << mode << (argc == 3 ? " (evidence directory)" : "") << std::endl;
    return 0;
}