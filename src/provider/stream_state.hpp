#pragma once

#include "runtime.hpp"
#include "host_buffer.hpp"
#include <gige_mel/image_field_of_view.hpp>
#include <irmel/library/irmel-types/ImageListener.h>
#include <latch>
#include <thread>

namespace gige_mel {
namespace [[gnu::visibility("hidden")]] provider_detail {

/// Exclusive Stack acquisition; owned by its channel and receive worker.
struct StreamState {
    std::shared_ptr<Runtime> runtime;
    std::unique_ptr<backend::IStackedImageStream> stack_stream;
    std::shared_ptr<ir::ImageListener> listener;
    std::vector<std::shared_ptr<HostBuffer>> buffers;
    std::uint64_t generation{};
    std::atomic<bool> stopping{false};
    std::atomic<bool> failed{false};
};

/// One enable generation of a single Image attachment. No device/receiver ownership.
struct ImageSubscription {
    std::weak_ptr<ChannelCore> channel;
    std::shared_ptr<ir::ImageListener> listener;
    std::vector<std::shared_ptr<HostBuffer>> buffers;
    backend::ImageFieldOfView field_of_view;
    mel::ComponentLocation location;
    std::atomic<bool> failed{false};
    bool accepting{true}; // channel callback mutex
    bool in_flight{false}; // same; at most one receive owner
};

struct ImageRoute {
    backend::ImageProductDescriptor product; // includes frozen representation and source layout constraints
    backend::ImageLayout layout; // checked, tightly packed MEL destination
    std::shared_ptr<ImageSubscription> subscription; // routing mutex
    bool clock_fault{false}; // routing mutex, requires a fresh run
    // Receive-worker only; independent across products even on the same transport.
    std::optional<std::uint64_t> clock_generation;
    std::optional<std::chrono::nanoseconds> last_timestamp;
};

/// One transport receive owner, regardless of the number of products attached.
/// Runtime owns the published handle until retirement. The worker holds this state
/// across receive and retains Runtime; no worker owns a persistent Control pin.
struct ImageTransport {
    std::unique_ptr<backend::IFrameStream> stream;
    std::thread worker; // operations; joined or self-detached before unpublication
    std::latch ready{1}; // gate receive until startup is committed
    std::mutex routing;
    backend::StreamId source;
    std::uint64_t generation{};
    std::vector<ImageRoute> routes; // membership frozen before start
    std::atomic<bool> stopping{false}, failed{false};
    // Writes under routing; prepared writers also hold state_mutex for a
    // coherent Health capture with subscription membership and group phase.
    std::atomic<std::size_t> faulted_subscriptions{0};
    std::atomic<std::size_t> clock_faults{0}; // includes dormant products
};

/// One batch and its publication fence. Workers pin it only for their lifetime.
/// Membership and token are immutable once the shared startup gate is released.
struct PreparedImageGroup {
    enum class Phase { preparing, active, faulted, retiring };
    std::atomic<Phase> phase{Phase::preparing}; // transitions under state_mutex once published
    std::atomic<bool> cancellation_requested{false};
    std::latch ready{1};
    std::vector<std::shared_ptr<ImageTransport>> receivers;
    std::uint64_t generation{};
    backend::IPreparedAcquisitionRetirement* retirement{}; // borrowed from Runtime's device
    std::size_t subscriptions{}; // state_mutex and operations for writers
    bool terminal_fault{false}; // state_mutex, remains visible during retirement

    void cancel() noexcept;
    void join() noexcept;
};

} // namespace provider_detail
} // namespace gige_mel
