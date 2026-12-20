// TEST-ONLY matched-C++ profile module (GIGE-MEL-DEPLOY-003). It packages the
// existing controlled wire-fixture policy (native_image_test_profile.hpp) for
// file-driven deployment selection. Never installed; not a detector profile.
//   CONTROLLED_VARIANT 0: controlled_two_gvsp_v1 on the AuxGvsp fixture:
//     stream 0 multipart Float32 product 100 + Mono16 product 300,
//     stream 1 Float32 product 200.
//   CONTROLLED_VARIANT 1: controlled_mono16_gvsp_v1 on the TwoGvsp fixture:
//     integer-only Mono16 products 100 and 200.
#include <gige_mel/profile/profile_module.hpp>
#include "native_image_test_profile.hpp" // tests/support

#include <cstdio>
#include <cstdlib>

namespace b = gige_mel::backend;
namespace p = b::profiles;
namespace m = p::module;
namespace fixture = native_image_test_profile;
using namespace std::chrono_literals;

#if CONTROLLED_VARIANT == 0
#define CONTROLLED_PROFILE_ID "controlled_two_gvsp_v1"
#else
#define CONTROLLED_PROFILE_ID "controlled_mono16_gvsp_v1"
#endif

namespace {
// Test-only event log, tagged with this module's profile ID.
void deployment_event(const char* event) noexcept {
    if (const auto* path = std::getenv("GIGE_MEL_TEST_DEPLOYMENT_LOG")) {
        if (auto* file = std::fopen(path, "a")) {
            std::fputs(CONTROLLED_PROFILE_ID ":", file);
            std::fputs(event, file);
            std::fclose(file);
        }
    }
}

// Observation of ELF load/unload only; never used to manage lifetime.
struct LoadObserver {
    LoadObserver() { deployment_event("load\n"); }
    ~LoadObserver() { deployment_event("unload\n"); }
} observer;

#if CONTROLLED_VARIANT == 0
const p::ICameraProfile* make() { return new fixture::Profile(fixture::auxiliary_plan(), "AuxGvsp", CONTROLLED_PROFILE_ID); }
#else
const p::ICameraProfile* make() {
    // Same declaration the in-process contract derives from two Mono16 images.
    p::NativeImagePlan plan;
    plan.select_while_acquiring = plan.retire_while_acquiring = plan.join_while_acquiring = true;
    for (std::uint32_t i = 0; i < 2; ++i) {
        b::CameraConfiguration c;
        c.width = 9; c.height = 5; c.exposure = 1ms; c.frame_rate_hz = 50;
        plan.transports.push_back({i, {i}, {{{{100u + i * 100u}, {i}, b::mono16, c, {}, {}}}}, 90});
    }
    return new fixture::Profile(std::move(plan), "TwoGvsp", CONTROLLED_PROFILE_ID);
}
#endif

std::int32_t create(const p::ICameraProfile** out, char* error, std::uint32_t capacity) noexcept {
    deployment_event("create\n");
    return m::guarded_create(out, error, capacity, make);
}
void destroy(const p::ICameraProfile* profile) noexcept {
    delete profile;
    deployment_event("destroy\n");
}
const m::Descriptor descriptor{m::api_version, sizeof(m::Descriptor), m::interface_version, m::aravis,
    GIGE_MEL_PROFILE_BUILD_ID, CONTROLLED_PROFILE_ID, "gige-mel controlled test fixture", "1", create, destroy};
} // namespace

extern "C" __attribute__((visibility("default")))
const m::Descriptor* gige_mel_camera_profile_module_v1() noexcept { return &descriptor; }
