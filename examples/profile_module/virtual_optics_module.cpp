#include <gige_mel/profile/profile_module.hpp>
#include <gige_mel/profile/image_field_of_view.hpp>
#include <gige_mel/profile/mono_free_running_device.hpp>
#include <gige_mel/profile/mono_free_running_profile.hpp>
#include "virtual_optics_model.hpp"
#if VIRTUAL_OPTICS_WITH_NAVIGATION
#include "navigation_record_policy.hpp"
#endif
#if VIRTUAL_OPTICS_WITH_TIMING
#include "fixture_timing_policy.hpp"
#endif

#include <atomic>
#include <cstdio>
#include <cstdlib>

namespace b = gige_mel::backend;
namespace p = b::profiles;
namespace m = p::module;
namespace mono = p::mono_free_running;
namespace {

using VirtualOptics = virtual_optics_model::Lens;
using virtual_optics_model::fixture;

std::atomic<unsigned> live_profiles{}, live_states{};
// Observes actual unload, not ownership. This environment variable is solely
// the existing test unload probe; it never supplies or changes optical data.
struct UnloadObserver {
    ~UnloadObserver() {
        if (live_profiles || live_states) std::abort();
        if (const auto* path = std::getenv("GIGE_MEL_TEST_UNLOAD_LOG")) {
            if (auto* file = std::fopen(path, "a")) { std::fputs("unloaded\n", file); std::fclose(file); }
        }
    }
} observer;

/// @brief Inherit configuration and frame policy; add a pure ROI interpretation.
class State final : public p::MonoFreeRunningProfileState
#if VIRTUAL_OPTICS_WITH_LEGACY
    , public p::IProfileImageFieldOfView
#endif
#if VIRTUAL_OPTICS_WITH_PRODUCT
    , public p::IProfileProductImageFieldOfView
#endif
#if VIRTUAL_OPTICS_WITH_NAVIGATION
    , public p::IProfileNavigationHandler
#endif
#if VIRTUAL_OPTICS_WITH_TIMING
    , public p::IProfileImageTiming
#endif
{
public:
    /// Own the virtual deployment model alongside immutable native admission facts.
    State(mono::NativeSnapshot snapshot, b::CameraCapabilities caps, VirtualOptics optics)
        : MonoFreeRunningProfileState(std::move(snapshot), std::move(caps))
#if VIRTUAL_OPTICS_WITH_LEGACY
        , optics_(optics)
#endif
    { (void)optics; ++live_states; }
    ~State() override { --live_states; }

    /// Interpret a borrowed, complete actual configuration; retain no references.
    /// The closed-open pixel ROI must have positive extent and fit inside the
    /// fixture sensor. Subtract the angular directions at its two pixel edges.
#if VIRTUAL_OPTICS_WITH_LEGACY
    b::Result<b::ImageFieldOfView> image_field_of_view(const b::CameraConfiguration& c) const override {
        return virtual_optics_model::resolve(optics_, c);
    }
#endif
#if VIRTUAL_OPTICS_WITH_PRODUCT
    b::Result<std::optional<b::ImageFieldOfView>> product_image_field_of_view(
        b::ImageProductId product, const b::CameraConfiguration& c) const override {
        return products_.resolve(product, c);
    }
#endif
#if VIRTUAL_OPTICS_WITH_NAVIGATION
    /// Test-only composition with a fictional navigation record; no transport.
    b::Result<p::NavigationOperation> prepare_navigation(const b::NavigationReport& report) const override {
        if (report.state == b::NavigationSolutionState::aligning)
            return b::Error{b::ErrorCode::unsupported, "virtual fixture does not encode Aligning"};
        return p::NavigationOperation{std::string(navigation_record::format), report, navigation_record::encode(report)};
    }
#endif
#if VIRTUAL_OPTICS_WITH_TIMING
    /// Test-only device-wide timing over fictional products 100 and 200.
    const b::ImageTimingSupport& image_timing_support() const noexcept override { return timing_.support(); }
    b::Result<b::ImageTimingSnapshot> read_image_timing(p::ImageTimingAccess& a) const override { return timing_.read(a); }
    b::Status apply_image_timing(p::ImageTimingAccess& a, const b::ImageTimingSnapshot& d) const override {
        return timing_.apply(a, d);
    }
#endif
private:
#if VIRTUAL_OPTICS_WITH_TIMING
    const fixture_timing_policy::DeviceWideTiming timing_{{{100}, {200}}, "AcquisitionFrameRate", "ExposureTimeAbs"};
#endif
#if VIRTUAL_OPTICS_WITH_LEGACY
    const VirtualOptics optics_;
#endif
#if VIRTUAL_OPTICS_WITH_PRODUCT
    const virtual_optics_model::Products products_;
#endif
};

/// @brief SDK-free profile explicitly creating its derived state on admission.
class Profile final : public p::MonoFreeRunningProfile {
public:
    /// Construct with explicit immutable fixture deployment data; no I/O.
    explicit Profile(VirtualOptics optics) : optics_(optics) { ++live_profiles; }
    ~Profile() override { --live_profiles; }
    std::string_view id() const noexcept override { return VIRTUAL_OPTICS_PROFILE_ID; }

    /// Read native facts, require the fixture sensor bounds, and copy in the model.
    b::Result<std::shared_ptr<const p::ICameraProfileState>> open(b::device_features::IDeviceFeatures& features) const override {
        auto snapshot = mono::read_snapshot(features);
        if (!snapshot) return snapshot.error();
        auto caps = mono::capabilities_from(snapshot.value());
        if (!caps) return caps.error();
        if (caps.value().sensor_width != optics_.sensor_width || caps.value().sensor_height != optics_.sensor_height)
            return b::Error{b::ErrorCode::unsupported, "virtual optics requires the 384x256 fixture sensor"};
        return std::shared_ptr<const p::ICameraProfileState>(
            std::make_shared<State>(std::move(snapshot).value(), std::move(caps).value(), optics_));
    }
private:
    const VirtualOptics optics_;
};

std::int32_t create(const p::ICameraProfile** out, char* error, std::uint32_t capacity) noexcept {
    return m::guarded_create(out, error, capacity, [] { return new Profile(fixture); });
}
void destroy(const p::ICameraProfile* profile) noexcept { delete profile; }

// v1 requires a recognized SDK backend bit. The fixture selects this profile
// explicitly; the descriptor does not qualify optics or forwarding on an SDK.
const m::Descriptor descriptor{m::api_version, sizeof(m::Descriptor), m::interface_version,
    m::aravis | m::pleora, GIGE_MEL_PROFILE_BUILD_ID, VIRTUAL_OPTICS_PROFILE_ID, "gige-mel virtual fixture", "1", create, destroy};
} // namespace

extern "C" __attribute__((visibility("default")))
const m::Descriptor* gige_mel_camera_profile_module_v1() noexcept { return &descriptor; }