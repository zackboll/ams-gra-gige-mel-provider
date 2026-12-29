// GIGE-MEL-SURFACE-OPTIONAL: lifecycle-first rejection of the unadvertised C2
// calibration/protection and Image candidate-object/NUC metadata registrations.
// Included by provider_multistream_tests.cpp after provider_static_optical_tests.inc
// (reuses Session, Listener, Gate, ownership and the recording fixture).
// Contract: docs/tasks/GIGE-MEL-SURFACE-OPTIONAL-design.md.
//
// Live attached channel (enabled or not, empty or nonempty callable):
// NotSupported. Provider callback/sink reentry, unavailable Control and
// detached channels: Fail. No callable is retained or invoked and no backend,
// acquisition, configuration, task, Health/BIT or held-buffer state changes.
namespace optional_tests {
using M = ir::ChannelMetadataCapabilityType;
using R = ir::Return;
using CT = ir::ChannelType;
template<class T> using Callback = std::function<void(ir::Channel&, const T*)>;

// Stage-labelled, line-independent diagnostics for the negative-control runner.
[[noreturn]] void fail(const char* stage, const std::string& detail) {
    throw std::runtime_error(std::string("optional metadata [") + stage + "]: " + detail);
}
#define OPTIONAL_CHECK(stage, e) do { if (!(e)) fail(stage, #e); } while (false)

std::string describe(const std::exception_ptr& error) {
    try { std::rethrow_exception(error); }
    catch (const std::exception& e) { return e.what(); }
    catch (...) { return "non-standard exception"; }
}

// Gate (barrier) and witness failures raised on provider or fixture threads,
// where they must not propagate, are kept here. The scenario reports them only
// after releasing its gates and joining its workers. A gate failure takes
// precedence: it invalidates any ordering the witness appeared to observe.
class Recorded {
public:
    // Call only from a catch handler; keeps the first original exception.
    void barrier() noexcept { keep(barrier_); }
    void witness() noexcept { keep(witness_); }
    void report(const char* scenario) {
        std::exception_ptr barrier, witness;
        {
            std::lock_guard lock(mutex_);
            barrier = barrier_;
            witness = witness_;
        }
        if (barrier) fail("barrier", std::string(scenario) + ": " + describe(barrier));
        if (witness) std::rethrow_exception(witness);
    }
private:
    void keep(std::exception_ptr& slot) noexcept {
        std::lock_guard lock(mutex_);
        if (!slot) slot = std::current_exception();
    }
    std::mutex mutex_;
    std::exception_ptr barrier_, witness_;
};

const char* text(R value) {
    switch (value) {
    case R::Success: return "Success";
    case R::BadPointer: return "BadPointer";
    case R::Fail: return "Fail";
    case R::NotSupported: return "NotSupported";
    case R::NotImplemented: return "NotImplemented";
    }
    return "unknown";
}

// Typed overload only. The by-value callable must be neither invoked nor
// retained: the shared sentinel returns to sole ownership after the call.
template<class T, class Channel> void reject(Channel& channel, R expected, const char* stage, const char* type) {
    const auto check = [&](R actual, const char* form) {
        if (actual != expected)
            fail(stage, std::string(type) + " " + form + " registration returned " + text(actual) + ", expected " + text(expected));
    };
    check(channel.registerMetadataCallback(Callback<T>{}), "empty");
    const auto sentinel = std::make_shared<int>(0);
    check(channel.registerMetadataCallback(Callback<T>{[sentinel](auto&, auto*) { ++*sentinel; }}), "nonempty");
    if (*sentinel != 0 || sentinel.use_count() != 1)
        fail("non-retention", std::string(type) + " callable invoked " + std::to_string(*sentinel) +
             " times, use_count " + std::to_string(sentinel.use_count()));
}

void c2_all(ir::C2Channel& c2, R expected, const char* stage) {
    reject<mel::CalibrationConfiguration>(c2, expected, stage, "mel::CalibrationConfiguration");
    reject<ir::CameraProtectCmdResp>(c2, expected, stage, "ir::CameraProtectCmdResp");
    reject<mel::CalibrationStatus>(c2, expected, stage, "mel::CalibrationStatus");
}

void image_all(ir::ImageChannel& image, R expected, const char* stage) {
    reject<ir::CandidateObjectMessage>(image, expected, stage, "ir::CandidateObjectMessage");
    reject<ir::CandidateObjectPreProcMessage>(image, expected, stage, "ir::CandidateObjectPreProcMessage");
    reject<ir::NUC_TempData>(image, expected, stage, "ir::NUC_TempData");
}

// The three types with a pinned enumerator are absent from discovery and every
// attached channel. CalibrationConfiguration, CalibrationStatus and NUC_TempData
// have no enumerator: the exact unchanged sets prove no value was invented.
void unadvertised(Session& s, ir::C2Channel& c2, ir::ImageChannel& image) {
    const std::set c2_expected{M::ChannelCommsTestRep, M::CommandStatus, M::BITConfiguration, M::BITStatus};
    const std::set image_expected{M::ChannelCommsTestRep, M::NavigationReportResp};
    for (const auto& cap : s.control->getCapabilities()) {
        const auto& metadata = cap.getChannelMetadataCapabilities();
        for (const auto value : {M::CameraProtectCmdResp, M::CandidateObjectMessage, M::CandidateObjectPreProcMessage})
            OPTIONAL_CHECK("capability", !metadata.contains(value));
        if (cap.getChannelTypes() == std::vector{CT::CommandAndControl}) OPTIONAL_CHECK("capability", metadata == c2_expected);
        if (cap.getChannelTypes() == std::vector{CT::IRSTImage}) OPTIONAL_CHECK("capability", metadata == image_expected);
    }
    OPTIONAL_CHECK("capability", c2.getCapabilities().getChannelMetadataCapabilities() == c2_expected);
    OPTIONAL_CHECK("capability", image.getCapabilities().getChannelMetadataCapabilities() == image_expected);
}

// A. Capability and basic rejection, repeated, before/while/after enable.
void live_rejection() {
    Session s;
    CHECK(s.control->init("") == R::Success);
    const auto listener = std::make_shared<Listener>();
    const auto image = s.image(100, listener); // bound, so enable starts acquisition
    const auto c2 = s.c2();
    CHECK(c2);
    unadvertised(s, *c2, *image);
    for (int repeat = 0; repeat < 3; ++repeat) { // No slot: never the duplicate-registration Fail.
        c2_all(*c2, R::NotSupported, "live");
        image_all(*image, R::NotSupported, "live");
    }
    CHECK(c2->enable() == R::Success);
    c2_all(*c2, R::NotSupported, "enabled");
    CHECK(c2->disable() == R::Success);
    c2_all(*c2, R::NotSupported, "disabled");
    CHECK(image->enable() == R::Success);
    image_all(*image, R::NotSupported, "enabled");
    CHECK(image->disable() == R::Success);
    image_all(*image, R::NotSupported, "disabled");
    unadvertised(s, *c2, *image);
    CHECK(s.stats().callback_failures == 0);
}

// B. Reentry from admitted provider callbacks, including while another thread
// holds the operation lock draining that callback; detach; replacement;
// manager-first and Control retirement.
void lifecycle_and_reentry() {
    Session a, b;
    CHECK(a.control->init("") == R::Success && b.control->init("") == R::Success);
    const auto listener = std::make_shared<Listener>();
    const auto c2 = a.c2(), other_c2 = b.c2();
    const auto image = a.image(100, listener, false), other_image = b.image(100, listener, false);
    CHECK(c2 && other_c2);
    c2_all(*other_c2, R::NotSupported, "live");
    image_all(*other_image, R::NotSupported, "live");

    // Same-runtime and cross-runtime reentry from both C2 and Image dispatch.
    for (ir::Channel* dispatcher : {static_cast<ir::Channel*>(c2.get()), static_cast<ir::Channel*>(image.get())}) {
        std::exception_ptr failure;
        bool entered = false;
        CHECK(dispatcher->registerMetadataCallback(Callback<ir::ChannelCommsTestRep>{[&](auto&, auto*) {
            entered = true;
            try {
                c2_all(*c2, R::Fail, "reentry");
                image_all(*image, R::Fail, "reentry");
                c2_all(*other_c2, R::Fail, "cross-runtime reentry");
                image_all(*other_image, R::Fail, "cross-runtime reentry");
            } catch (...) { failure = std::current_exception(); }
        }}) == R::Success);
        CHECK(static_cast<bool>(dispatcher->send(ir::ChannelCommsTestReq{}).get()));
        if (failure) std::rethrow_exception(failure);
        CHECK(entered);
    }
    CHECK(a.stats().callback_failures == 0 && b.stats().callback_failures == 0);

    // Reentry while detach holds the operation lock and waits for this very
    // callback: rejection must not need that lock (a lock would deadlock here).
    // A failed consumer gate is recorded and never credited as ordering evidence.
    {
        Session c;
        CHECK(c.control->init("") == R::Success);
        const auto gated = c.image(100, listener, false);
        const auto peer = c.c2();
        CHECK(peer);
        Gate consumer;
        std::promise<void> draining;
        auto drain_observed = draining.get_future();
        Recorded recorded; // written on the provider callback thread
        std::atomic<bool> draining_seen{false}, under_detach{false}, checked{false};
        std::future<mel::ErrorOr<std::shared_ptr<ir::ChannelCommsTestRep>>> sent;
        std::future<R> detach;
        struct Release { Gate& gate; ~Release() { gate.open(); } } release{consumer};
        CHECK(gated->registerMetadataCallback(Callback<ir::ChannelCommsTestRep>{[&](auto&, auto*) {
            try { consumer.block(); } catch (...) { recorded.barrier(); return; } // No witness without the hold.
            under_detach = draining_seen.load(); // Published before the gate opened.
            try {
                c2_all(*peer, R::Fail, "reentry under detach");
                image_all(*gated, R::Fail, "reentry under detach");
                checked = true;
            } catch (...) { recorded.witness(); }
        }}) == R::Success);
        sent = std::async(std::launch::async, [&] { return gated->send(ir::ChannelCommsTestReq{}).get(); });
        std::exception_ptr ordering; // main-thread witness failure, reported after cleanup
        bool observed = false, pending = false;
        try {
            consumer.wait();
            detach = std::async(std::launch::async, [&] {
                using Point = gige_mel::test_seams::ConfigurationResponsePoint;
                gige_mel::test_seams::set_configuration_response_hook([](Point point, void* context) noexcept {
                    if (point != Point::detach_waiting) return;
                    try { static_cast<std::promise<void>*>(context)->set_value(); } catch (...) {}
                }, &draining);
                const auto result = c.control->detachChannel(gated);
                gige_mel::test_seams::set_configuration_response_hook(nullptr, nullptr);
                return result;
            });
            observed = drain_observed.wait_for(3s) == std::future_status::ready;
            pending = detach.wait_for(0ns) == std::future_status::timeout;
            draining_seen = observed && pending;
        } catch (...) { ordering = std::current_exception(); }
        consumer.open();
        // Join the send and detach workers before reporting anything.
        const bool sent_done = sent.wait_for(3s) == std::future_status::ready;
        const bool detach_done = detach.valid() && detach.wait_for(3s) == std::future_status::ready;
        recorded.report("reentry under detach");
        if (ordering) std::rethrow_exception(ordering);
        CHECK(sent_done && static_cast<bool>(sent.get()));
        CHECK(detach_done && detach.get() == R::Success);
        CHECK(observed && pending && under_detach && checked);
    }

    // Detach, replacement and retained old handles.
    CHECK(a.control->detachChannel(c2) == R::Success && a.control->detachChannel(image) == R::Success);
    c2_all(*c2, R::Fail, "detached");
    image_all(*image, R::Fail, "detached");
    const auto c2_replacement = a.c2();
    const auto image_replacement = a.image(100, listener, false);
    CHECK(c2_replacement && c2_replacement != c2 && image_replacement != image);
    c2_all(*c2_replacement, R::NotSupported, "replacement");
    image_all(*image_replacement, R::NotSupported, "replacement");
    c2_all(*c2, R::Fail, "detached");
    image_all(*image, R::Fail, "detached");

    // Manager retirement alone leaves the Control-owned attachments usable.
    a.manager.reset();
    c2_all(*c2_replacement, R::NotSupported, "manager-first");
    image_all(*image_replacement, R::NotSupported, "manager-first");
    const std::weak_ptr<ir::Control> owner = a.control;
    a.control.reset();
    CHECK(owner.expired());
    c2_all(*c2_replacement, R::Fail, "control retired");
    image_all(*image_replacement, R::Fail, "control retired");
    c2_all(*c2, R::Fail, "control retired");
    b.control.reset();
    c2_all(*other_c2, R::Fail, "control retired");
    image_all(*other_image, R::Fail, "control retired");
    CHECK(!ownership(a, 0).starts && !ownership(b, 0).starts && !a.recording->applies && !b.recording->applies);
}

// Control has expired, but its destructor is held stopping the first Image,
// before it reaches the later Image and C2 attachments (still not detached).
// The hook runs inside the fixture's noexcept Stream::stop(): a gate failure is
// recorded there and reported after the retirement worker is joined. Only the
// first stop is held; retirement stops again after the gate opens, and a
// second block() on the one-shot Gate would itself be a gate error.
void control_retiring() {
    Gate stop;
    Recorded recorded;
    std::atomic<bool> held{false};
    auto fixture = optical_tests::fixed_rasters();
    fixture->stop_hook = [&] {
        if (held.exchange(true)) return;
        try { stop.block(); } catch (...) { recorded.barrier(); }
    };
    Session s(fixture);
    CHECK(s.control->init("") == R::Success);
    const auto listener = std::make_shared<Listener>();
    const auto first = s.image(100, listener);
    const auto second = s.image(300, listener, false);
    const auto c2 = s.c2();
    CHECK(c2);
    c2_all(*c2, R::NotSupported, "live");
    image_all(*second, R::NotSupported, "live");
    CHECK(first->enable() == R::Success);
    const std::weak_ptr<ir::Control> owner = s.control;
    std::future<void> retirement;
    struct Release { Gate& gate; ~Release() { gate.open(); } } release{stop};
    retirement = std::async(std::launch::async, [control = std::move(s.control)]() mutable { control.reset(); });
    std::exception_ptr witness; // reported after the retirement worker is joined
    try {
        stop.wait();
        CHECK(owner.expired());
        c2_all(*c2, R::Fail, "control retiring");
        image_all(*second, R::Fail, "control retiring");
        CHECK(retirement.wait_for(0ns) == std::future_status::timeout); // Not yet detached individually.
    } catch (...) { witness = std::current_exception(); }
    stop.open();
    const bool retired = retirement.wait_for(3s) == std::future_status::ready;
    recorded.report("control retiring");
    if (witness) std::rethrow_exception(witness);
    CHECK(retired);
    retirement.get();
    c2_all(*c2, R::Fail, "control retired");
    image_all(*second, R::Fail, "control retired");
}

// Retains one genuinely delivered stack product.
struct HeldStack final : ir::StackedImageListener {
    std::mutex mutex;
    std::condition_variable changed;
    std::shared_ptr<ir::Buffer> held;
    std::vector<std::byte> bytes;
    void onImage(const ir::Channel&, const ir::FrameHeader&, std::shared_ptr<ir::Buffer>) override {}
    R onImageStack(ir::Channel&, const ir::StackFrameHeader&, std::shared_ptr<ir::Buffer> buffer) override {
        const auto* data = static_cast<const std::byte*>(buffer->getImageAddress());
        std::lock_guard lock(mutex);
        bytes.assign(data, data + 24);
        held = std::move(buffer);
        changed.notify_all();
        return R::Success;
    }
    std::shared_ptr<ir::Buffer> wait() {
        std::unique_lock lock(mutex);
        CHECK(changed.wait_for(lock, 3s, [&] { return held != nullptr; }));
        return held;
    }
};

// Committed configuration, acquisition ownership and BIT fault state from the
// first Health batch. Periodic counters are deliberately not compared.
struct Observed {
    std::string generation, valid, acquisition;
    std::size_t faults{};
    bool operator==(const Observed&) const = default;
};

Observed observe(Session& s) {
    auto health = std::dynamic_pointer_cast<ir::HealthStatusChannel>(s.control->attachChannel(s.config(CT::HealthAndStatus)));
    CHECK(health);
    std::mutex mutex;
    std::condition_variable changed;
    std::optional<std::map<std::string, std::string>> details;
    std::optional<std::size_t> faults;
    // Join the worker and drain callbacks before the borrowed state is destroyed.
    struct Retire {
        std::shared_ptr<ir::Control> control;
        std::shared_ptr<ir::HealthStatusChannel> channel;
        ~Retire() { try { (void)channel->disable(); (void)control->detachChannel(channel); } catch (...) {} }
    } retire{s.control, health};
    CHECK(health->registerMetadataCallback(Callback<mel::MFA_StatusDetailed>{[&](auto&, auto* message) {
        std::lock_guard lock(mutex);
        if (details) return;
        details.emplace();
        for (const auto& pair : message->getStatus()) details->emplace(pair.getName(), pair.getValue());
        changed.notify_all();
    }}) == R::Success);
    CHECK(health->registerMetadataCallback(Callback<mel::BIT_Status>{[&](auto&, auto* message) {
        std::lock_guard lock(mutex);
        if (!faults) faults = message->getFaults().size();
        changed.notify_all();
    }}) == R::Success);
    CHECK(health->enable() == R::Success);
    std::unique_lock lock(mutex);
    CHECK(changed.wait_for(lock, 3s, [&] { return details && faults; }));
    return {details->at("gige_mel.configuration_generation"), details->at("gige_mel.configuration_valid"),
            details->at("gige_mel.acquisition_state"), *faults};
}

struct DeviceWork {
    unsigned opens, closes, reads, applies, streams, stack_opens, task_opens, navigation, stack_source_opens, tasks;
    bool operator==(const DeviceWork&) const = default;
};
DeviceWork device_work(const rm::Recording& r) {
    return {r.opens, r.closes, r.reads, r.applies, r.legacy_stream_creations, r.stack_opens, r.task_opens,
            r.navigation_submissions, r.stacks->opens, r.tasks->opens};
}

// C. No side effects while Image acquisition runs and delivered Image and Stack
// buffers are held by the application.
void no_side_effects() {
    auto fixture = std::make_shared<rm::Recording>();
    fixture->stacks = std::make_shared<recording_stack::Recording>();
    fixture->tasks = std::make_shared<recording_task::Recording>();
    Session s(fixture);
    CHECK(s.control->init("") == R::Success);
    const auto c2 = s.c2();
    CHECK(c2);
    std::atomic<unsigned> statuses{0};
    CHECK(c2->registerMetadataCallback(Callback<ir::CommandStatus>{[&](auto&, auto*) { ++statuses; }}) == R::Success);

    const auto stack_listener = std::make_shared<HeldStack>();
    const auto stack = s.control->attachChannel(s.config(CT::StackedImage, 0, stack_listener));
    CHECK(stack && stack->registerBuffer(s.buffer(24)) == R::Success && stack->enable() == R::Success);
    const auto subscription = fixture->stacks->latest;
    CHECK(subscription);
    subscription->deliver();
    const auto held_stack = stack_listener->wait();
    const auto pixels = recording_stack::pixels();
    {
        std::lock_guard lock(stack_listener->mutex);
        CHECK(std::equal(pixels->begin(), pixels->end(), stack_listener->bytes.begin(), stack_listener->bytes.end()));
    }
    subscription->wait_after_delivery();
    CHECK(stack->disable() == R::Success); // The delivered buffer stays application-held.

    const auto listener = std::make_shared<Listener>();
    listener->retain = true;
    const auto image = s.image(100, listener);
    CHECK(image->enable() == R::Success);
    rm::deliver(fixture, {100}, 1);
    listener->wait(1);
    const auto frame = listener->at(0);
    CHECK(frame.held && !frame.bytes.empty());

    const auto before = observe(s);
    CHECK(before.acquisition == "running" && before.valid == "true" && before.faults == 0);
    const auto work = device_work(*fixture);
    const auto source = ownership(s, 0);
    const auto stats = s.stats();
    unsigned stop_requests;
    { std::lock_guard lock(subscription->mutex); stop_requests = subscription->stop_requests; }
    for (int repeat = 0; repeat < 3; ++repeat) {
        c2_all(*c2, R::NotSupported, "no side effects");
        image_all(*image, R::NotSupported, "no side effects");
    }
    const auto after = observe(s);
    OPTIONAL_CHECK("no side effects", after == before);
    OPTIONAL_CHECK("no side effects", device_work(*fixture) == work);
    const auto now = ownership(s, 0);
    OPTIONAL_CHECK("no side effects", now.live && now.starts == source.starts && now.retirements == source.retirements);
    const auto current = s.stats();
    OPTIONAL_CHECK("no side effects", current.delivered_frames == stats.delivered_frames &&
        current.rejected_frames == stats.rejected_frames && current.dropped_no_buffer == stats.dropped_no_buffer &&
        current.callback_failures == 0 && current.stream_failures == 0);
    OPTIONAL_CHECK("no side effects", statuses == 0 && fixture->stacks->latest == subscription && !fixture->tasks->owned);
    { std::lock_guard lock(subscription->mutex); OPTIONAL_CHECK("no side effects", subscription->stop_requests == stop_requests); }
    OPTIONAL_CHECK("held buffers", std::memcmp(frame.bytes.data(), frame.held->getImageAddress(), frame.bytes.size()) == 0);
    OPTIONAL_CHECK("held buffers", std::memcmp(pixels->data(), held_stack->getImageAddress(), pixels->size()) == 0);
    CHECK(image->disable() == R::Success);
    // Still held by the application until its own explicit release.
    OPTIONAL_CHECK("held buffers", frame.held->release() == R::Success);
    OPTIONAL_CHECK("held buffers", held_stack->release() == R::Success);
    CHECK(s.control->detachChannel(image) == R::Success && s.control->detachChannel(stack) == R::Success);
}

int run() try {
    live_rejection();
    lifecycle_and_reentry();
    control_retiring();
    no_side_effects();
    std::cout << "SURFACE_OPTIONAL_METADATA_COMPLETE 4 scenarios\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}

#undef OPTIONAL_CHECK
} // namespace optional_tests
