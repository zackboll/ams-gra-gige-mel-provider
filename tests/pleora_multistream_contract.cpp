#include "support/pleora_multistream_fixture.hpp"
#include "support/aravis_virtual_clock.hpp"
#include "support/native_optics_oracle.hpp"
#include <PvMultiPartContainer.h>
#ifdef GIGE_MEL_CROSS_BACKEND
#include "backends/aravis/aravis_private.hpp"
#endif

#include <gige_mel/provider.hpp>
#include <irmel/library/c2/C2Channel.h>
#include <irmel/library/image/ImageChannel.h>
#include <irmel/library/irmel-types/FrameHeader.h>
#include <irmel/library/irmel-types/ImageListener.h>

#include <future>
#include <iostream>

namespace {
using namespace pleora_multistream_fixture;
namespace vc = aravis_virtual_clock;
namespace ir = ams::iface::irmel;
namespace mel = ams::iface::mel;
using Codes = b::ErrorCode;
#define CHECK(e) do { if (!(e)) throw std::runtime_error(std::to_string(__LINE__) + ": " #e); } while (false)
template<class T> T take(b::Result<T> r) {
    if (!r) throw std::runtime_error(r.error().message);
    return std::move(r).value();
}
template<class T> void expect(const b::Result<T>& r, Codes code, std::string_view text = {}) {
    if (r || r.error().code != code || r.error().message.find(text) == std::string::npos)
        throw std::runtime_error("Expected failure " + std::string(text) + ": " + (r ? "success" : r.error().message));
}
template<class F> void eventually(F f) {
    const auto deadline = std::chrono::steady_clock::now() + 3s;
    while (!f()) {
        CHECK(std::chrono::steady_clock::now() < deadline);
        std::this_thread::sleep_for(1ms);
    }
}
auto calls(const Recording& r, std::string_view operation) { return std::ranges::count(r.history, operation); }
void print(const Recording& r, std::string_view label) {
    std::cout << label << ':';
    for (const auto& step : r.history) std::cout << ' ' << step;
    std::cout << '\n';
}
void idle(const Recording& r) {
    CHECK(r.selector == 0 && r.locked == 0);
    CHECK((r.destinations == std::array<p::Destination, 2>{{{0x7f00000a, 0}, {0x7f00000b, 0}}}));
}
void bytes(std::span<const std::byte> data, const wire::Image& image, unsigned channel,
           std::uint64_t id, std::size_t stride) {
    const std::size_t word = image.format == wire::float32 ? 4 : 2;
    CHECK(data.size() == (image.height - 1) * stride + image.width * word);
    for (std::size_t y = 0; y < image.height; ++y) for (std::size_t x = 0; x < image.width; ++x) {
        const auto sample = wire::sample(channel, id, y * image.width + x, image.format);
        for (std::size_t i = 0; i < word; ++i)
            CHECK(data[y * stride + x * word + i] == static_cast<std::byte>((sample >> (8 * i)) & 0xff));
    }
}
void frame(const b::FrameLease& lease, const Recording& r, unsigned ch, std::uint64_t config_generation) {
    const auto& f = lease.descriptor();
    const auto& image = r.images[ch];
    CHECK(f.source == both[ch] && f.product.value == 100 + ch * 100);
    CHECK(f.width == image.width && f.height == image.height && f.configuration_generation == config_generation);
    CHECK(f.representation == (image.format == wire::float32 ? b::float32 : b::mono16));
    CHECK(!f.timestamp.valid && f.stream_generation);
    CHECK(f.row_stride_bytes == image.width * (image.format == wire::float32 ? 4u : 2u) + (r.padded ? 4u : 0u));
    bytes(lease.bytes(), image, ch, f.native_frame_id, f.row_stride_bytes);
}

void admission() {
    auto r = std::make_shared<Recording>();
    auto dev = take(open(r));
    CHECK((r->history == std::vector<std::string>{"select1", "select0"}));
    const auto topology = take(dev->stream_topology());
    CHECK(topology.products.size() == 2 && topology.products[0].id.value == 100 && topology.products[1].id.value == 200);
    expect(dev->configuration(), Codes::unsupported);
    expect(dev->apply({}), Codes::unsupported);
    expect(dev->create_stream(), Codes::unsupported);
    auto* registers = dynamic_cast<b::device_registers::IRegisterDevice*>(dev.get());
    CHECK(registers && !registers->with_registers([](auto&) -> b::device_registers::Status {
        throw std::runtime_error("fixed-plan register bypass");
    }));
    expect(dev->start_acquisition(std::array{b::StreamId{99}}, 1), Codes::invalid_argument, "Unknown");
    expect(dev->start_acquisition(std::array{both[0], both[0]}, 1), Codes::invalid_argument, "Duplicate");
    CHECK(dev->close());
    using Profile = native_image_test_profile::Profile;
    const auto plan = *take(Profile(mixed, true).open(Native(r).features()))->native_image_plan();
    for (unsigned i = 0; i < 8; ++i) {
        auto bad = plan;
        r = std::make_shared<Recording>();
        switch (i) {
        case 0: bad.transports[1].channel = 0; break;
        case 1: bad.transports[1].source = both[0]; break;
        case 2: bad.transports[1].components[0].image.id = bad.transports[0].components[0].image.id; break;
        case 3: r->count = 1; break;
        case 4: ++r->images[1].payload; break;
        case 5: r->images[1].endian = 1; break;
        case 6: r->sequencing.independent_retirement = false; break;
        case 7: bad.retire_while_acquiring = false; break;
        }
        expect(open(r, std::make_shared<Profile>(bad)), i < 4 ? Codes::invalid_argument : Codes::unsupported);
        CHECK(calls(*r, "open0") == 0 && calls(*r, "Start") == 0);
        idle(*r);
    }
    r = std::make_shared<Recording>();
    for (auto& image : r->images) image.payload = 32 * 1024 * 1024;
    dev = take(open(r));
    expect(dev->start_acquisition(both, 1), Codes::resource_exhausted, "aggregate");
    CHECK(calls(*r, "host0") == 0 && calls(*r, "open0") == 0);
}

void batch_leases() {
    auto r = std::make_shared<Recording>();
    r->padded = true;
    for (auto& image : r->images) image.payload += 4 * image.height;
    auto dev = take(open(r));
    r->history.clear();
    auto streams = take(dev->start_acquisition(std::array{both[1], both[0]}, 9));
    CHECK((r->history == std::vector<std::string>{"select1", "select0", "host1", "host0", "open1", "set1",
        "pipeline1", "open0", "set0", "pipeline0", "enable", "Start"}));
    std::vector<b::FrameLease> retained;
    for (unsigned i = 0; i < 4; ++i) {
        retained.push_back(take(streams[1]->receive(100ms)));
        frame(retained.back(), *r, 0, 9);
    }
    expect(streams[1]->receive(100ms), Codes::resource_exhausted);
    CHECK(r->releases[0] == 5);
    frame(take(streams[0]->receive(100ms)), *r, 1, 9);
    streams[1]->stop(); streams[1]->stop();
    CHECK(r->locked == 1 && r->destinations[0].port == 0 && r->destinations[1].port && calls(*r, "Stop") == 0);
    auto joined = take(dev->start_acquisition(first, 10));
    auto new_frame = take(joined[0]->receive(100ms)); frame(new_frame, *r, 0, 10);
    CHECK(new_frame.descriptor().stream_generation != retained.front().descriptor().stream_generation);
    CHECK(dev->close());
    CHECK(calls(*r, "Start") == 1 && calls(*r, "Stop") == 1 && calls(*r, "disable") == 1);
    idle(*r); print(*r, "controlled reversed batch, retirement and rejoin");
    dev = take(open(r));
    streams.clear(); joined.clear();
    auto reopened = take(dev->start_acquisition(first, 11));
    frame(take(reopened[0]->receive(100ms)), *r, 0, 11);
    for (const auto& lease : retained) frame(lease, *r, 0, 9);
    frame(new_frame, *r, 0, 10);
    CHECK(dev->close());
}

void retained_budget() {
    auto r = std::make_shared<Recording>();
    // The fixture allocates normal-sized native images. The coordinator still
    // charges their declared native reservations and allocates full host slots.
    r->images[0].payload = 16 * 1024 * 1024;
    r->images[1].payload = 24 * 1024 * 1024;
    auto dev = take(open(r));
    auto streams = take(dev->start_acquisition(both, 1)); // 480 MiB charged
    std::vector<b::FrameLease> retained;
    for (unsigned i = 0; i < 4; ++i) retained.push_back(take(streams[0]->receive(100ms)));
    streams[0]->stop();
    const auto host_calls = calls(*r, "host0");
    expect(dev->start_acquisition(first, 2), Codes::resource_exhausted, "aggregate"); // 544 MiB
    CHECK(calls(*r, "host0") == host_calls);
    frame(take(streams[1]->receive(100ms)), *r, 1, 1);
    retained.pop_back(); retained.pop_back();
    auto joined = take(dev->start_acquisition(first, 3)); // exactly 512 MiB
    frame(take(joined[0]->receive(100ms)), *r, 0, 3);
    CHECK(dev->close());
    for (const auto& lease : retained) frame(lease, *r, 0, 1);
}

void failures() {
    for (auto step : {"host1", "open1", "pipeline1", "set1", "ignore1", "enable", "Start"}) {
        auto r = std::make_shared<Recording>();
        auto dev = take(open(r));
        r->fail = step;
        auto result = dev->start_acquisition(both, 1);
        CHECK(!result);
        CHECK(calls(*r, "Start") == (r->fail == "Start" ? 1 : 0));
        CHECK(calls(*r, "Stop") == calls(*r, "Start"));
        if (r->fail == "host1") CHECK(calls(*r, "open0") == 0);
        idle(*r);
        if (r->fail == "ignore1" || r->fail == "Start") print(*r, "controlled failed preparation/command");
        r->fail.clear();
        auto retry = take(dev->start_acquisition(both, 2));
        CHECK(dev->close());
    }
    for (auto step : {"disable", "Stop", "restore0", "retire0"}) {
        auto r = std::make_shared<Recording>();
        auto dev = take(open(r));
        auto streams = take(dev->start_acquisition(first, 1));
        r->fail = step;
        streams[0]->stop(); streams[0]->stop();
        expect(dev->start_acquisition(both, 2), Codes::invalid_state, "uncertain");
        expect(dev->close(), Codes::io_error, step);
        CHECK(calls(*r, "Stop") == 1);
    }
    auto r = std::make_shared<Recording>();
    auto dev = take(open(r));
    r->destinations[1].port = 8888;
    expect(dev->start_acquisition(both, 1), Codes::busy, "already owned");
    CHECK(r->destinations[1].port == 8888 && calls(*r, "set1") == 0);
    r->fail = "select0";
    expect(dev->start_acquisition(second, 2), Codes::io_error, "selector restoration");
    expect(dev->close(), Codes::io_error, "selector restoration");
    r = std::make_shared<Recording>();
    r->sequencing.live_join = false;
    dev = take(open(r));
    expect(dev->start_acquisition(first, 1), Codes::unsupported, "batch-only");
    auto batch = take(dev->start_acquisition(both, 1));
    batch[0]->stop();
    expect(dev->start_acquisition(first, 2), Codes::unsupported, "batch-only");
    frame(take(batch[1]->receive(100ms)), *r, 1, 1);
    CHECK(dev->close());

    r = std::make_shared<Recording>();
    dev = take(open(r));
    auto streams = take(dev->start_acquisition(first, 1));
    r->fail = "pipeline1"; r->also_fail = "restore1";
    expect(dev->start_acquisition(second, 2), Codes::io_error, "cleanup: eBUS destination restoration");
    frame(take(streams[0]->receive(100ms)), *r, 0, 1);
    CHECK(calls(*r, "Start") == 1 && calls(*r, "Stop") == 0 && r->locked == 1);
    expect(dev->close(), Codes::io_error, "restore1");
}

void retirement_negative_controls(bool stop_case) {
    using Throw = Recording::Throw;
    if (stop_case) {
        auto r = std::make_shared<Recording>();
        auto dev = take(open(r));
        auto streams = take(dev->start_acquisition(first, 1));
        r->injections = {{"Stop", Throw::after}};
        streams[0]->stop();
        const auto retired_before_close = calls(*r, "retire0");
        auto closed = dev->close();
        print(*r, "Stop threw after effect, then explicit close");
        std::cout << "retired before close: " << retired_before_close << "; close success: " << bool(closed) << '\n';
        CHECK(retired_before_close == 1 && calls(*r, "Stop") == 1 && !closed);
    } else {
        auto r = std::make_shared<Recording>();
        auto reservation = std::make_shared<int>(0);
        std::weak_ptr<void> held = reservation;
        auto dev = take(open(r, {}, std::move(reservation)));
        auto streams = take(dev->start_acquisition(first, 1));
        r->injections = {{"retire0", Throw::before}};
        bool threw = false;
        b::Status closed;
        try { closed = dev->close(); } catch (...) { threw = true; }
        const auto again = dev->close();
        print(*r, "receiver retirement threw during close");
        std::cout << "first close threw: " << threw << "; repeated close success: " << bool(again)
                  << "; reservation held: " << !held.expired() << '\n';
        CHECK(!threw && !closed && !again && calls(*r, "close") == 1 && held.expired());
        CHECK(r->destroyed_receivers == 1 && calls(*r, "Stop") == 1);
    }
}

auto singleton(const std::shared_ptr<Recording>& r) {
    r->images[0] = {13, 3, b::profiles::pfnc_mono8, 39, 0};
    return take(open(r, b::profiles::make_mono_free_running_profile()));
}

void command_exceptions() {
    using Throw = Recording::Throw;
    for (bool legacy : {false, true}) {
        for (auto when : {Throw::before, Throw::after}) for (bool compensation_throws : {false, true}) {
            auto r = std::make_shared<Recording>();
            auto dev = legacy ? singleton(r) : take(open(r));
            auto stream = legacy ? take(dev->create_stream()) : nullptr;
            r->injections = {{"Start", when}};
            if (compensation_throws) r->injections.push_back({"Stop", Throw::before});
            if (legacy) expect(stream->start(1), Codes::io_error, "injected Start");
            else expect(dev->start_acquisition(both, 1), Codes::io_error, "injected Start");
            CHECK(r->destroyed_receivers == (legacy ? 1 : 2));
            CHECK(calls(*r, "Start") == 1 && calls(*r, "Stop") == 1);
            CHECK(r->acquiring == (when == Throw::after && compensation_throws));
            CHECK(calls(*r, "disable") == (compensation_throws ? 0 : 1));
            if (compensation_throws) {
                if (legacy) expect(stream->start(2), Codes::invalid_state, "uncertain");
                else expect(dev->start_acquisition(both, 2), Codes::invalid_state, "uncertain");
                expect(dev->close(), Codes::io_error, "injected Stop");
            } else {
                if (!legacy) idle(*r);
                CHECK(dev->close());
            }
            stream.reset(); dev.reset();
            CHECK(calls(*r, "Stop") == 1 && calls(*r, "close") == 1);
        }
        enum class Retire { stop, stream_destructor, device_destructor };
        for (auto when : {Throw::before, Throw::after, Throw::allocation})
        for (auto mode : {Retire::stop, Retire::stream_destructor, Retire::device_destructor}) {
            auto r = std::make_shared<Recording>();
            auto dev = legacy ? singleton(r) : take(open(r));
            std::unique_ptr<b::IFrameStream> stream;
            if (legacy) {
                stream = take(dev->create_stream());
                const auto started = stream->start(1);
                if (!started) throw std::runtime_error(started.error().message);
            } else {
                auto streams = take(dev->start_acquisition(first, 1));
                stream = std::move(streams.front());
            }
            auto lease = take(stream->receive(100ms));
            const std::vector<std::byte> snapshot(lease.bytes().begin(), lease.bytes().end());
            r->injections = {{"Stop", when}};
            if (mode != Retire::device_destructor) {
                if (mode == Retire::stop) { stream->stop(); stream->stop(); }
                else stream.reset();
                CHECK(r->destroyed_receivers == 1);
                expect(dev->close(), when == Throw::allocation ? Codes::resource_exhausted : Codes::io_error,
                       "AcquisitionStop");
            } else {
                dev.reset(); // close via device destructor while the wrapper still exists
                expect(stream->receive(0ms), Codes::stopped);
            }
            stream.reset(); dev.reset();
            CHECK(calls(*r, "Stop") == 1 && calls(*r, "close") == 1 && r->destroyed_receivers == 1);
            CHECK(calls(*r, "disable") == 0 && calls(*r, "restore0") == 0 && r->locked == 1);
            CHECK(r->acquiring == (when == Throw::before));
            CHECK(!snapshot.empty() && std::ranges::equal(lease.bytes(), snapshot));
        }
    }
}

void restoration_exceptions() {
    using Throw = Recording::Throw;
    for (const auto& injection : {Recording::Injection{"host1", Throw::allocation},
             {"set1", Throw::after}, {"read-destination1", Throw::before}, {"read-destination1", Throw::before, 1},
             {"read-selector", Throw::before}, {"read-selector", Throw::before, 2}, {"select1", Throw::after}}) {
        auto r = std::make_shared<Recording>();
        auto dev = take(open(r));
        r->injections = {injection};
        expect(dev->start_acquisition(both, 1), injection.when == Throw::allocation ? Codes::resource_exhausted : Codes::io_error);
        CHECK(calls(*r, "Start") == 0 && calls(*r, "Stop") == 0);
        idle(*r);
        auto retry = take(dev->start_acquisition(both, 2));
        CHECK(dev->close());
    }
    for (const auto& injection : {Recording::Injection{"stop-pipeline0", Throw::before},
             {"close-stream0", Throw::allocation}, {"retire0", Throw::before}, {"disable", Throw::after},
             {"restore0", Throw::allocation}, {"read-destination0", Throw::before}}) {
        auto r = std::make_shared<Recording>();
        auto dev = take(open(r));
        auto streams = take(dev->start_acquisition(both, 1));
        r->injections = {injection};
        if (injection.when == Throw::allocation) expect(dev->close(), Codes::resource_exhausted, "allocation failed");
        else expect(dev->close(), Codes::io_error, injection.step);
        CHECK(r->destroyed_receivers == 2 && calls(*r, "close-stream1") == 1 && calls(*r, "close") == 1);
        if (injection.step == "stop-pipeline0") CHECK(calls(*r, "close-stream0") == 1);
        if (injection.step == "disable") CHECK(calls(*r, "restore0") == 0 && calls(*r, "restore1") == 0);
        else CHECK(calls(*r, "restore1") == 1 && r->destinations[1].port == 0);
        if (injection.step == "read-destination0") CHECK(calls(*r, "restore0") == 0 && r->destinations[0].port == 5560);
        CHECK(!dev->close() && calls(*r, "Stop") == 1);
    }
    {
        auto r = std::make_shared<Recording>();
        auto dev = take(open(r));
        auto streams = take(dev->start_acquisition(both, 1));
        const p::Destination external{0x7f000002, 7788};
        r->destinations[0] = external;
        expect(dev->close(), Codes::invalid_state, "left untouched");
        CHECK(r->destinations[0] == external && r->destinations[1].port == 0 && calls(*r, "restore0") == 0);
    }
    {
        auto r = std::make_shared<Recording>();
        auto dev = take(open(r));
        auto streams = take(dev->start_acquisition(both, 1));
        const auto endpoints = r->destinations;
        r->lost_on_destination_read = 1; // status confirms loss before the callback observes it
        expect(dev->close(), Codes::disconnected, "lost during destination readback");
        CHECK(!r->lost && r->destinations == endpoints && r->destroyed_receivers == 2);
        CHECK(calls(*r, "restore0") == 0 && calls(*r, "restore1") == 0 && calls(*r, "close") == 1);
        expect(streams[0]->receive(0ms), Codes::disconnected);
    }
    for (auto when : {Throw::before, Throw::after, Throw::allocation}) {
        auto r = std::make_shared<Recording>();
        auto dev = take(open(r));
        auto peer = take(dev->start_acquisition(first, 1));
        const auto endpoint = r->destinations[0];
        r->injections = {{"select1", Throw::after}, {"select0", when}};
        auto failed = dev->start_acquisition(second, 2);
        expect(failed, Codes::io_error, "cleanup: eBUS selector restoration");
        CHECK(calls(*r, "select0") == 2 && calls(*r, "open1") == 0);
        CHECK(r->selector == (when == Throw::before ? 1 : 0));
        expect(dev->start_acquisition(second, 3), Codes::invalid_state, "uncertain");
        frame(take(peer[0]->receive(100ms)), *r, 0, 1);
        CHECK(r->destinations[0] == endpoint && calls(*r, "Start") == 1 && calls(*r, "Stop") == 0);
        expect(dev->close(), when == Throw::allocation ? Codes::resource_exhausted : Codes::io_error, "restoration");
    }
    for (bool join : {false, true}) {
        auto r = std::make_shared<Recording>();
        auto dev = take(open(r));
        auto streams = take(dev->start_acquisition(join ? std::span<const b::StreamId>(first) : std::span<const b::StreamId>(both), 1));
        const auto endpoint = r->destinations[0];
        r->injections = {{"stop-pipeline1", Throw::before}, {"restore1", Throw::allocation}};
        if (join) {
            r->fail = "pipeline1";
            expect(dev->start_acquisition(second, 2), Codes::io_error, "controlled pipeline1; cleanup:");
        } else streams[1]->stop();
        CHECK(r->destroyed_receivers == 1 && calls(*r, "close-stream1") == 1 && calls(*r, "restore1") == 1);
        expect(dev->start_acquisition(second, 3), Codes::invalid_state, "uncertain");
        frame(take(streams[0]->receive(100ms)), *r, 0, 1);
        CHECK(r->destinations[0] == endpoint && r->locked == 1 && calls(*r, "Start") == 1 && calls(*r, "Stop") == 0);
        expect(dev->close(), Codes::io_error, "stop-pipeline1");
        CHECK(calls(*r, "restore1") == 1 && calls(*r, "Stop") == 1);
    }
}

void close_exceptions() {
    using Throw = Recording::Throw;
    for (const auto& injection : {Recording::Injection{"unregister", Throw::before}, {"disconnect", Throw::before},
             {"close", Throw::allocation}, {"close", Throw::before}, {"incomplete", Throw::none}}) {
        auto r = std::make_shared<Recording>();
        auto reservation = std::make_shared<int>(0);
        std::weak_ptr<void> held = reservation;
        auto dev = take(open(r, {}, std::move(reservation)));
        auto streams = take(dev->start_acquisition(first, 1));
        r->abandon_close = injection.when == Throw::none;
        r->injections = {injection};
        const bool resolved = injection.step != "close" || injection.when != Throw::before;
        const bool local = resolved && !r->abandon_close;
        const auto code = injection.when == Throw::allocation ? Codes::resource_exhausted : Codes::io_error;
        expect(dev->close(), code);
        expect(dev->close(), code);
        CHECK(calls(*r, "close") == 1 && calls(*r, "Stop") == 1 && r->destroyed_receivers == 1);
        if (local) CHECK(calls(*r, "unregister") == 1 && calls(*r, "disconnect") == 1);
        CHECK(r->reserved_at_close && held.expired() == local);
        expect(dev->start_acquisition(first, 2), Codes::stopped);
        expect(dev->configuration(), Codes::stopped);
        expect(dev->apply({}), Codes::stopped);
        expect(dev->create_stream(), Codes::stopped);
        expect(streams[0]->receive(0ms), Codes::stopped);
        dev.reset();
        CHECK(!r->native_destroyed && held.expired() == local);
        streams.clear();
        CHECK(r->native_destroyed && r->reserved_at_destruction == !local && held.expired());
    }
}

void exception_contracts() {
    retirement_negative_controls(true);
    retirement_negative_controls(false);
    command_exceptions(); restoration_exceptions(); close_exceptions();
}

void concurrency() {
    for (unsigned i = 0; i < 12; ++i) {
        auto r = std::make_shared<Recording>(); r->images = identical;
        auto dev = take(open(r));
        auto streams = take(dev->start_acquisition(both, i + 1));
        r->rendezvous = true;
        auto a = std::async(std::launch::async, [&] { return streams[0]->receive(2s); });
        auto z = std::async(std::launch::async, [&] { return streams[1]->receive(2s); });
        frame(take(a.get()), *r, 0, i + 1); frame(take(z.get()), *r, 1, i + 1);
        r->rendezvous = false;
        r->hold_release = true;
        auto held = std::async(std::launch::async, [&] { return streams[0]->receive(2s); });
        {
            std::unique_lock lock(r->mutex);
            CHECK(r->changed.wait_for(lock, 1s, [&] { return r->borrowed == 3; }));
        }
        const bool uncertain = i % 2 != 0;
        if (uncertain) r->injections = {{"Stop", Recording::Throw::after}};
        auto close = std::async(std::launch::async, [&] { return dev->close(); });
        auto repeated = std::async(std::launch::async, [&] { return dev->close(); });
        std::jthread stop([&] { streams[1]->stop(); });
        const auto blocked = close.wait_for(10ms);
        {
            std::lock_guard lock(r->mutex); r->allow_release = true; r->changed.notify_all();
        }
        CHECK(blocked == std::future_status::timeout);
        (void)held.get();
        CHECK(bool(close.get()) == !uncertain && bool(repeated.get()) == !uncertain); stop.join();
        CHECK(r->releases[0] == 2 && r->releases[1] == 1 && calls(*r, "Stop") == 1 && calls(*r, "close") == 1);
        CHECK(r->destroyed_receivers == 2);
        if (!uncertain) idle(*r);
    }
    auto r = std::make_shared<Recording>();
    auto dev = take(open(r));
    auto streams = take(dev->start_acquisition(both, 1));
    using Traffic = Recording::Traffic;
    r->traffic[0] = Traffic::incomplete;
    expect(streams[0]->receive(6ms), Codes::timeout);
    CHECK(streams[0]->statistics().incomplete_frames > 0);
    r->traffic[0] = Traffic::wrong;
    expect(streams[0]->receive(100ms), Codes::unsupported);
    r->traffic[0] = Traffic::release_error;
    const auto before = r->releases[0].load();
    expect(streams[0]->receive(100ms), Codes::io_error, "release");
    expect(streams[0]->receive(100ms), Codes::io_error, "release");
    CHECK(r->releases[0] == before + 1);
    streams[0]->stop();
    frame(take(streams[1]->receive(100ms)), *r, 1, 1);
    r->traffic[0] = Traffic::terminal;
    auto rejoined = take(dev->start_acquisition(first, 2));
    expect(rejoined[0]->receive(100ms), Codes::io_error, "local retrieval");
    r->traffic[1] = Traffic::timeout;
    auto wait = std::async(std::launch::async, [&] { return streams[1]->receive(10s); });
    streams[1]->request_stop(); expect(wait.get(), Codes::stopped);
    r->lost.store(true);
    expect(rejoined[0]->receive(100ms), Codes::disconnected);
    expect(dev->close(), Codes::disconnected);
    CHECK(calls(*r, "Stop") == 0 && calls(*r, "disable") == 0);
}

struct Listener final : ir::ImageListener {
    Listener(unsigned ch, wire::Image geometry, std::shared_ptr<vc::Ledger> evidence, void* memory, bool check_optics)
        : channel(ch), image(geometry), ledger(std::move(evidence)), destination(memory), optics(check_optics) {}
    void onImage(const ir::Channel&, const ir::FrameHeader& h, std::shared_ptr<ir::Buffer> buffer) override {
        try {
            const auto source = ledger->by_frame_id(h.getFrameID());
            CHECK(source && source->retired && source->substituted && !source->original.timestamp.valid);
            CHECK(source->original.source == both[channel] && source->original.product.value == 100 + 100 * channel);
            const auto word = image.format == wire::float32 ? 4u : 2u;
            CHECK(h.getWidth() == image.width && h.getHeight() == image.height);
            CHECK(h.getBitsPerPixel() == 8 * word && h.getNumBands() == 1 && h.getIntegrationTime() == 1ms);
            if (optics) CHECK(native_optics_oracle::matches(100 + 100 * channel,
                h.getHorizontalFieldOfView(), h.getVerticalFieldOfView()));
            CHECK(h.getSystemTime() == source->delivered.timestamp.value && buffer->getImageAddress() == destination);
            bytes({static_cast<const std::byte*>(destination), image.width * image.height * word}, image,
                channel, h.getFrameID(), image.width * word);
        } catch (const std::exception& e) { std::cerr << e.what() << '\n'; correct = false; }
        if (buffer->release() != ir::Return::Success) correct = false;
        ++seen;
    }
    const unsigned channel;
    const wire::Image image;
    const std::shared_ptr<vc::Ledger> ledger;
    void* const destination;
    const bool optics;
    std::atomic<unsigned> seen{};
    std::atomic<bool> correct{true};
};

void mel_delivery(const std::array<wire::Image, 2>& images, bool virtual_time, bool optics = false) {
    auto r = std::make_shared<Recording>(); r->images = images;
    auto calls_optics = optics ? std::make_shared<std::atomic<unsigned>>() : nullptr;
    const auto profile = std::make_shared<native_image_test_profile::Profile>(images, true, false, calls_optics);
    auto backend = std::make_shared<Backend>(r, profile);
    auto ledger = std::make_shared<vc::Ledger>();
    auto clock = virtual_time ? std::make_shared<vc::Clock>() : std::shared_ptr<vc::Clock>{};
    auto decorated = std::make_shared<vc::Backend>(backend, clock, ledger);
    const gige_mel::ProviderSettings settings{.instance = "native-multi", .device_id = "ProjectFixture-TwoGvsp-MSTREAM003",
        .timestamp_domain = b::ClockDomain::device};
    const auto format = images[1].format == wire::float32 ? b::float32 : b::mono16;
    std::vector<gige_mel::ImageRepresentationAgreement> agreements{{{100}, b::float32}};
    if (format == b::float32) {
        auto denied = gige_mel::make_api_manager(settings, decorated, {{{100}, b::float32}});
        auto control = ir::getControl(settings.instance, denied);
        CHECK(control && control->init("") == ir::Return::Fail && calls(*r, "Start") == 0);
        agreements.push_back({{200}, b::float32});
    }
    auto manager = gige_mel::make_api_manager(settings, decorated, agreements);
    auto control = ir::getControl(settings.instance, manager);
    if (!control || control->init("") != ir::Return::Success)
        throw std::runtime_error("Pleora fixture MEL init: " + gige_mel::provider_statistics(manager).last_error);
#ifdef GIGE_MEL_CROSS_BACKEND
    if (virtual_time && !optics) {
        namespace ar = b::aravis;
        arv_gv_interface_set_discovery_interface_name("lo");
        wire::Camera wire_camera(images);
        auto aravis = ar::make_backend_for_interface({"GigEVision", [] { return arv_gv_interface_get_instance(); }}, {}, profile);
        const auto topology = take(take(backend->open(settings.device_id))->stream_topology());
        const auto native = take(take(aravis->open(settings.device_id))->stream_topology());
        CHECK(topology.streams.size() == native.streams.size() && topology.products.size() == native.products.size());
        for (std::size_t i = 0; i < topology.streams.size(); ++i) CHECK(topology.streams[i].id == native.streams[i].id);
        for (std::size_t i = 0; i < topology.products.size(); ++i) {
            const auto& a = topology.products[i]; const auto& z = native.products[i];
            CHECK(a.id == z.id && a.source == z.source && a.representation == z.representation &&
                  a.configuration == z.configuration && a.row_stride_bytes == z.row_stride_bytes && a.span_bytes == z.span_bytes);
        }
        auto aravis_manager = gige_mel::make_api_manager(settings, aravis, agreements);
        auto aravis_control = ir::getControl(settings.instance, aravis_manager);
        CHECK(aravis_control && aravis_control->init("") == ir::Return::Success);
        for (const auto& cap : control->getCapabilities()) {
            if (cap.getChannelTypes() != std::vector{ir::ChannelType::IRSTImage}) continue;
            const auto aravis_caps = aravis_control->getCapabilities();
            CHECK(std::ranges::any_of(aravis_caps, [&](const auto& native_cap) {
                return cap.getChanID().getUUID() == native_cap.getChanID().getUUID() &&
                    cap.getChanID().getDescriptiveLabel() == native_cap.getChanID().getDescriptiveLabel() &&
                    cap.getBitDepth() == native_cap.getBitDepth();
            }));
        }
        std::cout << "Shared profile topology and MEL identities match Aravis wire discovery\n";
    }
#endif
    std::array<std::array<std::byte, 156>, 2> memory{};
    auto native = decorated->last_opened_inner();
    CHECK(native && dynamic_cast<b::device_registers::IRegisterDevice*>(native.get()));
    CHECK((dynamic_cast<b::IProductImageFieldOfViewSource*>(native.get()) != nullptr) == optics);
    CHECK(!dynamic_cast<b::IImageFieldOfViewSource*>(native.get()));
    native.reset();
    std::array listeners{std::make_shared<Listener>(0, images[0], ledger, memory[0].data(), optics),
                         std::make_shared<Listener>(1, images[1], ledger, memory[1].data(), optics)};
    std::array<std::shared_ptr<ir::ImageChannel>, 2> channels{};
    std::shared_ptr<ir::C2Channel> c2;
    for (const auto& cap : control->getCapabilities()) {
        ir::Config cfg; cfg.setChanID(cap.getChanID());
        if (cap.getChannelTypes() == std::vector{ir::ChannelType::CommandAndControl}) {
            cfg.setChannelType(ir::ChannelType::CommandAndControl);
            c2 = std::dynamic_pointer_cast<ir::C2Channel>(control->attachChannel(cfg));
        } else if (cap.getChannelTypes() == std::vector{ir::ChannelType::IRSTImage}) {
            const auto label = cap.getChanID().getDescriptiveLabel();
            CHECK(label == "native-multi/image/100" || label == "native-multi/image/200");
            const unsigned i = label.ends_with("100") ? 0 : 1;
            const auto word = images[i].format == wire::float32 ? 4u : 2u;
            CHECK(!channels[i] && cap.getBitDepth() == 8 * word && cap.getRowPitch() == images[i].width * word);
            cfg.setChannelType(ir::ChannelType::IRSTImage); cfg.setImgLstnr(listeners[i]);
            channels[i] = std::dynamic_pointer_cast<ir::ImageChannel>(control->attachChannel(cfg));
            auto buffer = ir::getBuffer(settings.instance, manager);
            CHECK(buffer && buffer->init(memory[i].data(), memory[i].size(), 0) == ir::Return::Success);
            CHECK(channels[i] && channels[i]->registerBuffer(buffer) == ir::Return::Success);
        }
    }
    CHECK(c2 && channels[0] && channels[1]);
    CHECK(channels[0]->enable() == ir::Return::Success);
    if (virtual_time) eventually([&] { return listeners[0]->seen >= 2; });
    CHECK(!listeners[1]->seen && !r->destinations[1].port);
    CHECK(channels[1]->enable() == ir::Return::Success);
    if (virtual_time) {
        eventually([&] { return listeners[1]->seen >= 2; });
        if (optics) CHECK(*calls_optics == 2 && ledger->runs() == 2);
        CHECK(channels[0]->disable() == ir::Return::Success);
        const auto stopped = listeners[0]->seen.load(), peer = listeners[1]->seen.load();
        eventually([&] { return listeners[1]->seen > peer; });
        CHECK(listeners[0]->seen == stopped && calls(*r, "Stop") == 0);
        CHECK(channels[0]->enable() == ir::Return::Success);
        eventually([&] { return listeners[0]->seen > stopped; });
    } else {
        eventually([&] { return gige_mel::provider_statistics(manager).rejected_frames >= 6; });
        CHECK(!listeners[0]->seen && !listeners[1]->seen);
    }
    ir::ModeCmd standby; standby.setState(mel::MFA_State::Standby); standby.setMode(ir::MFA_Mode::Unused);
    CHECK(c2->send(standby).get());
    CHECK(listeners[0]->correct && listeners[1]->correct && ledger->outstanding() == 0);
    CHECK(calls(*r, "Start") == 1 && calls(*r, "Stop") == 1);
    if (optics) CHECK(*calls_optics == 3);
    idle(*r);
}

struct MultipartSource final : p::NativeSource {
    MultipartSource() {
        auto* writer = buffer.GetMultiPartContainer();
        CHECK(writer);
        // Reversed table order, independent attachments in one known backing.
        CHECK(writer->AddImagePart(PvMultiPart2DImage, 5, 2, PvPixelMono16, 0, 0, 4).IsOK());
        CHECK(writer->AddImagePart(PvMultiPart2DImage, 13, 3, static_cast<PvPixelType>(0x0120012f), 0, 0, 4).IsOK());
        CHECK(writer->AttachPart(0, storage.data() + 196, 28).IsOK());
        CHECK(writer->AttachPart(1, storage.data() + 16, 168).IsOK());
        CHECK(writer->SetPartIDs(0, 9, 47, 2).IsOK() && writer->SetPartIDs(1, 9, 21, 2).IsOK());
        CHECK(writer->SetPartFinalImageHeight(0, 2).IsOK() && writer->SetPartFinalImageHeight(1, 3).IsOK());
        CHECK(writer->Validate().IsOK());
        CHECK(buffer.GetDataPointer() == nullptr && buffer.GetAcquiredSize() == 0);
        CHECK(writer->GetPart(0)->GetSourceID() == 9 && writer->GetPart(1)->GetRegionID() == 2);
    }
    b::Result<p::RunConfiguration> start() override { return b::Error{Codes::unsupported, "controlled fixed receiver"}; }
    b::Result<p::NativeBuffer> next(std::uint32_t) override {
        CHECK(!borrowed);
        borrowed = true;
        ++retrieved;
        for (std::size_t i = 0; i < storage.size(); ++i) storage[i] = static_cast<std::uint8_t>(i);
        return p::NativeBuffer{&buffer, PvResult(PvResult::Code::OK), std::as_bytes(std::span(storage)), received};
    }
    b::Status release(PvBuffer* got) override {
        CHECK(got == &buffer && borrowed);
        borrowed = false;
        ++released;
        storage.fill(0);
        if (fail_return) return b::Error{Codes::io_error, "controlled multipart release failed"};
        return {};
    }
    b::Status stop() override { CHECK(!borrowed); ++stops; return {}; }
    std::array<std::uint8_t, 256> storage{};
    PvBuffer buffer{PvPayloadTypeMultiPart};
    std::size_t received{232};
    unsigned retrieved{}, released{}, stops{};
    bool borrowed{}, fail_return{};
};

void multipart_memory() {
    auto plan = native_image_test_profile::auxiliary_plan().transports.front();
    plan.payload_bytes = 256;
    plan.received_bytes = 232;
    plan.components[0].offset = 16;
    plan.components[1].offset = 196;
    auto native = std::make_shared<MultipartSource>();
    auto stream = p::make_controlled_multipart_stream(native, plan, 7, 21);
    auto primary = take(stream->receive(0ms));
    CHECK(native->released == 1 && !native->borrowed);
    auto aux = take(stream->receive(0ms));
    CHECK(native->released == 1 && native->retrieved == 1);
    CHECK(primary.descriptor().product.value == 100 && aux.descriptor().product.value == 300);
    CHECK(aux.descriptor().representation == b::mono16 && primary.descriptor().representation == b::float32);
    CHECK(aux.descriptor().stream_generation == 7 && aux.descriptor().configuration_generation == 21);
    CHECK(primary.bytes().size() == 164 && aux.bytes().size() == 24);
    CHECK(aux.bytes().data() == primary.bytes().data() + 180);
    auto pending = take(stream->receive(0ms));
    stream->request_stop();
    expect(stream->receive(0ms), Codes::stopped);
    stream.reset();
    CHECK(native->retrieved == 2 && native->released == 2 && native->stops == 1);
    native.reset();
    for (std::size_t i = 0; i < primary.bytes().size(); ++i) CHECK(primary.bytes()[i] == static_cast<std::byte>(16 + i));
    primary = b::FrameLease({}, {}, {});
    for (std::size_t i = 0; i < aux.bytes().size(); ++i) CHECK(aux.bytes()[i] == static_cast<std::byte>(196 + i));

    for (unsigned i = 0; i < 4; ++i) {
        auto bad = std::make_shared<MultipartSource>();
        auto* writer = bad->buffer.GetMultiPartContainer();
        if (i == 0) --bad->received;
        if (i == 1) CHECK(writer->SetPartIDs(0, 9, 21, 2).IsOK());
        if (i == 2) CHECK(writer->AttachPart(0, bad->storage.data() + 12, 28).IsOK());
        if (i == 3) bad->fail_return = true;
        auto s = p::make_controlled_multipart_stream(bad, plan, 8, 22);
        expect(s->receive(0ms), Codes::io_error);
        CHECK(bad->released == 1 && !bad->borrowed && s->statistics().delivered_frames == 0);
        if (i == 3) {
            expect(s->receive(0ms), Codes::io_error, "release failed");
            CHECK(bad->released == 1 && bad->retrieved == 1);
        }
    }
}
} // namespace

int main(int argc, char** argv) {
    try {
        if (argc == 2 && std::string_view(argv[1]) == "stop-negative") retirement_negative_controls(true);
        else if (argc == 2 && std::string_view(argv[1]) == "close-negative") retirement_negative_controls(false);
        else if (argc == 2 && std::string_view(argv[1]) == "exceptions") exception_contracts();
        else if (argc == 2 && std::string_view(argv[1]) == "concurrency") concurrency();
        else if (argc == 2 && std::string_view(argv[1]) == "auxiliary") multipart_memory();
        else if (argc == 2 && std::string_view(argv[1]) == "optics") mel_delivery(identical, true, true);
        else {
            admission(); batch_leases(); retained_budget(); failures(); concurrency();
            mel_delivery(identical, true); mel_delivery(mixed, true); mel_delivery(identical, false);
        }
        std::cout << "Controlled Pleora multi-stream passed (real PvBuffers; not eBUS GVSP)\n";
    } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}