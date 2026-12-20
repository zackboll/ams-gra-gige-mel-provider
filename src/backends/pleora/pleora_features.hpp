#pragma once

// Private adapter implementation, never installed.
#include <gige_mel/profile/device_features.hpp>
#include <PvGenParameterArray.h>
#include <PvResult.h>
#include <GenApi/GenApi.h>

namespace gige_mel::backend::pleora {

Error native_error(const PvResult& result, std::string_view operation);
Status checked(const PvResult& result, std::string_view operation);

// Borrowed native view used only while the caller owns the device lifetime
// and operation lock (or exclusive, unpublished open). Feature aliases and
// camera policy live in the profile.
class Features final : public device_features::IDeviceFeatures {
public:
    explicit Features(PvGenParameterArray& parameters) : parameters_(&parameters), nodes_(parameters.GetNodeMap()) {}
    // Internal borrowed-map seam for original XML tests; commands still require eBUS.
    explicit Features(PV_GENAPI_NS::INodeMap& nodes) : nodes_(&nodes) {}
    Result<bool> implemented(std::string_view name) override;
    Result<std::int64_t> read_integer(std::string_view name) override;
    Result<device_features::IntegerFeature> read_integer_feature(
        std::string_view name, device_features::ReadAccess access) override;
    Result<device_features::FloatFeature> read_float_feature(
        std::string_view name, device_features::ReadAccess access) override;
    Result<std::int64_t> read_enum_value(std::string_view name) override;
    Result<std::string> read_string_or_enum(std::string_view name) override;
    Result<bool> read_boolean(std::string_view name) override;
    Result<bool> enum_entry_available(std::string_view name, std::string_view entry) override;
    Status write_integer(std::string_view name, std::int64_t value) override;
    Status write_float(std::string_view name, double value) override;
    Status command(std::string_view name);
    Result<std::int64_t> read_selector(std::string_view name);
    Status write_selector(std::string_view name, std::int64_t value);
private:
    Result<PV_GENAPI_NS::INode*> parameter(std::string_view name, bool readable, bool writable);
    PvGenParameterArray* parameters_{nullptr};
    PV_GENAPI_NS::INodeMap* nodes_;
};

} // namespace gige_mel::backend::pleora
