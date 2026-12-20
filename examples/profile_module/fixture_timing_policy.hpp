#pragma once

// TEST/EXAMPLE-ONLY device-wide timing policy. SDK-free: it names fictional
// fixture features and is not a statement about any physical detector. One
// native rate (Hz) and one native exposure (microseconds) govern every product.
#include <gige_mel/profile/image_timing.hpp>
#include <gige_mel/profile/mono_free_running.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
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
        if (auto ok = constraints(rate.value(), rate_, "Hz"); !ok) return ok.error();
        if (auto ok = constraints(exposure.value(), exposure_, "us"); !ok) return ok.error();
        auto hz = observed_rate(rate.value());
        if (!hz) return hz.error();
        auto ns = observed_exposure(exposure.value());
        if (!ns) return ns.error();
        if (!fits_period(hz.value(), ns.value()))
            return b::Error{b::ErrorCode::io_error, "Observed exposure exceeds the observed frame period"};
        b::ImageTimingSnapshot snapshot;
        for (const auto& entry : support_) snapshot.push_back({entry.product, hz.value(), ns.value()});
        return snapshot;
    }

    b::Status apply(p::ImageTimingAccess& a, const b::ImageTimingSnapshot& desired) const {
        if (desired.empty() || desired.size() != support_.size())
            return b::Error{b::ErrorCode::invalid_argument, "Expected one timing entry per fixture product"};
        const auto& want = desired.front();
        for (const auto& entry : support_) {
            const auto count = std::ranges::count(desired, entry.product, &b::ProductTiming::product);
            const auto* value = b::find_image_timing(desired, entry.product);
            if (count != 1 || !value || value->frame_rate_hz != want.frame_rate_hz || value->exposure != want.exposure)
                return b::Error{b::ErrorCode::invalid_argument, "Invalid fixture product identities or unequal device-wide timing"};
        }
        auto rate_native = mono::frame_rate_to_native(want.frame_rate_hz);
        if (!rate_native) return rate_native.error();
        auto exposure_native = mono::exposure_to_native(want.exposure);
        if (!exposure_native) return exposure_native.error();
        const auto round_trip = mono::exposure_from_native(exposure_native.value(), exposure_);
        if (!round_trip || round_trip.value() != want.exposure)
            return b::Error{b::ErrorCode::invalid_argument, "Requested exposure cannot be represented exactly in native units"};
        if (!fits_period(want.frame_rate_hz, want.exposure))
            return b::Error{b::ErrorCode::invalid_argument, "exposure exceeds the requested frame period; nothing was written"};
        if (auto ok = a.check(); !ok) return ok;
        auto rate = a.device.read_float_feature(rate_, df::ReadAccess::read_write);
        if (!rate) return rate.error();
        auto exposure = a.device.read_float_feature(exposure_, df::ReadAccess::read_write);
        if (!exposure) return exposure.error();
        if (auto ok = constraints(rate.value(), rate_, "Hz"); !ok) return ok;
        if (auto ok = constraints(exposure.value(), exposure_, "us"); !ok) return ok;
        if (auto ok = member(rate.value(), rate_native.value(), rate_, b::ErrorCode::invalid_argument); !ok) return ok;
        if (auto ok = member(exposure.value(), exposure_native.value(), exposure_, b::ErrorCode::invalid_argument); !ok) return ok;
        const auto hz = observed_rate(rate.value());
        const auto ns = observed_exposure(exposure.value());
        const bool can_write_rate = ns && fits_period(want.frame_rate_hz, ns.value());
        const bool can_write_exposure = hz && fits_period(hz.value(), want.exposure);
        if (!can_write_rate && !can_write_exposure) return unsafe_order();
        // Repair the invalid field first if possible. For two valid choices,
        // retain the normal fixture ordering (lengthen the period first).
        const bool rate_first = can_write_rate && (!can_write_exposure || want.frame_rate_hz < hz.value());
        const auto write = [&](bool set_rate) -> b::Status {
            const auto& feature = set_rate ? rate_ : exposure_;
            const auto& other = set_rate ? exposure_ : rate_;
            const auto value = set_rate ? rate_native.value() : exposure_native.value();
            if (auto ok = a.before_write(feature); !ok) return ok;
            auto fresh = a.device.read_float_feature(feature, df::ReadAccess::read_write);
            if (!fresh) return fresh.error();
            auto untouched = a.device.read_float_feature(other, df::ReadAccess::readable);
            if (!untouched) return untouched.error();
            if (auto ok = constraints(fresh.value(), feature, set_rate ? "Hz" : "us"); !ok) return ok;
            if (auto ok = constraints(untouched.value(), other, set_rate ? "us" : "Hz"); !ok) return ok;
            if (auto ok = member(fresh.value(), value, feature, b::ErrorCode::invalid_argument); !ok) return ok;
            if (set_rate) {
                auto effective_ns = observed_exposure(untouched.value());
                if (!effective_ns || !fits_period(want.frame_rate_hz, effective_ns.value())) return unsafe_order();
            } else {
                auto effective_hz = observed_rate(untouched.value());
                if (!effective_hz || !fits_period(effective_hz.value(), want.exposure)) return unsafe_order();
            }
            if (auto ok = a.check(); !ok) return ok;
            return a.device.write_float(feature, value);
        };
        if (auto ok = write(rate_first); !ok) return ok;
        if (auto ok = write(!rate_first); !ok) return ok;
        return a.check();
    }
private:
    static bool fits_period(std::uint32_t rate, std::chrono::nanoseconds exposure) {
        return exposure.count() <= 1'000'000'000LL / rate; // both quantities already validated positive
    }
    static b::Error unsafe_order() {
        return {b::ErrorCode::invalid_state, "Cannot establish a safe intermediate fixture timing pair"};
    }
    static b::Status constraints(const df::FloatFeature& f, const std::string& name, std::string_view unit) {
        // The two named fixture features have known conversion semantics even
        // if no unit is advertised. Reject contradictory unit declarations.
        if (f.unit && !f.unit->empty() && *f.unit != unit)
            return b::Error{b::ErrorCode::unsupported, name + " has incompatible units: " + *f.unit};
        if (!std::isfinite(f.minimum) || !std::isfinite(f.maximum) || f.minimum < 0 || f.maximum < f.minimum)
            return b::Error{b::ErrorCode::unsupported, name + " has invalid native bounds"};
        if (f.increment && (!std::isfinite(*f.increment) || *f.increment <= 0))
            return b::Error{b::ErrorCode::unsupported, name + " has an invalid native increment"};
        return {};
    }
    static b::Status member(const df::FloatFeature& f, double value, const std::string& name, b::ErrorCode code) {
        if (!(value >= f.minimum && value <= f.maximum))
            return b::Error{code, name + " is outside the native bounds"};
        if (f.increment) {
            const auto step = static_cast<long double>(*f.increment);
            const auto steps = (static_cast<long double>(value) - f.minimum) / step;
            // Account for the binary64 representation of the grid operands,
            // but refuse if that error leaves step membership indeterminate.
            const auto tolerance = 4 * std::numeric_limits<double>::epsilon() *
                std::max({1.0L, std::abs(steps), std::abs(static_cast<long double>(value) / step)});
            if (!std::isfinite(steps) || tolerance >= 0.125L || std::abs(steps - std::round(steps)) > tolerance)
                return b::Error{code, name + " is not on a verifiable native increment grid"};
        }
        return {};
    }
    b::Result<std::uint32_t> observed_rate(const df::FloatFeature& rate) const {
        auto hz = mono::frame_rate_from_native(rate.value, rate_);
        if (!hz) return hz.error();
        if (auto ok = member(rate, rate.value, rate_, b::ErrorCode::io_error); !ok) return ok.error();
        return hz;
    }
    b::Result<std::chrono::nanoseconds> observed_exposure(const df::FloatFeature& exposure) const {
        auto ns = mono::exposure_from_native(exposure.value, exposure_);
        if (!ns) return ns.error();
        if (auto ok = member(exposure, exposure.value, exposure_, b::ErrorCode::io_error); !ok) return ok.error();
        return ns;
    }
    const std::string rate_, exposure_;
    b::ImageTimingSupport support_;
};

} // namespace fixture_timing_policy