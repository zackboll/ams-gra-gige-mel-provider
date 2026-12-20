#pragma once

#include "profiles/native_frame_policy.hpp"
#include "acquisition_policy.hpp"
#include "aravis_backend.hpp"

namespace gige_mel::backend::aravis {

inline constexpr std::size_t selected_probe_max_components =
    maximum_image_transports * time_probe_max_frames * profiles::max_native_image_components;
inline constexpr std::size_t selected_probe_max_report_bytes = 2 * 1024 * 1024;
inline constexpr std::size_t selected_probe_max_identity_bytes = 256;

struct SelectedTimeProbeRequest {
    std::string_view device_id;
    std::span<const StreamId> transports;
    std::uint32_t payloads_per_transport;
    std::chrono::milliseconds receive_deadline{time_probe_max_deadline};
    std::uint64_t configuration_generation{1};
    std::string_view provider_source_revision{}; // optional manifest identity from the composing caller
};

struct SelectedTimingContext {
    TimingContext timing;
    std::string profile_id;
    bool frequency_read_failed{};
    std::vector<std::string_view> unavailable_identity_fields; // static allowlist only
};

struct SelectedTimeProbeOutcome {
    std::size_t output_bytes{};
    std::optional<Error> error;
    std::optional<Error> cleanup_error;
    [[nodiscard]] bool ok() const noexcept { return output_bytes && !error && !cleanup_error; }
};

// Internal active acquisition. The supplied backend binds the exact profile;
// no fallback, extra device/receiver, or passive-metadata claim. Controlled
// fixture use only without separate explicit hardware authorization.
SelectedTimeProbeOutcome observe_selected_timing(ICameraBackend& backend, const SelectedTimeProbeRequest& request,
                                                 const std::string& output_path);
SelectedTimeProbeOutcome observe_selected_timing_with_faults_for_testing(ICameraBackend& backend,
    const SelectedTimeProbeRequest& request, const std::string& output_path, const TimeProbeTestFaults& faults);

namespace detail {
Result<SelectedTimingContext> read_selected_timing_context(ICameraDevice& device);
// Aravis uses its close coordinator, without retrying an uncertain command
// left by failed setup. Must also retire adapters rejected during validation.
Status close_timing_session(ICameraDevice& device);
} // namespace detail
} // namespace gige_mel::backend::aravis