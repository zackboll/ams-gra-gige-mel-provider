#include <gige_mel/backend.hpp>
#include "support/float32_bits.hpp"

#include <iostream>
#include <stdexcept>

namespace b = gige_mel::backend;
using namespace std::chrono_literals;
#define CHECK(e) do { if (!(e)) throw std::runtime_error(std::to_string(__LINE__) + ": " #e); } while (false)

namespace {
void storage_layout_contract() {
    CHECK(b::valid_representation(b::mono8) && b::valid_representation(b::mono12) && b::valid_representation(b::mono16));
    CHECK(b::image_layout(b::mono8, 11, 3)->image_bytes == 33);
    CHECK(b::image_layout(b::mono12, 11, 3)->image_bytes == 66);
    const auto words = b::image_layout(b::mono16, 11, 3).value();
    CHECK(words.row_bytes == 22 && words.image_bytes == 66 && words.storage_bits_per_pixel == 16);
    CHECK(b::minimum_source_span(words, 3, 27) == 76);
    CHECK(b::minimum_source_span(words, 1, SIZE_MAX) == 22);
    CHECK(!b::minimum_source_span(words, 0, 22) && !b::minimum_source_span(words, 3, 21));
    CHECK(!b::minimum_source_span(words, 2, SIZE_MAX));
    CHECK(!b::image_layout(b::mono16, UINT32_MAX, UINT32_MAX));
    CHECK(!b::image_layout(b::mono16, 0, 1) && !b::image_layout(b::mono16, 1, 0));

    constexpr auto floats = *b::image_layout(b::float32, 11, 3);
    static_assert(b::valid_representation(b::float32) && floats.storage_bits_per_pixel == 32);
    static_assert(floats.row_bytes == 44 && floats.image_bytes == 132);
    static_assert(b::minimum_source_span(floats, 3, 49) == 142);
    static_assert(b::minimum_source_span(floats, 1, SIZE_MAX) == 44);
    static_assert(!b::minimum_source_span(floats, 3, 43) && !b::minimum_source_span(floats, 2, SIZE_MAX));
    static_assert(!b::image_layout(b::float32, UINT32_MAX, UINT32_MAX));
    constexpr b::PixelRepresentation signed24{{b::SampleEncoding::signed_integer, 24, 20,
                                                 b::ByteOrder::big_endian, b::BitAlignment::most_significant}};
    static_assert(b::image_layout(signed24, 11, 3)->row_bytes == 33);
    auto pair = b::mono16;
    pair.components_per_pixel = 2;
    CHECK(!b::valid_representation(pair));
    pair.layout = b::ComponentLayout::pixel_interleaved;
    const auto interleaved = b::image_layout(pair, 11, 3).value();
    CHECK(interleaved.row_bytes == 44 && interleaved.image_bytes == 132 && interleaved.plane_count == 1);
    CHECK(interleaved.storage_bits_per_pixel == 32 && interleaved.plane_offset(0) == 0);
    CHECK(b::minimum_source_span(interleaved, 3, 47) == 138);
    pair.layout = b::ComponentLayout::planar;
    const auto planar = b::image_layout(pair, 11, 3).value();
    CHECK(planar.row_bytes == 22 && planar.image_bytes == 132 && planar.plane_count == 2);
    CHECK(planar.plane_offset(1) == 66 && !planar.plane_offset(2));
    CHECK(planar.storage_bits_per_pixel == 32 && !b::minimum_source_span(planar, 3, 22));
    pair.components_per_pixel = 0;
    CHECK(!b::valid_representation(pair));

    auto bad = b::mono16;
    bad.sample.encoding = static_cast<b::SampleEncoding>(99);
    CHECK(!b::valid_representation(bad));
    for (auto width : {0u, 12u}) {
        bad = b::mono16; bad.sample.storage_bits = width;
        CHECK(!b::valid_representation(bad));
    }
    for (auto significant : {0u, 17u}) {
        bad = b::mono16; bad.sample.significant_bits = significant;
        CHECK(!b::valid_representation(bad));
    }
    bad = b::mono12; bad.sample.alignment = b::BitAlignment::not_applicable;
    CHECK(!b::valid_representation(bad));
    bad = b::mono16; bad.sample.alignment = b::BitAlignment::least_significant;
    CHECK(!b::valid_representation(bad));
    bad = b::mono16; bad.sample.byte_order = b::ByteOrder::unspecified;
    CHECK(!b::valid_representation(bad));
    bad = b::mono8; bad.sample.byte_order = b::ByteOrder::little_endian;
    CHECK(!b::valid_representation(bad));
    bad = b::float32; bad.sample.significant_bits = 23;
    CHECK(!b::valid_representation(bad));
    bad = b::float32; bad.sample.alignment = b::BitAlignment::least_significant;
    CHECK(!b::valid_representation(bad));
    bad = b::float32; bad.sample.storage_bits = 24;
    CHECK(!b::valid_representation(bad));
}

void synthetic_padded_allocation() {
    b::SyntheticOptions options;
    options.representation = b::mono16;
    options.initial_configuration.width = 11;
    options.initial_configuration.height = 3;
    options.row_stride_bytes = 27;
    const auto backend = b::make_synthetic_backend(options);
    const auto device = backend->open("synthetic-0").value();
    const auto topology = device->stream_topology().value();
    CHECK(topology.products.front().row_stride_bytes == 27 && !topology.products.front().span_bytes);
    CHECK(topology.products.front().representation == b::mono16);
    auto stream = std::move(device->create_stream()).value();
    CHECK(stream->start(42));
    auto lease = std::move(stream->receive(1s)).value();
    const auto& d = lease.descriptor();
    CHECK(d.configuration_generation == 42 && d.representation == b::mono16 && d.row_stride_bytes == 27);
    CHECK(lease.bytes().size() == 76); // previously allocated only the packed 66 bytes
    constexpr std::uint16_t words[]{0, 1, 0xff, 0x100, 0xfff, 0x1000, 0x7fff, 0x8000, 0xfffe, 0xffff};
    for (std::size_t y = 0; y < 3; ++y) for (std::size_t x = 0; x < 11; ++x) {
        const auto value = words[(x + 3 * y + d.native_frame_id) % 10];
        const auto off = y * 27 + 2 * x;
        CHECK(lease.bytes()[off] == static_cast<std::byte>(value & 0xff));
        CHECK(lease.bytes()[off + 1] == static_cast<std::byte>(value >> 8));
    }
    stream->stop();
    auto oversized = d.configuration;
    oversized.width = 14;
    CHECK(!device->apply(oversized) && device->configuration().value() == d.configuration);
    CHECK(device->close());
    options.row_stride_bytes = 64 * 1024 * 1024;
    const auto large_backend = b::make_synthetic_backend(options);
    const auto large_device = large_backend->open("synthetic-0").value();
    auto large_pool = std::move(large_device->create_stream()).value();
    CHECK(large_pool->start(43).error().code == b::ErrorCode::resource_exhausted);
}

void synthetic_float32_lease() {
    b::SyntheticOptions opts;
    opts.initial_configuration.width = 13;
    opts.initial_configuration.height = 3;
    opts.representation = b::float32;
    opts.row_stride_bytes = 57;
    const auto device = b::make_synthetic_backend(opts)->open("synthetic-0").value();
    auto stream = std::move(device->create_stream()).value();
    CHECK(stream->start(42));
    auto lease = std::move(stream->receive(1s)).value();
    const auto d = lease.descriptor();
    CHECK(d.representation == b::float32 && d.row_stride_bytes == 57 && lease.bytes().size() == 166);
    CHECK(d.configuration_generation == 42 && d.timestamp.valid &&
        d.timestamp.domain == b::ClockDomain::host_monotonic && d.timestamp.event == b::TimestampEvent::integration_start);
    stream->request_stop();
    CHECK(stream->receive(1s).error().code == b::ErrorCode::stopped);
    stream->stop();
    CHECK(stream->start(43).error().code == b::ErrorCode::resource_exhausted);
    for (unsigned y = 0; y < 3; ++y) for (unsigned x = 0; x < 13; ++x)
        CHECK(float32_fixture::load(lease.bytes().data() + y * 57 + x * 4) ==
            float32_fixture::bits[(x + 3 * y + d.native_frame_id) % float32_fixture::bits.size()]);
    lease = b::FrameLease({}, {}, {});
    CHECK(stream->start(43));
    const auto next = std::move(stream->receive(1s)).value();
    CHECK(next.descriptor().stream_generation != d.stream_generation && next.descriptor().configuration_generation == 43);
    stream->stop();
    CHECK(device->close());
    opts.row_stride_bytes = 51;
    CHECK(!b::make_synthetic_backend(opts)->open("synthetic-0"));
}
}

int main() {
    try {
        storage_layout_contract();
        synthetic_padded_allocation();
        synthetic_float32_lease();
        std::cout << "PASS descriptor validation, checked layouts and padded Mono16/Float32 leases\n";
    } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}