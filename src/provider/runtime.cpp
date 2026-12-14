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

void PreparedImageGroup::join_and_stop() noexcept {
    for (const auto& receiver : receivers) if (receiver->worker.joinable()) {
        // A self-retiring worker has relinquished its callback reservation and
        // current source lease; its next loop check sees the retiring phase.
        if (receiver->worker.get_id() == std::this_thread::get_id()) receiver->worker.detach();
        else receiver->worker.join();
    }
    for (const auto& receiver : receivers) if (receiver->stream) {
        receiver->stream->stop();
        receiver->stream.reset();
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

void Runtime::observe_prepared_cleanup_locked() {
    const auto record_failure = [&](const char* message) {
        std::lock_guard lock(state_mutex);
        prepared_cleanup_fault = true;
        try {
            if (!last_error.empty()) last_error += "; ";
            last_error += "Prepared acquisition cleanup: ";
            last_error += message;
        } catch (...) { /* retain the fence even if diagnostics cannot allocate */ }
    };
    try {
        auto status = dynamic_cast<const backend::IImageReceiverCoordination&>(*device).prepared_retirement_status();
        if (!status) record_failure(status.error().message.c_str());
    } catch (...) { record_failure("adapter could not report its retirement outcome"); }
}

void Runtime::finish_prepared_retirement_locked() {
    if (!prepared_images) return;
    begin_prepared_retirement_locked();
    const auto group = prepared_images;
    group->join_and_stop();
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
