#include "profile.hpp"
#include <gige_mel/provider.hpp>
#include <irmel/library/image/ImageChannel.h>
#include <irmel/library/irmel-types/ImageListener.h>
#include <iostream>
#include <stdexcept>

namespace ir = ams::iface::irmel;
namespace {
class Listener final : public ir::ImageListener {
public:
    void onImage(const ir::Channel&, const ir::FrameHeader&, std::shared_ptr<ir::Buffer>) override {}
};

void require(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}

void exercise(bool supplied) {
    auto manager = gige_mel::make_api_manager({.instance = "installed-defects", .device_id = "fixture"},
                                              make_fixture_backend(supplied));
    auto control = ir::getControl("installed-defects", manager);
    require(control && control->init("") == ir::Return::Success, "init failed");
    const auto& caps = control->getCapabilities();
    const auto image_cap = std::ranges::find_if(caps, [](const auto& c) {
        return c.getChannelTypes().front() == ir::ChannelType::IRSTImage;
    });
    require(image_cap != caps.end(), "Image missing");
    require(image_cap->getChannelMetadataCapabilities().contains(ir::ChannelMetadataCapabilityType::BadPixelList) == supplied,
            "unexpected defect capability");
    ir::Config config;
    config.setChannelType(ir::ChannelType::IRSTImage);
    config.setChanID(image_cap->getChanID());
    config.setImgLstnr(std::make_shared<Listener>());
    const auto image = std::dynamic_pointer_cast<ir::ImageChannel>(control->attachChannel(config));
    require(static_cast<bool>(image), "Image attach failed");
    unsigned calls = 0;
    bool exact = false;
    const auto result = image->registerMetadataCallback(std::function<void(ir::Channel&, const ir::BadPixelList*)>{
        [&](auto& channel, auto* payload) {
            ++calls;
            if (!payload) return;
            const auto& p = payload->getBadPixelList();
            exact = &channel == image.get() && payload->getBadPixelCount() == 2 &&
                payload->getSize() == 2 * sizeof(ir::BadPixel) && p.size() == 2 &&
                p[0].getRow() == 2 && p[0].getCol() == 3 && p[0].getReason() == ir::BadPixelReason::Unknown &&
                p[1].getRow() == 0 && p[1].getCol() == 1 && p[1].getReason() == ir::BadPixelReason::Unknown;
        }});
    require(result == (supplied ? ir::Return::Success : ir::Return::NotSupported), "bad registration result");
    require(calls == (supplied ? 1u : 0u) && exact == supplied, "incorrect snapshot");
    require(control->detachChannel(image) == ir::Return::Success, "detach failed");
}
} // namespace

int main() try {
    exercise(false);
    exercise(true);
    std::cout << "INSTALLED_STATIC_DEFECTS_COMPLETE\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}