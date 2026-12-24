// GIGE-MEL-MSTREAM-007: SDK-free multi-image timing configuration contracts.
// Included by provider_multistream_tests.cpp (shares its Session/Listener
// helpers and the recording fixture). Fixture scopes are not detector facts.
namespace timing_tests {
using Fault = rm::Timing::Fault;
using Op = rm::Timing::Op;
using StatusCallback = std::function<void(ir::Channel&, const ir::CommandStatus*)>;

std::string payload(std::uint32_t rate, std::int64_t e0, std::int64_t e200, std::int64_t e300 = -1) {
    if (e300 < 0) e300 = e0;
    return R"({"schema":"gige-mel.multi-image-timing","version":1,"products":[)"
           R"({"product_id":100,"frame_rate_hz":)" + std::to_string(rate) + R"(,"exposure_ns":)" + std::to_string(e0) + "},"
           R"({"product_id":200,"frame_rate_hz":)" + std::to_string(rate) + R"(,"exposure_ns":)" + std::to_string(e200) + "},"
           R"({"product_id":300,"frame_rate_hz":)" + std::to_string(rate) + R"(,"exposure_ns":)" + std::to_string(e300) + "}]}";
}
ir::ConfigSetCommand command(std::uint32_t id, std::string text) {
    ir::ConfigSetCommand c;
    c.setCommandID(id);
    c.setConfig(std::move(text));
    return c;
}

struct Fixture {
    std::shared_ptr<rm::Recording> recording = std::make_shared<rm::Recording>();
    std::shared_ptr<rm::Timing> timing = std::make_shared<rm::Timing>();
    std::vector<std::vector<std::byte>> storage;
    std::shared_ptr<API_Manager> manager;
    std::shared_ptr<ir::Control> control;
    std::shared_ptr<ir::C2Channel> c2;
    std::mutex mutex;
    std::vector<ir::CommandStatus> statuses;
    explicit Fixture(std::shared_ptr<rm::Batch> batch = {}, bool companion = true) {
        recording->batch = std::move(batch);
        manager = gige_mel::make_api_manager({.instance = "timing", .device_id = "recording"},
            companion ? std::make_shared<rm::Backend>(recording, timing) : std::make_shared<rm::Backend>(recording));
        control = ir::getControl("timing", manager);
        CHECK(control);
    }
    void init() {
        CHECK(control->init("") == ir::Return::Success);
        ir::Config cfg;
        cfg.setChannelType(ir::ChannelType::CommandAndControl);
        for (const auto& c : control->getCapabilities())
            if (c.getChannelTypes() == std::vector{ir::ChannelType::CommandAndControl}) cfg.setChanID(c.getChanID());
        c2 = std::dynamic_pointer_cast<ir::C2Channel>(control->attachChannel(cfg));
        CHECK(c2 && c2->registerMetadataCallback(StatusCallback{[this](auto&, const ir::CommandStatus* s) {
            std::lock_guard lock(mutex); statuses.push_back(*s);
        }}) == ir::Return::Success);
    }
    const ir::ChannelCapability& cap(unsigned id) {
        for (const auto& entry : control->getCapabilities())
            if (entry.getChanID().getDescriptiveLabel() == "timing/image/" + std::to_string(id)) return entry;
        throw std::runtime_error("missing capability");
    }
    std::shared_ptr<ir::ImageChannel> image(unsigned id, std::shared_ptr<Listener> listener) {
        ir::Config cfg;
        cfg.setChannelType(ir::ChannelType::IRSTImage); cfg.setChanID(cap(id).getChanID()); cfg.setImgLstnr(std::move(listener));
        auto ch = std::dynamic_pointer_cast<ir::ImageChannel>(control->attachChannel(cfg));
        CHECK(ch);
        const auto size = ch->getCapabilities().getBufferSize();
        auto buffer = ir::getBuffer("timing", manager);
        CHECK(buffer && buffer->init(storage.emplace_back(size).data(), size, 0) == ir::Return::Success);
        CHECK(ch->registerBuffer(buffer) == ir::Return::Success);
        return ch;
    }
    ir::CommandStatus last_status() { std::lock_guard lock(mutex); CHECK(!statuses.empty()); return statuses.back(); }
    std::size_t status_count() { std::lock_guard lock(mutex); return statuses.size(); }
    // Ready future result: Success, Fail, or an error code.
    std::variant<ir::Return, mel::ErrorCode> send(std::uint32_t id, std::string text) {
        auto result = c2->send(command(id, std::move(text))).get();
        if (!result) return result.getError().getCode();
        return *result.get();
    }
    gige_mel::ProviderStatistics stats() { return gige_mel::provider_statistics(manager); }
    b::ImageTimingSnapshot native() { std::lock_guard lock(timing->mutex); return timing->snapshot_locked(); }
    unsigned writes() {
        unsigned n = 0;
        for (const auto& e : timing->events()) n += e.op != Op::read && e.op != Op::select_transport;
        return n;
    }
};

using Outcome = std::variant<ir::Return, mel::ErrorCode>;
bool is(const Outcome& o, ir::Return r) { return std::holds_alternative<ir::Return>(o) && std::get<ir::Return>(o) == r; }
bool is(const Outcome& o, mel::ErrorCode c) { return std::holds_alternative<mel::ErrorCode>(o) && std::get<mel::ErrorCode>(o) == c; }

struct Sample {
    mel::MFA_Status status;
    std::map<std::string, std::string> details;
    ir::SubsystemStatusResp subsystem;
    const std::string& at(const std::string& name) const { return details.at(name); }
};

// Persistent observer of Status, Detailed and Subsystem from one cycle
// (extends the GIGE-MEL-DEPLOY-003-R1 Detailed-only observer).
//
// Causal sequencing: the channel's single Health worker captures a snapshot,
// dispatches it, and captures the next one only after that dispatch returns.
// The first sample recorded after fence() may have been captured BEFORE the
// fence; every later sample was captured after it. after_fence() returns both
// so the first is validated against the contract of its own generation and
// only the second is required to show the phase. (Hosted run 49724214502:
// the reviewed next() required "applying" of the first.)
//
// Retirement: the attachment is declared last. On every exit, including a
// throwing constructor or a failed assertion, a held dispatch is released and
// the channel disabled (worker joined) and detached (callbacks drained) before
// the samples and synchronization members are destroyed.
struct HealthObserver {
    enum class Hold { idle, armed, holding, released };
    std::mutex m;
    std::condition_variable cv;
    std::vector<Sample> samples; // capture order (one worker per enable)
    // Staging fields are accessed only by the single Health publisher, in
    // callback order. The test thread receives only complete batch copies.
    Sample pending;
    Hold hold_state{Hold::idle};
    bool hold_expired{false};
    struct Attachment {
        HealthObserver& owner;
        std::shared_ptr<ir::Control> control;
        std::shared_ptr<ir::HealthStatusChannel> channel;
        explicit Attachment(HealthObserver& o) : owner(o) {}
        Attachment(const Attachment&) = delete;
        Attachment& operator=(const Attachment&) = delete;
        ~Attachment() { retire(); }
        void retire() noexcept {
            owner.release();
            if (channel && control) {
                try { (void)channel->disable(); (void)control->detachChannel(channel); } catch (...) {}
            }
            channel.reset();
            control.reset();
        }
    } attachment{*this};

    explicit HealthObserver(Fixture& f) {
        attachment.control = f.control;
        ir::Config cfg;
        cfg.setChannelType(ir::ChannelType::HealthAndStatus);
        for (const auto& c : f.control->getCapabilities())
            if (c.getChannelTypes() == std::vector{ir::ChannelType::HealthAndStatus}) cfg.setChanID(c.getChanID());
        attachment.channel = std::dynamic_pointer_cast<ir::HealthStatusChannel>(f.control->attachChannel(cfg));
        CHECK(attachment.channel);
        CHECK(attachment.channel->registerMetadataCallback(std::function<void(ir::Channel&, const mel::MFA_Status*)>{
            [this](auto&, auto* msg) { pending.status = *msg; }}) == ir::Return::Success);
        CHECK(attachment.channel->registerMetadataCallback(std::function<void(ir::Channel&, const mel::MFA_StatusDetailed*)>{
            [this](auto&, auto* msg) {
                pending.details.clear();
                for (const auto& p : msg->getStatus()) pending.details.emplace(p.getName(), p.getValue());
            }}) == ir::Return::Success);
        CHECK(attachment.channel->registerMetadataCallback(std::function<void(ir::Channel&, const ir::SubsystemStatusResp*)>{
            [this](auto&, auto* msg) { record(*msg); }}) == ir::Return::Success);
        CHECK(attachment.channel->enable() == ir::Return::Success);
    }
    HealthObserver(const HealthObserver&) = delete;
    HealthObserver& operator=(const HealthObserver&) = delete;

    std::shared_ptr<ir::HealthStatusChannel> channel() const { return attachment.channel; }
    // Health worker. A held dispatch waits (bounded) for release().
    void record(const ir::SubsystemStatusResp& msg) {
        pending.subsystem = msg;
        std::unique_lock lock(m);
        if (hold_state == Hold::armed) {
            hold_state = Hold::holding;
            cv.notify_all();
            if (!cv.wait_for(lock, 4s, [&] { return hold_state == Hold::released; })) hold_expired = true;
        }
        samples.push_back(std::move(pending));
        cv.notify_all();
    }
    // Hold the next dispatch before it is recorded; its snapshot is already captured.
    void hold_next() {
        std::lock_guard lock(m);
        CHECK(hold_state == Hold::idle || hold_state == Hold::released);
        hold_state = Hold::armed;
    }
    void await_held() {
        std::unique_lock lock(m);
        CHECK(cv.wait_for(lock, 3s, [&] { return hold_state == Hold::holding; }));
    }
    void release() noexcept {
        { std::lock_guard lock(m); if (hold_state != Hold::idle) hold_state = Hold::released; }
        cv.notify_all();
    }
    bool held_too_long() { std::lock_guard lock(m); return hold_expired; }
    std::size_t fence() { std::lock_guard lock(m); return samples.size(); }
    // {first sample recorded after FENCE, first sample captured after it}.
    std::pair<Sample, Sample> after_fence(std::size_t mark) {
        std::unique_lock lock(m);
        CHECK(cv.wait_for(lock, 3s, [&] { return samples.size() >= mark + 2; }));
        return {samples[mark], samples[mark + 1]};
    }
    Sample first() {
        std::unique_lock lock(m);
        CHECK(cv.wait_for(lock, 3s, [&] { return !samples.empty(); }));
        return samples.front();
    }
    std::vector<Sample> recorded() { std::lock_guard lock(m); return samples; }
    // Explicit, checked retirement; the attachment retires on any other exit.
    void close() {
        release();
        CHECK(attachment.channel && attachment.control);
        const bool disabled = attachment.channel->disable() == ir::Return::Success;
        const bool detached = attachment.control->detachChannel(attachment.channel) == ir::Return::Success;
        if (detached) { attachment.channel.reset(); attachment.control.reset(); } // else retried on destruction
        CHECK(disabled && detached);
    }
};

// First Detailed sample after enable; retired before return or unwinding.
Sample health_detail(Fixture& f) {
    HealthObserver observer(f);
    auto sample = observer.first();
    observer.close();
    return sample;
}

// Hold the Health worker in dispatch of a snapshot captured after every
// earlier transaction completed and before the next one starts. Returns the
// settled sample (captured after the call began).
Sample hold_settled(HealthObserver& health) {
    const auto settled = health.after_fence(health.fence()).second;
    health.hold_next();
    health.await_held();
    return settled;
}

// Actual timing per product as published (100 and 300 share transport 0).
struct TimingValues { std::uint32_t rate; std::int64_t e100, e300, e200; };
std::uint64_t generation_of(const Sample& s) { return std::stoull(s.at("gige_mel.configuration_generation")); }
std::string timing_state(const Sample& s) { return s.at("gige_mel.image_timing_state"); }
// Applying: no current or historical value of any product, no product count.
void check_applying(const Sample& s) {
    CHECK(timing_state(s) == "applying" && s.at("gige_mel.image_timing_products") == "0");
    CHECK(s.at("gige_mel.configuration_valid") == "true"); // Last committed validity, not current readback.
    CHECK(s.status.getMFAState() == mel::MFA_State::Unknown);
    CHECK(s.status.getMFAStateDescription().find("in progress") != std::string::npos);
    const auto csci = s.subsystem.getCSCI();
    CHECK(csci.size() == 1 && csci.front().getMode() == ir::CSCIMode::Unknown);
    CHECK(s.subsystem.getFailureLevel() == ir::Failure::Available); // No software fault introduced by applying.
    CHECK(std::ranges::none_of(s.details, [](const auto& p) {
        return p.first.starts_with("gige_mel.image_timing.") || p.first.starts_with("gige_mel.image_timing_historical.");
    }));
}
// Current: exactly one complete snapshot with these values, nothing historical.
void check_current(const Sample& s, const TimingValues& v) {
    CHECK(timing_state(s) == "current" && s.at("gige_mel.configuration_valid") == "true");
    CHECK(s.at("gige_mel.image_timing_products") == "3");
    for (const auto& [product, exposure] : {std::pair{100, v.e100}, std::pair{300, v.e300}, std::pair{200, v.e200}}) {
        const auto prefix = "gige_mel.image_timing." + std::to_string(product);
        CHECK(s.at(prefix + ".frame_rate_hz") == std::to_string(v.rate));
        CHECK(s.at(prefix + ".exposure_ns") == std::to_string(exposure));
    }
    CHECK(std::ranges::none_of(s.details, [](const auto& p) { return p.first.starts_with("gige_mel.image_timing_historical."); }));
}
// Any recorded sample: applying at a generation whose transaction was in
// progress, or current with exactly the authoritative values of its generation.
void check_consistent(const Sample& s, const std::map<std::uint64_t, TimingValues>& authoritative,
                      const std::vector<std::uint64_t>& applying) {
    if (timing_state(s) == "applying") {
        check_applying(s);
        CHECK(std::ranges::find(applying, generation_of(s)) != applying.end());
        return;
    }
    const auto found = authoritative.find(generation_of(s));
    CHECK(found != authoritative.end());
    check_current(s, found->second);
}

namespace {
// Test-owned barriers and asynchronous work. Declared after (so destroyed
// before) everything the work references: on every exit it opens both
// barriers, joins every task, and only then clears the fixture hooks, so a
// failed assertion never leaves a transaction blocked or a task (or hook)
// referring to destroyed state.
struct Concurrent {
    std::shared_ptr<rm::Timing> timing;
    Gate apply_gate, read_gate;
    std::vector<std::function<void()>> joins;
    explicit Concurrent(std::shared_ptr<rm::Timing> t) : timing(std::move(t)) {}
    Concurrent(const Concurrent&) = delete;
    Concurrent& operator=(const Concurrent&) = delete;
    template<class F> auto spawn(F work) {
        auto future = std::async(std::launch::async, std::move(work)).share();
        joins.push_back([future] { future.wait(); });
        return future;
    }
    ~Concurrent() {
        apply_gate.open();
        read_gate.open();
        for (const auto& join : joins) join();
        std::lock_guard lock(timing->mutex);
        timing->in_apply = {};
        timing->in_read = {};
    }
};
} // namespace

// A. Admission, parsing and validation; no native effect on rejection.
void admission_and_validation() {
    {
        Fixture absent({}, false);
        absent.init();
        CHECK(is(absent.send(1, payload(20, 1'000'000, 2'000'000)), mel::ErrorCode::Unsupported));
        CHECK(absent.last_status().getReasonID() == ir::CannotComply::CapabilityUnavailable);
        CHECK(absent.recording->applies == 0 && absent.recording->reads == 0);
    }
    Fixture f;
    f.init();
    const auto reads = f.timing->reads;
    CHECK(f.writes() == 0 && reads == 1); // admission readback only
    const auto invalid = [&](std::uint32_t id, const std::string& text, mel::ErrorCode code = mel::ErrorCode::InvalidParameters) {
        CHECK(is(f.send(id, text), code));
        const auto s = f.last_status();
        CHECK(s.getCommandID() == id && s.getState() == ir::CommandState::Rejected);
    };
    const std::string head = R"({"schema":"gige-mel.multi-image-timing","version":1,"products":[)";
    const std::string p100 = R"({"product_id":100,"frame_rate_hz":20,"exposure_ns":1000000})";
    const std::string p200 = R"({"product_id":200,"frame_rate_hz":20,"exposure_ns":2000000})";
    const std::string p300 = R"({"product_id":300,"frame_rate_hz":20,"exposure_ns":1000000})";
    invalid(10, head + p100 + "," + p200 + "]}");                              // missing product
    invalid(11, head + p100 + "," + p200 + "," + p300 + "," + p100 + "]}");      // duplicate product
    invalid(12, head + p100 + "," + p200 + "," + R"({"product_id":999,"frame_rate_hz":20,"exposure_ns":1})" + "]}");
    invalid(13, payload(20, 1'000'000, 2'000'000, 3'000'000));                 // conflicting transport exposure
    invalid(14, head + p100 + "," + R"({"product_id":200,"frame_rate_hz":25,"exposure_ns":2000000})" + "," + p300 + "]}"); // device rate
    invalid(15, head + p100 + "," + p200 + "," + p300 + "], \"x\":1}");          // unknown member
    invalid(16, head + p100 + "," + p200 + "," + p300 + "],\"version\":1}");     // duplicate decoded member
    invalid(17, R"({"schema":"gige-mel.multi-image-timing","\u0076ersion":1,"version":1,"products":[]})");
    invalid(18, head + R"({"product_id":100,"frame_rate_hz":20.0,"exposure_ns":1000000})" + "]}");
    invalid(19, head + R"({"product_id":100,"frame_rate_hz":4294967296,"exposure_ns":1})" + "]}");
    invalid(20, head + R"({"product_id":100,"frame_rate_hz":20,"exposure_ns":9223372036854775808})" + "]}");
    invalid(21, head + R"({"product_id":100,"frame_rate_hz":0,"exposure_ns":1})" + "]}");
    invalid(22, head + R"({"product_id":100,"frame_rate_hz":20})" + "]}");     // incomplete product (no defaults)
    invalid(23, payload(20, 1'000'000, 2'000'000) + " x");                     // trailing content
    invalid(24, std::string(4097, ' '));                                       // oversized
    std::string many = head;
    for (unsigned i = 0; i < 33; ++i) many += (i ? "," : "") + std::string(R"({"product_id":)") + std::to_string(i + 1) +
                                             R"(,"frame_rate_hz":1,"exposure_ns":1})";
    invalid(25, many + "]}");                                                  // product-count bound
    invalid(26, R"({"schema":"gige-mel.camera-config","version":1,"products":[]})", mel::ErrorCode::InvalidParameters);
    invalid(27, R"({"schema":"gige-mel.multi-image-timing","version":2,"products":[)" + p100 + "]}", mel::ErrorCode::Unsupported);
    invalid(28, R"({"schema":"gige-mel.multi-image-timing","version":1,"products":[)" + p100 + "]"); // malformed
    CHECK(f.writes() == 0 && f.timing->applies == 0 && f.timing->reads == reads); // no native effect
    // Legacy camera-config remains a different schema; not reinterpreted.
    invalid(29, R"({"schema":"gige-mel.camera-config","version":1,"width":8,"height":5,"offset_x":0,"offset_y":0,"frame_rate_hz":10,"exposure_ns":1})");
    // Image-origin CameraCommand remains unsupported for nonlegacy products.
    auto ch = f.image(100, std::make_shared<Listener>());
    error(ch->send(ir::CameraCommand{}), mel::ErrorCode::Unsupported);
    error(f.c2->send(ir::CameraCommand{}), mel::ErrorCode::Unsupported);
    CHECK(f.recording->applies == 0 && f.writes() == 0);

    // Invalid scope declarations reject init before discovery publication.
    for (const auto& bad : std::vector<b::ImageTimingSupport>{
             {{{100}, b::TimingControl::device, b::TimingControl::transport}, {{300}, b::TimingControl::product, b::TimingControl::transport},
              {{200}, b::TimingControl::device, b::TimingControl::product}},   // inconsistent device scope
             {{{100}, b::TimingControl::device, b::TimingControl::transport}, {{300}, b::TimingControl::device, b::TimingControl::product},
              {{200}, b::TimingControl::device, b::TimingControl::product}},   // inconsistent transport scope
             {{{100}, b::TimingControl::device, b::TimingControl::transport}, {{200}, b::TimingControl::device, b::TimingControl::product}},
             {{{100}, b::TimingControl::device, b::TimingControl::transport}, {{100}, b::TimingControl::device, b::TimingControl::transport},
              {{200}, b::TimingControl::device, b::TimingControl::product}},
             {{{100}, b::TimingControl::device, b::TimingControl::transport}, {{300}, b::TimingControl::device, b::TimingControl::transport},
              {{200}, b::TimingControl::device, static_cast<b::TimingControl>(9)}}}) {
        Fixture g;
        g.timing->support = bad;
        CHECK(g.control->init("") == ir::Return::Fail && g.control->getCapabilities().empty());
        CHECK(g.writes() == 0);
    }
    // Valid independent declarations and fixed fields: read-only change rejected before writes.
    Fixture fixed;
    fixed.timing->support = {{{100}, b::TimingControl::fixed, b::TimingControl::product},
                             {{300}, b::TimingControl::fixed, b::TimingControl::product},
                             {{200}, b::TimingControl::fixed, b::TimingControl::product}};
    fixed.init();
    CHECK(is(fixed.send(30, payload(20, 1'000'000, 2'000'000, 1'000'000)), mel::ErrorCode::InvalidParameters));
    CHECK(fixed.last_status().getReasonDescription().find("read-only") != std::string::npos && fixed.writes() == 0);
}

// B. Stopped-state transaction, authoritative readback and Health.
void stopped_transaction() {
    Fixture f;
    f.init();
    const auto before = std::make_tuple(f.cap(100).getWidth(), f.cap(100).getBufferSize(), f.cap(300).getRowPitch(),
                                        f.cap(200).getBitDepth(), f.cap(200).getChanID().getUUID());
    auto h = health_detail(f);
    CHECK(h.at("gige_mel.image_timing_state") == "current" && h.at("gige_mel.image_timing.200.exposure_ns") == "3000000");
    const auto generation = generation_of(h);
    const auto before_responses = f.status_count();
    CHECK(is(f.send(UINT32_MAX, payload(20, 1'000'000, 2'000'000)), ir::Return::Success));
    CHECK(f.status_count() == before_responses + 1);
    const auto s = f.last_status();
    CHECK(s.getCommandID() == UINT32_MAX && s.getState() == ir::CommandState::Accepted && s.getReasonDescription().empty());
    const auto native = f.native();
    CHECK(native == (b::ImageTimingSnapshot{{{100}, 20, 1ms}, {{300}, 20, 1ms}, {{200}, 20, 2ms}}));
    std::vector<Op> ops;
    for (const auto& e : f.timing->events()) ops.push_back(e.op);
    CHECK((ops == std::vector{Op::read, Op::write_rate, Op::write_exposure_t0, Op::write_exposure_200, Op::read}));
    h = health_detail(f);
    CHECK(generation_of(h) == generation + 1 && h.at("gige_mel.configuration_valid") == "true");
    CHECK(h.at("gige_mel.image_timing.100.frame_rate_hz") == "20" && h.at("gige_mel.image_timing.300.exposure_ns") == "1000000");
    CHECK(h.at("gige_mel.image_timing.200.exposure_ns") == "2000000" && h.at("gige_mel.image_timing_products") == "3");
    CHECK(std::ranges::none_of(h.details, [](const auto& p) { return p.first.find("historical") != std::string::npos; }));
    // The checked-in example document applies exactly to this fixture's scopes.
    std::ifstream file(GIGE_MEL_TIMING_EXAMPLE);
    const std::string example{std::istreambuf_iterator<char>(file), {}};
    CHECK(!example.empty() && is(f.send(5, example), ir::Return::Success));
    CHECK(f.native() == (b::ImageTimingSnapshot{{{100}, 20, 1ms}, {{300}, 20, 1ms}, {{200}, 20, 2ms}}));
    // No implicit acquisition, no topology/representation/identity change.
    CHECK(f.recording->sources[0].starts == 0 && f.recording->sources[1].starts == 0);
    CHECK(before == std::make_tuple(f.cap(100).getWidth(), f.cap(100).getBufferSize(), f.cap(300).getRowPitch(),
                                    f.cap(200).getBitDepth(), f.cap(200).getChanID().getUUID()));
}

// C. Failures, invalidation and explicit recovery.
void failures_and_recovery() {
    const auto attempt = [](Fault fault, const Outcome& expected, bool valid, b::ImageTimingSnapshot actual, const char* text) {
        Fixture f;
        f.init();
        f.timing->fault = fault;
        const auto before_responses = f.status_count();
        const auto outcome = f.send(7, payload(20, 1'005'000, 2'000'000));
        CHECK(outcome == expected);
        CHECK(f.status_count() == before_responses + 1);
        const auto s = f.last_status();
        CHECK(s.getCommandID() == 7 && s.getState() == ir::CommandState::Rejected);
        CHECK(s.getReasonDescription().find(text) != std::string::npos);
        auto h = health_detail(f);
        CHECK(h.at("gige_mel.configuration_valid") == (valid ? "true" : "false"));
        CHECK(h.at("gige_mel.image_timing_state") == (valid ? "current" : "invalid"));
        if (valid) {
            for (const auto& e : actual) {
                CHECK(h.at("gige_mel.image_timing." + std::to_string(e.product.value) + ".exposure_ns") == std::to_string(e.exposure.count()));
                CHECK(h.at("gige_mel.image_timing." + std::to_string(e.product.value) + ".frame_rate_hz") == std::to_string(e.frame_rate_hz));
            }
        } else {
            // Prior values are explicitly historical, never current.
            CHECK(!h.details.contains("gige_mel.image_timing.100.exposure_ns"));
            CHECK(h.at("gige_mel.image_timing_historical.100.exposure_ns") == "1000000");
        }
        auto ch = f.image(100, std::make_shared<Listener>());
        CHECK((ch->enable() == ir::Return::Success) == valid);
        if (valid) CHECK(ch->disable() == ir::Return::Success);
        else {
            CHECK(f.recording->sources[0].starts == 0);
            // Explicit stopped-state recovery with a fresh complete transaction.
            f.timing->fault = Fault::none;
            CHECK(is(f.send(8, payload(15, 1'000'000, 2'000'000)), ir::Return::Success));
            CHECK(health_detail(f).at("gige_mel.configuration_valid") == "true");
            CHECK(ch->enable() == ir::Return::Success && ch->disable() == ir::Return::Success);
        }
    };
    using b::ImageTimingSnapshot;
    // First setter fails: actual unchanged and valid; ordinary transport error.
    attempt(Fault::first_setter, mel::ErrorCode::InsufficientRemoteResources, true,
            ImageTimingSnapshot{{{100}, 10, 1ms}, {{300}, 10, 1ms}, {{200}, 10, 3ms}}, "fixture setter rejected");
    // Later setter after two successful writes: partial, valid actual retained.
    attempt(Fault::later_setter, mel::ErrorCode::InsufficientRemoteResources, true,
            ImageTimingSnapshot{{{100}, 20, 1005us}, {{300}, 20, 1005us}, {{200}, 20, 3ms}}, "fixture setter rejected");
    // Quantized readback: Return::Fail, actual representable value retained.
    attempt(Fault::quantize, ir::Return::Fail, true,
            ImageTimingSnapshot{{{100}, 20, 1ms}, {{300}, 20, 1ms}, {{200}, 20, 2ms}}, "differs from the requested");
    attempt(Fault::missing_readback, mel::ErrorCode::InsufficientRemoteResources, false, {}, "fixture readback unavailable");
    attempt(Fault::malformed_readback, mel::ErrorCode::InsufficientRemoteResources, false, {}, "invalid actual timing");
    attempt(Fault::apply_throw_after_write, mel::ErrorCode::InsufficientRemoteResources, true,
            ImageTimingSnapshot{{{100}, 20, 1005us}, {{300}, 20, 1005us}, {{200}, 20, 3ms}}, "fixture apply exception after a write");
    attempt(Fault::readback_throw, mel::ErrorCode::InsufficientRemoteResources, false, {}, "fixture readback exception");
}

void rejected_recovery(Fault fault, bool replace_control = false) {
    auto batch = std::make_shared<rm::Batch>();
    Fixture f(batch);
    f.recording->stacks = std::make_shared<recording_stack::Recording>();
    f.recording->tasks = std::make_shared<recording_task::Recording>();
    f.init();
    const auto initial = std::stoull(health_detail(f).at("gige_mel.configuration_generation"));
    f.timing->fault = Fault::missing_readback;
    const auto invalid = f.send(70, payload(11, 4'000'000, 3'000'000));
    CHECK(is(invalid, mel::ErrorCode::InsufficientRemoteResources));
    CHECK(f.last_status().getState() == ir::CommandState::Rejected);
    auto h = health_detail(f);
    CHECK(h.at("gige_mel.configuration_valid") == "false" && h.at("gige_mel.image_timing_state") == "invalid");
    CHECK(h.at("gige_mel.image_timing_historical.100.frame_rate_hz") == "10");
    auto listener = std::make_shared<Listener>();
    auto image = f.image(100, listener);
    CHECK(image->enable() == ir::Return::Fail && batch->attempts == 0);
    f.timing->fault = fault;
    const auto result = f.send(71, payload(20, 1'005'000, 2'000'000));
    CHECK(fault == Fault::quantize ? is(result, ir::Return::Fail) : is(result, mel::ErrorCode::InsufficientRemoteResources));
    CHECK(f.last_status().getCommandID() == 71 && f.last_status().getState() == ir::CommandState::Rejected);
    h = health_detail(f);
    const auto enabled = image->enable();
    std::cout << "rejected recovery fault=" << static_cast<int>(fault) << " valid=" << h.at("gige_mel.configuration_valid")
              << " state=" << h.at("gige_mel.image_timing_state") << " enabled=" << (enabled == ir::Return::Success) << '\n';
    CHECK(enabled == ir::Return::Fail && batch->attempts == 0);
    CHECK(h.at("gige_mel.configuration_valid") == "false" && h.at("gige_mel.image_timing_state") == "invalid");
    CHECK(h.at("gige_mel.image_timing_recovery_required") == "true");
    CHECK(!h.details.contains("gige_mel.image_timing.100.frame_rate_hz"));
    CHECK(std::stoull(h.at("gige_mel.configuration_generation")) == initial + 2);
    CHECK(h.at("gige_mel.image_timing_historical.100.frame_rate_hz") ==
          (fault == Fault::missing_readback ? "10" : fault == Fault::first_setter ? "11" : "20"));
    if (replace_control) {
        image.reset(); f.c2.reset(); f.control.reset();
        f.control = ir::getControl("timing", f.manager);
        f.init();
        image = f.image(100, listener);
        CHECK(health_detail(f).at("gige_mel.image_timing_recovery_required") == "true");
        CHECK(image->enable() == ir::Return::Fail && batch->attempts == 0);
    }
    ir::Config cfg;
    cfg.setChannelType(ir::ChannelType::StackedImage); cfg.setImgLstnr(std::make_shared<StackListener>());
    for (const auto& c : f.control->getCapabilities())
        if (c.getChannelTypes() == std::vector{ir::ChannelType::StackedImage}) cfg.setChanID(c.getChanID());
    auto stack = f.control->attachChannel(cfg);
    auto buffer = ir::getBuffer("timing", f.manager);
    CHECK(stack && buffer->init(f.storage.emplace_back(24).data(), 24, 0) == ir::Return::Success);
    CHECK(stack->registerBuffer(buffer) == ir::Return::Success && stack->enable() == ir::Return::Fail);
    error(f.c2->send(mode(true)), mel::ErrorCode::InvalidState);
    CHECK(f.recording->task_opens == 0 && f.recording->stack_opens == 0);
    f.timing->fault = Fault::none;
    CHECK(is(f.send(72, payload(25, 3'000'000, 2'000'000)), ir::Return::Success));
    h = health_detail(f);
    CHECK(h.at("gige_mel.image_timing_recovery_required") == "false" && h.at("gige_mel.image_timing_state") == "current");
    CHECK(std::stoull(h.at("gige_mel.configuration_generation")) == initial + 3);
    CHECK(image->enable() == ir::Return::Success);
    rm::deliver(f.recording, {100}, 1); listener->wait(1);
    CHECK(listener->at(0).header.getIntegrationTime() == 3ms && image->disable() == ir::Return::Success);
    if (fault == Fault::apply_throw_after_write) {
        // A secondary readback exception must not replace the primary apply
        // failure, nor leave the newly recovered authorization intact.
        f.timing->fault = fault;
        f.timing->in_read = [] { throw std::runtime_error("secondary readback failure"); };
        CHECK(is(f.send(73, payload(30, 2'000'000, 2'000'000)), mel::ErrorCode::InsufficientRemoteResources));
        const auto description = f.last_status().getReasonDescription();
        CHECK(description.starts_with("timing apply: fixture apply exception") &&
              description.find("actual timing readback: secondary readback failure") != std::string::npos);
        CHECK(health_detail(f).at("gige_mel.image_timing_recovery_required") == "true");
        CHECK(image->enable() == ir::Return::Fail);
    }
}

void recovery_authority_order() {
    auto batch = std::make_shared<rm::Batch>();
    Fixture f(batch);
    for (auto& item : f.timing->support) item.frame_rate = b::TimingControl::fixed;
    f.timing->selected_read = true;
    f.init();
    f.timing->fault = Fault::missing_readback;
    CHECK(is(f.send(80, payload(10, 2'000'000, 3'000'000)), mel::ErrorCode::InsufficientRemoteResources));
    CHECK(health_detail(f).at("gige_mel.configuration_valid") == "false");
    const auto generation = health_detail(f).at("gige_mel.configuration_generation");
    const auto applies = f.timing->applies;
    const auto writes = f.writes();
    // With authority intact an unavailable fixed baseline is a read-only refusal.
    CHECK(is(f.send(81, payload(10, 3'000'000, 3'000'000)), mel::ErrorCode::InsufficientRemoteResources));
    CHECK(f.timing->applies == applies && f.writes() == writes);
    f.timing->fault = Fault::none;
    for (const bool throws : {false, true}) {
        batch->unresolved = !throws;
        batch->retirement_status_throws = throws;
        const auto n = f.timing->events().size();
        const auto reads = f.timing->reads;
        CHECK(is(f.send(82, payload(10, 3'000'000, 3'000'000)), mel::ErrorCode::InvalidState));
        const auto events = f.timing->events();
        const auto selections = std::count_if(events.begin() + static_cast<std::ptrdiff_t>(n), events.end(),
                                              [](const auto& e) { return e.op == Op::select_transport; });
        std::cout << "unresolved status throws=" << throws << " reads=" << f.timing->reads - reads
                  << " selections=" << selections << " applies=" << f.timing->applies - applies
                  << " writes=" << f.writes() - writes << " starts=" << batch->attempts << '\n';
        CHECK(f.timing->reads == reads && selections == 0 && f.timing->applies == applies && f.writes() == writes);
        CHECK(batch->attempts == 0 && batch->stops == 0);
        CHECK(health_detail(f).at("gige_mel.configuration_generation") == generation);
    }
    batch->retirement_status_throws = false;
    CHECK(is(f.send(83, payload(10, 3'000'000, 3'000'000)), ir::Return::Success));
}

// D. Acquisition integration, prepared ownership, Stack/task exclusion.
void acquisition_integration(bool whole_group) {
    auto batch = std::make_shared<rm::Batch>();
    batch->policy = whole_group ? b::ImageReceiverCoordination::PreparedWholeGroup : b::ImageReceiverCoordination::PreparedAllReceivers;
    Fixture f(batch);
    f.recording->stacks = std::make_shared<recording_stack::Recording>();
    f.recording->tasks = std::make_shared<recording_task::Recording>();
    f.init();
    auto l100 = std::make_shared<Listener>(), l200 = std::make_shared<Listener>(), l300 = std::make_shared<Listener>();
    l100->retain = true;
    auto c100 = f.image(100, l100), c200 = f.image(200, l200), c300 = f.image(300, l300);
    CHECK(c100->enable() == ir::Return::Success);
    const auto old_token = f.recording->sources[0].token;
    rm::deliver(f.recording, {100}, 1); l100->wait(1);
    CHECK(l100->at(0).header.getIntegrationTime() == 1ms);
    // Any owned receiver, including dormant ones, blocks configuration.
    CHECK(is(f.send(40, payload(20, 4'000'000, 2'000'000)), mel::ErrorCode::InvalidState) && f.writes() == 0);
    CHECK(c100->disable() == ir::Return::Success);
    // Retained destination from the old run survives detach and reconfiguration.
    const auto held = l100->at(0);
    CHECK(f.control->detachChannel(c100) == ir::Return::Success);
    l100 = std::make_shared<Listener>();
    c100 = f.image(100, l100);
    // Stack and task sessions are acquisition owners.
    ir::Config stack_cfg;
    stack_cfg.setChannelType(ir::ChannelType::StackedImage); stack_cfg.setImgLstnr(std::make_shared<StackListener>());
    for (const auto& c : f.control->getCapabilities())
        if (c.getChannelTypes() == std::vector{ir::ChannelType::StackedImage}) stack_cfg.setChanID(c.getChanID());
    auto stack = f.control->attachChannel(stack_cfg);
    auto stack_buffer = ir::getBuffer("timing", f.manager);
    CHECK(stack && stack_buffer->init(f.storage.emplace_back(24).data(), 24, 0) == ir::Return::Success);
    CHECK(stack->registerBuffer(stack_buffer) == ir::Return::Success && stack->enable() == ir::Return::Success);
    CHECK(is(f.send(41, payload(20, 4'000'000, 2'000'000)), mel::ErrorCode::InvalidState));
    CHECK(stack->disable() == ir::Return::Success);
    CHECK(f.c2->send(mode(true)).get());
    CHECK(is(f.send(42, payload(20, 4'000'000, 2'000'000)), mel::ErrorCode::InvalidState) && f.writes() == 0);
    CHECK(f.c2->send(mode(false)).get());
    // Stopped: apply; next acquisition freezes the new effective timing.
    CHECK(is(f.send(43, payload(20, 4'000'000, 2'000'000)), ir::Return::Success));
    if (c100->enable() != ir::Return::Success) throw std::runtime_error("c100 enable: " + f.stats().last_error);
    if (c200->enable() != ir::Return::Success) throw std::runtime_error("c200 enable: " + f.stats().last_error);
    if (c300->enable() != ir::Return::Success) throw std::runtime_error("c300 enable: " + f.stats().last_error);
    CHECK(f.recording->sources[0].token != old_token);
    rm::deliver(f.recording, {100}, 2); rm::deliver(f.recording, {300}, 2); rm::deliver(f.recording, {200}, 2);
    l100->wait(1); l300->wait(1); l200->wait(1);
    // Per-product effective timing, not copied from a sibling.
    CHECK(l100->at(0).header.getIntegrationTime() == 4ms && l300->at(0).header.getIntegrationTime() == 4ms);
    CHECK(l200->at(0).header.getIntegrationTime() == 2ms);
    // Old-timing frames and stale tokens are rejected.
    const auto rejected = f.stats().rejected_frames;
    rm::deliver(f.recording, {200}, 3, [](auto& d, auto&) { d.configuration.exposure = 3ms; });
    rm::deliver(f.recording, {200}, 4, [&](auto& d, auto&) { d.configuration_generation = old_token; });
    rm::deliver(f.recording, {200}, 5); l200->wait(2);
    CHECK(f.stats().rejected_frames == rejected + 2 && l200->at(1).header.getFrameID() == 5);
    // Held destination from the old run remains intact and releasable.
    CHECK(std::equal(held.bytes.begin(), held.bytes.end(), static_cast<const std::byte*>(held.held->getImageAddress())));
    CHECK(held.header.getIntegrationTime() == 1ms);
    CHECK(c100->disable() == ir::Return::Success && c200->disable() == ir::Return::Success && c300->disable() == ir::Return::Success);
    // Control replacement preserves the manager's actual snapshot.
    f.c2.reset(); c100.reset(); c200.reset(); c300.reset(); stack.reset();
    f.control.reset();
    f.control = ir::getControl("timing", f.manager);
    f.init();
    auto h = health_detail(f);
    CHECK(h.at("gige_mel.image_timing.100.exposure_ns") == "4000000" && h.at("gige_mel.image_timing_state") == "current");
    CHECK(held.held->release() == ir::Return::Success);
    // Unresolved native retirement fence cannot be cleared by configuration.
    auto c = f.image(200, std::make_shared<Listener>());
    CHECK(c->enable() == ir::Return::Success);
    if (whole_group) batch->next_outcome = b::PreparedRetirementState::acquisition_unresolved;
    else batch->unresolved = true;
    CHECK(c->disable() == ir::Return::Success);
    const auto writes = f.writes();
    const auto before_rejections = f.status_count();
    CHECK(is(f.send(44, payload(25, 1'000'000, 2'000'000)), mel::ErrorCode::InvalidState));
    CHECK(is(f.send(45, payload(25, 1'000'000, 2'000'000)), mel::ErrorCode::InvalidState));
    CHECK(f.status_count() == before_rejections + 2);
    CHECK(f.last_status().getCommandID() == 45 && f.last_status().getState() == ir::CommandState::Rejected &&
          f.last_status().getReasonID() == ir::CannotComply::StateOrSettings);
    CHECK(f.writes() == writes && c->enable() == ir::Return::Fail);
    h = health_detail(f);
    CHECK(h.at("gige_mel.acquisition_state") == "retirement_unresolved");
    batch->unresolved = false;
}

// Independent receivers: restart freezes the new timing; native drift refused.
void independent_restart_and_drift() {
    Fixture f;
    f.init();
    auto l = std::make_shared<Listener>();
    auto c = f.image(300, l);
    CHECK(c->enable() == ir::Return::Success);
    rm::deliver(f.recording, {300}, 1); l->wait(1);
    CHECK(l->at(0).header.getIntegrationTime() == 1ms);
    CHECK(is(f.send(50, payload(20, 6'000'000, 2'000'000)), mel::ErrorCode::InvalidState));
    CHECK(c->disable() == ir::Return::Success);
    CHECK(is(f.send(51, payload(20, 6'000'000, 2'000'000)), ir::Return::Success));
    CHECK(c->enable() == ir::Return::Success);
    rm::deliver(f.recording, {300}, 2); l->wait(2);
    CHECK(l->at(1).header.getIntegrationTime() == 6ms);
    CHECK(c->disable() == ir::Return::Success);
    f.timing->fault = Fault::drift;
    CHECK(c->enable() == ir::Return::Fail && f.stats().last_error.find("drifted") != std::string::npos);
}

// E. Concurrency: configuration vs enable, last disable, detach and Control
// retirement; Health reads during apply/readback; callback reentry.
//
// GIGE-MEL-DEPLOY-003-R1: each barrier phase holds the Health worker in the
// dispatch of a snapshot captured BEFORE the transaction (the hosted
// ordering, now forced on every run). That in-flight sample must be the
// complete authoritative snapshot of the earlier generation; the next one,
// captured while the barrier is still closed, must be "applying".
void concurrency() {
    std::optional<Outcome> nested; // read by the listener hook; outlives every receiver
    Fixture f;
    f.init();
    auto l = std::make_shared<Listener>();
    auto c = f.image(100, l);
    HealthObserver health(f);
    Concurrent run(f.timing); // destroyed first: opens barriers, joins tasks
    const auto initial = hold_settled(health);
    const auto g0 = generation_of(initial);
    std::map<std::uint64_t, TimingValues> authoritative{{g0, {10, 1'000'000, 1'000'000, 3'000'000}}};
    std::vector<std::uint64_t> applying;
    check_current(initial, authoritative.at(g0));
    CHECK(initial.status.getMFAState() == mel::MFA_State::Standby);
    // Apply barrier: Health is "applying" with no values while it is closed.
    f.timing->in_apply = [&] { run.apply_gate.block(); };
    auto submit = run.spawn([&] { return f.send(60, payload(20, 2'000'000, 2'000'000)); });
    run.apply_gate.wait();
    applying.push_back(g0);
    auto fence = health.fence();
    health.release();
    auto [in_flight, during_apply] = health.after_fence(fence);
    check_current(in_flight, authoritative.at(g0));      // captured before the transaction
    CHECK(generation_of(in_flight) == g0);
    check_applying(during_apply);                        // captured with the barrier closed
    CHECK(generation_of(during_apply) == g0 && !health.held_too_long());
    // Enable racing with configuration serializes behind it.
    auto enable = run.spawn([&] { return c->enable(); });
    CHECK(enable.wait_for(50ms) == std::future_status::timeout);
    CHECK(submit.wait_for(0s) == std::future_status::timeout); // the barrier is still closed
    run.apply_gate.open();
    CHECK(is(submit.get(), ir::Return::Success) && enable.get() == ir::Return::Success);
    f.timing->in_apply = {};
    authoritative.emplace(g0 + 1, TimingValues{20, 2'000'000, 2'000'000, 2'000'000});
    // Completion is followed by the exact new authoritative snapshot.
    auto after_apply = health.after_fence(health.fence()).second;
    check_current(after_apply, authoritative.at(g0 + 1));
    CHECK(generation_of(after_apply) == g0 + 1);
    rm::deliver(f.recording, {100}, 1); l->wait(1);
    CHECK(l->at(0).header.getIntegrationTime() == 2ms);
    // Last disable racing with configuration: either order is consistent.
    auto disable = run.spawn([&] { return c->disable(); });
    auto config = f.send(61, payload(20, 3'000'000, 2'000'000));
    CHECK(disable.get() == ir::Return::Success);
    CHECK(is(config, ir::Return::Success) || is(config, mel::ErrorCode::InvalidState));
    auto g = g0 + 1;
    if (is(config, ir::Return::Success)) {
        applying.push_back(g);
        authoritative.emplace(++g, TimingValues{20, 3'000'000, 3'000'000, 2'000'000});
    }
    // Callback reentry is rejected before parsing and emits no status.
    l->hook = [&] { if (!nested) nested = f.send(62, payload(20, 1'000'000, 2'000'000)); };
    const auto statuses = f.status_count();
    CHECK(c->enable() == ir::Return::Success);
    rm::deliver(f.recording, {100}, 2); l->wait(2);
    CHECK(c->disable() == ir::Return::Success);
    CHECK(nested && is(*nested, mel::ErrorCode::InvalidState) && f.status_count() == statuses);
    l->hook = {};
    // Readback barrier: detach and Control retirement wait for the transaction.
    const auto settled = hold_settled(health);
    check_current(settled, authoritative.at(g));
    CHECK(generation_of(settled) == g);
    f.timing->in_read = [&] { run.read_gate.block(); };
    auto submit2 = run.spawn([&] { return f.send(63, payload(30, 1'000'000, 2'000'000)); });
    run.read_gate.wait();
    applying.push_back(g);
    fence = health.fence();
    health.release();
    auto [in_flight2, during_read] = health.after_fence(fence);
    check_current(in_flight2, authoritative.at(g));
    CHECK(generation_of(in_flight2) == g);
    check_applying(during_read);
    CHECK(generation_of(during_read) == g && !health.held_too_long());
    auto detach = run.spawn([&] { return f.control->detachChannel(c); });
    CHECK(detach.wait_for(50ms) == std::future_status::timeout);
    CHECK(submit2.wait_for(0s) == std::future_status::timeout); // the barrier is still closed
    run.read_gate.open();
    CHECK(is(submit2.get(), ir::Return::Success) && detach.get() == ir::Return::Success);
    f.timing->in_read = {};
    authoritative.emplace(g + 1, TimingValues{30, 1'000'000, 1'000'000, 2'000'000});
    const auto after_read = health.after_fence(health.fence()).second;
    check_current(after_read, authoritative.at(g + 1));
    CHECK(generation_of(after_read) == g + 1);
    health.close();
    // Every recorded sample, in capture order: applying (no values) at a
    // generation whose transaction was in progress, or the complete exact
    // snapshot of its generation. Generations never go backwards.
    const auto samples = health.recorded();
    CHECK(samples.size() >= 8);
    for (std::size_t i = 0; i < samples.size(); ++i) {
        check_consistent(samples[i], authoritative, applying);
        if (i) CHECK(generation_of(samples[i - 1]) <= generation_of(samples[i]));
    }
    // Detached C2 rejects with InvalidState and no status.
    CHECK(f.control->detachChannel(f.c2) == ir::Return::Success);
    const auto count = f.status_count();
    CHECK(is(f.send(64, payload(30, 1'000'000, 2'000'000)), mel::ErrorCode::InvalidState) && f.status_count() == count);
    c.reset(); f.c2.reset();
    f.control.reset(); // Control retirement after the transaction
    f.control = ir::getControl("timing", f.manager);
    CHECK(f.control && f.control->init("") == ir::Return::Success);
    check_current(health_detail(f), authoritative.at(g + 1));
}

// GIGE-MEL-DEPLOY-003-R1 cleanup regression. A failed assertion while the
// Health worker is held inside the observer's callback and a configuration
// transaction is blocked in its apply barrier must unwind completely: the
// transaction completes, its task is joined, the hooks are cleared, and the
// Health channel is disabled and detached before the observer's storage is
// destroyed. (The reviewed observer left the channel attached and enabled
// with a callback into the destroyed observer.)
void failure_cleanup() {
    Fixture f;
    f.init();
    std::shared_ptr<ir::HealthStatusChannel> channel;
    std::shared_future<Outcome> submitted;
    try {
        HealthObserver health(f);
        Concurrent run(f.timing);
        channel = health.channel();
        hold_settled(health); // the worker is now inside the observer's callback
        f.timing->in_apply = [&] { run.apply_gate.block(); };
        submitted = run.spawn([&] { return f.send(90, payload(20, 2'000'000, 2'000'000)); });
        run.apply_gate.wait();
        throw std::logic_error("injected assertion failure with Health held and apply blocked");
    } catch (const std::logic_error&) {}
    // Joined, not abandoned: the transaction ran to completion.
    CHECK(submitted.valid() && submitted.wait_for(0s) == std::future_status::ready);
    CHECK(is(submitted.get(), ir::Return::Success) && !f.timing->in_apply && !f.timing->in_read);
    // Retired: detached (no further enable, no callback into freed state).
    CHECK(channel && channel->enable() == ir::Return::Fail);
    CHECK(f.control->detachChannel(channel) == ir::Return::BadPointer);
    channel.reset();
    // Configuration and Health remain usable; nothing is left blocked.
    CHECK(is(f.send(91, payload(30, 1'000'000, 2'000'000)), ir::Return::Success));
    check_current(health_detail(f), {30, 1'000'000, 1'000'000, 2'000'000});
}

} // namespace timing_tests