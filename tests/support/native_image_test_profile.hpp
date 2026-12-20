#pragma once

// Shared camera semantics. No SDK selectors or native handles here.
#include <gige_mel/profile/mono_free_running.hpp>
#include <gige_mel/profile/image_field_of_view.hpp>
#include <gige_mel/profile/image_timing.hpp>
#include "../../examples/profile_module/virtual_optics_model.hpp"
#include "../../examples/profile_module/fixture_timing_policy.hpp"
#include "aravis_multistream_wire.hpp"
#include <atomic>

namespace native_image_test_profile {
namespace b = gige_mel::backend;
namespace p = b::profiles;
namespace wire = aravis_multistream_wire;
using namespace std::chrono_literals;

class State : public p::ICameraProfileState {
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
        const auto& c = entry.components.front().image.configuration;
        const auto r = entry.components.front().image.representation;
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
        // Fixed profiles verify the declared timing. A timing profile's timing
        // is verified by the adapter against its last authoritative readback.
        if (!timing_scoped_) {
            if (exposure.value().value != std::chrono::duration<double, std::micro>(c.exposure).count()) return mismatch("ExposureTime");
            if (rate.value().value != c.frame_rate_hz) return mismatch("AcquisitionFrameRate");
        }
        return {};
    }
protected:
    bool timing_scoped_{false};
private:
    static b::Error unsupported() { return {b::ErrorCode::unsupported, "Use fixed native products"}; }
    static b::Error mismatch(std::string_view feature) {
        return {b::ErrorCode::unsupported, "Controlled profile evidence mismatch: " + std::string(feature)};
    }
    const p::NativeImagePlan plan_;
};

class OpticsState final : public State, public p::IProfileProductImageFieldOfView {
public:
    OpticsState(p::NativeImagePlan plan, std::shared_ptr<std::atomic<unsigned>> calls)
        : State(std::move(plan)), calls_(std::move(calls)) {}
    b::Result<std::optional<b::ImageFieldOfView>> product_image_field_of_view(
        b::ImageProductId product, const b::CameraConfiguration& c) const override {
        ++*calls_;
        return models_.resolve(product, c);
    }
private:
    const std::shared_ptr<std::atomic<unsigned>> calls_;
    const virtual_optics_model::Products models_;
};

// MSTREAM-007: controlled fixture with one device-wide rate and exposure.
// TEST POLICY, not a detector statement: the wire fixture implements exactly
// two unselected registers.
class TimingState final : public State, public p::IProfileImageTiming {
public:
    explicit TimingState(p::NativeImagePlan plan) : State(plan), policy_(products(plan), "AcquisitionFrameRate", "ExposureTime") {
        timing_scoped_ = true;
    }
    const b::ImageTimingSupport& image_timing_support() const noexcept override { return policy_.support(); }
    b::Result<b::ImageTimingSnapshot> read_image_timing(p::ImageTimingAccess& a) const override { return policy_.read(a); }
    b::Status apply_image_timing(p::ImageTimingAccess& a, const b::ImageTimingSnapshot& d) const override {
        return policy_.apply(a, d);
    }
private:
    static std::vector<b::ImageProductId> products(const p::NativeImagePlan& plan) {
        std::vector<b::ImageProductId> ids;
        for (const auto& t : plan.transports) for (const auto& c : t.components) ids.push_back(c.image.id);
        return ids;
    }
    const fixture_timing_policy::DeviceWideTiming policy_;
};

class Profile final : public p::ICameraProfile {
public:
    explicit Profile(p::NativeImagePlan plan, std::string_view model = "TwoGvsp",
                     std::string_view id = "controlled_two_gvsp_v1", std::shared_ptr<std::atomic<unsigned>> optics = {},
                     bool timing = false)
        : plan_(std::move(plan)), model_(model), id_(id), optics_(std::move(optics)), timing_(timing) {}
    Profile(const std::array<wire::Image, 2>& images, bool live_join, bool invalid = false,
            std::shared_ptr<std::atomic<unsigned>> optics = {}) : optics_(std::move(optics)) {
        plan_.select_while_acquiring = plan_.retire_while_acquiring = true;
        plan_.join_while_acquiring = live_join;
        for (unsigned i = 0; i < images.size(); ++i) {
            const auto& g = images[i];
            b::CameraConfiguration c;
            c.width = g.width; c.height = g.height; c.exposure = 1ms; c.frame_rate_hz = 50;
            plan_.transports.push_back({i, {i}, {{{{invalid ? 100u : 100u + i * 100u}, {i},
                g.format == wire::float32 ? b::float32 : b::mono16, c, {}, {}}}}, g.payload});
        }
    }
    std::string_view id() const noexcept override { return id_; }
    b::Result<std::shared_ptr<const p::ICameraProfileState>> open(b::device_features::IDeviceFeatures& f) const override {
        for (const auto& [feature, expected] : std::array<std::pair<std::string_view, std::string_view>, 2>{{
                 {"DeviceVendorName", "ProjectFixture"}, {"DeviceModelName", model_}}}) {
            auto got = f.read_string_or_enum(feature);
            if (!got) return got.error();
            if (got.value() != expected) return b::Error{b::ErrorCode::unsupported, "Not the controlled camera model"};
        }
        if (optics_) return std::shared_ptr<const p::ICameraProfileState>(std::make_shared<OpticsState>(plan_, optics_));
        if (timing_) return std::shared_ptr<const p::ICameraProfileState>(std::make_shared<TimingState>(plan_));
        return std::shared_ptr<const p::ICameraProfileState>(std::make_shared<State>(plan_));
    }
private:
    p::NativeImagePlan plan_;
    const std::string model_{"TwoGvsp"};
    const std::string id_{"controlled_two_gvsp_v1"};
    const std::shared_ptr<std::atomic<unsigned>> optics_;
    const bool timing_{false};
};

inline p::NativeImagePlan auxiliary_plan(bool join = true) {
    using enum p::ComponentIdentityKind;
    const b::CameraConfiguration primary{13, 3, 0, 0, 50, 1ms};
    const b::CameraConfiguration auxiliary{5, 2, 0, 0, 50, 1ms};
    return {{
        {0, {0}, {{{{100}, {0}, b::float32, primary, 56, 164}, {data_purpose, wire::primary_purpose}, 0, 168},
                   {{{300}, {0}, b::mono16, auxiliary, 14, 24}, {data_purpose, wire::auxiliary_purpose}, 168, 28}},
         196, p::NativePayload::multipart, 196},
        {1, {1}, {{{{200}, {1}, b::float32, primary, {}, {}}}}, 156}}, true, join, true};
}

inline p::NativeImagePlan stopped_only_auxiliary_plan() {
    auto plan = auxiliary_plan(false);
    plan.select_while_acquiring = plan.retire_while_acquiring = false;
    return plan;
}

} // namespace native_image_test_profile
