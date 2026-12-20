#include <gige_mel/profile/mono_free_running_device.hpp>
#include <gige_mel/profile/mono_free_running_profile.hpp>
#include <gige_mel/profile/profile_module.hpp>

namespace b = gige_mel::backend;
namespace p = b::profiles;
namespace mono = p::mono_free_running;
namespace m = p::module;
namespace {
constexpr char profile_id[] = "demo_mono_profile_v1";
constexpr std::uint32_t rate_limit = 25;

class DemoState final : public p::MonoFreeRunningProfileState {
public:
    using MonoFreeRunningProfileState::MonoFreeRunningProfileState;

    b::Result<b::CameraConfiguration> apply(b::device_features::IDeviceFeatures& features,
        const b::CameraConfiguration& request, const p::ConnectionCheck& check,
        const p::BeforeWrite& before) const override {
        if (request.frame_rate_hz > rate_limit)
            return b::Error{b::ErrorCode::unsupported, "Demo profile permits at most 25 Hz"};
        return MonoFreeRunningProfileState::apply(features, request, check, before);
    }
};

class DemoProfile final : public p::ICameraProfile {
public:
    std::string_view id() const noexcept override { return profile_id; }

    b::Result<std::shared_ptr<const p::ICameraProfileState>> open(b::device_features::IDeviceFeatures& features) const override {
        // A software fixture identity, not an approved physical camera.
        auto model = features.read_string_or_enum("DeviceModelName");
        if (!model) return model.error();
        if (model.value() != "InstalledProfileDemo")
            return b::Error{b::ErrorCode::unsupported, "Expected the InstalledProfileDemo model"};
        auto native = mono::read_snapshot(features);
        if (!native) return native.error();
        auto caps = mono::capabilities_from(native.value());
        if (!caps) return caps.error();
        auto& policy = caps.value();
        policy.maximum_frame_rate_hz = std::min(policy.maximum_frame_rate_hz, rate_limit);
        if (policy.minimum_frame_rate_hz > policy.maximum_frame_rate_hz)
            return b::Error{b::ErrorCode::unsupported, "No native rates within demo policy"};
        // Do not narrow the native snapshot: truthful readback must survive
        // an out-of-policy current rate so that an explicit apply can recover.
        return std::shared_ptr<const p::ICameraProfileState>(
            std::make_shared<DemoState>(std::move(native).value(), std::move(policy)));
    }
};

std::int32_t create(const p::ICameraProfile** out, char* error, std::uint32_t capacity) noexcept {
    return m::guarded_create(out, error, capacity, [] { return new DemoProfile; });
}
void destroy(const p::ICameraProfile* profile) noexcept { delete profile; }

constexpr auto descriptor = [] {
    m::Descriptor result{m::api_version, sizeof(m::Descriptor), m::interface_version,
        m::aravis, GIGE_MEL_PROFILE_BUILD_ID, {}, "gige-mel software demonstration", "1", create, destroy};
    std::ranges::copy(profile_id, result.profile_id);
    return result;
}();
}

extern "C" const m::Descriptor* gige_mel_camera_profile_module_v1() noexcept { return &descriptor; }