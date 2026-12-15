#pragma once

// TEST/EXAMPLE-ONLY device-wide timing policy. SDK-free: it names fictional
// fixture features and is not a statement about any physical detector. One
// native rate (Hz) and one native exposure (microseconds) govern every product.
#include "profiles/image_timing.hpp"
#include "profiles/mono_free_running.hpp"

#include <string>

namespace fixture_timing_policy {
namespace b = gige_mel::backend;
namespace p = b::profiles;
namespace mono = p::mono_free_running;
namespace df = b::device_features;

class DeviceWideTiming final {
public:
    DeviceWideTiming(std::vector<b::ImageProductId> products, std::string rate, std::string exposure)
        : rate_(std::move(rate)), exposure_(std::move(exposure)) {
        for (const auto id : products) support_.push_back({id, b::TimingControl::device, b::TimingControl::device});
    }
    const b::ImageTimingSupport& support() const noexcept { return support_; }

    b::Result<b::ImageTimingSnapshot> read(p::ImageTimingAccess& a) const {
        if (auto ok = a.check(); !ok) return ok.error();
        auto rate = a.device.read_float_feature(rate_, df::ReadAccess::readable);
        if (!rate) return rate.error();
        auto exposure = a.device.read_float_feature(exposure_, df::ReadAccess::readable);
        if (!exposure) return exposure.error();
        if (auto ok = a.check(); !ok) return ok.error();
        auto hz = mono::frame_rate_from_native(rate.value().value, rate_);
        if (!hz) return hz.error();
        auto ns = mono::exposure_from_native(exposure.value().value, exposure_);
        if (!ns) return ns.error();
        b::ImageTimingSnapshot snapshot;
        for (const auto& entry : support_) snapshot.push_back({entry.product, hz.value(), ns.value()});
        return snapshot;
    }

    b::Status apply(p::ImageTimingAccess& a, const b::ImageTimingSnapshot& desired) const {
        // Caller has validated identities and sharing; one entry is the device value.
        if (desired.empty()) return b::Error{b::ErrorCode::invalid_argument, "empty timing request; nothing was written"};
        const auto& want = desired.front();
        auto rate_native = mono::frame_rate_to_native(want.frame_rate_hz);
        if (!rate_native) return rate_native.error();
        auto exposure_native = mono::exposure_to_native(want.exposure);
        if (!exposure_native) return exposure_native.error();
        // Fixture relationship, validated before writes: exposure fits one period.
        if (want.exposure.count() > 1'000'000'000LL / want.frame_rate_hz)
            return b::Error{b::ErrorCode::invalid_argument, "exposure exceeds the requested frame period; nothing was written"};
        auto rate = a.device.read_float_feature(rate_, df::ReadAccess::read_write);
        if (!rate) return rate.error();
        auto exposure = a.device.read_float_feature(exposure_, df::ReadAccess::read_write);
        if (!exposure) return exposure.error();
        const auto in_range = [](const df::FloatFeature& f, double v) { return v >= f.minimum && v <= f.maximum; };
        if (!in_range(rate.value(), rate_native.value()) || !in_range(exposure.value(), exposure_native.value()))
            return b::Error{b::ErrorCode::invalid_argument, "requested timing is outside fresh native bounds; nothing was written"};
        // A longer period first permits a longer exposure; otherwise shorten exposure first.
        const bool rate_first = rate_native.value() < rate.value().value;
        const auto write = [&](const std::string& feature, double value) -> b::Status {
            if (auto ok = a.before_write(feature); !ok) return ok;
            auto fresh = a.device.read_float_feature(feature, df::ReadAccess::read_write);
            if (!fresh) return fresh.error();
            if (!in_range(fresh.value(), value))
                return b::Error{b::ErrorCode::invalid_argument, feature + " fresh bounds exclude the request"};
            return a.device.write_float(feature, value);
        };
        for (const bool first_rate : {rate_first, !rate_first}) {
            auto status = first_rate ? write(rate_, rate_native.value()) : write(exposure_, exposure_native.value());
            if (!status) return status;
        }
        return a.check();
    }
private:
    const std::string rate_, exposure_;
    b::ImageTimingSupport support_;
};

} // namespace fixture_timing_policy