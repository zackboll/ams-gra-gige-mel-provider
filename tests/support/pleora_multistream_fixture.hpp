#pragma once

// TEST ONLY: lifecycle operations are recorded, pixels are real SDK buffers.
#include "backends/pleora/pleora_device.hpp"
#include "native_image_test_profile.hpp"
#include "recording_features.hpp"
#include <condition_variable>
#include <cstring>
#include <stdexcept>
#include <thread>

namespace pleora_multistream_fixture {
namespace b = gige_mel::backend;
namespace p = b::pleora;
namespace wire = aravis_multistream_wire;
namespace rf = recording_features_fixture;
using namespace std::chrono_literals;
inline constexpr std::array mixed{wire::Image{}, wire::Image{9, 5, wire::mono16, 90, 0}};
inline constexpr std::array identical{wire::Image{}, wire::Image{}};
inline constexpr std::array both{b::StreamId{0}, b::StreamId{1}};
inline constexpr std::array first{both[0]}, second{both[1]};

struct Recording {
    enum class Traffic { normal, timeout, incomplete, wrong, release_error, terminal };
    std::array<wire::Image, 2> images{mixed};
    p::NativeSequencing sequencing{true, true};
    std::array<p::Destination, 2> destinations{{{0x7f00000a, 0}, {0x7f00000b, 0}}};
    std::uint32_t count{2};
    std::int64_t selector{}, locked{};
    bool padded{false};
    std::atomic<bool> lost{false};
    std::array<std::atomic<Traffic>, 2> traffic{};
    std::array<std::atomic<unsigned>, 2> releases{};
    std::array<std::atomic<std::uint64_t>, 2> frames{100, 10000};
    std::vector<std::string> history;
    std::string fail, also_fail;
    std::mutex mutex;
    std::condition_variable changed;
    unsigned entered{}, borrowed{};
    bool rendezvous{}, hold_release{}, allow_release{};
    b::Status record(std::string step) {
        history.push_back(step); // device lock only; never on receive threads
        if (step == fail || step == also_fail) return b::Error{b::ErrorCode::io_error, "controlled " + step};
        return {};
    }
};

class Receiver final : public p::NativeReceiver {
public:
    explicit Receiver(Recording& r) : r_(r) {}
    b::Result<p::Destination> open(std::uint32_t channel, bool) override {
        ch_ = channel;
        if (auto s = r_.record(name("open")); !s) return s.error();
        return p::Destination{0x7f000001, static_cast<std::uint16_t>(5560 + channel)};
    }
    b::Status prepare(std::size_t bytes, bool) override {
        if (auto s = r_.record(name("pipeline")); !s) return s;
        const auto& image = r_.images[ch_];
        const std::uint16_t padding = r_.padded ? 4u : 0u;
        for (auto& buffer : pool_) {
            auto status = buffer.GetImage()->Alloc(image.width, image.height, static_cast<PvPixelType>(image.format), padding);
            if (!status.IsOK() || buffer.GetSize() > bytes) return b::Error{b::ErrorCode::io_error, "controlled PvBuffer allocation"};
        }
        return {};
    }
    b::Result<p::NativeBuffer> next(std::uint32_t ms) override {
        const auto traffic = r_.traffic[ch_].load();
        {
            std::unique_lock lock(r_.mutex);
            if (r_.rendezvous) {
                ++r_.entered;
                r_.changed.notify_all();
                if (!r_.changed.wait_for(lock, 1s, [&] { return r_.entered >= 2; }))
                    return b::Error{b::ErrorCode::io_error, "independent receives did not overlap"};
            }
        }
        if (traffic == Recording::Traffic::timeout) {
            std::this_thread::sleep_for(std::chrono::milliseconds(ms));
            return b::Error{b::ErrorCode::timeout, "controlled receive timeout"};
        }
        if (traffic == Recording::Traffic::terminal)
            return b::Error{b::ErrorCode::io_error, "controlled local retrieval failure"};
        std::this_thread::sleep_for(1ms);
        if (outstanding_) throw std::logic_error("controlled native buffer already borrowed");
        auto& buffer = pool_[slot_++ % pool_.size()];
        const auto id = ++r_.frames[ch_];
        (void)buffer.SetBlockID(id);
        auto* image = buffer.GetImage();
        const auto& description = r_.images[ch_];
        const std::size_t word = description.format == wire::float32 ? 4u : 2u;
        const auto type = traffic == Recording::Traffic::wrong ?
            (word == 4 ? PvPixelMono32 : PvPixelMono12) : static_cast<PvPixelType>(description.format);
        if (image->GetPixelType() != type) {
            auto s = image->Alloc(description.width, description.height, type, r_.padded ? 4u : 0u);
            if (!s.IsOK()) return b::Error{b::ErrorCode::io_error, "controlled wrong-format allocation"};
        }
        const auto stride = description.width * word + image->GetPaddingX();
        std::memset(image->GetDataPointer(), 0xa5, image->GetImageSize());
        for (std::size_t y = 0; y < description.height; ++y) for (std::size_t x = 0; x < description.width; ++x) {
            const auto value = wire::sample(ch_, id, y * description.width + x, description.format);
            for (std::size_t byte = 0; byte < word; ++byte)
                image->GetDataPointer()[y * stride + x * word + byte] = static_cast<std::uint8_t>(value >> (8 * byte));
        }
        outstanding_ = &buffer;
        {
            std::lock_guard lock(r_.mutex);
            ++r_.borrowed;
            r_.changed.notify_all();
        }
        return p::NativeBuffer{&buffer, PvResult(traffic == Recording::Traffic::incomplete ?
            PvResult::Code::MISSING_PACKETS : PvResult::Code::OK)};
    }
    b::Status release(PvBuffer* buffer) override {
        if (outstanding_ != buffer) throw std::logic_error("wrong original pipeline or duplicate return");
        {
            std::unique_lock lock(r_.mutex);
            if (r_.hold_release && !r_.changed.wait_for(lock, 1s, [&] { return r_.allow_release; }))
                return b::Error{b::ErrorCode::io_error, "controlled release wait expired"};
        }
        outstanding_ = nullptr;
        ++r_.releases[ch_];
        if (r_.traffic[ch_].load() == Recording::Traffic::release_error)
            return b::Error{b::ErrorCode::io_error, "controlled release failure"};
        return {};
    }
    b::Status retire() override {
        if (outstanding_) throw std::logic_error("retired a borrowed native buffer");
        return r_.record(name("retire"));
    }
private:
    std::string name(std::string_view operation) const { return std::string(operation) + std::to_string(ch_); }
    Recording& r_;
    std::uint32_t ch_{};
    std::size_t slot_{};
    std::array<PvBuffer, p::native_slots> pool_;
    PvBuffer* outstanding_{};
};

class Native final : public p::NativeDevice {
public:
    explicit Native(std::shared_ptr<Recording> r) : r_(std::move(r)) {
        features_.nodes["DeviceVendorName"] = rf::text_node("ProjectFixture");
        features_.nodes["DeviceModelName"] = rf::text_node("TwoGvsp");
        features_.nodes["AcquisitionMode"] = rf::text_node("Continuous");
        features_.nodes["ExposureTime"] = rf::float_node(1000, 1000, 1000, "us");
        features_.nodes["AcquisitionFrameRate"] = rf::float_node(50, 50, 50, "Hz");
    }
    b::device_features::IDeviceFeatures& features() override {
        const auto& i = r_->images.at(static_cast<std::size_t>(r_->selector));
        for (const auto& [name, value] : std::array<std::pair<const char*, std::int64_t>, 6>{{
            {"Width", i.width}, {"Height", i.height}, {"OffsetX", 0}, {"OffsetY", 0},
            {"PayloadSize", i.payload}, {"TLParamsLocked", r_->locked}}})
            features_.nodes[name] = rf::integer_node(value, value, value);
        auto pixel = rf::text_node(i.format == wire::float32 ? "Mono32f" : "Mono16");
        pixel.integer.value = i.format;
        features_.nodes["PixelFormat"] = std::move(pixel);
        features_.nodes["DeviceStreamChannelEndianness"] = rf::text_node(i.endian ? "BigEndian" : "LittleEndian");
        return features_;
    }
    bool lost() const noexcept override { return r_->lost.load(); }
    bool connected() const override { return !lost(); }
    b::Status close() override { return r_->record("close"); }
    p::NativeSequencing sequencing() const noexcept override { return r_->sequencing; }
    b::Result<std::uint32_t> channel_count() override { return r_->count; }
    b::Result<std::int64_t> selector() override { return r_->selector; }
    b::Status select(std::int64_t channel) override {
        if (auto s = r_->record("select" + std::to_string(channel)); !s) return s;
        r_->selector = channel;
        return {};
    }
    b::Result<p::Destination> destination(std::uint32_t channel) override { return r_->destinations.at(channel); }
    b::Status destination(std::uint32_t channel, p::Destination d) override {
        if (auto s = r_->record(std::string(d.port ? "set" : "restore") + std::to_string(channel)); !s) return s;
        if (r_->fail != "ignore" + std::to_string(channel) || !d.port) r_->destinations.at(channel) = d;
        return {};
    }
    b::Status streaming(bool enable) override {
        r_->locked = enable ? 1 : 0; // failure may occur after effect
        return r_->record(enable ? "enable" : "disable");
    }
    b::Status acquisition(bool start) override { return r_->record(start ? "Start" : "Stop"); }
    std::unique_ptr<p::NativeReceiver> receiver() override { return std::make_unique<Receiver>(*r_); }
    b::Status prepare_host(p::HostPool& pool, const p::RunConfiguration& run,
                           const std::shared_ptr<std::atomic<std::size_t>>& charge) override {
        if (auto s = r_->record("host" + std::to_string(run.source.value)); !s) return s;
        return pool.prepare(run, charge);
    }
    b::device_registers::Status registers(
        const std::function<b::device_registers::Status(b::device_registers::IDeviceRegisters&)>&,
        const b::profiles::ConnectionCheck&) override { return b::Error{b::ErrorCode::unsupported, "fixture register seam"}; }
private:
    std::shared_ptr<Recording> r_;
    rf::RecordingFeatures features_;
};

inline b::Result<std::shared_ptr<b::ICameraDevice>> open(const std::shared_ptr<Recording>& r,
    std::shared_ptr<const b::profiles::ICameraProfile> profile = {}) {
    if (!profile) profile = std::make_shared<native_image_test_profile::Profile>(r->images, true);
    return p::admit_device(std::make_unique<Native>(r), std::move(profile));
}
class Backend final : public b::ICameraBackend {
public:
    Backend(std::shared_ptr<Recording> r, std::shared_ptr<const b::profiles::ICameraProfile> profile)
        : r_(std::move(r)), profile_(std::move(profile)) {}
    std::string_view id() const noexcept override { return "pleora-controlled-multistream"; }
    b::Result<std::vector<b::DeviceInfo>> enumerate() override { return std::vector<b::DeviceInfo>{}; }
    b::Result<std::shared_ptr<b::ICameraDevice>> open(std::string_view) override {
        return pleora_multistream_fixture::open(r_, profile_);
    }
private:
    std::shared_ptr<Recording> r_;
    std::shared_ptr<const b::profiles::ICameraProfile> profile_;
};
} // namespace pleora_multistream_fixture