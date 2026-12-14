#pragma once

#include "session_selection.hpp"

#include <optional>

namespace gige_mel::selection {

inline constexpr char deployment_config_env[] = "GIGE_MEL_DEPLOYMENT_CONFIG";
inline constexpr std::string_view legacy_instance = "synthetic";
inline constexpr std::size_t deployment_max_bytes = 64 * 1024;
inline constexpr std::size_t deployment_max_instances = 64;
inline constexpr std::size_t deployment_max_id_bytes = 255;
inline constexpr std::size_t deployment_max_path_bytes = 4095;

struct DeploymentInstance {
    SessionSelection session;
    std::optional<std::string> profile_module;
};

/// Read once and validate the entire snapshot before returning just the exact
/// requested row. Never loads modules or constructs backends.
backend::Result<DeploymentInstance> read_deployment(std::string_view absolute_path, std::string_view instance);

/// Bind the selected session using an already-composed catalog; module
/// admission must have been handled by the caller. Errors are log-safe.
backend::Result<SelectedSession> select_deployment(const BackendCatalog&, SessionSelection);

/// Fixed-catalog composition (no external modules).
backend::Result<SelectedSession> resolve_deployment(const BackendCatalog&, std::string_view absolute_path,
                                                   std::string_view instance);

} // namespace gige_mel::selection