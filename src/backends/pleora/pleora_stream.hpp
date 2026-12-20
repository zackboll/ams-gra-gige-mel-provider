#pragma once

// Private native boundary, also used by tests with real, locally allocated
// PvBuffers. Test sources are not a GigE transport or a camera simulator.
#include "pleora_backend.hpp"
#include <gige_mel/profile/frame_policy.hpp>
#include <PvBuffer.h>
#include <PvResult.h>
#include <array>
#include <atomic>
#include <mutex>

namespace gige_mel::backend::pleora {

struct RunConfiguration {
    CameraConfiguration configuration;
    PixelRepresentation format{mono8};
    std::size_t payload_bytes{0};
    StreamId source{};
    ImageProductId product{};
    std::uint64_t generation{};
};
inline constexpr std::size_t native_slots = 8, host_slots = 4;
inline constexpr std::size_t frame_limit = 64 * 1024 * 1024, pool_limit = 256 * 1024 * 1024;
inline constexpr std::size_t device_limit = 512 * 1024 * 1024;

// Shared with the receiver's teardown, not with the native buffer. Leases pin
// only the individual slot and accounting counter, never this pool or device.
class HostPool {
public:
    struct Slot {
        Slot(std::size_t, std::shared_ptr<std::atomic<std::size_t>>);
        ~Slot();
        std::vector<std::byte> bytes;
        const std::shared_ptr<std::atomic<std::size_t>> charge;
    };
    Status prepare(const RunConfiguration&, std::shared_ptr<std::atomic<std::size_t>> = {});
    void retire();
    std::mutex mutex;
    std::array<std::shared_ptr<Slot>, host_slots> slots;
};
struct NativeBuffer {
    PvBuffer* buffer{nullptr};
    PvResult operation;
    // Only an explicitly composed controlled memory source supplies this.
    // Neither the SDK writer's GetSize nor GetAcquiredSize is wire evidence.
    std::span<const std::byte> controlled_storage{};
    std::size_t controlled_received{};
};
class NativeSource {
public:
    virtual ~NativeSource() = default;
    virtual Result<RunConfiguration> start() = 0;
    // Production legacy start can prepare the host pool before the command, in
    // the same transaction as selected starts. The default is for old fixtures.
    virtual Result<RunConfiguration> start_with_pool(const std::shared_ptr<HostPool>&);
    virtual Status receive_status() const { return {}; }
    virtual Result<NativeBuffer> next(std::uint32_t timeout_ms) = 0;
    virtual Status release(PvBuffer* buffer) = 0;
    virtual Status stop() = 0;
};

// Construct a stopped wrapper, retaining the native source and (in production)
// the selected per-device profile state without native I/O. Frame leases pin
// copied host bytes, not the pipeline or requeued native buffers. The one-argument
// overload uses default monochrome frame admission for controlled test sources.
std::unique_ptr<IFrameStream> make_stream(std::shared_ptr<NativeSource> source);
// Standalone controlled SDK-memory exercise, not a device admission path.
std::unique_ptr<IFrameStream> make_controlled_multipart_stream(std::shared_ptr<NativeSource>,
    profiles::NativeImageTransport, std::uint64_t stream_generation, std::uint64_t configuration_generation);
std::unique_ptr<IFrameStream> make_stream(std::shared_ptr<NativeSource>,
    std::shared_ptr<const profiles::ICameraProfileState>, std::shared_ptr<HostPool> = {},
    std::optional<RunConfiguration> prepared = {}, std::uint64_t configuration_generation = 0);

} // namespace gige_mel::backend::pleora
