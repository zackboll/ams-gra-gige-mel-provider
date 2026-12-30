#pragma once

#include "recording_stack_backend.hpp"
#include "recording_task_backend.hpp"
#include "float32_bits.hpp"
#include <gige_mel/static_defect_list.hpp>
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
    unsigned waiting{}; // source mutex; group retirement drains native wait stand-ins
    std::thread::id receive_owner;
    std::atomic<unsigned> held_leases{0};
    std::optional<b::ImageTimingSnapshot> frozen_timing; // mutex; MSTREAM-007 device timing at run start
};

struct Batch {
    enum class Reply { complete, reject, missing, extra, null_receiver, partial_setup };
    enum class Operation { prepare, start, group_retire, stop_attempt, stop_confirmed, finalize, restore };
    struct Event { Operation operation; std::uint64_t token; unsigned source{}; };
    Reply reply{Reply::complete}; // test writes between synchronous starts
    b::ImageReceiverCoordination policy{b::ImageReceiverCoordination::PreparedAllReceivers};
    std::vector<b::StreamId> selected;
    std::vector<std::uint64_t> tokens;
    unsigned attempts{}, starts{}; // provider operations thread
    std::atomic<unsigned> receivers{}, stops{};
    std::atomic<unsigned> group_calls{};
    bool unresolved{}; // test writes before the retirement call
    bool retirement_status_throws{};
    bool group_companion{true}; // test sets before open
    b::PreparedRetirementState next_outcome{b::PreparedRetirementState::retired};
    std::vector<Event> history; // serialized group device operations; read at quiescence
};

struct Recording {
    b::StreamTopology declaration{topology()}; // test mutates only before init or after failed open
    std::array<Source, 2> sources;
    std::atomic<unsigned> opens{0}, closes{0}, reads{0}, applies{0}, stack_opens{0}, task_opens{0};
    bool refuse_join{false}; // caller changes only between enable calls
    bool device_navigation_sink{false}; // opt-in before open; intentionally not product-aware
    std::function<b::StaticDefectList(b::ImageProductId)> static_defects; // opt-in before open
    std::function<void()> stop_hook; // configured before receiver start
    std::atomic<unsigned> navigation_submissions{0}, legacy_stream_creations{0};
    std::shared_ptr<Batch> batch;
    std::function<b::Result<std::optional<b::ImageFieldOfView>>(b::ImageProductId, const b::CameraConfiguration&)> product_optics;
    mutable unsigned legacy_optics_calls{}; // operations thread only
    // MSTREAM-007: opt-in owned Stack and task sessions (set before init).
    std::shared_ptr<recording_stack::Recording> stacks;
    std::shared_ptr<recording_task::Recording> tasks;
};

// MSTREAM-007 recording timing companion (SDK-free). One native "register"
// per declared scope: a device-wide rate, an exposure shared by transport 0
// (products 100 and 300), and an independent exposure for product 200. These
// are fixture scopes, not facts about a detector.
struct Timing {
    enum class Op { read, select_transport, write_rate, write_exposure_t0, write_exposure_200 };
    struct Event { Op op; std::uint64_t value; bool applied; };
    enum class Fault { none, first_setter, later_setter, quantize, missing_readback, malformed_readback,
                       apply_throw_after_write, readback_throw, drift };
    std::mutex mutex;
    b::ImageTimingSupport support{{{100}, b::TimingControl::device, b::TimingControl::transport},
                                  {{300}, b::TimingControl::device, b::TimingControl::transport},
                                  {{200}, b::TimingControl::device, b::TimingControl::product}};
    std::uint32_t rate{10};
    std::chrono::nanoseconds exposure_t0{1ms}, exposure_200{3ms};
    Fault fault{Fault::none};
    std::vector<Event> history;
    unsigned applies{}, reads{};
    bool selected_read{}; // model a baseline requiring select and restore
    // Deterministic barriers (null when unused) inside apply and readback.
    std::function<void()> in_apply, in_read;
    b::ImageTimingSnapshot snapshot_locked() const {
        return {{{100}, rate, exposure_t0}, {{300}, rate, exposure_t0}, {{200}, rate, exposure_200}};
    }
    std::vector<Event> events() { std::lock_guard lock(mutex); return history; }
};

class Stream final : public b::IFrameStream {
public:
    explicit Stream(Source& source, std::shared_ptr<Batch> batch = {}, std::uint64_t group_token = 0,
                    std::shared_ptr<Recording> owner = {})
        : source_(source), batch_(std::move(batch)), group_token_(group_token), owner_(std::move(owner)) {}
    ~Stream() override { retire(); }
    void admit() { owns_ = true; }
    b::Status start(std::uint64_t) override { return b::Error{b::ErrorCode::unsupported, "selected-start only"}; }
    b::Result<b::FrameLease> receive(std::chrono::milliseconds timeout) override {
        std::unique_lock lock(source_.mutex);
        if (group_token_ && (!source_.live || source_.cancelled || source_.token != group_token_))
            return b::Error{b::ErrorCode::stopped, "fixture generation retired"};
        const auto thread = std::this_thread::get_id();
        if (source_.receive_owner != std::thread::id{} && source_.receive_owner != thread)
            return b::Error{b::ErrorCode::invalid_state, "receiver has more than one worker"};
        source_.receive_owner = thread;
        ++source_.receives;
        ++source_.waiting;
        struct Done {
            Source& source;
            ~Done() { --source.waiting; source.changed.notify_all(); }
        } done{source_};
        source_.changed.notify_all();
        if (!source_.changed.wait_for(lock, timeout, [&] {
            return (group_token_ && source_.token != group_token_) || source_.cancelled || source_.fault || !source_.pending.empty();
        })) return b::Error{b::ErrorCode::timeout, "waiting for test frame"};
        if (source_.cancelled || (group_token_ && source_.token != group_token_))
            return b::Error{b::ErrorCode::stopped, "fixture cancelled"};
        if (source_.fault) return b::Error{b::ErrorCode::io_error, "fixture transport failure"};
        auto frame = std::move(source_.pending.front());
        source_.pending.pop_front();
        return frame;
    }
    void request_stop() noexcept override {
        std::lock_guard lock(source_.mutex);
        if (group_token_ && (!source_.live || source_.token != group_token_)) return;
        ++source_.cancellations;
        source_.cancelled = true;
        source_.changed.notify_all();
    }
    void stop() noexcept override {
        { std::lock_guard lock(source_.mutex); ++source_.stop_calls; }
        if (group_token_) { request_stop(); return; }
        if (owner_ && owner_->stop_hook) owner_->stop_hook();
        retire();
    }
    b::StreamStatistics statistics() const override { return {}; }
private:
    void retire() noexcept {
        if (group_token_) return request_stop();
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
    const std::uint64_t group_token_;
    const std::shared_ptr<Recording> owner_; // group wrapper can outlive logical close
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
    b::Result<std::unique_ptr<b::IFrameStream>> create_stream() override { ++r_->legacy_stream_creations; return unsupported(); }
    b::Status close() override { ++r_->closes; return {}; }
    b::Result<b::StreamTopology> stream_topology() const override { return r_->declaration; }
    b::Result<b::ImageFieldOfView> image_field_of_view(const b::CameraConfiguration& c) const override {
        ++r_->legacy_optics_calls;
        if (r_->static_defects || r_->stop_hook) return b::ImageFieldOfView{0.01, 0.02};
        return b::ImageFieldOfView{c.offset_x / 100., c.offset_y / 100.};
    }
    b::StackSupport stacked_image_support() const override { return recording_stack::support(); }
    b::Result<std::unique_ptr<b::IStackedImageStream>> open_stacked_images(std::uint64_t generation) override {
        ++r_->stack_opens;
        if (!r_->stacks) return unsupported();
        auto s = std::make_shared<recording_stack::Subscription>();
        s->configuration = generation; // As recording_stack::Device: deliveries carry the opened generation.
        r_->stacks->latest = s;
        return std::unique_ptr<b::IStackedImageStream>{std::make_unique<recording_stack::Stream>(s)};
    }
    b::TaskExecutionSupport task_execution_support() const override { return recording_task::support(); }
    b::Result<std::unique_ptr<b::ITaskExecutionSession>> open_task_session(std::chrono::steady_clock::time_point) override {
        ++r_->task_opens;
        if (!r_->tasks) return unsupported();
        std::lock_guard lock(r_->tasks->mutex);
        if (r_->tasks->owned) return b::Error{b::ErrorCode::busy, "fixture task session owned"};
        auto session = std::make_unique<recording_task::Session>(r_->tasks);
        r_->tasks->observation = {}; r_->tasks->owned = true; ++r_->tasks->opens;
        return std::unique_ptr<b::ITaskExecutionSession>{std::move(session)};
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
        auto stream = std::make_unique<Stream>(source, nullptr, 0, r_);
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

template<class Base>
class StaticDefectDevice final : public Base, public b::IStaticDefectListSource {
public:
    template<class... Args>
    explicit StaticDefectDevice(std::shared_ptr<Recording> r, Args&&... args)
        : Base(r, std::forward<Args>(args)...), recording_(std::move(r)) {}
    b::StaticDefectList static_defect_list(b::ImageProductId id) const noexcept override {
        return recording_->static_defects(id);
    }
private:
    std::shared_ptr<Recording> recording_;
};

class NavigationDevice final : public Device, public b::INavigationSink {
public:
    explicit NavigationDevice(std::shared_ptr<Recording> r) : Device(r), recording_(std::move(r)) {}
    b::Status submit_navigation(b::NavigationReport) override {
        ++recording_->navigation_submissions;
        return {}; // A forwarding bug must not look like the intended Unsupported result.
    }
private:
    const std::shared_ptr<Recording> recording_;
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

class PreparedDevice : public ProductDevice, public b::IImageReceiverCoordination {
public:
    explicit PreparedDevice(std::shared_ptr<Recording> r) : ProductDevice(r), r_(std::move(r)), policy_(r_->batch->policy) {}
    b::ImageReceiverCoordination image_receiver_coordination() const noexcept override { return policy_; }
    b::Status prepared_retirement_status() const override {
        if (r_->batch->retirement_status_throws) throw std::runtime_error("fixture status unavailable");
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
protected:
    const std::shared_ptr<Recording> r_;
private:
    const b::ImageReceiverCoordination policy_;
};

class GroupDevice : public PreparedDevice, public b::IPreparedAcquisitionRetirement {
public:
    using PreparedDevice::PreparedDevice;
    ~GroupDevice() override { try { (void)close(); } catch (...) {} }

    b::Result<std::vector<std::unique_ptr<b::IFrameStream>>> start_acquisition(
        std::span<const b::StreamId> selected, std::uint64_t token) override {
        std::lock_guard lock(mutex_);
        using enum Batch::Operation;
        using Reply = Batch::Reply;
        auto& batch = *r_->batch;
        ++batch.attempts;
        batch.selected.assign(selected.begin(), selected.end());
        batch.tokens.push_back(token);
        if (closed_ || active_ || token == 0 || token <= last_token_ || unresolved() || batch.reply == Reply::reject ||
            selected.size() != r_->sources.size() ||
            !std::equal(selected.begin(), selected.end(), r_->declaration.streams.begin(), r_->declaration.streams.end(),
                [](auto id, const auto& stream) { return id == stream.id; }))
            return b::Error{b::ErrorCode::invalid_state, "fixture rejected complete batch"};
        last_token_ = token;
        std::vector<std::unique_ptr<b::IFrameStream>> result;
        result.reserve(selected.size() + 1);
        batch.history.reserve(batch.history.size() + 12);
        for (const auto id : selected) {
            const auto i = id.value;
            if (!result.empty() && batch.reply == Reply::partial_setup) {
                const auto first = selected.front().value;
                event(finalize, token, first); event(restore, token, first);
                return b::Error{b::ErrorCode::io_error, "fixture second receiver setup failed"};
            }
            result.push_back(std::make_unique<Stream>(r_->sources.at(i), r_->batch, token, r_));
            event(prepare, token, i);
        }
        if (batch.reply == Reply::extra) result.push_back(std::make_unique<Stream>(r_->sources[0], r_->batch, token, r_));
        event(start, token);
        active_ = token;
        ++batch.starts;
        for (auto& source : r_->sources) {
            std::lock_guard source_lock(source.mutex);
            source.live = true;
            source.cancelled = source.fault = false;
            source.token = token;
            source.receive_owner = {};
            ++source.generation;
            ++source.starts;
            ++batch.receivers;
        }
        if (batch.reply == Reply::missing) result.pop_back();
        if (batch.reply == Reply::null_receiver) result.back().reset();
        return result;
    }

    b::Status prepared_retirement_status() const override {
        std::lock_guard lock(mutex_);
        if (active_) return b::Error{b::ErrorCode::busy, "fixture still owns the batch"};
        if (unresolved()) return b::Error{b::ErrorCode::invalid_state, "fixture native outcome unresolved"};
        return {};
    }

    b::Result<b::PreparedRetirementOutcome> retire_prepared_acquisition(std::uint64_t token) override {
        std::lock_guard lock(mutex_);
        ++r_->batch->group_calls;
        if (!closed_ && token != 0) {
            if (active_ == token) retire_group(token);
            if (!active_ && token == retired_token_) return outcome();
        }
        return b::Error{b::ErrorCode::invalid_argument, "fixture stale or invalid group token"};
    }

    b::Status close() override {
        std::lock_guard lock(mutex_);
        if (closed_) return {};
        if (active_) retire_group(active_);
        closed_ = true;
        (void)PreparedDevice::close();
        if (unresolved()) return b::Error{b::ErrorCode::io_error, outcome().diagnostic};
        return {};
    }

private:
    using State = b::PreparedRetirementState;
    mutable std::mutex mutex_;
    std::uint64_t last_token_{}, active_{}, retired_token_{};
    State retired_state_{State::retired};
    bool closed_{};

    bool unresolved() const { return retired_state_ != State::retired; }

    b::PreparedRetirementOutcome outcome() const {
        switch (retired_state_) {
            case State::retired: return {retired_state_, {}};
            case State::acquisition_unresolved: return {retired_state_, "fixture Stop not confirmed; remote cleanup skipped"};
            case State::cleanup_unresolved: return {retired_state_, "fixture destination restoration failed"};
            case State::control_lost: return {retired_state_, "fixture confirmed control loss; no Stop attempted"};
        }
        std::terminate();
    }

    void event(Batch::Operation op, std::uint64_t token, unsigned source = 0) {
        r_->batch->history.push_back({op, token, source});
    }

    void retire_group(std::uint64_t token) {
        using enum Batch::Operation;
        auto& batch = *r_->batch;
        for (auto& source : r_->sources) {
            std::lock_guard lock(source.mutex);
            source.cancelled = true;
            source.changed.notify_all();
        }
        for (auto& source : r_->sources) {
            std::unique_lock lock(source.mutex);
            source.changed.wait(lock, [&] { return source.waiting == 0; });
        }
        std::scoped_lock source_locks(r_->sources[0].mutex, r_->sources[1].mutex);
        event(group_retire, token);
        retired_state_ = batch.next_outcome;
        if (retired_state_ != State::control_lost) { event(stop_attempt, token); ++batch.stops; }
        if (retired_state_ == State::retired || retired_state_ == State::cleanup_unresolved) event(stop_confirmed, token);
        for (unsigned i = 0; i < r_->sources.size(); ++i) {
            event(finalize, token, i);
            auto& source = r_->sources[i];
            source.live = false;
            source.pending.clear();
            ++source.retirements;
            source.changed.notify_all();
        }
        if (retired_state_ == State::retired || retired_state_ == State::cleanup_unresolved)
            for (unsigned i = 0; i < r_->sources.size(); ++i) event(restore, token, i);
        batch.receivers = 0;
        retired_token_ = token;
        active_ = 0;
    }
};

class Backend final : public b::ICameraBackend {
public:
    explicit Backend(std::shared_ptr<Recording> r) : r_(std::move(r)) {}
    Backend(std::shared_ptr<Recording> r, std::shared_ptr<Timing> timing) : r_(std::move(r)), timing_(std::move(timing)) {}
    std::string_view id() const noexcept override { return "recording-multistream"; }
    b::Result<std::vector<b::DeviceInfo>> enumerate() override { return std::vector<b::DeviceInfo>{}; }
    b::Result<std::shared_ptr<b::ICameraDevice>> open(std::string_view) override;
private:
    std::shared_ptr<Recording> r_;
    std::shared_ptr<Timing> timing_;
};

// Adds the companion to any existing recording device. Apply refuses while
// any fixture receiver is live (independent ownership enforcement). Each
// receiver start freezes the device's actual timing into its descriptors.
template<class Base>
class TimingDevice : public Base, public b::IMultiImageTimingConfiguration {
public:
    TimingDevice(std::shared_ptr<Recording> r, std::shared_ptr<Timing> t) : Base(r), rec_(std::move(r)), t_(std::move(t)) {}
    const b::ImageTimingSupport& image_timing_support() const noexcept override { return t_->support; }
    b::Result<b::ImageTimingSnapshot> read_image_timing() const override {
        if (t_->in_read) t_->in_read();
        std::lock_guard lock(t_->mutex);
        ++t_->reads;
        t_->history.push_back({Timing::Op::read, 0, true});
        if (t_->selected_read) {
            t_->history.push_back({Timing::Op::select_transport, 1, true});
            t_->history.push_back({Timing::Op::select_transport, 0, true});
        }
        using F = Timing::Fault;
        if (t_->fault == F::readback_throw) throw std::runtime_error("fixture readback exception");
        if (t_->fault == F::missing_readback) return b::Error{b::ErrorCode::io_error, "fixture readback unavailable"};
        auto s = t_->snapshot_locked();
        if (t_->fault == F::malformed_readback) s.pop_back();
        return s;
    }
    b::Status apply_image_timing(const b::ImageTimingSnapshot& desired) override {
        if (t_->in_apply) t_->in_apply();
        for (auto& source : rec_->sources) {
            std::lock_guard lock(source.mutex);
            if (source.live) return b::Error{b::ErrorCode::busy, "fixture receiver owned; nothing was written"};
        }
        if (rec_->batch && rec_->batch->receivers) return b::Error{b::ErrorCode::busy, "fixture batch owned; nothing was written"};
        std::lock_guard lock(t_->mutex);
        ++t_->applies;
        using F = Timing::Fault;
        using Op = Timing::Op;
        const auto& rate = *b::find_image_timing(desired, {100});
        const auto& t0 = rate.exposure;
        const auto t200 = b::find_image_timing(desired, {200})->exposure;
        const auto write = [&](Op op, std::uint64_t value, bool fail) -> b::Status {
            t_->history.push_back({op, value, !fail});
            if (fail) return b::Error{b::ErrorCode::io_error, "fixture setter rejected"};
            if (op == Op::write_rate) t_->rate = static_cast<std::uint32_t>(value);
            else if (op == Op::write_exposure_t0)
                t_->exposure_t0 = std::chrono::nanoseconds(t_->fault == F::quantize ? value / 10000 * 10000 : value);
            else t_->exposure_200 = std::chrono::nanoseconds(value);
            return {};
        };
        if (auto s = write(Op::write_rate, rate.frame_rate_hz, t_->fault == F::first_setter); !s) return s;
        if (auto s = write(Op::write_exposure_t0, static_cast<std::uint64_t>(t0.count()), false); !s) return s;
        if (t_->fault == F::apply_throw_after_write) throw std::runtime_error("fixture apply exception after a write");
        if (auto s = write(Op::write_exposure_200, static_cast<std::uint64_t>(t200.count()), t_->fault == F::later_setter); !s) return s;
        return {};
    }
    b::Result<std::vector<std::unique_ptr<b::IFrameStream>>> start_acquisition(
        std::span<const b::StreamId> selected, std::uint64_t token) override {
        {
            std::lock_guard lock(t_->mutex);
            if (t_->fault == Timing::Fault::drift) return b::Error{b::ErrorCode::invalid_state, "fixture native timing drifted"};
            frozen = t_->snapshot_locked();
        }
        for (auto& source : rec_->sources) { std::lock_guard lock(source.mutex); source.frozen_timing = frozen; }
        return Base::start_acquisition(selected, token);
    }
    // Last frozen run timing (operations thread writes before start; test reads at quiescence).
    b::ImageTimingSnapshot frozen;
private:
    const std::shared_ptr<Recording> rec_;
    const std::shared_ptr<Timing> t_;
};

inline b::Result<std::shared_ptr<b::ICameraDevice>> Backend::open(std::string_view) {
        ++r_->opens;
        if (r_->static_defects) {
            if (timing_) return std::shared_ptr<b::ICameraDevice>(std::make_shared<StaticDefectDevice<TimingDevice<Device>>>(r_, timing_));
            return std::shared_ptr<b::ICameraDevice>(std::make_shared<StaticDefectDevice<Device>>(r_));
        }
        if (timing_) {
            if (r_->batch && r_->batch->group_companion && r_->batch->policy == b::ImageReceiverCoordination::PreparedWholeGroup)
                return std::shared_ptr<b::ICameraDevice>(std::make_shared<TimingDevice<GroupDevice>>(r_, timing_));
            if (r_->batch) return std::shared_ptr<b::ICameraDevice>(std::make_shared<TimingDevice<PreparedDevice>>(r_, timing_));
            return std::shared_ptr<b::ICameraDevice>(std::make_shared<TimingDevice<Device>>(r_, timing_));
        }
        if (r_->batch && r_->batch->group_companion && r_->batch->policy == b::ImageReceiverCoordination::PreparedWholeGroup)
            return std::shared_ptr<b::ICameraDevice>(std::make_shared<GroupDevice>(r_));
        if (r_->batch) return std::shared_ptr<b::ICameraDevice>(std::make_shared<PreparedDevice>(r_));
        if (r_->product_optics) return std::shared_ptr<b::ICameraDevice>(std::make_shared<ProductDevice>(r_));
        if (r_->device_navigation_sink) return std::shared_ptr<b::ICameraDevice>(std::make_shared<NavigationDevice>(r_));
        return std::shared_ptr<b::ICameraDevice>(std::make_shared<Device>(r_));
}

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
    auto& source = recording->sources[p.source.value];
    std::lock_guard lock(source.mutex);
    auto timed = p;
    if (source.frozen_timing) b::set_image_timing(timed, *source.frozen_timing);
    const auto& c = timed.configuration;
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