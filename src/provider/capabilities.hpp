#pragma once

#include "runtime.hpp"

namespace gige_mel {
namespace [[gnu::visibility("hidden")]] provider_detail {

std::optional<backend::ImageLayout> mel_image_layout(backend::PixelRepresentation p,
                                                     const backend::CameraConfiguration& c);

/// Check supported packed output layout, ROI containment in sensor pixels and
/// MEL byte-count representability. Not a validation of all backend controls.
bool valid_layout(const backend::CameraConfiguration& c, const backend::CameraCapabilities& caps);
bool valid_product_layout(const backend::ImageProductDescriptor& product);
mel::UCI_ID image_identity(const Runtime& runtime, backend::ImageProductId product);
/** @brief Build a value snapshot from retained state under state_mutex, not device I/O.
 * @param runtime Initialized session; caller must not hold state_mutex.
 * @param type Advertised channel family.
 * @param id Copied channel identity.
 * @param config Optional borrowed attachment configuration for platform/location.
 * @param product Admitted product descriptor for Image, null for other channels.
 * @return Geometry (logical bit depth, row pitch and sizes in bytes) where
 * applicable, and only the supported metadata families. Stack uses the declared
 * product. Does not assert actual configuration validity or device readiness.
 * @throws std::overflow_error If an Image/C2 layout cannot be represented.
 */
ir::ChannelCapability capability(const Runtime& runtime, ir::ChannelType type,
                                 const mel::UCI_ID& id, const ir::Config* config = nullptr,
                                 const backend::ImageProductDescriptor* product = nullptr);

} // namespace provider_detail
} // namespace gige_mel
