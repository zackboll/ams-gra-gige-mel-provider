// The deployment manifest supplies encoding. MEL discovery only verifies
// identity and storage; a Mono capability with 32 bits is not self-describing.
#include <gige_mel/provider.hpp>
#include <irmel/library/irmel-types/FrameHeader.h>
#include <irmel/library/irmel-types/ImageListener.h>

#include <array>
#include <bit>
#include <condition_variable>
#include <iostream>
#include <limits>
#include <mutex>
#include <stdexcept>

namespace b = gige_mel::backend;
namespace ir = ams::iface::irmel;
namespace mel = ams::iface::mel;
using namespace std::chrono_literals;

namespace {
constexpr char instance[] = "mixed-image";
struct Declaration {
    b::ImageProductId product;
    b::PixelRepresentation representation;
    unsigned width, height;
};
constexpr Declaration manifest[]{ {{100}, b::float32, 13, 3}, {{300}, b::mono16, 9, 4} };
constexpr std::uint32_t binary32[]{0, 0x80000000, 0x3f800000, 0xbf800000, 0x3fc00000, 0xc0200000,
    1, 0x00800000, 0x7f7fffff, 0x7f800000, 0xff800000, 0x7fc00001, 0x7fc12345};
constexpr std::uint32_t words[]{0, 1, 0xff, 0x100, 0xfff, 0x1000, 0x7fff, 0x8000, 0xfffe, 0xffff};

void require(bool ok, const char* message) { if (!ok) throw std::runtime_error(message); }

class Listener final : public ir::ImageListener {
public:
    explicit Listener(Declaration expected) : expected_(expected) {}
    void onImage(const ir::Channel&, const ir::FrameHeader& h, std::shared_ptr<ir::Buffer> buffer) override {
        const auto word = expected_.representation.sample.storage_bits / 8;
        const auto size = expected_.width * expected_.height * word;
        const auto* data = static_cast<const std::byte*>(buffer->getImageAddress());
        bool ok = data && buffer->getSize() >= size && h.getWidth() == expected_.width &&
                  h.getHeight() == expected_.height && h.getBitsPerPixel() == word * 8 &&
                  h.getFormat() == ir::PixelFormat::Mono && h.getNumBands() == 1;
        for (unsigned y = 0; ok && y < expected_.height; ++y) for (unsigned x = 0; ok && x < expected_.width; ++x) {
            const auto* sample = data + (y * expected_.width + x) * word;
            std::uint32_t bits = 0;
            for (unsigned n = 0; n < word; ++n) bits |= std::to_integer<std::uint32_t>(sample[n]) << (8 * n);
            const auto i = x + 3ull * y + h.getFrameID();
            if (expected_.representation == b::float32) {
                ok = bits == binary32[i % std::size(binary32)]; // includes signed zero and NaN payloads
                if (bits == 0x3fc00000 && ok) {
                    static_assert(sizeof(float) == sizeof(bits) && std::numeric_limits<float>::is_iec559 &&
                                  std::numeric_limits<float>::digits == 24 && std::numeric_limits<float>::max_exponent == 128);
                    finite_ = std::bit_cast<float>(bits); // bytes never treated as a live float object
                }
            } else {
                ok = bits == words[i % std::size(words)];
            }
        }
        const auto released = buffer->release(); // also release on a validation failure
        std::lock_guard lock(mutex_);
        valid_ = valid_ && ok && released == ir::Return::Success;
        seen_ = true;
        ready_.notify_one();
    }

    void await() {
        std::unique_lock lock(mutex_);
        require(ready_.wait_for(lock, 3s, [&] { return seen_; }) && valid_, "Image validation or release failed");
    }
    float finite_sample() const { return finite_; } // call only after disable drains callbacks

private:
    const Declaration expected_;
    std::mutex mutex_;
    std::condition_variable ready_;
    float finite_{0};
    bool seen_{false}, valid_{true};
};

struct Product {
    std::vector<std::byte> storage;
    std::shared_ptr<Listener> listener;
    std::shared_ptr<ir::Channel> channel;
};
}

int main() try {
    std::array<Product, std::size(manifest)> products; // memory outlives Control on unwind
    auto manager = gige_mel::make_api_manager({.instance = instance, .device_id = "synthetic-mixed-0"},
        b::make_synthetic_mixed_image_backend(), {{{100}, b::float32}});
    auto control = ir::getControl(instance, manager);
    require(control && control->init() == ir::Return::Success, "Control initialization failed");
    std::array<const ir::ChannelCapability*, std::size(manifest)> selected{};
    for (const auto& cap : control->getCapabilities()) {
        if (cap.getChannelTypes() != std::vector{ir::ChannelType::IRSTImage}) continue;
        bool matched = false;
        for (std::size_t i = 0; i < std::size(manifest); ++i) {
            const auto& m = manifest[i];
            const auto label = std::string(instance) + "/image/" + std::to_string(m.product.value);
            if (cap.getChanID().getDescriptiveLabel() != label) continue;
            std::array<std::uint8_t, mel::UUID_SIZE> uuid{};
            uuid.front() = 0x49;
            for (unsigned byte = 0; byte < 4; ++byte) uuid[uuid.size() - 1 - byte] =
                static_cast<std::uint8_t>(m.product.value >> (8 * byte));
            const auto pitch = m.width * (m.representation.sample.storage_bits / 8);
            require(!selected[i] && cap.getChanID().getUUID() == uuid && cap.getWidth() == m.width &&
                cap.getHeight() == m.height && cap.getBitDepth() == m.representation.sample.storage_bits &&
                cap.getFormat() == ir::PixelFormat::Mono && cap.getNumberOfBands() == 1 &&
                cap.getRowPitch() == pitch && cap.getImageSize() == pitch * m.height &&
                cap.getBufferSize() == pitch * m.height, "Deployment identity or storage mismatch");
            selected[i] = &cap;
            matched = true;
        }
        require(matched, "Unexpected Image product in this deployment");
    }
    for (const auto* cap : selected) require(cap, "Missing Image product");
    for (std::size_t i = 0; i < products.size(); ++i) {
        auto& p = products[i];
        p.storage.resize(selected[i]->getBufferSize());
        p.listener = std::make_shared<Listener>(manifest[i]);
        ir::Config cfg;
        cfg.setChanID(selected[i]->getChanID());
        cfg.setChannelType(ir::ChannelType::IRSTImage);
        cfg.setImgLstnr(p.listener);
        p.channel = control->attachChannel(cfg);
        auto buffer = ir::getBuffer(instance, manager);
        require(p.channel && buffer && buffer->init(p.storage.data(), p.storage.size(), 0) == ir::Return::Success &&
                p.channel->registerBuffer(buffer) == ir::Return::Success, "Buffer registration failed");
    }
    for (auto& p : products) require(p.channel->enable() == ir::Return::Success, "Enable failed");
    for (auto& p : products) {
        p.listener->await();
        require(p.channel->disable() == ir::Return::Success && control->detachChannel(p.channel) == ir::Return::Success,
                "Image cleanup failed");
    }
    std::cout << "Verified Float32 and Mono16 bytes; interpreted Float32 sample: " << products[0].listener->finite_sample() << '\n';
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}