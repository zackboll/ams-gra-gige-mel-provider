#pragma once

// Internal, uninstalled matched-C++ companion (GIGE-MEL-MSTREAM-007). Part of
// the profile build-identity closure; not a stable binary ABI.
#include "camera_profile.hpp"

namespace gige_mel::backend::profiles {

/// @brief Borrowed native access for one serialized timing transaction.
/// The adapter supplies it under its device operation lock and only for the
/// call. `select_transport` runs an operation with the transport's native
/// selection established and verifies restoration afterwards; it is empty when
/// the adapter offers no selection. Do not retain any member.
struct ImageTimingAccess {
    device_features::IDeviceFeatures& device;
    std::function<Status(StreamId, const std::function<Status(device_features::IDeviceFeatures&)>&)> select_transport;
    ConnectionCheck check;
    BeforeWrite before_write;
};

/// @brief Optional profile policy for stopped-state multi-image timing.
/// The profile, not the provider, owns native feature names, units, sharing,
/// selection scope, access and ordering. Absence preserves fixed timing.
class IProfileImageTiming {
public:
    virtual ~IProfileImageTiming() = default;

    /// Immutable, I/O-free declaration, one entry per admitted product.
    virtual const ImageTimingSupport& image_timing_support() const noexcept = 0;

    /// Fresh, complete, read-only native readback keyed by product. Convert
    /// units with checked helpers; never report a requested value.
    virtual Result<ImageTimingSnapshot> read_image_timing(ImageTimingAccess& access) const = 0;

    /// Validate the complete request against fresh native bounds, access and
    /// declared relationships before the first write, then perform ordered,
    /// guarded writes. Recheck dependent bounds before each setter. No
    /// rollback, no unrelated mode changes, no acquisition commands. Success is
    /// not readback: the caller reads back after any attempt.
    virtual Status apply_image_timing(ImageTimingAccess& access, const ImageTimingSnapshot& desired) const = 0;
};

/// Borrow the companion from a live state, or return null if absent.
inline const IProfileImageTiming* image_timing_handler(const ICameraProfileState& state) noexcept {
    return dynamic_cast<const IProfileImageTiming*>(&state);
}

} // namespace gige_mel::backend::profiles