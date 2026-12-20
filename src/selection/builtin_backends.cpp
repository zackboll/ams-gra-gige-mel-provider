#include "builtin_backends.hpp"
#include <gige_mel/profile/profile_module.hpp>

#ifdef GIGE_MEL_SELECT_ARAVIS
#include "backends/aravis/aravis_backend.hpp"
#endif
#ifdef GIGE_MEL_SELECT_PLEORA
#include "backends/pleora/pleora_backend.hpp"
#endif

namespace gige_mel::selection {
namespace b = backend;
namespace m = b::profiles::module;

backend::Result<BackendCatalog> make_builtin_catalog(const std::vector<LoadedProfile>& modules) {
    auto base = make_synthetic_catalog();
    if (!base) return base.error();
    auto catalog = std::move(base).value();
    [[maybe_unused]] const auto compatible = [&](std::uint32_t bit) {
        std::vector<std::string> ids{std::string(mono_free_running_v1)};
        for (const auto& module : modules)
            if (module.compatible_backends & bit) ids.emplace_back(module.profile->id());
        return ids;
    };
    for (const auto& module : modules) {
        auto registered = register_loaded_profile(catalog, module);
        if (!registered) return registered.error();
    }
#ifdef GIGE_MEL_SELECT_ARAVIS
    auto aravis = catalog.register_backend(std::string(b::aravis::backend_id), compatible(m::aravis),
                                           [](BackendCatalog::Profile p) { return b::aravis::make_backend(std::move(p)); });
    if (!aravis) return aravis.error();
#endif
#ifdef GIGE_MEL_SELECT_PLEORA
    auto pleora = catalog.register_backend(std::string(b::pleora::backend_id), compatible(m::pleora),
                                           [](BackendCatalog::Profile p) { return b::pleora::make_backend(std::move(p)); });
    if (!pleora) return pleora.error();
#endif
    return catalog;
}

b::Result<SelectedSession> select_builtin_deployment(DeploymentInstance entry) {
    const auto& id = entry.session.backend_id;
    std::uint32_t module_backend = 0;
    if (id != "synthetic") {
#ifdef GIGE_MEL_SELECT_ARAVIS
        if (id == b::aravis::backend_id) {
            if (b::aravis::runtime_version() != b::aravis::compiled_version())
                return b::Error{b::ErrorCode::unsupported, "incompatible Aravis runtime version"};
            module_backend = m::aravis;
        }
#endif
#ifdef GIGE_MEL_SELECT_PLEORA
        if (id == b::pleora::backend_id) {
            if (b::pleora::runtime_version() != b::pleora::compiled_version())
                return b::Error{b::ErrorCode::unsupported, "incompatible Pleora runtime version"};
            module_backend = m::pleora;
        }
#endif
        if (!module_backend)
            return b::Error{b::ErrorCode::not_found, "selected deployment backend is unavailable"};
    }

    std::vector<LoadedProfile> modules;
    if (entry.profile_module) {
        if (!module_backend)
            return b::Error{b::ErrorCode::unsupported, "external deployment profiles require a native backend"};
        if (entry.session.profile_id == mono_free_running_v1)
            return b::Error{b::ErrorCode::unsupported, "external deployment profiles cannot replace a built-in profile"};
        auto loaded = load_profile_module(*entry.profile_module);
        if (!loaded)
            return b::Error{loaded.error().code, "could not admit the selected deployment profile module"};
        if (loaded.value().profile->id() != entry.session.profile_id)
            return b::Error{b::ErrorCode::unsupported, "deployment profile module ID does not match the selected profile"};
        if (!(loaded.value().compatible_backends & module_backend))
            return b::Error{b::ErrorCode::unsupported, "deployment profile module is incompatible with the selected backend"};
        modules.push_back(std::move(loaded).value());
    }
    auto catalog = make_builtin_catalog(modules);
    if (!catalog)
        return b::Error{catalog.error().code, "could not compose the deployment backend catalog"};
    return select_deployment(catalog.value(), std::move(entry.session));
}

} // namespace gige_mel::selection
