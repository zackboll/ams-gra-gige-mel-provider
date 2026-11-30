// Select the SDK-free fixture explicitly; all discovery/acquisition/delivery
// below the composition line uses the standard upstream MEL interfaces.
#include <gige_mel/provider.hpp>
#include <irmel/library/irmel-types/FrameHeader.h>
#include <irmel/library/irmel-types/ImageListener.h>

#include <chrono>
#include <condition_variable>
#include <iostream>
#include <mutex>
#include <stdexcept>
#include <vector>

namespace ir = ams::iface::irmel;
using namespace std::chrono_literals;

namespace {
constexpr char instance[] = "multi-image";

void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

class Listener final : public ir::ImageListener {
public:
    void onImage(const ir::Channel&, const ir::FrameHeader& header, std::shared_ptr<ir::Buffer> buffer) override {
        std::lock_guard lock(mutex_);
        released_ = buffer->release() == ir::Return::Success;
        if (!seen_) header_ = header;
        seen_ = true;
        changed_.notify_one();
    }

    ir::FrameHeader first_frame() {
        std::unique_lock lock(mutex_);
        require(changed_.wait_for(lock, 3s, [&] { return seen_; }) && released_, "Image delivery failed");
        return header_;
    }

private:
    std::mutex mutex_;
    std::condition_variable changed_;
    ir::FrameHeader header_;
    bool seen_{false}, released_{false};
};

struct Product {
    std::vector<std::byte> storage;
    std::shared_ptr<Listener> listener{std::make_shared<Listener>()};
    std::shared_ptr<ir::Buffer> buffer;
    std::shared_ptr<ir::Channel> channel;
};
} // namespace

int main() try {
    // Allocations must outlive Control cleanup, including on exceptions.
    std::vector<Product> products;
    auto manager = gige_mel::make_api_manager({.instance = instance, .device_id = "synthetic-multi-0"},
        gige_mel::backend::make_synthetic_multi_stream_backend());
    auto control = ir::getControl(instance, manager);
    require(control && control->init("") == ir::Return::Success, "Control initialization failed");
    for (const auto& cap : control->getCapabilities()) {
        if (cap.getChannelTypes() != std::vector{ir::ChannelType::IRSTImage}) continue;
        auto& product = products.emplace_back();
        product.storage.resize(cap.getBufferSize());
        ir::Config cfg;
        cfg.setChanID(cap.getChanID());
        cfg.setChannelType(ir::ChannelType::IRSTImage);
        cfg.setImgLstnr(product.listener);
        product.channel = control->attachChannel(cfg);
        product.buffer = ir::getBuffer(instance, manager);
        require(product.channel && product.buffer &&
                product.buffer->init(product.storage.data(), product.storage.size(), 0) == ir::Return::Success &&
                product.channel->registerBuffer(product.buffer) == ir::Return::Success, "Image registration failed");
    }
    require(products.size() == 2, "Expected two Image channels");
    for (auto& p : products) require(p.channel->enable() == ir::Return::Success, "Image enable failed");
    for (auto& p : products) {
        const auto header = p.listener->first_frame();
        const auto label = p.channel->getCapabilities().getChanID().getDescriptiveLabel();
        std::cout << label << ": " << header.getWidth() << 'x' << header.getHeight()
                  << ", " << header.getBitsPerPixel() << " storage bits, frame " << header.getFrameID() << '\n';
        require(p.channel->disable() == ir::Return::Success &&
                control->detachChannel(p.channel) == ir::Return::Success, "Image detach failed");
    }
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}