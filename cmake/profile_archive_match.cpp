#include "profile_build_identity.hpp"

namespace gige_mel::profile_archive_detail {
template <unsigned N>
struct BuildIdentity {
    char bytes[N]{};
    constexpr BuildIdentity(const char (&text)[N]) {
        for (unsigned i = 0; i < N; ++i) bytes[i] = text[i];
    }
};

// Hidden ELF symbols must resolve within the linked module. The identity in
// the mangled name comes from the actual compilation on each side.
template <BuildIdentity>
[[gnu::visibility("hidden")]] void require_matching_profile_archive() noexcept;

#ifdef GIGE_MEL_DEFINE_PROFILE_ARCHIVE_ID
template <>
void require_matching_profile_archive<GIGE_MEL_PROFILE_BUILD_ID>() noexcept {}
#else
namespace {
// Keep the relocation even with LTO and section GC. No runtime call or shared
// library lookup is needed; archive resolution is enforced at module link.
[[gnu::used, gnu::retain]] constexpr auto archive_match =
    &require_matching_profile_archive<GIGE_MEL_PROFILE_BUILD_ID>;
}
#endif
} // namespace gige_mel::profile_archive_detail