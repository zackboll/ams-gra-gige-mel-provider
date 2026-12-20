#pragma once

#include <gige_mel/profile/image_field_of_view.hpp>
#include <tuple>

namespace gige_mel::backend::profiles {
namespace detail {

class LegacyOptics : public IImageFieldOfViewSource {
public:
    explicit LegacyOptics(std::shared_ptr<const IProfileImageFieldOfView> handler) : handler_(std::move(handler)) {}
    Result<ImageFieldOfView> image_field_of_view(const CameraConfiguration& c) const override {
        return handler_->image_field_of_view(c);
    }
private:
    const std::shared_ptr<const IProfileImageFieldOfView> handler_;
};

class ProductOptics : public IProductImageFieldOfViewSource {
public:
    explicit ProductOptics(std::shared_ptr<const IProfileProductImageFieldOfView> handler) : handler_(std::move(handler)) {}
    Result<std::optional<ImageFieldOfView>> product_image_field_of_view(
        ImageProductId product, const CameraConfiguration& c) const override {
        return handler_->product_image_field_of_view(product, c);
    }
private:
    const std::shared_ptr<const IProfileProductImageFieldOfView> handler_;
};

template<class Device, class... Optics>
class DeviceWithOptics final : public Device, public Optics... {
public:
    template<class... Handlers, class... Args>
    DeviceWithOptics(std::tuple<Handlers...> handlers, Args&&... args)
        : Device(std::forward<Args>(args)...), Optics(std::move(std::get<Handlers>(handlers)))... {}
};

} // namespace detail

// Build the native device itself, not a second device delegating to it. All
// register and concrete-device cross-casts therefore continue to work. Retain
// both aliases before forwarding constructor arguments that may move state.
template<class Device, class... Args>
std::shared_ptr<Device> make_device_with_profile_optics(
    const std::shared_ptr<const ICameraProfileState>& state, Args&&... args) {
    auto legacy = retain_image_field_of_view(state);
    auto product = retain_product_image_field_of_view(state);
    using detail::DeviceWithOptics, detail::LegacyOptics, detail::ProductOptics;
    if (legacy && product)
        return std::make_shared<DeviceWithOptics<Device, LegacyOptics, ProductOptics>>(
            std::tuple{std::move(legacy), std::move(product)}, std::forward<Args>(args)...);
    if (legacy)
        return std::make_shared<DeviceWithOptics<Device, LegacyOptics>>(
            std::tuple{std::move(legacy)}, std::forward<Args>(args)...);
    if (product)
        return std::make_shared<DeviceWithOptics<Device, ProductOptics>>(
            std::tuple{std::move(product)}, std::forward<Args>(args)...);
    return std::make_shared<Device>(std::forward<Args>(args)...);
}

} // namespace gige_mel::backend::profiles