#include "runtime.hpp"
#include "stream_state.hpp"
#include <algorithm>

namespace gige_mel {
namespace [[gnu::visibility("hidden")]] provider_detail {

bool Runtime::acquisition_active_locked() const {
    return prepared_images || !stack_acquisition.expired() || std::any_of(image_receivers.begin(), image_receivers.end(),
        [](const auto& receiver) { return static_cast<bool>(receiver); });
}

void PreparedImageGroup::cancel() noexcept {
    if (cancellation_requested.exchange(true)) return;
    for (const auto& receiver : receivers) if (receiver->stream) receiver->stream->request_stop();
}

void PreparedImageGroup::join() noexcept {
    for (const auto& receiver : receivers) if (receiver->worker.joinable()) {
        // A self-retiring worker has relinquished its callback reservation and
        // current source lease; its next loop check sees the retiring phase.
        if (receiver->worker.get_id() == std::this_thread::get_id()) receiver->worker.detach();
        else receiver->worker.join();
    }
}

void Runtime::begin_prepared_retirement_locked() {
    if (!prepared_images || prepared_images->phase == PreparedImageGroup::Phase::retiring) return;
    {
        std::lock_guard lock(state_mutex);
        prepared_images->phase = PreparedImageGroup::Phase::retiring;
    }
    prepared_images->cancel();
}

void Runtime::record_prepared_cleanup_fault(const char* message) {
    std::lock_guard lock(state_mutex);
    prepared_cleanup_fault = true;
    try {
        if (!prepared_cleanup_diagnostic.empty()) prepared_cleanup_diagnostic += "; ";
        prepared_cleanup_diagnostic += message;
    } catch (...) { /* retain the fence even if diagnostics cannot allocate */ }
}

std::string Runtime::diagnostic_locked() const {
    if (!prepared_cleanup_fault) return last_error;
    return last_error + (last_error.empty() ? "" : "; ") + "Prepared acquisition cleanup: " + prepared_cleanup_diagnostic;
}

void Runtime::observe_prepared_cleanup_locked() {
    try {
        auto status = dynamic_cast<const backend::IImageReceiverCoordination&>(*device).prepared_retirement_status();
        if (!status) record_prepared_cleanup_fault(status.error().message.c_str());
    } catch (...) { record_prepared_cleanup_fault("adapter could not report its retirement outcome"); }
}

void Runtime::retire_prepared_locked(PreparedImageGroup& group, bool admitted) {
    group.join();
    if (group.retirement && admitted) {
        using State = backend::PreparedRetirementState;
        try {
            auto result = group.retirement->retire_prepared_acquisition(group.generation);
            if (!result) record_prepared_cleanup_fault(result.error().message.c_str());
            else {
                const auto& outcome = result.value();
                if (outcome.state != State::retired)
                    record_prepared_cleanup_fault(outcome.diagnostic.empty() ? "native retirement was not confirmed" : outcome.diagnostic.c_str());
                std::lock_guard lock(state_mutex);
                prepared_retirement_state = outcome.state;
            }
        } catch (...) { record_prepared_cleanup_fault("explicit group retirement threw; native outcome unresolved"); }
    }
    for (const auto& receiver : group.receivers) if (receiver->stream) {
        if (!group.retirement) receiver->stream->stop();
        receiver->stream.reset();
    }
}

void Runtime::finish_prepared_retirement_locked() {
    if (!prepared_images) return;
    begin_prepared_retirement_locked();
    const auto group = prepared_images;
    retire_prepared_locked(*group, true);
    observe_prepared_cleanup_locked();
    std::lock_guard lock(state_mutex);
    prepared_images.reset();
}

Runtime::~Runtime() {
    if (task_session) task_session->retire();
    if (device) {
        try { (void)device->close(); } catch (...) { /* destructors must not throw */ }
    }
}

void Runtime::report(std::string message) {
    std::lock_guard lock(state_mutex);
    last_error = std::move(message);
}

} // namespace provider_detail
} // namespace gige_mel
