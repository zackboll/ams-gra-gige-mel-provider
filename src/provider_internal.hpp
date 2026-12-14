#pragma once

#include <gige_mel/provider.hpp>

#include <cmath>
#include <memory>
#include <string_view>

namespace gige_mel {

namespace [[gnu::visibility("hidden")]] provider_detail {
inline bool valid_provider_settings(const ProviderSettings& settings) noexcept {
    return !settings.instance.empty() && !settings.device_id.empty() &&
        settings.maximum_registered_buffers >= 1 && settings.maximum_registered_buffers <= 256 &&
        std::isfinite(settings.horizontal_radians_per_pixel) && settings.horizontal_radians_per_pixel > 0 &&
        std::isfinite(settings.vertical_radians_per_pixel) && settings.vertical_radians_per_pixel > 0 &&
        (settings.timestamp_domain == backend::ClockDomain::host_monotonic ||
         settings.timestamp_domain == backend::ClockDomain::device || settings.timestamp_domain == backend::ClockDomain::utc);
}
}

/** @brief Reuse the live Control or create an uninitialized wrapper for this session.
 * @param instance Exact instance name (borrowed for the call).
 * @param manager Shared manager handle from make_api_manager.
 * @return Shared wrapper, or empty on foreign manager, instance mismatch or
 * callback/sink reentry. Under operations, publish a weak link on creation.
 * No discovery or device open; allocation may throw.
 */
std::shared_ptr<ams::iface::irmel::Control> control_for(
    std::string_view instance, const std::shared_ptr<API_Manager>& manager);
/// Create an uninitialized wrapper carrying only the manager affinity token.
/// No Control or open device is needed. A foreign manager or mismatched instance
/// returns empty; allocation can throw. Does not allocate consumer pixel storage.
std::shared_ptr<ams::iface::irmel::Buffer> buffer_for(
    std::string_view instance, const std::shared_ptr<API_Manager>& manager);

} // namespace gige_mel
