#include "session_manager.hpp"

namespace gige_mel::selection {
namespace b = backend;

// Kept apart from deployment.cpp: archive consumers that only parse or bind
// (catalog tools and selection tests) do not acquire a provider dependency.
std::shared_ptr<API_Manager> make_session_manager(SelectedSession session) {
    return make_api_manager(std::move(session.settings), std::move(session.backend),
                            std::move(session.image_agreements));
}

b::Result<std::shared_ptr<API_Manager>> make_deployment_manager(
    const BackendCatalog& catalog, std::string_view path, std::string_view instance) {
    auto selected = resolve_deployment(catalog, path, instance);
    if (!selected) return selected.error();
    auto manager = make_session_manager(std::move(selected).value());
    if (!manager) return b::Error{b::ErrorCode::invalid_argument, "provider rejected the selected deployment session"};
    return manager;
}

} // namespace gige_mel::selection
