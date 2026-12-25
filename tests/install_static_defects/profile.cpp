#include "profile.hpp"
#include <gige_mel/static_defect_list.hpp>

namespace b = gige_mel::backend;
namespace {
constexpr b::CameraConfiguration fixed_configuration{4, 3};

b::Error unsupported() { return {b::ErrorCode::unsupported, "discovery-only fixture"}; }

class Device : public b::ICameraDevice {
public:
    b::CameraCapabilities capabilities() const override { return {}; }
    b::Result<b::CameraConfiguration> configuration() const override { return unsupported(); }
    b::Result<b::CameraConfiguration> apply(const b::CameraConfiguration&) override { return unsupported(); }
    b::Result<std::unique_ptr<b::IFrameStream>> create_stream() override { return unsupported(); }
    b::Status close() override { return {}; }
    b::Result<b::StreamTopology> stream_topology() const override {
        return b::StreamTopology{{{{1}}}, {{{7}, {1}, b::mono8, fixed_configuration, {}, {}}}};
    }
};

class ProfiledDevice final : public Device, public b::IStaticDefectListSource {
public:
    b::StaticDefectList static_defect_list(b::ImageProductId id) const noexcept override {
        return {{7}, fixed_configuration, b::mono8,
            id.value == 7 ? b::StaticDefectListState::populated : b::StaticDefectListState::unknown, pixels};
    }
private:
    static constexpr std::array<b::StaticDefectPixel, 2> pixels{{{2, 3}, {0, 1}}};
};

class Backend final : public b::ICameraBackend {
public:
    explicit Backend(bool selected) : selected_(selected) {}
    std::string_view id() const noexcept override { return "external-static-defect-fixture"; }
    b::Result<std::vector<b::DeviceInfo>> enumerate() override { return unsupported(); }
    b::Result<std::shared_ptr<b::ICameraDevice>> open(std::string_view id) override {
        if (id != "fixture") return b::Error{b::ErrorCode::not_found, "expected the explicitly selected fixture"};
        if (selected_) return std::shared_ptr<b::ICameraDevice>{std::make_shared<ProfiledDevice>()};
        return std::shared_ptr<b::ICameraDevice>{std::make_shared<Device>()};
    }
private:
    bool selected_;
};
} // namespace

std::shared_ptr<b::ICameraBackend> make_fixture_backend(bool supply_defects) {
    return std::make_shared<Backend>(supply_defects);
}