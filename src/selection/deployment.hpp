#pragma once

#include "session_selection.hpp"

namespace gige_mel::selection {

inline constexpr char deployment_config_env[] = "GIGE_MEL_DEPLOYMENT_CONFIG";
inline constexpr std::string_view legacy_instance = "synthetic";
inline constexpr std::size_t deployment_max_bytes = 64 * 1024;
inline constexpr std::size_t deployment_max_instances = 64;
inline constexpr std::size_t deployment_max_id_bytes = 255;

/// Validate an entire owned snapshot before selecting an exact instance.
/// Only the selected row is checked against the supplied catalog. This binds
/// an independent backend but does not open the device or qualify its format.
/// Errors contain bounded diagnostic text, never raw input or a file path.
backend::Result<SelectedSession> resolve_deployment(const BackendCatalog&, std::string_view absolute_path,
                                                    std::string_view instance);

} // namespace gige_mel::selection