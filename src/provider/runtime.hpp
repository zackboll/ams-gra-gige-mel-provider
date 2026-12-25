#pragma once

#include "mel_types.hpp"
#include <gige_mel/task_execution.hpp>
#include <mel/library/CompletedBIT.h>
#include <irmel/library/irmel-types/BadPixelList.h>
#include <array>
#include <atomic>
#include <mutex>
#include <optional>
#include <vector>

namespace gige_mel {
namespace [[gnu::visibility("hidden")]] provider_detail {

class ChannelCore;
class ControlImpl;
class C2ChannelImpl;
class HostBuffer;
struct StreamState;
struct ImageTransport;
struct PreparedImageGroup;

/** @brief Shared state of one provider manager session, not one Control attachment.
 *
 * The manager, Control, attached or retained channels, and active worker state
 * can all pin this object. A successfully initialized device stays open across
 * channel detach and Control replacement. Host buffers retain only the affinity
 * token, not this object or the device. Weak publications of Control, channels
 * and registered buffers do not extend their lifetimes. Control retirement
 * empties the receiver slots and joins workers that pin Runtime.
 *
 * State | Synchronization
 * ----- | ---------------
 * Settings, backend identity, backend and affinity | Fixed before publication by the manager
 * Device, camera capabilities, static defect lists and optional LOS/Stack/task declarations | Published at initialization, then fixed
 * Attachment and acquisition ownership changes, memory reservations, LOS subscription IDs, task session and duplicate history | operations
 * Initialization, actual configuration/validity/generation, acquisition publication, tasking flag, diagnostics and retained BIT/subsystem state | state_mutex for snapshots and updates; lifecycle/configuration writers also serialize via operations
 * Control publication, counters | Atomic; counters are sampled individually, not as one atomic tuple
 *
 * The backend task session is uniquely owned here; C2 establishes it and
 * Scheduling uses it. Its presence excludes Image/Stack enable and camera
 * configuration. The published tasking flag is ownership, not physical activity.
 */
struct Runtime {
    ProviderSettings settings;
    std::shared_ptr<backend::ICameraBackend> backend;
    std::string backend_id; // immutable, acquired before any publisher exists
    std::shared_ptr<backend::ICameraDevice> device;
    std::shared_ptr<const int> affinity{std::make_shared<const int>(0)};
    /// Serializes provider mutations. Workers do not acquire it for delivery;
    /// consumer dispatch does not hold it, and lock-taking reentry is rejected.
    std::mutex operations;
    mutable std::mutex state_mutex;
    backend::CameraConfiguration configuration;
    backend::CameraCapabilities camera_capabilities;
    using BadPixelLists = std::vector<std::pair<backend::ImageProductId, ir::BadPixelList>>;
    BadPixelLists bad_pixel_lists; // owned and immutable after init
    const ir::BadPixelList* bad_pixel_list(backend::ImageProductId product) const noexcept {
        const auto found = std::ranges::find(bad_pixel_lists, product, &BadPixelLists::value_type::first);
        return found == bad_pixel_lists.end() ? nullptr : &found->second;
    }
    backend::LosSupport los_support; // immutable after init, before discovery
    backend::StackSupport stack_support;
    backend::TaskExecutionSupport task_support;
    std::unique_ptr<backend::ITaskExecutionSession> task_session; // operations
    std::array<std::uint32_t, 256> task_ids{}; // bounded session duplicate history
    std::size_t task_admissions{0};
    bool tasking_active{false}; // state_mutex; genuine session, not physical activity
    std::vector<std::weak_ptr<HostBuffer>> registered_memory; // operations
    std::uint64_t los_subscription{0}; // operations; never reused across attachments
    std::vector<ImageRepresentationAgreement> image_agreements; // fixed at manager composition
    bool initialized{false};
    // Acquisition authorization, not merely the existence of a readable
    // observation. Once invalidated, timing requires successful exact recovery.
    bool configuration_valid{false};
    backend::StreamTopology topology; // immutable after admission
    backend::IMultiImageTimingConfiguration* timing_device{}; // borrowed from immutable device
    backend::ImageTimingSupport timing_support; // immutable admitted declaration
    // operations for readers that start runs, state_mutex for Health. Invalid
    // configurations retain the latest complete valid observation as history.
    std::shared_ptr<const backend::ImageTimingSnapshot> actual_timing;
    bool timing_in_progress{false}; // state_mutex; no current actual during native writes
    bool legacy_image{false}; // one transport/product, both compatibility IDs
    backend::INavigationSink* navigation_sink{}; // device-wide, borrowed from immutable device
    bool image_navigation_supported() const noexcept { return legacy_image || !navigation_sink; }
    // Admitted once, before discovery, fixed for this initialized manager.
    backend::ImageReceiverCoordination image_coordination{backend::ImageReceiverCoordination::IndependentReceivers};
    backend::IPreparedAcquisitionRetirement* prepared_retirement{}; // borrowed from immutable device
    // Published together under operations and state_mutex; null means no group
    // owns receivers. A cleanup fence is separate from local receiver ownership.
    std::shared_ptr<PreparedImageGroup> prepared_images;
    bool prepared_starting{false}; // Health sees the transition, never staged ownership
    bool prepared_cleanup_fault{false};
    std::optional<backend::PreparedRetirementState> prepared_retirement_state; // state_mutex; last explicit outcome
    std::string prepared_cleanup_diagnostic; // state_mutex; sticky independently of last_error
    // Indexed by admitted transport, not by the numeric StreamId. Mutations
    // hold operations AND state_mutex; Health only takes state_mutex.
    std::vector<std::shared_ptr<ImageTransport>> image_receivers;
    std::weak_ptr<StreamState> stack_acquisition; // state_mutex
    std::uint64_t image_run_token{0}; // operations; fixed topology receiver starts
    std::uint64_t configuration_generation{1};
    std::atomic<std::weak_ptr<ControlImpl>> control;
    bool control_owned{false}; // operations; weak publication can expire before teardown
    std::weak_ptr<ChannelCore> legacy_image_channel; // operations; C2 replies only
    bool acquisition_active_locked() const; // operations or state_mutex
    void begin_prepared_retirement_locked(); // operations, cancels every receiver
    void finish_prepared_retirement_locked(); // operations, after subscription drains
    void observe_prepared_cleanup_locked(); // operations, no state/routing lock on adapter entry
    void retire_prepared_locked(PreparedImageGroup& group, bool admitted); // operations, workers already cancelled
    void record_prepared_cleanup_fault(const char* message);
    std::string diagnostic_locked() const; // state_mutex
    std::atomic<std::uint64_t> delivered{0}, dropped{0}, rejected{0}, callback_failures{0}, stream_failures{0};
    std::string last_error;
    // Manager lifetime; bounded latest completion and two category observations.
    std::shared_ptr<const mel::CompletedBIT> completed_bit;
    std::array<std::optional<std::chrono::nanoseconds>, 2> fault_observations;
    // Manager lifetime, guarded by state_mutex. bit_revision is committed with
    // completed_bit/fault_observations; subsystem_sequence is consumed only by a
    // successfully prepared SubsystemStatusResp. Zero is the initial state.
    std::uint32_t bit_revision{0};
    std::uint32_t subsystem_sequence{0};

    /// At last owner release, retire a residual task session and attempt device
    /// close. Neither the close result nor an exception from close is propagated.
    ~Runtime();

    /// Replace diagnostic history under state_mutex; this is not current Health
    /// state. Do not call with state_mutex held. Preparing the message may throw.
    void report(std::string message);
};

} // namespace provider_detail
} // namespace gige_mel
