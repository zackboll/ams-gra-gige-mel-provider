#include "test_hooks.hpp"

#if defined(GIGE_MEL_PROVIDER_TEST_SEAMS)
namespace gige_mel {
namespace [[gnu::visibility("hidden")]] provider_detail {

constinit thread_local test_seams::UnsupportedStatusHook unsupported_status_hook = nullptr;
constinit thread_local void* unsupported_status_hook_context = nullptr;
constinit thread_local test_seams::ConfigurationResponseHook configuration_response_hook = nullptr;
constinit thread_local void* configuration_response_hook_context = nullptr;
constinit thread_local test_seams::TaskHook task_hook = nullptr;
constinit thread_local void* task_hook_context = nullptr;
constinit thread_local test_seams::DiscoveryHook discovery_hook = nullptr;
constinit thread_local void* discovery_hook_context = nullptr;
std::atomic<test_seams::StackHook> stack_hook{nullptr};
std::atomic<void*> stack_hook_context{nullptr};
constinit thread_local test_seams::ImageStartupHook image_startup_hook = nullptr;
std::atomic<test_seams::ImageAdmissionHook> image_admission_hook{nullptr};
std::atomic<void*> image_admission_context{nullptr};

} // namespace provider_detail
} // namespace gige_mel

namespace gige_mel::test_seams {
using namespace provider_detail;
void set_unsupported_status_hook(UnsupportedStatusHook hook, void* context) noexcept {
    unsupported_status_hook = hook;
    unsupported_status_hook_context = context;
}
void set_configuration_response_hook(ConfigurationResponseHook hook, void* context) noexcept {
    configuration_response_hook = hook;
    configuration_response_hook_context = context;
}
void set_stack_hook(StackHook hook, void* context) noexcept {
    stack_hook_context = context;
    stack_hook = hook;
}
void set_task_hook(TaskHook hook, void* context) noexcept {
    task_hook = hook;
    task_hook_context = context;
}
void set_discovery_hook(DiscoveryHook hook, void* context) noexcept {
    discovery_hook = hook;
    discovery_hook_context = context;
}
void set_image_startup_hook(ImageStartupHook hook) noexcept { image_startup_hook = hook; }
void set_image_admission_hook(ImageAdmissionHook hook, void* context) noexcept {
    image_admission_context = context;
    image_admission_hook = hook;
}
} // namespace test_seams
#endif
