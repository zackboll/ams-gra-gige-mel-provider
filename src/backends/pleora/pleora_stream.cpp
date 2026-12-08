#include "pleora_stream.hpp"
#include "pleora_features.hpp"
#include "profiles/mono_free_running.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <mutex>
#include <new>
#include <stdexcept>

namespace gige_mel::backend::pleora {
namespace {
namespace profile = profiles;
using namespace std::chrono_literals;
using FrameValidator = std::function<profiles::FrameDecision(const profiles::NativeFrameFacts&, const CameraConfiguration&, PixelRepresentation)>;
class Stream final : public IFrameStream {
public:
    Stream(std::shared_ptr<NativeSource> source, FrameValidator validate, std::shared_ptr<HostPool> pool = {},
           std::optional<RunConfiguration> prepared = {}, std::uint64_t generation = 0)
        : source_(std::move(source)), validate_(std::move(validate)),
          pool_(pool ? std::move(pool) : std::make_shared<HostPool>()), fixed_(prepared.has_value()) {
        if (prepared) ready(*prepared, generation);
    }
    ~Stream() override { stop(); }
    Status start(std::uint64_t configuration_generation) override {
        std::lock_guard lock(mutex_);
        if (fixed_) return Error{ErrorCode::unsupported, "Start fixed eBUS receivers through selected acquisition"};
        if (running_) return Error{ErrorCode::invalid_state, "eBUS stream already started"};
        if (terminal_) return *terminal_;
        auto run = source_->start_with_pool(pool_);
        if (!run) return run.error();
        ready(run.value(), configuration_generation);
        return {};
    }
    Result<FrameLease> receive(std::chrono::milliseconds timeout) override {
        if (timeout < 0ms || timeout > 24h)
            return Error{ErrorCode::invalid_argument, "eBUS timeout outside 0..24 hours"};
        const auto deadline = std::chrono::steady_clock::now() + timeout;
        do {
            if (cancelled_.load()) return Error{ErrorCode::stopped, "eBUS receive cancelled"};
            // Stop waits at most one 10ms native poll plus bounded validation/copy.
            // The SDK graph cannot be destroyed while a buffer is in use.
            std::unique_lock lock(mutex_);
            if (auto status = source_->receive_status(); !status) return status.error();
            if (terminal_) return *terminal_;
            if (!running_ || cancelled_.load()) return Error{ErrorCode::stopped, "eBUS stream stopped"};
            const auto remaining = std::chrono::ceil<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now());
            const auto slice = std::clamp(remaining, 0ms, 10ms);
            auto native = source_->next(static_cast<std::uint32_t>(slice.count()));
            if (!native) {
                if (native.error().code != ErrorCode::timeout) {
                    if (native.error().code != ErrorCode::stopped) terminal_ = native.error();
                    return native.error();
                }
            } else {
                if (!native.value().buffer) return Error{ErrorCode::io_error, "eBUS returned a null buffer"};
                auto* buffer = native.value().buffer;
                // Always release, including allocation/diagnostic exceptions.
                struct ReturnBuffer {
                    NativeSource& source;
                    PvBuffer* buffer;
                    ~ReturnBuffer() {
                        if (buffer) { try { (void)source.release(buffer); } catch (...) {} }
                    }
                } returned{*source_, buffer};
                auto result = copy(*buffer, native.value().operation);
                returned.buffer = nullptr;
                auto released = source_->release(buffer);
                if (!released) {
                    terminal_ = released.error();
                    return *terminal_;
                }
                if (auto status = source_->receive_status(); !status) return status.error();
                if (result) ++statistics_.delivered_frames;
                if (result || result.error().code != ErrorCode::timeout) return result;
            }
            lock.unlock(); // allow stop to acquire the operation boundary between polls
        } while (!cancelled_.load() && std::chrono::steady_clock::now() < deadline);
        if (cancelled_.load()) return Error{ErrorCode::stopped, "eBUS receive cancelled"};
        std::lock_guard lock(mutex_);
        ++statistics_.timeout_count;
        return Error{ErrorCode::timeout, "eBUS receive deadline expired"};
    }
    void request_stop() noexcept override { cancelled_.store(true); }
    void stop() noexcept override {
        request_stop();
        std::lock_guard lock(mutex_);
        if (running_) {
            try { cleanup(); }
            catch (...) {
                // Allocation while constructing a diagnostic must not escape
                // noexcept stop. Latch failure without another allocation.
                terminal_.emplace(ErrorCode::io_error, std::string{});
            }
        }
        running_ = false;
    }
    StreamStatistics statistics() const override {
        std::lock_guard lock(mutex_);
        return statistics_;
    }
private:
    void ready(RunConfiguration run, std::uint64_t generation) {
        run_ = run;
        configuration_generation_ = generation;
        stream_generation_ = run.generation ? run.generation : stream_generation_ + 1;
        running_ = true;
        cancelled_.store(false);
    }
    void cleanup() {
        auto result = source_->stop();
        if (!result) terminal_ = result.error(); // uncertain cleanup cannot silently restart
    }
    Result<FrameLease> copy(PvBuffer& buffer, const PvResult& operation) {
        if (!operation.IsOK()) {
            switch (operation.GetCode()) {
            case PvResult::Code::MISSING_PACKETS:
            case PvResult::Code::IMAGE_ERROR:
            case PvResult::Code::BUFFER_TOO_SMALL:
            case PvResult::Code::TOO_MANY_RESENDS:
            case PvResult::Code::RESENDS_FAILURE:
            case PvResult::Code::TOO_MANY_CONSECUTIVE_RESENDS:
            case PvResult::Code::CORRUPTED_DATA:
                break; // incomplete data is discarded, not delivered
            default:
                terminal_ = native_error(operation, "buffer operation");
                return *terminal_;
            }
        }
        profile::NativeFrameFacts facts;
        facts.status = operation.IsOK() && buffer.IsHeaderValid() && buffer.IsTrailerValid()
            ? profile::NativeStatus::success : profile::NativeStatus::incomplete;
        facts.raw_status = static_cast<int>(operation.GetCode());
        if (facts.status == profile::NativeStatus::success) {
            facts.raw_payload = static_cast<int>(buffer.GetPayloadType());
            facts.payload = buffer.GetPayloadType() == PvPayloadTypeImage
                ? profile::NativePayload::image : profile::NativePayload::other;
            facts.has_chunks = buffer.HasChunks();
            facts.parts = 1;
            facts.part_is_2d_image = true;
            facts.capacity_bytes = buffer.GetSize();
            facts.received_bytes = buffer.GetAcquiredSize();
            facts.frame_id = buffer.GetBlockID();
            if (facts.payload == profile::NativePayload::image) {
                auto* image = buffer.GetImage();
                static_assert(PvPixelMono8 == profile::pfnc_mono8 && PvPixelMono12 == profile::pfnc_mono12 &&
                              PvPixelMono16 == profile::pfnc_mono16);
                facts.native_format = {static_cast<std::uint32_t>(image->GetPixelType())};
                // eBUS can retain the numeric Mono32f type without naming it.
                // Match the exact PFNC code, not just occupied bits. The SDK
                // exposes bytes; the run's word order was checked at preflight.
                facts.representation = profile::unpacked_pfnc(facts.native_format, run_.format.sample.byte_order);
                if (image->GetBitsPerPixel() != facts.representation.sample.storage_bits)
                    facts.representation = {};
                facts.width = image->GetWidth(); facts.height = image->GetHeight();
                facts.offset_x = image->GetOffsetX(); facts.offset_y = image->GetOffsetY();
                facts.padding_x = image->GetPaddingX(); facts.padding_y = image->GetPaddingY();
                facts.image_bytes = image->GetImageSize();
                const auto base = reinterpret_cast<std::uintptr_t>(buffer.GetDataPointer());
                const auto data = reinterpret_cast<std::uintptr_t>(image->GetDataPointer());
                facts.data_present = base != 0 && data >= base;
                if (facts.data_present) facts.part_offset = data - base;
            }
        }
        const auto decision = validate_(facts, run_.configuration, run_.format);
        if (decision.verdict == profile::FrameVerdict::incomplete) {
            ++statistics_.incomplete_frames;
            return Error{ErrorCode::timeout, "eBUS incomplete frame discarded: " + decision.reason};
        }
        if (decision.verdict != profile::FrameVerdict::accept)
            return Error{decision.code, "eBUS frame rejected: " + decision.reason};
        std::lock_guard pool_lock(pool_->mutex);
        for (auto& slot : pool_->slots) {
            if (!slot || slot.use_count() != 1) continue;
            if (decision.span_bytes > slot->bytes.size())
                return Error{ErrorCode::io_error, "eBUS frame exceeds frozen copy capacity"};
            std::memcpy(slot->bytes.data(), buffer.GetImage()->GetDataPointer(), decision.span_bytes);
            if (facts.representation == mono12 &&
                !profile::mono12_unused_bits_zero(slot->bytes, decision.row_stride, run_.configuration))
                return Error{ErrorCode::io_error, "eBUS Mono12 sample has nonzero unused bits"};
            FrameDescriptor descriptor;
            descriptor.width = run_.configuration.width; descriptor.height = run_.configuration.height;
            descriptor.row_stride_bytes = decision.row_stride;
            descriptor.representation = facts.representation;
            descriptor.native_frame_id = facts.frame_id;
            descriptor.configuration = run_.configuration;
            descriptor.configuration_generation = configuration_generation_;
            descriptor.stream_generation = stream_generation_;
            descriptor.source = run_.source;
            descriptor.product = run_.product;
            // Raw device/reception clocks are deliberately NOT qualified timestamps.
            return FrameLease(descriptor, {slot->bytes.data(), decision.span_bytes}, slot);
        }
        ++statistics_.pool_starvation_events;
        return Error{ErrorCode::resource_exhausted, "eBUS host lease pool full"};
    }
    std::shared_ptr<NativeSource> source_;
    const FrameValidator validate_;
    const std::shared_ptr<HostPool> pool_;
    const bool fixed_;
    mutable std::mutex mutex_;
    std::atomic<bool> cancelled_{true};
    bool running_{false};
    std::optional<Error> terminal_;
    RunConfiguration run_;
    std::uint64_t stream_generation_{0}, configuration_generation_{0};
    StreamStatistics statistics_;
};
}

HostPool::Slot::Slot(std::size_t size, std::shared_ptr<std::atomic<std::size_t>> counter)
    : bytes(size), charge(std::move(counter)) {
    if (charge) charge->fetch_add(size);
}
HostPool::Slot::~Slot() {
    const auto size = bytes.size();
    std::vector<std::byte>().swap(bytes); // free before making this budget available again
    if (charge) charge->fetch_sub(size);
}
Status HostPool::prepare(const RunConfiguration& run, std::shared_ptr<std::atomic<std::size_t>> counter) {
    std::lock_guard lock(mutex);
    for (const auto& slot : slots)
        if (slot && slot.use_count() > 1)
            return Error{ErrorCode::resource_exhausted, "eBUS retained leases prevent legacy restart"};
    slots = {};
    if (run.payload_bytes > frame_limit)
        return Error{ErrorCode::resource_exhausted, "eBUS payload exceeds copy budget"};
    const auto plan = profiles::plan_pool(static_cast<std::int64_t>(run.payload_bytes),
        run.configuration, host_slots, frame_limit, pool_limit, run.format);
    if (!plan) return plan.error();
    try {
        for (auto& slot : slots) slot = std::make_shared<Slot>(plan.value().buffer_bytes, counter);
    } catch (const std::bad_alloc&) {
        slots = {};
        return Error{ErrorCode::resource_exhausted, "eBUS host copy pool allocation failed"};
    }
    return {};
}
void HostPool::retire() {
    std::lock_guard lock(mutex);
    slots = {};
}
Result<RunConfiguration> NativeSource::start_with_pool(const std::shared_ptr<HostPool>& pool) {
    {
        std::lock_guard lock(pool->mutex);
        for (const auto& slot : pool->slots)
            if (slot && slot.use_count() > 1)
                return Error{ErrorCode::resource_exhausted, "eBUS retained leases prevent legacy restart"};
    }
    auto run = start();
    if (!run) return run.error();
    if (auto prepared = pool->prepare(run.value()); !prepared) {
        auto error = prepared.error();
        if (auto stopped = stop(); !stopped) error.message += "; cleanup: " + stopped.error().message;
        return error;
    }
    return run;
}

std::unique_ptr<IFrameStream> make_stream(std::shared_ptr<NativeSource> source) {
    return std::make_unique<Stream>(std::move(source), profiles::mono_free_running::validate_frame);
}
std::unique_ptr<IFrameStream> make_stream(std::shared_ptr<NativeSource> source,
    std::shared_ptr<const profiles::ICameraProfileState> policy, std::shared_ptr<HostPool> pool,
    std::optional<RunConfiguration> prepared, std::uint64_t generation) {
    if (!policy) throw std::invalid_argument("Pleora stream requires profile state");
    return std::make_unique<Stream>(std::move(source),
        [policy = std::move(policy)](const profiles::NativeFrameFacts& facts, const CameraConfiguration& frozen, PixelRepresentation format) {
            return policy->validate_frame(facts, frozen, format);
        }, std::move(pool), prepared, generation);
}
} // namespace gige_mel::backend::pleora
