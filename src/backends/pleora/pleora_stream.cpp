#include "profiles/native_frame_policy.hpp"
#include "pleora_stream.hpp"
#include "pleora_cleanup.hpp"
#include "pleora_features.hpp"
#include <gige_mel/profile/mono_free_running.hpp>
#include <PvMultiPartContainer.h>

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
           std::optional<RunConfiguration> prepared = {}, std::uint64_t generation = 0,
           std::optional<profiles::NativeImageTransport> multipart = {})
        : source_(std::move(source)), validate_(std::move(validate)),
          pool_(pool ? std::move(pool) : std::make_shared<HostPool>()), fixed_(prepared.has_value()),
          multipart_(std::move(multipart)) {
        if (prepared) ready(*prepared, generation);
    }
    ~Stream() override { stop(); }
    Status start(std::uint64_t configuration_generation) override {
        std::lock_guard lock(mutex_);
        if (fixed_) return Error{ErrorCode::unsupported, "Start fixed eBUS receivers through selected acquisition"};
        if (running_) return Error{ErrorCode::invalid_state, "eBUS stream already started"};
        if (terminal_) return copy_error(*terminal_);
        auto run = source_->start_with_pool(pool_);
        if (!run) return copy_error(run.error());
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
            if (multipart_) for (auto& pending : pending_) if (pending) {
                auto result = std::move(*pending);
                pending.reset();
                ++statistics_.delivered_frames;
                return result;
            }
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
                // Stage leases locally; no sibling is dispatchable unless the
                // original payload is successfully returned to its source.
                Pending siblings;
                auto result = multipart_ ? copy_multipart(native.value(), siblings) : copy(*buffer, native.value().operation);
                returned.buffer = nullptr;
                auto released = source_->release(buffer);
                if (!released) {
                    terminal_ = released.error();
                    return *terminal_;
                }
                if (auto status = source_->receive_status(); !status) return status.error();
                if (multipart_ && cancelled_.load()) return Error{ErrorCode::stopped, "eBUS receive cancelled"};
                if (result && multipart_) pending_ = std::move(siblings);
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
    void request_stop() noexcept override {
        cancelled_.store(true);
        if (multipart_) {
            std::lock_guard lock(mutex_);
            pending_ = {};
        }
    }
    void stop() noexcept override {
        request_stop();
        std::lock_guard lock(mutex_);
        if (running_) {
            Cleanup cleanup;
            cleanup.attempt("", [&] { return source_->stop(); });
            if (cleanup.failed() && !terminal_) terminal_.emplace(copy_error(cleanup.status().error()));
        }
        running_ = false;
    }
    StreamStatistics statistics() const override {
        std::lock_guard lock(mutex_);
        return statistics_;
    }
private:
    using Pending = std::array<std::optional<FrameLease>, profiles::max_native_image_components - 1>;

    Result<FrameLease> copy_multipart(const NativeBuffer& native, Pending& siblings) {
        auto& buffer = *native.buffer;
        const auto reject = [](const char* message) -> Result<FrameLease> { return Error{ErrorCode::io_error, message}; };
        if (!native.operation.IsOK() || buffer.GetPayloadType() != PvPayloadTypeMultiPart || buffer.HasChunks())
            return reject("Unqualified or incomplete controlled eBUS multipart buffer");
        const auto storage = native.controlled_storage;
        if (storage.empty() || native.controlled_received > storage.size())
            return reject("No bounded controlled eBUS multipart backing");
        auto* container = buffer.GetMultiPartContainer();
        if (!container) return reject("Missing eBUS multipart container");
        const auto n = container->GetPartCount();
        std::array<profiles::NativeComponentFacts, profiles::max_native_image_components> parts;
        if (n != multipart_->components.size() || n > parts.size()) return reject("Unexpected eBUS part count");
        for (std::uint32_t i = 0; i < n; ++i) {
            auto* p = container->GetPart(i);
            if (!p || p->GetDataType() != PvMultiPart2DImage) return reject("Not an eBUS multipart 2-D image");
            const auto* image = p->GetImage();
            if (!image || image->GetPaddingY() != 0) return reject("Invalid eBUS multipart image or padding");
            auto& part = parts[i];
            part.identity = {profiles::ComponentIdentityKind::data_purpose, p->GetDataPurposeID()};
            part.image_2d = true;
            part.format = {static_cast<std::uint32_t>(image->GetPixelType())};
            // Explicit little-endian contract of the controlled attached bytes.
            part.word_order = part.format.code == profiles::pfnc_mono8 ? ByteOrder::not_applicable : ByteOrder::little_endian;
            const auto representation = profiles::unpacked_pfnc(part.format, part.word_order);
            const auto layout = image_layout(representation, image->GetWidth(), image->GetHeight());
            const auto stride = layout ? checked_size_sum(layout->row_bytes, image->GetPaddingX()) : std::nullopt;
            part.length = p->GetEffectiveSize();
            const auto origin = reinterpret_cast<std::uintptr_t>(storage.data());
            const auto address = reinterpret_cast<std::uintptr_t>(p->GetDataPointer());
            if (!stride || image->GetDataPointer() != p->GetDataPointer() ||
                representation.sample.storage_bits != image->GetBitsPerPixel() ||
                part.length != image->GetImageSize() || part.length > p->GetSize() ||
                address < origin || address - origin > storage.size() || address == 0 ||
                p->GetSize() > storage.size() - (address - origin))
                return reject("Invalid eBUS component extent, pointer or pixel format");
            part.offset = address - origin;
            part.stride = *stride;
            part.width = image->GetWidth(); part.height = image->GetHeight();
            part.x = image->GetOffsetX(); part.y = image->GetOffsetY();
        }
        const profiles::NativePayloadFacts facts{profiles::NativePayload::multipart, profiles::NativeStatus::success,
            false, storage.size(), native.controlled_received, run_.source, buffer.GetBlockID(), stream_generation_,
            configuration_generation_, buffer.GetTimestamp(), {}, std::span(parts).first(n)};
        auto validated = profiles::validate_native_payload(*multipart_, facts, stream_generation_, configuration_generation_);
        if (!validated) return validated.error();
        const auto views = std::span(validated.value().slices).first(validated.value().count);
        for (const auto& v : views)
            if (v.descriptor.representation == mono12 && !profiles::mono12_unused_bits_zero(
                storage.subspan(v.offset, v.length), v.descriptor.row_stride_bytes, v.descriptor.configuration))
                return reject("eBUS multipart Mono12 sample has nonzero unused bits");
        std::lock_guard pool_lock(pool_->mutex);
        for (const auto& slot : pool_->slots) {
            if (!slot || slot.use_count() != 1) continue;
            if (slot->bytes.size() != storage.size()) return reject("eBUS multipart copy capacity mismatch");
            for (const auto& v : views)
                std::memcpy(slot->bytes.data() + v.offset, storage.data() + v.offset, v.length);
            const auto lease = [&](const auto& v) noexcept {
                return FrameLease{v.descriptor, {slot->bytes.data() + v.offset, v.length}, slot};
            };
            for (std::size_t i = 1; i < views.size(); ++i) siblings[i - 1].emplace(lease(views[i]));
            return lease(views.front());
        }
        ++statistics_.pool_starvation_events;
        return Error{ErrorCode::resource_exhausted, "eBUS host lease pool full"};
    }

    void ready(RunConfiguration run, std::uint64_t generation) {
        run_ = run;
        configuration_generation_ = generation;
        stream_generation_ = run.generation ? run.generation : stream_generation_ + 1;
        running_ = true;
        cancelled_.store(false);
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
    const std::optional<profiles::NativeImageTransport> multipart_;
    Pending pending_;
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
std::unique_ptr<IFrameStream> make_controlled_multipart_stream(std::shared_ptr<NativeSource> source,
    profiles::NativeImageTransport plan, std::uint64_t stream_generation, std::uint64_t configuration_generation) {
    if (plan.category != profiles::NativePayload::multipart || !profiles::validate_native_transport(plan))
        throw std::invalid_argument("Invalid controlled eBUS multipart plan");
    const auto& first = plan.components.front().image;
    RunConfiguration config{first.configuration, first.representation, static_cast<std::size_t>(plan.payload_bytes),
                            plan.source, first.id, stream_generation};
    auto pool = std::make_shared<HostPool>();
    if (auto prepared = pool->prepare(config); !prepared) throw std::runtime_error(prepared.error().message);
    return std::make_unique<Stream>(std::move(source), profiles::mono_free_running::validate_frame,
        std::move(pool), config, configuration_generation, std::move(plan));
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
