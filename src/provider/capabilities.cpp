#include "capabilities.hpp"
#include <limits>

namespace gige_mel {
namespace [[gnu::visibility("hidden")]] provider_detail {

std::optional<backend::ImageLayout> mel_image_layout(backend::PixelRepresentation p,
                                                     const backend::CameraConfiguration& c) {
    if (p != backend::mono8 && p != backend::mono12 && p != backend::mono16 && p != backend::float32) return std::nullopt;
    const auto layout = backend::image_layout(p, c.width, c.height);
    if (!layout || layout->image_bytes > std::numeric_limits<std::uint32_t>::max()) return std::nullopt;
    return layout;
}

bool valid_layout(const backend::CameraConfiguration& c, const backend::CameraCapabilities& caps) {
    const auto layout = mel_image_layout(caps.representation, c);
    return layout && c.width <= caps.sensor_width && c.height <= caps.sensor_height &&
        c.offset_x <= caps.sensor_width - c.width && c.offset_y <= caps.sensor_height - c.height;
}

bool valid_product_layout(const backend::ImageProductDescriptor& product) {
    const auto& c = product.configuration;
    const auto layout = mel_image_layout(product.representation, c);
    constexpr auto max = std::numeric_limits<std::uint32_t>::max();
    return layout && c.offset_x <= max - c.width &&
        c.offset_y <= max - c.height && c.frame_rate_hz > 0 && c.exposure.count() > 0;
}

mel::UCI_ID image_identity(const Runtime& runtime, backend::ImageProductId product) {
    std::array<std::uint8_t, mel::UUID_SIZE> uuid{};
    if (runtime.legacy_image) {
        uuid.back() = 1;
        return {uuid, runtime.settings.instance + "/image"};
    }
    // Separate UUID namespace from all reserved singleton channel identities.
    uuid.front() = 0x49;
    for (std::size_t i = 0; i < 4; ++i)
        uuid[uuid.size() - 1 - i] = static_cast<std::uint8_t>(product.value >> (8 * i));
    return {uuid, runtime.settings.instance + "/image/" + std::to_string(product.value)};
}

ir::ChannelCapability capability(const Runtime& runtime, ir::ChannelType type,
                                 const mel::UCI_ID& id, const ir::Config* config,
                                 const backend::ImageProductDescriptor* product) {
    std::lock_guard lock(runtime.state_mutex);
    ir::ChannelCapability cap;
    cap.setChanID(id);
    if (type == ir::ChannelType::StackedImage) {
        const auto& s = runtime.stack_support;
        cap.setWidth(s.width);
        cap.setHeight(s.height);
        cap.setBitDepth(s.logical_bits);
        cap.setRowPitch(s.width);
        cap.setBufferSize(static_cast<std::uint32_t>(s.packed_bytes));
        cap.setImageSize(static_cast<std::uint32_t>(s.packed_bytes));
        cap.setNumberOfBands(1);
        cap.setFormat(ir::PixelFormat::Mono);
    } else if (product || (type == ir::ChannelType::CommandAndControl && runtime.legacy_image)) {
        const auto& c = runtime.legacy_image ? runtime.configuration : product->configuration;
        const auto format = runtime.legacy_image ? runtime.camera_capabilities.representation : product->representation;
        cap.setWidth(c.width);
        cap.setHeight(c.height);
        const auto layout = mel_image_layout(format, c);
        if (!layout)
            throw std::overflow_error("MEL image layout is not representable");
        // Float32 has no integer significant bits. Under the admitted image
        // representation agreement this is the full encoded image-value width,
        // not detector dynamic range or significand precision.
        cap.setBitDepth(format == backend::float32 ? 32u : *format.sample.significant_bits);
        cap.setRowPitch(static_cast<std::uint32_t>(layout->row_bytes));
        cap.setBufferSize(static_cast<std::uint32_t>(layout->image_bytes));
        cap.setImageSize(static_cast<std::uint32_t>(layout->image_bytes));
        cap.setNumberOfBands(1);
        cap.setFormat(ir::PixelFormat::Mono);
    }
    cap.setChannelTypes({type});
    std::set<ir::ChannelMetadataCapabilityType> metadata{ir::ChannelMetadataCapabilityType::ChannelCommsTestRep};
    if (type == ir::ChannelType::IRSTImage && runtime.image_navigation_supported())
        metadata.insert(ir::ChannelMetadataCapabilityType::NavigationReportResp);
    if (type == ir::ChannelType::IRSTImage && runtime.legacy_image) {
        metadata.insert(ir::ChannelMetadataCapabilityType::CameraCommandResp);
        if (runtime.los_support.euler) metadata.insert(ir::ChannelMetadataCapabilityType::LineOfSightEuler);
        if (runtime.los_support.report) metadata.insert(ir::ChannelMetadataCapabilityType::LineOfSightReport);
    }
    if (type == ir::ChannelType::IRSTImage && product && runtime.bad_pixel_list(product->id))
        metadata.insert(ir::ChannelMetadataCapabilityType::BadPixelList);
    if (type == ir::ChannelType::CommandAndControl) {
        metadata.insert(ir::ChannelMetadataCapabilityType::CommandStatus);
        metadata.insert(ir::ChannelMetadataCapabilityType::BITConfiguration);
        metadata.insert(ir::ChannelMetadataCapabilityType::BITStatus);
    }
    if (type == ir::ChannelType::Scheduling) {
        cap.setTaskScheduleDepth(0); // actual immediate replacement, no queue
        metadata.insert(ir::ChannelMetadataCapabilityType::ExecuteTaskAck);
    }
    if (type == ir::ChannelType::HealthAndStatus) {
        metadata.insert(ir::ChannelMetadataCapabilityType::MFAStatus);
        metadata.insert(ir::ChannelMetadataCapabilityType::MFAStatusDetailed);
        metadata.insert(ir::ChannelMetadataCapabilityType::BITStatus);
        metadata.insert(ir::ChannelMetadataCapabilityType::SubsystemStatusResp);
    }
    cap.setChannelMetadataCapabilities(metadata);
    if (config) {
        cap.setPlatform(config->getPlatform());
        cap.setSensorLocation(config->getSensorLocation());
    }
    // Navigation receipt only, not image association, NUC, distortion or tracking.
    // TaskScheduleDepth's default zero is not a conformance claim: see the profile.
    return cap;
}

} // namespace provider_detail
} // namespace gige_mel
