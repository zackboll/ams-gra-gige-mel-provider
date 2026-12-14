#pragma once

#include "recording_stack_backend.hpp"
#include "recording_task_backend.hpp"
#include "float32_bits.hpp"
#include <array>
#include <deque>
#include <functional>
#include <thread>

namespace recording_multistream {
namespace b = gige_mel::backend;
using namespace std::chrono_literals;

inline b::StreamTopology topology() {
    return {{{{0}}, {{1}}}, {
        {{100}, {0}, b::mono8, {8, 5, 2, 3, 10, 1ms}, 8, 40},
        {{300}, {0}, b::mono16, {9, 4, 5, 6, 7, 2ms}, 22, 84},
        {{200}, {1}, b::mono12, {10, 3, 8, 9, 5, 3ms}, 26, 72},
    }};
}

inline b::StreamTopology mixed_topology() {
    return {{{{0}}, {{1}}}, {
        {{100}, {0}, b::float32, {13, 3, 2, 3, 10, 1ms}, 57, 166},
        {{300}, {0}, b::mono16, {9, 4, 5, 6, 7, 2ms}, 22, 84},
        {{200}, {1}, b::float32, {13, 3, 2, 3, 10, 1ms}, 57, 166},
    }};
}

inline std::uint16_t sample(b::ImageProductId product, std::uint32_t id, std::size_t x, std::size_t y) {
    if (product.value == 300) {
        constexpr std::uint16_t words[]{0, 1, 0xff, 0x100, 0xfff, 0x1000, 0x7fff, 0x8000, 0xfffe, 0xffff};
        return words[(x + 3 * y + id) % 10];
    }
    return static_cast<std::uint16_t>((product.value * 13 + id * 3 + x * 17 + y * 31) &
                                      (product.value == 100 ? 0xffu : 0xfffu));
}

struct Source {
    std::mutex mutex;
    std::condition_variable changed;
    std::deque<b::FrameLease> pending; // Test script only, bounded below.
    std::uint64_t token{}, generation{};
    unsigned starts{}, receives{}, cancellations{}, retirements{}, fail_starts{};
    unsigned stop_calls{};
    bool live{}, cancelled{}, fault{}, invalid_return{};
    std::thread::id receive_owner;
    std::atomic<unsigned> held_leases{0};
};

struct Batch {
    enum class Reply { complete, reject, missing, extra, null_receiver };
    Reply reply{Reply::complete}; // test writes between synchronous starts
    b::ImageReceiverCoordination policy{b::ImageReceiverCoordination::PreparedAllReceivers};
    std::vector<b::StreamId> selected;
    std::vector<std::uint64_t> tokens;
    unsigned attempts{}, starts{}; // provider operations thread
    std::atomic<unsigned> receivers{}, stops{};
    bool unresolved{}; // test writes before the retirement call
};

struct Recording {
    b::StreamTopology declaration{topology()}; // test mutates only before init or after failed open
    std::array<Source, 2> sources;
    std::atomic<unsigned> opens{0}, closes{0}, reads{0}, applies{0}, stack_opens{0}, task_opens{0};
    bool refuse_join{false}; // caller changes only between enable calls
    std::shared_ptr<Batch> batch;
    std::function<b::Result<std::optional<b::ImageFieldOfView>>(b::ImageProductId, const b::CameraConfiguration&)> product_optics;
    mutable unsigned legacy_optics_calls{}; // operations thread only
};

class Stream final : public b::IFrameStream {
public:
    explicit Stream(Source& source, std::shared_ptr<Batch> batch = {}) : source_(source), batch_(std::move(batch)) {}
    ~Stream() override { retire(); }
    void admit() { owns_ = true; }
    b::Status start(std::uint64_t) override { return b::Error{b::ErrorCode::unsupported, "selected-start only"}; }
    b::Result<b::FrameLease> receive(std::chrono::milliseconds timeout) override {
        std::unique_lock lock(source_.mutex);
        const auto thread = std::this_thread::get_id();
        if (source_.receive_owner != std::thread::id{} && source_.receive_owner != thread)
            return b::Error{b::ErrorCode::invalid_state, "receiver has more than one worker"};
        source_.receive_owner = thread;
        ++source_.receives;
        source_.changed.notify_all();
        if (!source_.changed.wait_for(lock, timeout, [&] {
            return source_.cancelled || source_.fault || !source_.pending.empty();
        })) return b::Error{b::ErrorCode::timeout, "waiting for test frame"};
        if (source_.cancelled) return b::Error{b::ErrorCode::stopped, "fixture cancelled"};
        if (source_.fault) return b::Error{b::ErrorCode::io_error, "fixture transport failure"};
        auto frame = std::move(source_.pending.front());
        source_.pending.pop_front();
        return frame;
    }
    void request_stop() noexcept override {
        std::lock_guard lock(source_.mutex);
        ++source_.cancellations;
        source_.cancelled = true;
        source_.changed.notify_all();
    }
    void stop() noexcept override {
        { std::lock_guard lock(source_.mutex); ++source_.stop_calls; }
        retire();
    }
    b::StreamStatistics statistics() const override { return {}; }
private:
    void retire() noexcept {
        std::lock_guard lock(source_.mutex);
        if (!owns_) return;
        owns_ = false;
        ++source_.retirements;
        source_.live = false;
        source_.cancelled = true;
        source_.pending.clear();
        source_.changed.notify_all();
        if (batch_ && --batch_->receivers == 0) ++batch_->stops;
    }
    Source& source_;
    const std::shared_ptr<Batch> batch_;
    bool owns_{false}; // source mutex after publication
};

class Device : public b::ICameraDevice, public b::IImageFieldOfViewSource,
                     public b::IStackedImageSource, public b::ITaskExecutionSource {
public:
    explicit Device(std::shared_ptr<Recording> r) : r_(std::move(r)) {}
    b::CameraCapabilities capabilities() const override {
        b::CameraCapabilities caps;
        caps.known_empty_defect_map = true; // Must not leak into fixed Image products.
        return caps;
    }
    b::Result<b::CameraConfiguration> configuration() const override { ++r_->reads; return unsupported(); }
    b::Result<b::CameraConfiguration> apply(const b::CameraConfiguration&) override { ++r_->applies; return unsupported(); }
    b::Result<std::unique_ptr<b::IFrameStream>> create_stream() override { return unsupported(); }
    b::Status close() override { ++r_->closes; return {}; }
    b::Result<b::StreamTopology> stream_topology() const override { return r_->declaration; }
    b::Result<b::ImageFieldOfView> image_field_of_view(const b::CameraConfiguration& c) const override {
        ++r_->legacy_optics_calls;
        return b::ImageFieldOfView{c.offset_x / 100., c.offset_y / 100.};
    }
    b::StackSupport stacked_image_support() const override { return recording_stack::support(); }
    b::Result<std::unique_ptr<b::IStackedImageStream>> open_stacked_images(std::uint64_t) override {
        ++r_->stack_opens; return unsupported();
    }
    b::TaskExecutionSupport task_execution_support() const override { return recording_task::support(); }
    b::Result<std::unique_ptr<b::ITaskExecutionSession>> open_task_session(std::chrono::steady_clock::time_point) override {
        ++r_->task_opens; return unsupported();
    }
    b::Result<std::vector<std::unique_ptr<b::IFrameStream>>> start_acquisition(
        std::span<const b::StreamId> selected, std::uint64_t token) override {
        if (selected.size() != 1 || selected.front().value >= r_->sources.size()) return unsupported();
        auto& source = r_->sources[selected.front().value];
        auto& other = r_->sources[1 - selected.front().value];
        std::scoped_lock lock(source.mutex, other.mutex);
        if (source.live || (other.live && r_->refuse_join))
            return b::Error{b::ErrorCode::busy, "fixture refused acquisition join"};
        if (source.fail_starts) { --source.fail_starts; return b::Error{b::ErrorCode::io_error, "fixture failed start"}; }
        auto stream = std::make_unique<Stream>(source);
        std::vector<std::unique_ptr<b::IFrameStream>> result;
        result.reserve(2);
        source.live = true;
        source.cancelled = source.fault = false;
        source.token = token;
        source.receive_owner = {};
        ++source.generation;
        ++source.starts;
        stream->admit();
        result.push_back(std::move(stream));
        if (source.invalid_return) result.push_back(nullptr);
        return result;
    }
private:
    static b::Error unsupported() { return {b::ErrorCode::unsupported, "fixture fixed product configuration"}; }
    std::shared_ptr<Recording> r_;
};

class ProductDevice : public Device, public b::IProductImageFieldOfViewSource {
public:
    explicit ProductDevice(std::shared_ptr<Recording> r) : Device(r), recording_(std::move(r)) {}
    b::Result<std::optional<b::ImageFieldOfView>> product_image_field_of_view(
        b::ImageProductId id, const b::CameraConfiguration& c) const override {
        return recording_->product_optics(id, c);
    }
private:
    const std::shared_ptr<Recording> recording_;
};

class PreparedDevice final : public ProductDevice, public b::IImageReceiverCoordination {
public:
    explicit PreparedDevice(std::shared_ptr<Recording> r) : ProductDevice(r), r_(std::move(r)) {}
    b::ImageReceiverCoordination image_receiver_coordination() const noexcept override { return r_->batch->policy; }
    b::Status prepared_retirement_status() const override {
        if (r_->batch->receivers || r_->batch->unresolved)
            return b::Error{b::ErrorCode::invalid_state, "fixture native outcome unresolved"};
        return {};
    }
    b::Result<std::optional<b::ImageFieldOfView>> product_image_field_of_view(
        b::ImageProductId id, const b::CameraConfiguration& c) const override {
        if (r_->product_optics) return ProductDevice::product_image_field_of_view(id, c);
        return std::optional<b::ImageFieldOfView>{};
    }
    b::Result<std::vector<std::unique_ptr<b::IFrameStream>>> start_acquisition(
        std::span<const b::StreamId> selected, std::uint64_t token) override {
        using Reply = Batch::Reply;
        auto& batch = *r_->batch;
        ++batch.attempts;
        batch.selected.assign(selected.begin(), selected.end());
        batch.tokens.push_back(token);
        if (batch.reply == Reply::reject || batch.receivers || selected.size() != r_->sources.size() ||
            !std::equal(selected.begin(), selected.end(), r_->declaration.streams.begin(), r_->declaration.streams.end(),
                [](auto id, const auto& stream) { return id == stream.id; }))
            return b::Error{b::ErrorCode::io_error, "fixture rejected complete batch"};
        std::vector<std::unique_ptr<b::IFrameStream>> result;
        result.reserve(selected.size() + 1);
        std::array<std::unique_ptr<Stream>, 2> staged;
        for (std::size_t i = 0; i < selected.size(); ++i)
            staged[i] = std::make_unique<Stream>(r_->sources.at(selected[i].value), r_->batch);
        ++batch.starts;
        for (std::size_t i = 0; i < selected.size(); ++i) {
            if (i == 1 && batch.reply == Reply::missing) break;
            if (i == 1 && batch.reply == Reply::null_receiver) { result.push_back(nullptr); break; }
            auto& source = r_->sources.at(selected[i].value);
            std::lock_guard lock(source.mutex);
            source.live = true;
            source.cancelled = source.fault = false;
            source.token = token;
            source.receive_owner = {};
            ++source.generation;
            ++source.starts;
            ++batch.receivers;
            staged[i]->admit();
            result.push_back(std::move(staged[i]));
        }
        if (batch.reply == Reply::extra) result.push_back(std::make_unique<Stream>(r_->sources[0]));
        return result;
    }
private:
    const std::shared_ptr<Recording> r_;
};

class Backend final : public b::ICameraBackend {
public:
    explicit Backend(std::shared_ptr<Recording> r) : r_(std::move(r)) {}
    std::string_view id() const noexcept override { return "recording-multistream"; }
    b::Result<std::vector<b::DeviceInfo>> enumerate() override { return std::vector<b::DeviceInfo>{}; }
    b::Result<std::shared_ptr<b::ICameraDevice>> open(std::string_view) override {
        ++r_->opens;
        if (r_->batch) return std::shared_ptr<b::ICameraDevice>(std::make_shared<PreparedDevice>(r_));
        if (r_->product_optics) return std::shared_ptr<b::ICameraDevice>(std::make_shared<ProductDevice>(r_));
        return std::shared_ptr<b::ICameraDevice>(std::make_shared<Device>(r_));
    }
private:
    std::shared_ptr<Recording> r_;
};

inline void deliver(const std::shared_ptr<Recording>& recording, b::ImageProductId product, std::uint32_t native_id,
                    std::function<void(b::FrameDescriptor&, std::size_t&)> alter = {}) {
    struct Pixels {
        std::shared_ptr<Recording> recording;
        Source& source;
        std::vector<std::byte> data;
        Pixels(std::shared_ptr<Recording> r, Source& s, std::size_t size)
            : recording(std::move(r)), source(s), data(size, std::byte{0xef}) { ++source.held_leases; }
        ~Pixels() { --source.held_leases; }
    };
    const auto& products = recording->declaration.products;
    const auto& p = *std::find_if(products.begin(), products.end(), [&](const auto& v) { return v.id == product; });
    const auto& c = p.configuration;
    auto& source = recording->sources[p.source.value];
    std::lock_guard lock(source.mutex);
    if (!source.live || source.pending.size() >= 32) throw std::runtime_error("fixture receiver unavailable or queue full");
    b::FrameDescriptor d;
    const auto stride = *p.row_stride_bytes;
    d.source = p.source; d.product = p.id; d.configuration = c;
    d.width = c.width; d.height = c.height; d.row_stride_bytes = stride;
    d.representation = p.representation;
    d.native_frame_id = (1ULL << 43) | native_id;
    d.stream_generation = source.generation; d.configuration_generation = source.token;
    d.timestamp = {std::chrono::nanoseconds{product.value * 1000 + native_id}, b::ClockDomain::host_monotonic,
                   b::TimestampEvent::integration_start, true, product.value};
    auto pixels = std::make_shared<Pixels>(recording, source, *p.span_bytes);
    const auto word = p.representation.sample.storage_bits / 8;
    for (std::size_t y = 0; y < c.height; ++y) for (std::size_t x = 0; x < c.width; ++x) {
        const auto value = p.representation == b::float32
            ? float32_fixture::bits[(x + 3 * y + native_id + (p.id.value == 200 ? 5 : 0)) % float32_fixture::bits.size()]
            : sample(p.id, native_id, x, y);
        for (unsigned byte = 0; byte < word; ++byte)
            pixels->data[y * stride + word * x + byte] = static_cast<std::byte>((value >> (8 * byte)) & 0xff);
    }
    auto size = pixels->data.size();
    if (alter) alter(d, size);
    source.pending.emplace_back(d, std::span(pixels->data).first(size), pixels);
    source.changed.notify_all();
}

} // namespace recording_multistream