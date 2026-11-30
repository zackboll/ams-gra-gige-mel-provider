// Original tests: real SDK memory buffers behind a controlled native source.
// No copied SDK declarations, camera simulation, network or license bypass.
#include "backends/pleora/pleora_backend.hpp"
#include "backends/pleora/pleora_features.hpp"
#include "backends/pleora/pleora_license.hpp"
#include "backends/pleora/pleora_stream.hpp"
#include "support/float32_bits.hpp"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <future>
#include <iostream>
#include <stdexcept>
#include <thread>

using namespace std::chrono_literals;
namespace b = gige_mel::backend;
namespace p = b::pleora;
#define CHECK(x) do { if (!(x)) throw std::runtime_error(#x); } while (false)

class Source final : public p::NativeSource {
public:
    b::CameraConfiguration config{16, 8, 0, 0, 10, 1ms};
    b::PixelRepresentation format{b::mono8};
    PvBuffer buffer;
    std::optional<PvPixelType> native_type;
    std::uint16_t padding_x{};
    bool timeout{false}, incomplete{false}, short_image{false}, fail_release{false}, fail_stop{false};
    unsigned releases{0}, starts{0}, stops{0};
    std::optional<std::size_t> payload_override;
    std::optional<std::uint32_t> operation_override;
    std::promise<void> waiting;
    bool notify{false};
    b::Result<p::RunConfiguration> start() override {
        ++starts;
        auto r = buffer.GetImage()->Alloc(short_image ? 15u : config.width, config.height,
            native_type.value_or(format == b::mono16 ? PvPixelMono16 : format == b::mono12 ? PvPixelMono12 : PvPixelMono8),
            padding_x);
        CHECK(r.IsOK());
        std::memset(buffer.GetImage()->GetDataPointer(), 3, buffer.GetImage()->GetImageSize());
        return p::RunConfiguration{config, format,
            payload_override.value_or(padding_x ? buffer.GetImage()->GetImageSize() :
                b::image_layout(format, config.width, config.height)->image_bytes)};
    }
    b::Result<p::NativeBuffer> next(std::uint32_t ms) override {
        if (notify) { notify = false; waiting.set_value(); }
        if (timeout) {
            std::this_thread::sleep_for(std::chrono::milliseconds(ms));
            return b::Error{b::ErrorCode::timeout, "controlled timeout"};
        }
        return p::NativeBuffer{&buffer, PvResult(operation_override.value_or(
            incomplete ? PvResult::Code::MISSING_PACKETS : PvResult::Code::OK))};
    }
    b::Status release(PvBuffer*) override {
        ++releases;
        if (fail_release) return b::Error{b::ErrorCode::io_error, "controlled release failure"};
        return {};
    }
    b::Status stop() override {
        ++stops;
        if (fail_stop) return b::Error{b::ErrorCode::io_error, "controlled stop failure"};
        return {};
    }
};

void leases() {
    auto source = std::make_shared<Source>();
    auto stream = p::make_stream(source);
    CHECK(stream->start(42));
    std::vector<b::FrameLease> retained;
    for (int i = 0; i < 4; ++i) {
        auto f = stream->receive(100ms);
        if (!f) throw std::runtime_error(f.error().message);
        CHECK(!f.value().descriptor().timestamp.valid);
        CHECK(f.value().descriptor().configuration_generation == 42);
        CHECK(f.value().bytes().size() == 128);
        retained.push_back(std::move(f).value());
    }
    auto full = stream->receive(0ms);
    CHECK(!full && full.error().code == b::ErrorCode::resource_exhausted);
    CHECK(stream->statistics().pool_starvation_events == 1);
    CHECK(source->releases == 5);
    std::memset(source->buffer.GetDataPointer(), 9, source->buffer.GetSize());
    for (const auto& f : retained)
        CHECK(std::ranges::all_of(f.bytes(), [](auto pixel) { return pixel == std::byte{3}; }));
    stream->stop();
    auto restart = stream->start(43);
    CHECK(!restart && restart.error().code == b::ErrorCode::resource_exhausted);
    CHECK(source->starts == 1);
    retained.clear();
    CHECK(stream->start(43));
    auto f = stream->receive(100ms);
    CHECK(f);
    CHECK(f.value().descriptor().stream_generation == 2);
    stream.reset(); source.reset();
    CHECK(std::ranges::all_of(f.value().bytes(), [](auto pixel) { return pixel == std::byte{3}; }));
    // Destruction with an entirely full pool must not invalidate any copy.
    auto second = std::make_shared<Source>();
    auto full_stream = p::make_stream(second);
    CHECK(full_stream->start(44));
    for (int i = 0; i < 4; ++i) {
        auto frame = full_stream->receive(10ms);
        CHECK(frame);
        retained.push_back(std::move(frame).value());
    }
    full_stream.reset(); second.reset();
    for (const auto& frame : retained)
        for (auto byte : frame.bytes()) CHECK(byte == std::byte{3});
}
void failures() {
    for (int mode = 0; mode < 5; ++mode) {
        auto source = std::make_shared<Source>();
        source->timeout = mode == 0;
        source->incomplete = mode == 1;
        source->short_image = mode == 2;
        source->fail_release = mode == 3;
        source->fail_stop = mode == 4;
        auto stream = p::make_stream(source);
        CHECK(stream->start(1));
        if (mode < 4) {
            auto frame = stream->receive(15ms);
            CHECK(!frame);
            if (mode < 2) CHECK(frame.error().code == b::ErrorCode::timeout);
            if (mode == 1) CHECK(stream->statistics().incomplete_frames > 0);
            if (mode > 0) CHECK(source->releases > 0);
        }
        stream->stop();
        if (mode >= 3) CHECK(!stream->start(2));
    }
    auto source = std::make_shared<Source>();
    source->format = b::mono12;
    auto stream = p::make_stream(source);
    CHECK(stream->start(1));
    CHECK(stream->receive(10ms));
    source->buffer.GetDataPointer()[1] = 0xf0;
    CHECK(!stream->receive(10ms));
}
void mono16_words() {
    auto source = std::make_shared<Source>();
    source->format = b::mono16;
    source->config.width = 11;
    source->config.height = 3;
    source->padding_x = 4;
    auto stream = p::make_stream(source);
    CHECK(stream->start(10));
    auto* image = source->buffer.GetImage();
    CHECK(image->GetPixelType() == PvPixelMono16 && image->GetBitsPerPixel() == 16);
    CHECK(image->GetPaddingX() == 4 && image->GetImageSize() == 78);
    constexpr unsigned words[]{0, 1, 0xff, 0x100, 0xfff, 0x1000, 0x7fff, 0x8000, 0xfffe, 0xffff};
    auto* data = image->GetDataPointer();
    for (unsigned y = 0; y < 3; ++y) for (unsigned x = 0; x < 11; ++x) {
        const auto value = words[(x + 3 * y) % 10];
        data[y * 26 + x * 2] = static_cast<unsigned char>(value & 0xff);
        data[y * 26 + x * 2 + 1] = static_cast<unsigned char>(value >> 8);
    }
    {
        auto f = stream->receive(10ms);
        if (!f) throw std::runtime_error(f.error().message);
        CHECK(f.value().descriptor().representation == b::mono16 && !f.value().descriptor().timestamp.valid);
        CHECK(f.value().descriptor().row_stride_bytes == 26 && f.value().bytes().size() == 74 && source->releases == 1);
        CHECK(std::memcmp(f.value().bytes().data(), data, 74) == 0);
        std::memset(data, 0, 78);
        CHECK(f.value().bytes()[19] == std::byte{0xff}); // retained copy of 0xffff survives native reuse
    }
    stream->stop();
    source->native_type = PvPixelMono12; // same occupied bits, wrong PFNC
    CHECK(stream->start(11));
    auto wrong = stream->receive(10ms);
    CHECK(!wrong && wrong.error().code == b::ErrorCode::unsupported && source->releases == 2);
    stream->stop();
}

void float32_words() {
    auto source = std::make_shared<Source>();
    source->format = b::float32;
    source->config.width = 7;
    source->config.height = 3;
    source->padding_x = 3;
    source->native_type = static_cast<PvPixelType>(b::profiles::pfnc_mono32f);
    auto stream = p::make_stream(source);
    CHECK(stream->start(10));
    auto* image = source->buffer.GetImage();
    CHECK(image->GetPixelType() == *source->native_type && image->GetBitsPerPixel() == 32);
    CHECK(image->GetPaddingX() == 3 && image->GetImageSize() == 93 && source->buffer.GetSize() == 93);
    auto* data = image->GetDataPointer();
    for (unsigned y = 0; y < 3; ++y) for (unsigned x = 0; x < 7; ++x)
        for (unsigned byte = 0; byte < 4; ++byte)
            data[y * 31 + x * 4 + byte] = static_cast<unsigned char>(
                float32_fixture::bits[(y * 7 + x) % float32_fixture::bits.size()] >> (byte * 8));
    auto frame = stream->receive(10ms);
    if (!frame) throw std::runtime_error(frame.error().message);
    CHECK(frame.value().descriptor().representation == b::float32 && !frame.value().descriptor().timestamp.valid);
    CHECK(frame.value().descriptor().row_stride_bytes == 31 && frame.value().bytes().size() == 90 && source->releases == 1);
    CHECK(std::memcmp(frame.value().bytes().data(), data, 90) == 0);
    std::memset(data, 0, 93);
    CHECK(float32_fixture::load(frame.value().bytes().data() + 4) == 0x80000000u);
    stream->stop();
    frame.value() = b::FrameLease({}, {}, {});
    for (const auto wrong : {PvPixelMono32, static_cast<PvPixelType>(0x0120011c)}) {
        source->native_type = wrong;
        CHECK(stream->start(11));
        auto f = stream->receive(10ms);
        CHECK(!f && f.error().code == b::ErrorCode::unsupported);
        stream->stop();
    }
    CHECK(source->releases == 3);
}

void cancellation() {
    auto source = std::make_shared<Source>();
    source->timeout = true; source->notify = true;
    auto waiting = source->waiting.get_future();
    auto stream = p::make_stream(source);
    CHECK(stream->start(1));
    auto receiver = std::async(std::launch::async, [&] { return stream->receive(10s); });
    waiting.wait();
    auto begin = std::chrono::steady_clock::now();
    stream->request_stop();
    // Cancellation alone wakes the receive; stop must not mask a broken signal.
    auto result = receiver.get();
    CHECK(!result && result.error().code == b::ErrorCode::stopped);
    CHECK(std::chrono::steady_clock::now() - begin < 500ms);
    CHECK(source->stops == 0);
    stream->stop();
    CHECK(source->stops == 1);
    CHECK(stream->receive(-1ms).error().code == b::ErrorCode::invalid_argument);
    CHECK(stream->start(2));
    source->notify = false;
    auto blocked = std::async(std::launch::async, [&] { return stream->receive(10s); });
    auto observer = std::async(std::launch::async, [&] {
        for (int i = 0; i < 20; ++i) (void)stream->statistics();
    });
    stream->stop(); // stop itself, without an earlier explicit request_stop
    auto stopped = blocked.get();
    observer.get();
    CHECK(!stopped && stopped.error().code == b::ErrorCode::stopped);
}
void budgets_and_native_errors() {
    for (auto bytes : {std::size_t{0}, std::size_t{127}, std::size_t{64 * 1024 * 1024 + 1}}) {
        auto source = std::make_shared<Source>();
        source->payload_override = bytes;
        auto stream = p::make_stream(source);
        CHECK(!stream->start(1));
        CHECK(source->stops == 1);
    }
    for (auto code : {PvResult::Code::NO_LICENSE, PvResult::Code::NOT_CONNECTED}) {
        auto source = std::make_shared<Source>();
        source->operation_override = code;
        auto stream = p::make_stream(source);
        CHECK(stream->start(1));
        auto frame = stream->receive(10ms);
        CHECK(!frame);
        CHECK(frame.error().code == (code == PvResult::Code::NO_LICENSE
            ? b::ErrorCode::unsupported : b::ErrorCode::disconnected));
        CHECK(source->releases == 1);
        stream->stop();
        CHECK(!stream->start(2));
    }
}
void licensing() {
    const p::LicenseStatus unlicensed{false, "Unlicensed. Watermark, limited use"};
    p::Options options;
    CHECK(!options.allow_watermarked_evaluation);
    std::string diagnostics;
    options.diagnostic = [&](std::string_view text) { diagnostics += std::string(text) + '\n'; };
    unsigned connects = 0;
    const auto permitted = [&]() -> b::Status { ++connects; return {}; };
    auto rejected = p::connect_with_license(unlicensed, options, permitted);
    CHECK(!rejected && rejected.error().code == b::ErrorCode::unsupported);
    CHECK(connects == 0);
    CHECK(rejected.error().message == "eBUS SDK license rejected: " + unlicensed.message);
    options.allow_watermarked_evaluation = true;
    CHECK(p::connect_with_license(unlicensed, options, permitted));
    CHECK(connects == 1);
    CHECK(!unlicensed.valid && unlicensed.message == "Unlicensed. Watermark, limited use");
    CHECK(diagnostics.find("valid=false") != std::string::npos);
    CHECK(diagnostics.find("UNLICENSED / WATERMARKED") != std::string::npos);
    CHECK(diagnostics.find("NOT PRODUCTION QUALIFIED") != std::string::npos);
    const auto denial = p::native_error(PvResult(PvResult::Code::NO_LICENSE), "exclusive Connect");
    auto denied = p::connect_with_license(unlicensed, options, [&]() -> b::Status {
        ++connects;
        return denial;
    });
    CHECK(connects == 2); // exactly one attempt, no retry/fallback on denial
    CHECK(!denied && denied.error().code == denial.code && denied.error().message == denial.message);
    CHECK(diagnostics.find(denial.message) != std::string::npos);
    options.allow_watermarked_evaluation = false;
    CHECK(p::connect_with_license({true, "valid"}, options, permitted));
    CHECK(connects == 3);
}
int main() {
    try {
        unsigned diagnostics = 0;
        auto backend = p::make_backend(p::Options{false, [&](std::string_view) { ++diagnostics; }});
        CHECK(backend->id() == "pleora");
        CHECK(diagnostics == 0);
        // These are not native discovery keys; reject before discovery/connect.
        for (const auto* alias : {"", "192.168.24.101", "mac:00:11:22:33:44:55", "00:11:22:AA:BB:CC"}) {
            const auto refused = backend->open(alias);
            CHECK(!refused && refused.error().code == b::ErrorCode::invalid_argument);
        }
        CHECK(diagnostics == 0);
        PvGenParameterArray parameters;
        p::Features features(parameters);
        CHECK(features.implemented("missing") && !features.implemented("missing").value());
        CHECK(!features.read_integer("missing"));
        CHECK(!features.write_float("missing", 1));
        CHECK(p::native_error(PvResult(PvResult::Code::NO_LICENSE), "test").code == b::ErrorCode::unsupported);
        CHECK(p::native_error(PvResult(PvResult::Code::NOT_CONNECTED), "test").code == b::ErrorCode::disconnected);
        licensing(); leases(); failures(); mono16_words(); float32_words(); cancellation(); budgets_and_native_errors();
        std::cout << "Pleora controlled-source contracts passed (not camera qualification)\n";
    } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
