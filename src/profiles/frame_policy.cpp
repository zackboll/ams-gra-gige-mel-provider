#include "profiles/native_frame_policy.hpp"
#include <limits>

namespace gige_mel::backend::profiles {
namespace {
Error fail(ErrorCode code, std::string message) { return {code, std::move(message)}; }
}
Result<PoolPlan> plan_pool(std::int64_t payload_size, const CameraConfiguration& frozen, std::size_t buffers,
                           std::size_t frame_limit, std::size_t pool_limit, PixelRepresentation format) {
    if (payload_size <= 0)
        return fail(ErrorCode::unsupported, "PayloadSize returned " + std::to_string(payload_size) +
                                                "; a positive payload is required; nothing was allocated");
    const auto payload = static_cast<std::uint64_t>(payload_size);
    const auto layout = image_layout(format, frozen.width, frozen.height);
    if (!layout)
        return fail(ErrorCode::unsupported, "the frozen configuration has an empty or overflowing image; nothing was allocated");
    const auto image = layout->image_bytes;
    if (payload < image)
        return fail(ErrorCode::unsupported, "PayloadSize " + std::to_string(payload) + " bytes is smaller than the " +
                                                std::to_string(frozen.width) + "x" + std::to_string(frozen.height) +
                                                " unpacked image (" +
                                                std::to_string(image) + " bytes); nothing was allocated");
    if (payload > std::numeric_limits<std::size_t>::max() || payload > frame_limit)
        return fail(ErrorCode::resource_exhausted, "PayloadSize " + std::to_string(payload) +
                                                       " bytes exceeds the per-frame limit of " + std::to_string(frame_limit) +
                                                       " bytes; nothing was allocated");
    if (buffers == 0) return fail(ErrorCode::invalid_argument, "the source pool needs at least one buffer");
    const auto per_buffer = static_cast<std::size_t>(payload);
    const auto total = checked_size_product(per_buffer, buffers);
    if (!total || *total > pool_limit)
        return fail(ErrorCode::resource_exhausted, std::to_string(buffers) + " buffers of " + std::to_string(per_buffer) +
                                                       " bytes exceed the pool limit of " + std::to_string(pool_limit) +
                                                       " bytes; nothing was allocated");
    return PoolPlan{per_buffer, buffers, *total};
}

bool mono12_unused_bits_zero(std::span<const std::byte> bytes, std::size_t stride,
                             const CameraConfiguration& geometry) noexcept {
    const auto layout = image_layout(mono12, geometry.width, geometry.height);
    const auto span = layout ? minimum_source_span(*layout, geometry.height, stride) : std::nullopt;
    if (!span || bytes.size() < *span) return false;
    for (std::size_t y = 0; y < geometry.height; ++y)
        for (std::size_t x = 1; x < layout->row_bytes; x += 2)
            if ((std::to_integer<unsigned>(bytes[y * stride + x]) & 0xf0u) != 0) return false;
    return true;
}

namespace {
bool within(std::size_t offset, std::size_t length, std::size_t extent) noexcept {
    return offset <= extent && length <= extent - offset;
}
// Both operands have already been bounded by the same extent.
bool overlap(std::size_t a, std::size_t an, std::size_t b, std::size_t bn) noexcept {
    return a < b + bn && b < a + an;
}
}

Status validate_native_transport(const NativeImageTransport& t) {
    const auto invalid = [](const char* message) { return fail(ErrorCode::invalid_argument, message); };
    if (t.components.empty() || t.components.size() > max_native_image_components)
        return invalid("Invalid native transport component count");
    if (t.payload_bytes <= 0 || !std::in_range<std::size_t>(t.payload_bytes))
        return invalid("Invalid transport capacity");
    const auto capacity = static_cast<std::size_t>(t.payload_bytes);
    if (t.category == NativePayload::image) {
        if (t.components.size() != 1 || t.components.front().identity != NativeComponentIdentity{} || t.received_bytes)
            return invalid("A plain image needs one singleton field");
    } else if (t.category != NativePayload::multipart || !t.received_bytes || t.received_bytes > capacity) {
        return invalid("Unsupported native payload declaration or received extent");
    }
    for (std::size_t i = 0; i < t.components.size(); ++i) {
        const auto& c = t.components[i];
        const auto& image = c.image;
        const auto& g = image.configuration;
        const auto layout = image_layout(image.representation, g.width, g.height);
        if (image.source != t.source || !layout || !native_pfnc(image.representation))
            return invalid("Invalid native component source, geometry or representation");
        const auto stride = image.row_stride_bytes.value_or(layout->row_bytes);
        const auto span = minimum_source_span(*layout, g.height, stride);
        if (!span || image.span_bytes.value_or(*span) < *span || image.span_bytes.value_or(*span) > capacity)
            return invalid("Invalid native component stride or span");
        if (t.category == NativePayload::image) continue;
        const auto full_rows = checked_size_product(g.height, stride);
        if (c.identity.kind != ComponentIdentityKind::data_purpose || !c.identity.value ||
            !image.row_stride_bytes || image.span_bytes != span ||
            (c.length != *span && c.length != full_rows) ||
            !within(c.offset, c.length, t.received_bytes))
            return invalid("Invalid fixed multipart identity or image region");
        for (std::size_t j = 0; j < i; ++j) {
            const auto& p = t.components[j];
            if (c.identity == p.identity || image.id == p.image.id || overlap(c.offset, c.length, p.offset, p.length))
                return invalid("Duplicate component identity/product or overlapping declared image regions");
        }
    }
    return {};
}

Result<ValidatedImages> validate_native_payload(const NativeImageTransport& t, const NativePayloadFacts& f,
                                                std::uint64_t stream_generation, std::uint64_t configuration_generation) {
    const auto reject = [](const char* message) { return fail(ErrorCode::io_error, message); };
    if (f.status != NativeStatus::success || f.has_chunks || f.category != NativePayload::multipart || f.category != t.category)
        return reject("Unqualified or incomplete multipart payload");
    if (!std::in_range<std::size_t>(t.payload_bytes) || f.capacity != static_cast<std::size_t>(t.payload_bytes) ||
        f.received > f.capacity || f.received != t.received_bytes || f.source != t.source ||
        f.stream_generation != stream_generation || f.configuration_generation != configuration_generation)
        return reject("Invalid multipart payload extent, transport or generation");
    if (f.components.empty() || f.components.size() != t.components.size() || f.components.size() > max_native_image_components)
        return reject("Missing or unexpected multipart components");

    ValidatedImages result;
    for (const auto& part : f.components) {
        if (!within(part.offset, part.length, f.received)) return reject("Multipart component outside received extent");
        const auto it = std::ranges::find(t.components, part.identity, &NativeImageComponent::identity);
        if (it == t.components.end()) return reject("Unknown multipart component identity");
        const auto i = static_cast<std::size_t>(it - t.components.begin());
        auto& slice = result.slices[i];
        if (slice.length) return reject("Duplicate multipart component identity");
        const auto& image = it->image;
        const auto& g = image.configuration;
        if (!part.image_2d || part.format != NativeFormatIdentity{native_pfnc(image.representation)} ||
            part.word_order != image.representation.sample.byte_order ||
            unpacked_pfnc(part.format, part.word_order) != image.representation ||
            part.width != g.width || part.height != g.height || part.x != g.offset_x || part.y != g.offset_y)
            return reject("Multipart component representation or geometry differs from frozen image");
        if (part.stride != image.row_stride_bytes || part.offset != it->offset || part.length != it->length)
            return reject("Multipart component differs from its declared stride or image region");
        const auto layout = image_layout(image.representation, g.width, g.height);
        const auto span = layout ? minimum_source_span(*layout, g.height, part.stride) : std::nullopt;
        if (!span || part.length < *span || image.span_bytes != span)
            return reject("Multipart component does not contain its final row");
        // Exact, pairwise disjoint declared full ranges were checked at setup.
        slice = {{g.width, g.height, part.stride, image.representation, FrameStatus::complete,
                  f.frame_id, stream_generation, configuration_generation, part.integration_start,
                  g, image.source, image.id}, part.offset, *span};
    }
    result.count = f.components.size();
    return result;
}

} // namespace gige_mel::backend::profiles
