#pragma once

#include "deployment.hpp"

namespace gige_mel::selection {

/// @brief The single manager composition used by both standard MEL factories.
/// Moves the session's settings, bound backend and its own agreement list into
/// make_api_manager(settings, backend, image_agreements). Performs no device
/// I/O and no representation validation; Control::init remains the single
/// authoritative topology admission.
/// @return A new, independent manager, or null if the provider rejects the
/// settings or backend.
std::shared_ptr<API_Manager> make_session_manager(SelectedSession session);

/// @brief Common-factory composition over an already-composed catalog: read
/// the snapshot once, bind the exact row and compose with make_session_manager.
/// @return The manager or a log-safe error. Never loads external modules.
backend::Result<std::shared_ptr<API_Manager>> make_deployment_manager(
    const BackendCatalog& catalog, std::string_view absolute_path, std::string_view instance);

} // namespace gige_mel::selection
