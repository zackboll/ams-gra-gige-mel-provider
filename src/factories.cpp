#include "provider_internal.hpp"
#include "selection/session_manager.hpp"
#ifdef GIGE_MEL_NATIVE_FACTORY
#include "selection/builtin_backends.hpp"
#endif

#include <cstdio>
#include <cstdlib>

namespace {
void deployment_diagnostic(const char* reason) noexcept {
    // Only trusted diagnostic text reaches stderr; never print configuration
    // bytes, identifiers, paths or arbitrary exception what() strings.
    std::fprintf(stderr, "gige-mel getAPI_Manager: %s\n", reason);
}
}

// These are exactly the upstream loader symbols: C linkage for lookup, C++ ABI
// for strings/shared_ptr. They are not a C-callable provider interface.
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wreturn-type-c-linkage"
#endif
extern "C" __attribute__((visibility("default"))) std::shared_ptr<API_Manager> getAPI_Manager(const std::string& instance) {
    namespace s = gige_mel::selection;
    try {
        if (instance == s::legacy_instance)
            return gige_mel::make_api_manager({}, gige_mel::backend::make_synthetic_backend());
        const auto* path = std::getenv(s::deployment_config_env);
#ifdef GIGE_MEL_NATIVE_FACTORY
        auto entry = s::read_deployment(path ? path : "", instance);
        if (!entry) {
            deployment_diagnostic(entry.error().message.c_str());
            return {};
        }
        auto selected = s::select_builtin_deployment(std::move(entry).value());
        if (!selected) {
            deployment_diagnostic(selected.error().message.c_str());
            return {};
        }
        // The same composition as the common factory: the session's own
        // version 3 agreement list reaches the three-argument overload.
        auto manager = s::make_session_manager(std::move(selected).value());
        if (!manager) deployment_diagnostic("provider rejected the selected deployment session");
        return manager;
#else
        auto catalog = s::make_synthetic_catalog();
        if (!catalog) {
            deployment_diagnostic("could not compose the deployment backend catalog");
            return {};
        }
        auto manager = s::make_deployment_manager(catalog.value(), path ? path : "", instance);
        if (!manager) {
            deployment_diagnostic(manager.error().message.c_str());
            return {};
        }
        return std::move(manager).value();
#endif
    } catch (...) {
        if (instance != s::legacy_instance) deployment_diagnostic("unexpected deployment factory failure");
        return {};
    }
}

namespace ams::iface::irmel {
extern "C" IR_MEL_EXPORT std::shared_ptr<Control> getControl(std::string_view instance, std::shared_ptr<::API_Manager> manager) {
    try { return gige_mel::control_for(instance, manager); } catch (...) { return {}; }
}
extern "C" IR_MEL_EXPORT std::shared_ptr<Buffer> getBuffer(std::string_view instance, std::shared_ptr<::API_Manager> manager) {
    try { return gige_mel::buffer_for(instance, manager); } catch (...) { return {}; }
}
} // namespace ams::iface::irmel
#if defined(__clang__)
#pragma clang diagnostic pop
#endif
