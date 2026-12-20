#include <gige_mel/profile/mono_free_running.hpp>
// Explicit SIMULATED Mono12 qualification. Stock Aravis Fake has no Mono12
// enum or generator. Public DOM APIs add its enum; a public fill-pattern hook
// records real SDK storage. The decoded-facts seam generates pixels after pop
// and supplies byte counts (no public received-size setter exists). The SDK
// never writes pixels concurrently with project readers. This is simulation.
#include "aravis_fake_support.hpp"
#include "aravis_virtual_clock.hpp"
#include <gige_mel/provider.hpp>
#include <irmel/library/image/ImageChannel.h>
#include <irmel/library/irmel-types/FrameHeader.h>
#include <irmel/library/irmel-types/ImageListener.h>

#include <algorithm>
#include <atomic>
#include <bit>
#include <condition_variable>
#include <functional>
#include <iostream>
#include <limits>
#include <map>
#include <mutex>
#include <stdexcept>
#include <thread>

namespace be = gige_mel::backend;
namespace av = be::aravis;
namespace p = be::profiles::mono_free_running;
namespace vc = aravis_virtual_clock;
namespace ir = ams::iface::irmel;
using namespace std::chrono_literals;

#define CHECK(x) do { if (!(x)) throw std::runtime_error(std::string(__FILE__) + ":" + std::to_string(__LINE__) + ": " #x); } while (false)

namespace {
ArvDomNode* add(ArvDevice* device, ArvDomNode* parent, const char* tag,
                const char* name = nullptr, const char* text = nullptr) {
    auto* doc = ARV_DOM_DOCUMENT(arv_device_get_genicam(device));
    auto* node = ARV_DOM_NODE(arv_dom_document_create_element(doc, tag));
    CHECK(arv_dom_node_append_child(parent, node));
    if (name) arv_dom_element_set_attribute(ARV_DOM_ELEMENT(node), "Name", name);
    if (text) CHECK(arv_dom_node_append_child(node, ARV_DOM_NODE(arv_dom_document_create_text_node(doc, text))));
    return node;
}

std::uint16_t sample(bool full_width, std::size_t x, std::size_t y, std::uint64_t id) {
    constexpr std::uint16_t words[]{0, 1, 0x00ff, 0x0100, 0x0fff, 0x1000, 0x7fff, 0x8000, 0xfffe, 0xffff};
    return full_width ? words[(x + 3 * y + id) % 10] : static_cast<std::uint16_t>((17 * x + 31 * y + id) & 4095);
}

struct Arrangement {
    explicit Arrangement(bool full = false) : full_width(full) {}
    const bool full_width;
    std::atomic<bool> bad_order{false};
    std::atomic<bool> corrupt_bits{false};
    std::atomic<bool> fill_ok{true};
    std::atomic<unsigned> writes{0};
    std::mutex mutex;
    std::map<std::uint64_t, unsigned char*> pending;
};

void fill(ArvBuffer* buffer, void* context, guint32, guint32, ArvPixelFormat format) {
    auto& state = *static_cast<Arrangement*>(context);
    std::lock_guard lock(state.mutex);
    const auto w = arv_buffer_get_image_width(buffer), h = arv_buffer_get_image_height(buffer);
    const auto layout = w > 0 && h > 0 ? be::image_layout(be::mono12,
        static_cast<std::uint32_t>(w), static_cast<std::uint32_t>(h)) : std::nullopt;
    auto* bytes = static_cast<unsigned char*>(const_cast<void*>(arv_buffer_get_data(buffer, nullptr)));
    if (!layout || !bytes || format != (state.full_width ? ARV_PIXEL_FORMAT_MONO_16 : ARV_PIXEL_FORMAT_MONO_12)) { state.fill_ok = false; return; }
    const auto id = arv_buffer_get_frame_id(buffer);
    state.pending[id] = bytes;
}

av::TestHooks hooks(Arrangement& state, bool use_stock_fill = false) {
    av::TestHooks result;
    result.after_native_open = [&, use_stock_fill](ArvDevice* device) {
        auto* enumeration = ARV_DOM_NODE(arv_device_get_feature(device, "PixelFormat"));
        const char* name = state.full_width ? "Mono16" : "Mono12";
        // Pinned Fake already declares Mono16; Mono12 is explicitly arranged.
        if (!state.full_width) add(device, add(device, enumeration, "EnumEntry", name), "Value", nullptr, "17825797");
        auto* root = ARV_DOM_NODE(arv_dom_document_get_document_element(ARV_DOM_DOCUMENT(arv_device_get_genicam(device))));
        auto* endian = add(device, root, "Enumeration", "DeviceStreamChannelEndianness");
        // Stock Fake writes native unsigned shorts; the arranged pattern
        // below writes explicit little-endian bytes on any host.
        const auto* order = use_stock_fill && std::endian::native != std::endian::little ? "Big" : "Little";
        add(device, add(device, endian, "EnumEntry", order), "Value", nullptr, "0");
        add(device, endian, "Value", nullptr, "0");
        GError* error = nullptr;
        arv_device_set_string_feature_value(device, "PixelFormat", name, &error);
        CHECK(!error);
        arv_device_set_integer_feature_value(device, "Width", 64, &error); CHECK(!error);
        arv_device_set_integer_feature_value(device, "Height", 48, &error); CHECK(!error);
        CHECK(std::string(arv_device_get_string_feature_value(device, "PixelFormat", &error)) == name);
        CHECK(!error);
        if (!use_stock_fill)
            arv_fake_camera_set_fill_pattern(arv_fake_device_get_fake_camera(ARV_FAKE_DEVICE(device)), fill, &state);
    };
    result.before_write = [&](auto, auto*) { ++state.writes; };
    if (use_stock_fill) return result;
    result.after_buffer_allocated = [&](ArvBuffer*) {
        // Publish allocation before the uninstrumented SDK queue transfers it.
        std::lock_guard lock(state.mutex);
    };
    result.decoded_facts = [&](p::NativeFrameFacts& facts) {
        if (facts.status == p::NativeStatus::success && facts.native_format.code == (state.full_width ? be::profiles::pfnc_mono16 : p::pfnc_mono12)) {
            std::lock_guard lock(state.mutex);
            const auto layout = be::image_layout(facts.representation,
                static_cast<std::uint32_t>(facts.width), static_cast<std::uint32_t>(facts.height));
            CHECK(layout && layout->image_bytes <= facts.capacity_bytes);
            auto* bytes = state.pending.at(facts.frame_id);
            state.pending.erase(facts.frame_id);
            for (std::size_t y = 0; y < static_cast<std::size_t>(facts.height); ++y)
                for (std::size_t x = 0; x < static_cast<std::size_t>(facts.width); ++x) {
                    const auto value = sample(state.full_width, x, y, facts.frame_id);
                    const auto i = y * layout->row_bytes + x * 2;
                    bytes[i] = static_cast<unsigned char>(value & 255);
                    bytes[i + 1] = static_cast<unsigned char>(value >> 8);
                }
            if (state.bad_order) facts.representation.sample.byte_order = be::ByteOrder::big_endian;
            if (state.corrupt_bits) bytes[1] |= 0xf0;
            // Fake's custom pattern does not set the SDK's received length.
            facts.image_bytes = facts.received_bytes = layout->image_bytes;
        }
    };
    return result;
}

void pixels(std::span<const std::byte> bytes, std::uint64_t id, bool full_width) {
    CHECK(bytes.size() == 6144);
    for (std::size_t y = 0; y < 48; ++y) for (std::size_t x = 0; x < 64; ++x) {
        const auto i = (y * 64 + x) * 2;
        CHECK((std::to_integer<unsigned>(bytes[i]) | (std::to_integer<unsigned>(bytes[i + 1]) << 8)) ==
              sample(full_width, x, y, id));
    }
}

void native_contract(bool full_width) {
    Arrangement state(full_width);
    const auto representation = full_width ? be::mono16 : be::mono12;
    auto camera = aravis_fake::make_backend(hooks(state));
    auto opened = camera->open(aravis_fake::device_id);
    if (!opened) throw std::runtime_error(opened.error().message);
    auto device = opened.value();
    CHECK(device->capabilities().representation == representation);
    CHECK(state.writes == 0); // adapter did not write PixelFormat or configuration
    auto stream = device->create_stream().value();
    CHECK(stream->start(22));
    std::vector<be::FrameLease> held;
    for (unsigned i = 0; i < 4; ++i) {
        auto f = stream->receive(1s); CHECK(f);
        held.push_back(std::move(f).value());
        const auto& d = held.back().descriptor();
        CHECK(d.representation == representation && d.row_stride_bytes == 128);
        CHECK(d.representation.sample.storage_bits == 16 && d.representation.sample.significant_bits == (full_width ? 16u : 12u));
        CHECK(d.representation.sample.byte_order == be::ByteOrder::little_endian && !d.timestamp.valid);
        CHECK(d.configuration_generation == 22);
        pixels(held.back().bytes(), d.native_frame_id, full_width);
    }
    const auto saved = std::vector(held.front().bytes().begin(), held.front().bytes().end());
    CHECK(stream->receive(30ms).error().code == be::ErrorCode::timeout);
    CHECK(stream->statistics().pool_starvation_events > 0);
    stream->stop();
    CHECK(stream->start(23).error().code == be::ErrorCode::resource_exhausted);
    CHECK(std::equal(saved.begin(), saved.end(), held.front().bytes().begin()));
    const auto old_generation = held.front().descriptor().stream_generation;
    held.clear();
    CHECK(stream->start(23));
    state.bad_order = true;
    CHECK(!stream->receive(100ms));
    state.bad_order = false;
    if (!full_width) {
        state.corrupt_bits = true;
        CHECK(!stream->receive(100ms));
        state.corrupt_bits = false;
    }
    auto fresh = stream->receive(1s).value();
    CHECK(fresh.descriptor().stream_generation != old_generation);
    pixels(fresh.bytes(), fresh.descriptor().native_frame_id, full_width);
    stream->stop();
    { auto release = std::move(fresh); }
    CHECK(av::with_native_device_for_testing(*device, [](ArvDevice* d) {
        arv_device_set_string_feature_value(d, "PixelFormat", "Mono8", nullptr);
    }));
    CHECK(!stream->start(24) && !device->configuration());
    CHECK(!device->apply(be::CameraConfiguration{}));
    CHECK(device->close() && state.fill_ok);
    // Diagnostic must never report a truncated Mono8 PGM from Mono12 words.
    const auto capture = av::capture_one(*camera, aravis_fake::device_id, "/dev/null", 1s);
    CHECK(capture.error && capture.error->code == be::ErrorCode::unsupported && !capture.report);
    CHECK(!capture.cleanup_error);
}

void stock_mono16_extent() {
    Arrangement state(true);
    auto camera = aravis_fake::make_backend(hooks(state, true));
    auto opened = camera->open(aravis_fake::device_id);
    if constexpr (std::endian::native != std::endian::little) {
        CHECK(!opened && opened.error().code == be::ErrorCode::unsupported);
        return;
    }
    if (!opened) throw std::runtime_error(opened.error().message);
    auto stream = opened.value()->create_stream().value();
    CHECK(stream->start(89));
    auto lease = stream->receive(1s).value();
    CHECK(lease.descriptor().representation == be::mono16 && lease.descriptor().row_stride_bytes == 128);
    CHECK(lease.bytes().size() == 6144 && !lease.descriptor().timestamp.valid && state.writes == 0);
    CHECK(std::ranges::any_of(lease.bytes(), [](auto value) { return value != std::byte{0}; }));
    stream->stop();
}

void retained_source_teardown() {
    Arrangement state;
    auto camera = aravis_fake::make_backend(hooks(state));
    auto device = camera->open(aravis_fake::device_id).value();
    auto stream = device->create_stream().value();
    CHECK(stream->start(90));
    auto lease = stream->receive(1s).value();
    const auto saved = std::vector(lease.bytes().begin(), lease.bytes().end());
    const auto id = lease.descriptor().native_frame_id;
    stream->request_stop();
    CHECK(device->close());
    stream.reset(); device.reset(); camera.reset();
    CHECK(std::equal(saved.begin(), saved.end(), lease.bytes().begin()));
    pixels(lease.bytes(), id, false);
    CHECK(state.fill_ok);
    // The final SDK buffer release happens after all adapter objects are gone.
}

class Listener final : public ir::ImageListener {
public:
    explicit Listener(bool full) : full_width(full) {}
    const bool full_width;
    std::mutex mutex;
    std::condition_variable changed;
    unsigned count{0};
    bool correct{true};
    void onImage(const ir::Channel&, const ir::FrameHeader& h, std::shared_ptr<ir::Buffer> b) override {
        std::lock_guard lock(mutex);
        try {
            CHECK(h.getBitsPerPixel() == 16 && h.getFormat() == ir::PixelFormat::Mono && h.getNumBands() == 1);
            pixels({static_cast<const std::byte*>(b->getImageAddress()), 6144}, h.getFrameID(), full_width);
        } catch (...) { correct = false; }
        ++count; changed.notify_all(); // intentionally retain ownership
    }
};

void mel_delivery(bool virtual_time, bool full_width) {
    Arrangement state(full_width);
    auto clock = virtual_time ? std::make_shared<vc::Clock>() : nullptr;
    auto decorated = std::make_shared<vc::Backend>(aravis_fake::make_backend(hooks(state)), clock,
                                                   std::make_shared<vc::Ledger>());
    gige_mel::ProviderSettings settings;
    settings.instance = "mono12-simulation"; settings.device_id = std::string(aravis_fake::device_id);
    settings.timestamp_domain = be::ClockDomain::device;
    auto manager = gige_mel::make_api_manager(settings, decorated);
    auto control = ir::getControl(settings.instance, manager);
    CHECK(control->init() == ir::Return::Success);
    auto listener = std::make_shared<Listener>(full_width);
    ir::Config config;
    for (const auto& cap : control->getCapabilities()) if (cap.getChannelTypes() == std::vector{ir::ChannelType::IRSTImage}) {
        CHECK(cap.getBitDepth() == (full_width ? 16u : 12u) && cap.getRowPitch() == 128 && cap.getBufferSize() == 6144);
        config.setChanID(cap.getChanID());
    }
    config.setChannelType(ir::ChannelType::IRSTImage); config.setImgLstnr(listener);
    auto image = std::dynamic_pointer_cast<ir::ImageChannel>(control->attachChannel(config)); CHECK(image);
    std::vector<std::byte> storage(6144, std::byte{0x5a});
    auto buffer = ir::getBuffer(settings.instance, manager);
    CHECK(buffer->init(storage.data(), storage.size(), 1) == ir::Return::Success);
    CHECK(image->registerBuffer(buffer) == ir::Return::Success);
    CHECK(image->enable() == ir::Return::Success);
    if (virtual_time) {
        std::unique_lock lock(listener->mutex);
        CHECK(listener->changed.wait_for(lock, 2s, [&] { return listener->count > 0; }));
        CHECK(listener->correct);
    } else {
        const auto deadline = std::chrono::steady_clock::now() + 2s;
        while (gige_mel::provider_statistics(manager).rejected_frames < 2) {
            CHECK(std::chrono::steady_clock::now() < deadline);
            std::this_thread::sleep_for(1ms);
        }
    }
    CHECK(image->disable() == ir::Return::Success);
    if (!virtual_time) {
        CHECK(listener->count == 0 && std::all_of(storage.begin(), storage.end(), [](auto b) { return b == std::byte{0x5a}; }));
    }
    const auto saved = storage;
    CHECK(control->detachChannel(image) == ir::Return::Success);
    control.reset(); manager.reset();
    CHECK(storage == saved && state.fill_ok);
    if (virtual_time) CHECK(buffer->release() == ir::Return::Success);
}
} // namespace

int main(int argc, char**) {
    try {
        const bool full_width = argc > 1;
        if (full_width) stock_mono16_extent();
        native_contract(full_width);
        if (!full_width) retained_source_teardown();
        mel_delivery(true, full_width); mel_delivery(false, full_width);
        std::cout << "PASS simulated " << (full_width ? "Mono16" : "Mono12") << ": exact pixels, native pool/restart, format-change rejection, MEL delivery, production timestamp rejection, negative controls\n";
    } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
