#include "profiles/native_frame_policy.hpp"

#include <iostream>
#include <stdexcept>

namespace b = gige_mel::backend;
namespace p = b::profiles;
#define CHECK(e) do { if (!(e)) throw std::runtime_error(std::to_string(__LINE__) + ": " #e); } while (false)

int main() try {
    using enum p::ComponentIdentityKind;
    // Recorded decoded table: [0,16) header, [16,44) image A, [44,56)
    // reserved, [56,84) image B, [84,92) trailer. Identical image layouts.
    const b::CameraConfiguration geometry{3, 2, 7, 8};
    const p::NativeImageTransport transport{0, {5}, {
        {{{100}, {5}, b::float32, geometry, 16, 28}, {data_purpose, 42}, 16, 28},
        {{{300}, {5}, b::float32, geometry, 16, 28}, {data_purpose, 11}, 56, 28}},
        96, p::NativePayload::multipart, 92};
    const std::array<p::NativeComponentFacts, 2> components{{
        {{data_purpose, 11}, true, 56, 28, 16, {0x0120012f}, b::ByteOrder::little_endian, 3, 2, 7, 8, {}},
        {{data_purpose, 42}, true, 16, 28, 16, {0x0120012f}, b::ByteOrder::little_endian, 3, 2, 7, 8, {}}}};
    const p::NativePayloadFacts payload{p::NativePayload::multipart, p::NativeStatus::success, false,
        96, 92, {5}, 987, 18, 19, 20, 21, components};
    CHECK(p::validate_native_transport(transport));
    const auto result = p::validate_native_payload(transport, payload, 18, 19);
    CHECK(result && result.value().count == 2);
    CHECK(result.value().slices[0].descriptor.product.value == 100 && result.value().slices[0].offset == 16);
    CHECK(result.value().slices[1].descriptor.product.value == 300 && result.value().slices[1].offset == 56);
    for (const auto& s : std::span(result.value().slices).first(result.value().count)) {
        CHECK(s.descriptor.native_frame_id == 987 && s.descriptor.stream_generation == 18);
        CHECK(s.descriptor.configuration_generation == 19 && !s.descriptor.timestamp.valid);
    }
    const auto bad_payload = [&](auto mutate) {
        auto f = payload;
        auto parts = components;
        f.components = parts;
        mutate(f, parts);
        CHECK(!p::validate_native_payload(transport, f, 18, 19));
    };
    bad_payload([](auto& f, auto&) { --f.received; });
    bad_payload([](auto& f, auto&) { f.received = f.capacity + 1; });
    bad_payload([](auto& f, auto& p) { p[0].offset = f.received + 1; });
    bad_payload([](auto&, auto& p) { p[0].length = SIZE_MAX; });
    bad_payload([](auto&, auto& p) { p[0].length = 37; });
    bad_payload([](auto&, auto& p) { p[0].offset = 43; });
    bad_payload([](auto&, auto& p) { p[0].offset = 55; });
    bad_payload([](auto&, auto& p) { p[0].offset = 8; });
    bad_payload([](auto&, auto& p) { p[0].identity = p[1].identity; });
    bad_payload([](auto& f, auto&) { f.components = f.components.last(1); });
    bad_payload([](auto&, auto& p) { ++p[0].identity.value; });
    bad_payload([](auto&, auto& p) { p[0].identity.kind = plain_image; });
    bad_payload([](auto&, auto& p) { std::swap(p[0].identity, p[1].identity); });
    bad_payload([](auto&, auto& p) { p[0].format.code = 0x01100007; });
    bad_payload([](auto&, auto& p) { p[0].word_order = b::ByteOrder::big_endian; });
    bad_payload([](auto&, auto& p) { p[0].width = 0; });
    bad_payload([](auto&, auto& p) { ++p[0].x; });
    bad_payload([](auto&, auto& p) { p[0].stride = 11; });
    bad_payload([](auto&, auto& p) { p[0].stride = SIZE_MAX; });
    bad_payload([](auto&, auto& p) { --p[0].length; });
    bad_payload([](auto&, auto& p) { p[0].image_2d = false; });
    bad_payload([](auto& f, auto&) { f.has_chunks = true; });
    bad_payload([](auto& f, auto&) { f.status = p::NativeStatus::incomplete; });
    bad_payload([](auto& f, auto&) { f.category = p::NativePayload::image; });
    bad_payload([](auto& f, auto&) { --f.stream_generation; });
    bad_payload([](auto& f, auto&) { --f.configuration_generation; });
    bad_payload([](auto& f, auto&) { ++f.source.value; });
    const auto bad_plan = [&](auto mutate) {
        auto plan = transport;
        mutate(plan);
        CHECK(!p::validate_native_transport(plan));
    };
    bad_plan([](auto& t) { t.components[1].identity = t.components[0].identity; });
    bad_plan([](auto& t) { t.components[1].image.id = t.components[0].image.id; });
    bad_plan([](auto& t) { t.components[1].image.source = {42}; });
    bad_plan([](auto& t) { t.components[1].offset = 43; });
    bad_plan([](auto& t) { t.components.resize(p::max_native_image_components + 1); });
    bad_plan([](auto& t) { t.components[1].image.row_stride_bytes.reset(); });
    bad_plan([](auto& t) { auto& r = t.components[1].image.representation; r.layout = b::ComponentLayout::pixel_interleaved; r.components_per_pixel = 2; });
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}