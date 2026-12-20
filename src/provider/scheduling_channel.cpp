#include "channels.hpp"
#include "channel_core.hpp"
#include "tasking.hpp"
#include "test_hooks.hpp"
#include <irmel/library/scheduling/SchedulingChannel.h>
#include <algorithm>

namespace gige_mel {
namespace [[gnu::visibility("hidden")]] provider_detail {

/** @brief Limited source-backed virtual stare admission, not physical scheduling.
 * Advertised only for a validated task source with bounded history, cancellation
 * and atomic replacement. C2 Operate/TaskSched establishes the Runtime session;
 * Scheduling enable does not. One current task, no queue or metadata worker.
 * Track lists, scan/track execution and execution/schedule/event/performance
 * metadata are unimplemented. No hardware motion, timing or completion is implied.
 */
class SchedulingChannelImpl final : public ChannelCore, public ir::SchedulingChannel {
public:
    using ChannelCore::ChannelCore;
    using ChannelCore::send;
    using ChannelCore::registerMetadataCallback;
    /// TrackListResponse has no NotSupported value; reject in the ErrorOr arm.
    mel::RequestFor<ir::TrackListResponse> send(ir::PrioritizedTrackListCmd) override {
        std::shared_ptr<ControlImpl> control_pin;
        if (const auto error = lifecycle_error(control_pin))
            return failed<ir::TrackListResponse>(mel::ErrorCode::InvalidState, error);
        return failed<ir::TrackListResponse>(mel::ErrorCode::Unsupported, "track lists are unsupported");
    }
    /// Reject live requests with the pinned Return payload; never execute either family.
    mel::RequestFor<ir::Return> exec(ir::IRSTScanTask) override {
        return unsupported_execution();
    }
    mel::RequestFor<ir::Return> exec(ir::IRSTTrackTask) override {
        return unsupported_execution();
    }
    ir::Return registerMetadataCallback(Callback<ir::TaskExecutingRep>) override {
        return unsupported_registration();
    }
    ir::Return registerMetadataCallback(Callback<ir::SchedCreatedRep>) override {
        return unsupported_registration();
    }
    ir::Return registerMetadataCallback(Callback<ir::UpdateTrackListResponse>) override {
        return unsupported_registration();
    }
    ir::Return registerMetadataCallback(Callback<ir::TaskEvents>) override {
        return unsupported_registration();
    }
    ir::Return registerMetadataCallback(Callback<ir::ScanPerformanceReport>) override {
        return unsupported_registration();
    }
    /// Install one admission-acknowledgement slot; no replay or task completion reports.
    ir::Return registerMetadataCallback(Callback<ir::ExecuteTaskAck> callback) override {
        std::shared_ptr<ControlImpl> control_pin;
        if (lifecycle_error(control_pin)) return ir::Return::Fail;
        return register_callback(ack_callback_, std::move(callback));
    }
    /** @brief Admit a virtual stare and atomically replace current work at the source.
     * @param command Immediate only, system time 0 ns, zero priority/precedence,
     * qualified center of zero azimuth/elevation radians (both references
     * Aircraft), and a duration in nanoseconds within the declared inclusive limits.
     * @return Ready Success on source admission, not completion; otherwise an
     * error future with no acknowledgement. Duplicate request IDs (including
     * terminal tasks) and source-declared capacity exhaustion reject without
     * admission; only successful admissions consume history (at most 256 per
     * session). Failed source admission must leave the current task unchanged.
     * New sessions reset history.
     * @note Requires a live TaskSched session and non-callback caller. Pins
     * Control/channel and admits under operations using a cooperative deadline.
     * Any registered ack is reserved before unlocking and delivered inline with
     * command/request IDs. It may delay detach; disable does not drain all sync acks.
     */
    mel::RequestFor<ir::Return> exec(ir::IRSTStareTask command) override {
        std::shared_ptr<ControlImpl> control_pin;
        if (const auto error = lifecycle_error(control_pin))
            return failed<ir::Return>(mel::ErrorCode::InvalidState, error);
        const auto self = shared_from_this();
        const auto info = command.getTaskInfo();
        const auto p = command.getParams();
        const auto center = p.getCenter();
        const ir::ExecuteTaskAck ack(command.getCommandID(), info.getReqId());
        auto result = ready(ir::Return::Success); // allocate before source mutation
        Callback<ir::ExecuteTaskAck> callback;
        {
            std::lock_guard operation(runtime_->operations);
            if (const auto error = task_session_error_locked())
                return failed<ir::Return>(mel::ErrorCode::InvalidState, error);
            const auto& s = runtime_->task_support;
            if (info.getAction() != ir::TaskListAction::Immediate)
                return failed<ir::Return>(mel::ErrorCode::Unsupported, "only Immediate; no queue or embedded abort");
            if (info.getSystemTime() != std::chrono::nanoseconds{0} || info.getPriority() != 0 ||
                info.getPrecedenceWithinPriority() != 0 || center.az != s.azimuth || center.el != s.elevation ||
                p.getCentFrameRefAz() != ir::CoordFrameRef::Aircraft ||
                p.getCentFrameRefEl() != ir::CoordFrameRef::Aircraft ||
                p.getDurationNanoseconds() < s.minimum_duration || p.getDurationNanoseconds() > s.maximum_duration)
                return failed<ir::Return>(mel::ErrorCode::InvalidParameters, "outside qualified virtual stare parameters");
            const auto end = runtime_->task_ids.begin() + static_cast<std::ptrdiff_t>(runtime_->task_admissions);
            if (std::find(runtime_->task_ids.begin(), end, info.getReqId()) != end)
                return failed<ir::Return>(mel::ErrorCode::InvalidId, "duplicate request ID in this session");
            if (runtime_->task_admissions >= s.session_admissions)
                return failed<ir::Return>(mel::ErrorCode::InsufficientLocalResources, "bounded session exhausted; enter Standby");
            // Copy potentially allocating consumer function before source admission.
            { std::lock_guard lock(callback_mutex_); callback = ack_callback_; }
            const auto admitted = task_call([&] { return runtime_->task_session->admit(
                {command.getCommandID(), info.getReqId(), info.getSystemTime(), p.getDurationNanoseconds(),
                 center.az, center.el}, task_deadline()); });
            if (!admitted) {
                runtime_->report(admitted.error().message);
                return failed<ir::Return>(map_error(admitted.error().code), admitted.error().message);
            }
            runtime_->task_ids[runtime_->task_admissions++] = info.getReqId();
            admit_callback(callback); // detach drains reservation before returning
        }
        GIGE_MEL_TASK_SEAM();
        invoke(callback, ack, nullptr, true);
        return result;
    }
    /// Cancel current work under operations with a cooperative deadline; no
    /// targeted ID (the pinned AbortTask exposes none), ack, session retirement
    /// or history reset. Requires a live session outside callbacks; return ready
    /// Success only once cancellation is established by the source. An idle or
    /// terminal task is not cancellable; a failed cancellation leaves session
    /// ownership for retry, Standby or mandatory retirement.
    mel::RequestFor<ir::Return> exec(ir::AbortTask) override {
        // Pinned AbortTask has no accessor: never inspect or claim targeted IDs.
        std::shared_ptr<ControlImpl> control_pin;
        if (const auto error = lifecycle_error(control_pin))
            return failed<ir::Return>(mel::ErrorCode::InvalidState, error);
        const auto self = shared_from_this();
        auto result = ready(ir::Return::Success);
        std::lock_guard operation(runtime_->operations);
        if (const auto error = task_session_error_locked())
            return failed<ir::Return>(mel::ErrorCode::InvalidState, error);
        auto cancelled = task_call([&] { return runtime_->task_session->cancel_current(task_deadline()); });
        if (!cancelled) {
            runtime_->report(cancelled.error().message);
            return failed<ir::Return>(map_error(cancelled.error().code), cancelled.error().message);
        }
        return result;
    }
protected:
    /// Force retirement on disable or detach, without waiting for acknowledgements here.
    void stop_auxiliary_locked() override { retire_tasking(*runtime_); }
private:
    // The atomic attachment check is the decision point for immutable negative
    // capabilities. They need neither the operation lock nor a task session,
    // and must not wait for a source call or a callback drain to return.
    const char* lifecycle_error(std::shared_ptr<ControlImpl>& control_pin) const {
        if (in_provider_callback()) return "submit Scheduling requests outside provider callbacks";
        control_pin = runtime_->control.load().lock();
        if (!control_pin) return "control is closing";
        if (is_detached()) return "channel is detached";
        return nullptr;
    }

    // Mutating paths must recheck attachment under operations. The owned
    // session proves entry through C2's TaskSched and acquisition fences.
    const char* task_session_error_locked() const {
        if (is_detached()) return "channel is detached";
        if (!runtime_->task_session) return "TaskSched session required";
        return nullptr;
    }

    mel::RequestFor<ir::Return> unsupported_execution() const {
        std::shared_ptr<ControlImpl> control_pin;
        if (const auto error = lifecycle_error(control_pin))
            return failed<ir::Return>(mel::ErrorCode::InvalidState, error);
        return ready(ir::Return::NotSupported);
    }

    ir::Return unsupported_registration() const {
        std::shared_ptr<ControlImpl> control_pin;
        return lifecycle_error(control_pin) ? ir::Return::Fail : ir::Return::NotSupported;
    }

    Callback<ir::ExecuteTaskAck> ack_callback_;
};

std::shared_ptr<ChannelCore> make_scheduling_channel(const std::shared_ptr<Runtime>& runtime, const ir::Config& config) {
    return std::make_shared<SchedulingChannelImpl>(runtime, config);
}

} // namespace provider_detail
} // namespace gige_mel
