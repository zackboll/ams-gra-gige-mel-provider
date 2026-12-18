#include "gvcp_owner_fixture.hpp"

#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>

// Test seam: install a scheduler probe before acquire. Test-only access.
namespace gige_mel::controlled_gvcp::test {
struct OwnerProbe {
    static void install(ControlOwner& owner, std::function<void(SchedulerPoint, std::stop_token)> probe) {
        owner.scheduler_probe_ = std::move(probe);
    }
};
}

using namespace gvcp_owner_fixture;
using namespace std::chrono_literals;
namespace gt = gv::test;

// Scenario policies (QA-005). The default policy (500 ms lease, 100 ms
// interval, 50 ms budgets) and default fixture lease remain the production
// defaults and are still exercised by the real-time scenarios.
// Semantic scenarios that count exact fixture commands use a 5 s lease and a
// 4 s interval: no automatic heartbeat or lease transition can occur during
// their bounded (< 2 s) exchanges, so the counts test protocol semantics, not
// how quickly the host scheduled a thread. Budgets are unchanged where a test
// measures them.
constexpr std::chrono::milliseconds semantic_lease = 5s;
const gv::HeartbeatPolicy semantic_policy{semantic_lease, 4s, 50ms, 50ms};

std::unique_ptr<gv::ControlOwner> owner(Device& d, gv::HeartbeatPolicy policy = {}) {
    auto r = gv::ControlOwner::create(fixture_ip(), d.port, policy);
    CHECK_THAT(r, "owner created", describe(r));
    return std::move(r.value());
}
// Owner bound to a semantic fixture. Device lease matches the policy.
struct Semantic {
    Device device;
    std::unique_ptr<gv::ControlOwner> owner;
    explicit Semantic(std::map<std::size_t, Fault> plan = {})
        : device(std::move(plan), semantic_lease), owner(::owner(device, semantic_policy)) {}
};

// Diagnostic context for an owner/fixture pair.
std::string context(gv::ControlOwner& c, Device& d) {
    return std::string("owner-state=") + name(c.state()) + " " + d.summary();
}
#define CHECK_STATE(c, d, expected) CHECK_THAT((c).state() == (expected), "owner state", \
    "expected=" << name(expected) << " " << context(c, d))
#define CHECK_OUTCOME(actual, expected, c, d) do { const auto outcome_ = (actual); \
    CHECK_THAT(outcome_ == (expected), "close outcome", "expected=" << name(expected) \
        << " observed=" << name(outcome_) << " " << context(c, d)); } while (false)
#define CHECK_EVENTS(d, n) do { const auto observed_ = (d).snapshot().size(); \
    CHECK_THAT(observed_ == (n), "exact fixture command count", "expected=" << (n) \
        << " observed=" << observed_ << " " << (d).summary()); } while (false)
#define CHECK_ELAPSED_BELOW(start, limit, what, c, d) do { const auto elapsed_ = ms_since(start); \
    CHECK_THAT(gv::Clock::now() - (start) < (limit), what, "elapsed-ms=" << elapsed_ << " bound-ms=" \
        << std::chrono::duration_cast<std::chrono::milliseconds>(limit).count() << " " << context(c, d)); } while (false)

// Test-owned barrier holding the scheduler at a probe point. Release is
// idempotent and runs on scope exit, so a failing assertion never leaves the
// scheduler blocked (shutdown would otherwise wait on it forever).
class SchedulerGate {
public:
    explicit SchedulerGate(gt::SchedulerPoint point, int occurrence = 1)
        : point_(point), occurrence_(occurrence) {}
    ~SchedulerGate() { release(); }
    SchedulerGate(const SchedulerGate&) = delete;
    SchedulerGate& operator=(const SchedulerGate&) = delete;
    auto probe() {
        return [this](gt::SchedulerPoint p, std::stop_token stop) {
            std::unique_lock lock(mutex_);
            if (p != point_ || ++seen_ != occurrence_) return;
            held_ = true; changed_.notify_all();
            expired_ = !changed_.wait_for(lock, stop, 2s, [&] { return released_; }) && !stop.stop_requested();
            held_ = false;
        };
    }
    bool wait_held(std::chrono::milliseconds limit = 2s) {
        std::unique_lock lock(mutex_);
        return changed_.wait_for(lock, limit, [&] { return held_; });
    }
    void release() { std::lock_guard lock(mutex_); released_ = true; changed_.notify_all(); }
    bool expired() { std::lock_guard lock(mutex_); return expired_; }
private:
    std::mutex mutex_; std::condition_variable_any changed_;
    gt::SchedulerPoint point_; int occurrence_; int seen_{};
    bool held_{}, released_{}, expired_{};
};
// Gate storage outlives the owner; this guard, declared *after* the owner,
// releases the gate before the owner's destructor joins the scheduler.
struct ReleaseGate {
    SchedulerGate& gate;
    ~ReleaseGate() { gate.release(); }
};

void retired(gv::ControlOwner& c, Device& d) {
    const auto before = d.snapshot().size();
    const auto write = c.write_register(0x100, 2, budget());
    CHECK_THAT(!write, "retired owner refuses writes", describe(write));
    const auto beat = c.heartbeat(budget());
    CHECK_THAT(!beat, "retired owner refuses heartbeat", describe(beat));
    const auto claim = c.acquire(budget());
    CHECK_THAT(!claim, "retired owner refuses acquire", describe(claim));
    c.shutdown();
    // Bounded: a refused call has no reply to drain; any stray command would be
    // received well within this window on loopback.
    CHECK_THAT(!d.wait_until([&] { return d.events.size() != before; }, 20ms),
        "retired owner transmits nothing", d.summary());
    CHECK_STATE(c, d, gv::OwnerState::Closed);
}

// Semantic: exactly 11 commands requires that no automatic heartbeat occurs.
// With the default 100 ms interval that was a host-scheduling assumption; the
// semantic policy makes it a fixture phase. The default policy is qualified
// separately in scheduling() ("default-policy").
void success() {
    Scenario scenario("success/semantic-policy");
    Semantic s; auto& d = s.device; auto& c = s.owner; CHECK_EVENTS(d, 0U);
    const auto start = gv::Clock::now();
    const auto claim = c->acquire(budget());
    CHECK_THAT(claim, "acquire", describe(claim) << ' ' << context(*c, d));
    CHECK_STATE(*c, d, gv::OwnerState::Owned);
    const auto beat = c->heartbeat(budget());
    CHECK_THAT(beat, "explicit heartbeat", describe(beat) << ' ' << context(*c, d));
    const auto write = c->write_register(0x100, 0x91ab23cd, budget());
    CHECK_THAT(write, "register write", describe(write) << ' ' << context(*c, d));
    auto r = c->read_register(0x100, budget());
    CHECK_THAT(r && r.value() == 0x91ab23cd, "register readback", describe(r) << ' ' << context(*c, d));
    std::array<std::byte, 336> data{}, output{};
    for (std::size_t i = 0; i < data.size(); ++i) data[i] = std::byte((i * 17 + 9) & 255);
    const auto memory = c->write_memory(0x200, data, budget());
    CHECK_THAT(memory, "memory write", describe(memory) << ' ' << context(*c, d));
    const auto readback = c->read_memory(0x200, output, budget());
    CHECK_THAT(readback, "memory read", describe(readback) << ' ' << context(*c, d));
    CHECK(output == data);
    const auto privileged = c->write_register(0xa00, 0, budget());
    CHECK_THAT(!privileged && privileged.error().code == gv::ErrorCode::invalid_argument,
        "privilege register is reserved", describe(privileged));
    const auto fixture = c->write_memory(0x9fc, data, budget());
    CHECK_THAT(!fixture && fixture.error().code == gv::ErrorCode::invalid_argument,
        "range overlapping privilege register is reserved", describe(fixture));
    const auto elapsed = ms_since(start);
    CHECK_OUTCOME(c->shutdown(), gv::CloseOutcome::released, *c, d); retired(*c, d);
    auto events = d.snapshot();
    CHECK_THAT(events.size() == 11, "11 commands: no automatic heartbeat before release",
        "elapsed-ms-before-release=" << elapsed << " interval-ms=4000 " << d.summary());
    for (std::size_t i = 0; i < events.size(); ++i) {
        CHECK_THAT(events[i].id == i + 1, "request IDs 1..n", "index=" << i << ' ' << d.summary());
        CHECK(events[i].port == events[0].port && events[i].ip == events[0].ip);
    }
    CHECK_THAT(d.claims == 1 && d.releases == 1 && d.writes == 2 && d.refreshes == 1,
        "fixture side effects", d.summary());
    std::cout << "success: 11 UDP commands, IDs 1..11; acquire/heartbeat/register/memory/release same endpoint PASS\n";
}
void competition() {
    {
        Scenario scenario("competition/sequential");
        Device d({}, semantic_lease); auto a = owner(d, semantic_policy), b = owner(d, semantic_policy);
        const auto first = a->acquire(budget());
        CHECK_THAT(first, "first candidate claims", describe(first) << ' ' << d.summary());
        const auto second = b->acquire(budget());
        CHECK_THAT(!second && second.error().code == gv::ErrorCode::device,
            "second candidate refused before claim", describe(second));
        CHECK_STATE(*b, d, gv::OwnerState::NotOwned);
        CHECK(!b->acquire(budget())); // Pre-claim refusal is terminal, not control loss.
        CHECK(!b->write_register(0x100, 8, budget()));
        auto rogue = gv::Client::create(fixture_ip(), d.port); CHECK(rogue);
        auto r = rogue.value()->write_register(0x100, 9, budget());
        CHECK_THAT(!r && r.error().device_status == 0x8006, "independent socket write refused", describe(r));
        CHECK(d.value(0x100).empty());
        CHECK_OUTCOME(b->shutdown(), gv::CloseOutcome::not_owned, *b, d);
        CHECK_OUTCOME(a->shutdown(), gv::CloseOutcome::released, *a, d);
        CHECK_EVENTS(d, 8U);
        CHECK_THAT(d.refused == 1 && d.claims == 1 && d.releases == 1,
            "one claim, one refusal, one release", d.summary());
    }
    // Simultaneous candidates: atomic server-side claim, not a read-then-write
    // lock assumption. Default policy; these counts do not depend on timing.
    Scenario scenario("competition/simultaneous");
    Device race; auto x = owner(race), y = owner(race);
    std::atomic<int> wins{};
    {
        std::jthread one([&] { if (x->acquire(budget())) ++wins; });
        std::jthread two([&] { if (y->acquire(budget())) ++wins; });
    }
    CHECK_THAT(wins == 1, "exactly one simultaneous candidate wins", "wins=" << wins.load() << ' ' << race.summary());
    x->shutdown(); y->shutdown();
    CHECK_THAT(race.claims == 1, "one server-side claim", race.summary());
    std::cout << "competing candidates and independent second socket write refusal PASS\n";
}

void transitions() {
    for (bool release : {false, true}) {
        Scenario scenario(release ? "transitions/lost-release-ack" : "transitions/lost-claim-ack");
        Semantic s({{release ? 4U : 2U, Fault::drop}}); auto& d = s.device; auto& c = s.owner;
        if (release) {
            const auto claim = c->acquire(budget());
            CHECK_THAT(claim, "acquire", describe(claim) << ' ' << context(*c, d));
        } else {
            auto r = c->acquire(budget());
            CHECK_THAT(!r && r.error().transmitted, "claim without ACK fails transmitted", describe(r));
            CHECK_STATE(*c, d, gv::OwnerState::OutcomeUnresolved);
        }
        CHECK_OUTCOME(c->shutdown(), gv::CloseOutcome::unresolved, *c, d); retired(*c, d);
        CHECK_EVENTS(d, release ? 5U : 3U);
        CHECK_THAT(d.claims == 1 && d.releases == (release ? 1U : 0U), "one transition, no retry", d.summary());
    }
    {
        Scenario scenario("transitions/pre-send-cancel");
        Semantic s; auto& d = s.device; auto& c = s.owner;
        std::stop_source stop; stop.request_stop();
        const auto r = c->acquire(budget(1s, stop.get_token()));
        CHECK_THAT(!r && r.error().code == gv::ErrorCode::cancelled && !r.error().transmitted,
            "cancelled before any send", describe(r));
        CHECK_EVENTS(d, 0U);
        CHECK_STATE(*c, d, gv::OwnerState::NotStarted);
        CHECK_OUTCOME(c->shutdown(), gv::CloseOutcome::not_owned, *c, d);
        CHECK(!gv::ControlOwner::create("192.0.2.1", d.port));
        CHECK(!gv::ControlOwner::create(fixture_ip(), 3956));
        CHECK(!gv::ControlOwner::create(fixture_ip(), d.port, {50ms, 50ms, 10ms, 10ms}));
    }
    // Shutdown cancels a claim whose ACK is pending; bounded by observable
    // fixture receipt of the claim (event 3), not by a sleep.
    Scenario scenario("transitions/pending-claim-shutdown");
    Semantic s({{2, Fault::pending}}); auto& pending = s.device; auto& candidate = s.owner;
    std::optional<gv::Status> acquisition;
    gv::Clock::time_point start;
    {
        std::jthread acquiring([&] { acquisition.emplace(candidate->acquire(budget())); });
        pending.wait(3); start = gv::Clock::now();
        CHECK_OUTCOME(candidate->shutdown(), gv::CloseOutcome::unresolved, *candidate, pending);
    }
    CHECK_THAT(acquisition && !*acquisition && acquisition->error().transmitted,
        "pending claim ends transmitted and unresolved", (acquisition ? describe(*acquisition) : "no result"));
    // Protocol: cancellation completes the claim and close; tolerance: 300 ms host scheduling.
    CHECK_ELAPSED_BELOW(start, 300ms, "shutdown cancels pending claim within tolerance", *candidate, pending);
    CHECK_EVENTS(pending, 3U); retired(*candidate, pending);
    std::cout << "lost acquire/release ACKs: one transition, no retry, unresolved retained; pre-send cancel zero packets PASS\n";
}
// Historical failure site (formerly line 252). The manual heartbeat must be
// admitted and transmitted on its first attempt: the semantic policy keeps the
// scheduler idle in its timing wait, which (after QA-005) holds no operation
// lock. Each result is checked separately so that a busy refusal, an early
// completion or a wrong state are individually reported.
void heartbeat_faults() {
    for (auto fault : {Fault::drop, Fault::pending, Fault::stale}) {
        Scenario scenario(std::string("heartbeat-faults/") +
            (fault == Fault::drop ? "drop" : fault == Fault::pending ? "pending" : "stale"));
        Semantic s({{4, fault}}); auto& d = s.device; auto& c = s.owner;
        const auto claim = c->acquire(budget());
        CHECK_THAT(claim, "acquire", describe(claim) << ' ' << context(*c, d));
        const auto start = gv::Clock::now();
        const auto beat = c->heartbeat(budget());
        const auto elapsed = ms_since(start);
        CHECK_THAT(!beat && beat.error().code != gv::ErrorCode::busy, "heartbeat admitted and fails",
            describe(beat) << " elapsed-ms=" << elapsed << ' ' << context(*c, d));
        CHECK_THAT(beat.error().transmitted && beat.error().code == gv::ErrorCode::timeout,
            "privilege read transmitted, then command budget expires", describe(beat) << ' ' << context(*c, d));
        // Protocol: 50 ms command budget. Tolerance: 300 ms for host scheduling.
        CHECK_THAT(elapsed < 300, "heartbeat bounded by command budget",
            "elapsed-ms=" << elapsed << " budget-ms=50 tolerance-ms=300 " << context(*c, d));
        CHECK_STATE(*c, d, gv::OwnerState::OutcomeUnresolved);
        const auto fenced = c->write_register(0x100, 9, budget());
        CHECK_THAT(!fenced && !fenced.error().transmitted, "unresolved owner fences writes", describe(fenced));
        CHECK_OUTCOME(c->shutdown(), gv::CloseOutcome::unresolved, *c, d);
        CHECK_EVENTS(d, 5U);
    }
    Scenario scenario("heartbeat-faults/revoked");
    Semantic s; auto& revoked = s.device; auto& c = s.owner;
    const auto claim = c->acquire(budget());
    CHECK_THAT(claim, "acquire", describe(claim));
    revoked.revoke();
    const auto beat = c->heartbeat(budget());
    CHECK_THAT(!beat && beat.error().code == gv::ErrorCode::device && !beat.error().device_status,
        "identity mismatch refusal", describe(beat) << ' ' << context(*c, revoked));
    CHECK_STATE(*c, revoked, gv::OwnerState::ControlLost);
    CHECK(!c->write_register(0x100, 3, budget()));
    CHECK_OUTCOME(c->shutdown(), gv::CloseOutcome::control_lost, *c, revoked);
    CHECK_EVENTS(revoked, 6U);
    CHECK_THAT(revoked.releases == 0, "no release to new controller", revoked.summary());
    std::cout << "heartbeat drop/pending/stale fail closed; identity revoked despite privilege=2; no release to new controller PASS\n";
}

void negative_acknowledgements() {
    // Long fixture/local lease keeps these assertions independent of scheduler expiry.
    for (unsigned scenario = 0; scenario < 4; ++scenario) {
        const bool claim = scenario == 1;
        const std::size_t fault_index = claim ? 2 : scenario == 3 ? 5 : 4;
        Device d({{fault_index, Fault::negative}}, 5s);
        auto c = owner(d, {5s, 4s, 500ms, 100ms});
        if (!claim) CHECK(c->acquire(budget()));
        auto result = claim ? c->acquire(budget()) : scenario == 0 ?
            c->write_register(0x100, 0x91ab23cd, budget()) : c->heartbeat(budget());
        CHECK(!result && result.error().code == gv::ErrorCode::device);
        CHECK(result.error().transmitted && result.error().device_status == 0x8006);
        CHECK(c->state() == gv::OwnerState::OutcomeUnresolved);
        CHECK(d.retains_controller() && d.claims == 1 && d.releases == 0);
        if (scenario == 0) CHECK(d.writes == 1 && d.value(0x100) == word(0x91ab23cd));
        auto events = d.snapshot(); CHECK(events.size() == fault_index + 1);
        CHECK(events.back().accepted);
        CHECK(events.back().command == (scenario < 2 ? 0x82U : 0x80U));
        CHECK(events.back().address == (scenario == 0 ? 0x100U : scenario == 3 ? 0xffff0004U : 0xa00U));
        CHECK(!c->write_register(0x100, 7, budget()));
        CHECK(!c->heartbeat(budget())); CHECK(!c->acquire(budget()));
        CHECK(c->shutdown() == gv::CloseOutcome::unresolved);
        CHECK(c->shutdown() == gv::CloseOutcome::unresolved);
        CHECK(d.retains_controller() && d.releases == 0);
        retired(*c, d); CHECK(d.snapshot().size() == events.size());
        for (std::size_t i = 0; i < events.size(); ++i) {
            CHECK(events[i].id == i + 1 && events[i].port == events[0].port && events[i].ip == events[0].ip);
        }
        std::cout << "negative ACK " << (claim ? "applied claim" : scenario == 0 ? "ordinary write" :
            scenario == 2 ? "privilege heartbeat" : "identity heartbeat")
            << ": server retains controller; unresolved; no retry/release or false control loss PASS\n";
    }
}
void scheduling() {
    Scenario scenario("scheduling/pending-write-lease-expiry");
    Device d({}, 180ms);
    SchedulerGate gate(gt::SchedulerPoint::cycle_start);
    auto c = owner(d, {180ms, 35ms, 150ms, 30ms});
    ReleaseGate release{gate};
    gt::OwnerProbe::install(*c, gate.probe());
    d.set_fault_on(0x82, 0x100, Fault::pending);
    CHECK(c->acquire(budget()));
    std::optional<gv::Status> result;
    gv::Clock::time_point start, completed;
    std::jthread writer([&] {
        start = gv::Clock::now();
        result.emplace(c->write_register(0x100, 11, budget()));
        completed = gv::Clock::now();
    });
    d.wait(5);
    CHECK(gate.wait_held());
    gate.release(); // The pending write is now holding the exchange slot.
    writer.join();
    CHECK(!gate.expired());
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(completed - start).count();
    CHECK_THAT(result && !*result && result->error().write_completion == gv::WriteCompletion::uncertain,
        "pending write outcome is uncertain", (result ? describe(*result) : "no result") << ' ' << context(*c, d));
    CHECK_THAT(completed - start >= 130ms, "pending ACK does not prematurely complete the write",
        "elapsed-ms=" << elapsed << " command-budget-ms=150 lease-ms=180 " << context(*c, d));
    CHECK_THAT(completed - start < 350ms, "pending ACK does not extend the write deadline",
        "elapsed-ms=" << elapsed << " host-tolerance-ms=350 " << context(*c, d));
    CHECK_THAT(d.wait_until([&] { return d.losses == 1; }, 1s), "device lease expires", d.summary());
    CHECK_OUTCOME(c->shutdown(), gv::CloseOutcome::unresolved, *c, d);
    CHECK_EVENTS(d, 5U);
    CHECK(d.value(0x100) == word(11));
    CHECK(d.losses == 1);
    std::cout << "ordinary pending write consumed heartbeat budget: lease expired, side effect retained PASS\n";
}
void concurrency() {
    Scenario scenario("concurrency/pending-write-admission-and-cancel");
    const gv::HeartbeatPolicy policy{5s, 4s, 750ms, 50ms};
    Device d({{4, Fault::pending}}, policy.lease); auto c = owner(d, policy); CHECK(c->acquire(budget()));
    std::optional<gv::Status> result;
    std::jthread writer([&](std::stop_token stop) { result.emplace(c->write_register(0x100, 42, budget(1s, stop))); });
    d.wait(5);
    // A waiting call's original deadline expires without receiving a new budget.
    const auto admission = gv::Clock::now();
    auto waiting = c->write_register(0x104, 99, {admission + 1ms, {}});
    CHECK(!waiting && !waiting.error().transmitted && gv::Clock::now() - admission < 100ms);
    std::atomic<int> busy{}; std::vector<std::jthread> callers;
    for (int i = 0; i < 12; ++i) callers.emplace_back([&] {
        auto r = c->write_register(0x104, 99, budget(10ms));
        if (!r && r.error().code == gv::ErrorCode::busy && !r.error().transmitted) ++busy;
    });
    callers.clear();
    CHECK_THAT(busy == 12, "all contending calls refused Busy without send", "busy=" << busy.load() << ' ' << d.summary());
    writer.request_stop(); writer.join();
    CHECK_THAT(result && !*result && result->error().transmitted && result->error().code == gv::ErrorCode::cancelled,
        "transmitted write completes by cancellation, not deadline", (result ? describe(*result) : "no result")
        << " budget-ms=750 " << context(*c, d));
    CHECK(d.value(0x100) == word(42));
    CHECK_OUTCOME(c->shutdown(), gv::CloseOutcome::unresolved, *c, d);
    CHECK_EVENTS(d, 5U); retired(*c, d);
    // Close cancels both an ordinary command and an automatically scheduled heartbeat.
    for (bool heartbeat : {false, true}) {
        Scenario shutdown_scenario(heartbeat ? "concurrency/shutdown-automatic-heartbeat" : "concurrency/shutdown-write");
        const auto phase_policy = heartbeat ? gv::HeartbeatPolicy{2s, 100ms, 750ms, 50ms} : policy;
        Device server({{4, Fault::pending}}, phase_policy.lease); auto a = owner(server, phase_policy);
        CHECK(a->acquire(budget()));
        std::optional<gv::Status> write;
        std::jthread in_flight;
        if (!heartbeat) in_flight = std::jthread([&](std::stop_token stop) {
            write.emplace(a->write_register(0x100, 7, budget(1s, stop)));
        });
        server.wait(5); const auto start = gv::Clock::now();
        const auto events = server.snapshot();
        CHECK(events.at(4).address == (heartbeat ? 0xa00U : 0x100U));
        gv::CloseOutcome first{}, second{};
        std::jthread closer([&] { first = a->shutdown(); }); second = a->shutdown(); closer.join();
        if (in_flight.joinable()) in_flight.join();
        CHECK_ELAPSED_BELOW(start, 300ms, "concurrent shutdown completed and joined", *a, server);
        CHECK_OUTCOME(first, gv::CloseOutcome::unresolved, *a, server);
        CHECK_OUTCOME(second, first, *a, server);
        CHECK_EVENTS(server, 5U); retired(*a, server);
    }
    std::cout << "12 concurrent busy/no-send; cancel after send retains write; concurrent/repeated shutdown and pending heartbeat bounded PASS\n";
}
void termination_and_hostile() {
    Scenario scenario("termination-and-hostile");
    Semantic terminated; auto& d = terminated.device; auto& c = terminated.owner;
    CHECK(c->acquire(budget())); d.stop();
    const auto start = gv::Clock::now(); CHECK(!c->heartbeat(budget()));
    CHECK_ELAPSED_BELOW(start, 300ms, "heartbeat after server exit is bounded", *c, d);
    CHECK_OUTCOME(c->shutdown(), gv::CloseOutcome::unresolved, *c, d);
    Semantic ignored({{4, Fault::hostile_then_good}}); auto& hostile = ignored.device; auto& a = ignored.owner;
    CHECK(a->acquire(budget()));
    CHECK(a->write_register(0x100, 5, budget())); CHECK(a->shutdown() == gv::CloseOutcome::released);
    CHECK(hostile.snapshot().size() == 6);
    Semantic late({{4, Fault::delay}}); auto& delayed = late.device; auto& b = late.owner;
    CHECK(b->acquire(budget()));
    CHECK(!b->write_register(0x100, 8, budget())); CHECK(b->shutdown() == gv::CloseOutcome::unresolved);
    CHECK_THAT(delayed.wait_until([&] { return delayed.scheduled.empty(); }), "delayed ACK actually emitted", delayed.summary());
    retired(*b, delayed); CHECK_EVENTS(delayed, 5U);
    std::cout << "unexpected server termination bounded; unknown/stale ignored; delayed ACK cannot revive retired session PASS\n";
}
std::size_t entries(const char* p) {
    return static_cast<std::size_t>(std::distance(std::filesystem::directory_iterator(p), std::filesystem::directory_iterator{}));
}

using TaskIds = std::set<pid_t>;
constexpr auto task_dir = "/proc/self/task";

TaskIds task_ids() {
    TaskIds ids;
    for (const auto& entry : std::filesystem::directory_iterator(task_dir))
        ids.insert(std::stoi(entry.path().filename().string()));
    return ids;
}

TaskIds observe_retirement(const TaskIds& expected, gv::Clock::time_point retired_at) {
    // Linux wakes pthread_join at clear_child_tid, before unlinking the task
    // from /proc. The test budget covers that observation gap, not worker I/O
    // or cleanup. See GIGE-MEL-PAYLOAD-001-R1 validation for the measurements.
    const auto deadline = retired_at + 20ms;
    for (;;) {
        auto actual = task_ids();
        const auto now = gv::Clock::now();
        if (actual == expected || now >= deadline) return actual;
        std::this_thread::sleep_until(std::min(now + 100us, deadline));
    }
}

void require_retirement(const TaskIds& expected, std::size_t fds, const char* boundary,
                        int iteration, gv::Clock::time_point retired_at) {
    const auto actual_fds = entries("/proc/self/fd"); // Never wait for descriptor closure.
    const auto actual = observe_retirement(expected, retired_at);
    if (actual == expected && actual_fds == fds) return;

    std::cerr << boundary << " iteration=" << iteration << " elapsed-us="
              << std::chrono::duration_cast<std::chrono::microseconds>(gv::Clock::now() - retired_at).count()
              << " fds(expected/actual)=" << fds << '/' << actual_fds << " expected task IDs:";
    for (const auto id : expected) std::cerr << ' ' << id;
    std::cerr << "; observed task IDs:";
    for (const auto id : actual) std::cerr << ' ' << id;
    std::cerr << '\n';
    for (const auto id : actual) {
        if (expected.contains(id)) continue;
        const auto path = std::filesystem::path(task_dir) / std::to_string(id);
        std::string comm, state, line;
        std::ifstream name(path / "comm"), status(path / "status");
        std::getline(name, comm);
        while (std::getline(status, line)) {
            if (line.starts_with("State:")) { state = line; break; }
        }
        std::cerr << "unexpected task " << id << " comm=" << (comm.empty() ? "<unavailable>" : comm)
                  << ' ' << (state.empty() ? "State: <unavailable; task may have exited>" : state) << '\n';
    }
    throw std::runtime_error("GVCP resource retirement mismatch");
}

TaskIds runtime_tasks() {
    // Start the thread runtime before any test creates an owner or a fixture.
    // In particular, TSan may start its own persistent helper on first use.
    const auto fds = entries("/proc/self/fd");
    pid_t warmup_tid{};
    std::thread warmup([&] { warmup_tid = gettid(); });
    warmup.join();
    const auto joined_at = gv::Clock::now();
    auto baseline = task_ids();
    baseline.erase(warmup_tid); // Never admit the joined warm-up task to the baseline.
    CHECK(baseline.contains(gettid()));
    require_retirement(baseline, fds, "runtime warm-up joined", 0, joined_at);
    return baseline;
}

// The idle scheduler keeps ownership across multiple leases. Observe the
// post-refresh cycle boundary, not the fixture CV: after the worker parks
// there may be no new packet or notification until the fixture loses control.
void idle_continuity(const TaskIds& baseline, std::size_t fds, bool force_boundary_order) {
    for (const auto policy : {gv::HeartbeatPolicy{180ms, 30ms, 25ms, 25ms}, gv::HeartbeatPolicy{}}) {
        const bool short_lease = policy.lease == 180ms;
        Scenario scenario(std::string(short_lease ? "scheduling/idle-short-lease" : "scheduling/idle-default-policy") +
            (force_boundary_order ? "/receipt-before-boundary" : ""));
        {
            Device idle({}, policy.lease);
            const auto minimum = gv::Clock::now() + policy.command_budget + (short_lease ? 430ms : 1050ms);
            SchedulerGate between(gt::SchedulerPoint::cycle_start);
            // Published by the gate mutex; read only after wait_held succeeds.
            gv::Clock::time_point completed{}, boundary{}, arrived{};
            std::size_t commands_at_completion{};
            auto a = owner(idle, policy);
            ReleaseGate release_idle{between};
            gt::OwnerProbe::install(*a, [&, park = between.probe()](auto point, auto stop) {
                if (point != gt::SchedulerPoint::cycle_start || completed != gv::Clock::time_point{}) return;
                const auto now = gv::Clock::now();
                if (now < minimum) return;
                completed = now;
                boundary = minimum;
                if (force_boundary_order) {
                    commands_at_completion = idle.snapshot().size();
                    // Build the reviewed failure ordering without influencing
                    // the real exchanges: the last ACK was accepted already,
                    // but gate arrival is after a later observation deadline.
                    // No packet is sent while crossing this boundary.
                    boundary = completed + policy.interval;
                    std::mutex mutex;
                    std::condition_variable_any timer;
                    std::unique_lock lock(mutex);
                    timer.wait_until(lock, stop, boundary, [] { return false; });
                    if (stop.stop_requested()) return;
                }
                arrived = gv::Clock::now();
                park(point, stop);
            });
            CHECK(a->acquire(budget()));
            CHECK_THAT(between.wait_held(), "scheduler reached post-heartbeat gate within 2 s", context(*a, idle));
            const auto us = [&](gv::Clock::time_point t) {
                return std::chrono::duration_cast<std::chrono::microseconds>(t - idle.created).count();
            };
            CHECK_THAT(completed >= minimum && arrived >= boundary, "continuity window elapsed at the gate",
                "completed-us=" << us(completed) << " boundary-us=" << us(boundary) << " gate-us=" << us(arrived));
            const auto events = idle.snapshot();
            CHECK_THAT(idle.refreshes >= 3 && events.size() >= 6 && events.back().accepted &&
                events.back().address == 0xffff0004 && events[events.size() - 2].address == 0xa00,
                "at least three automatic refreshes and final privilege/identity pair", idle.summary());
            if (force_boundary_order) {
                CHECK_THAT(events.back().at_us <= us(completed) && completed < boundary &&
                    events.size() == commands_at_completion,
                    "final heartbeat completed before boundary, with no further packet at the gate", idle.summary());
            }
            // A failed scheduler refresh would fence the owner and not reach
            // this cycle boundary. Still require both sides to attest ownership.
            CHECK_STATE(*a, idle, gv::OwnerState::Owned);
            CHECK_THAT(idle.retains_controller() && idle.losses == 0,
                "fixture still owns the session for this controller with zero losses", idle.summary());
            CHECK_OUTCOME(a->shutdown(), gv::CloseOutcome::released, *a, idle);
            CHECK(!between.expired());
            CHECK_THAT(idle.releases == 1 && idle.refreshes >= 3 && idle.losses == 0,
                "exactly one release with no lease loss", idle.summary());
            CHECK_EVENTS(idle, events.size() + 1);
            retired(*a, idle);
            std::cout << current_scenario << ": final-identity-us=" << events.back().at_us
                      << " completed-us=" << us(completed) << " boundary-us=" << us(boundary)
                      << " gate-us=" << us(arrived) << " refreshes=" << idle.refreshes
                      << " owner=Owned at gate; released=1 losses=0\n";
        }
        require_retirement(baseline, fds, "idle scheduler and fixture destroyed", 0, gv::Clock::now());
        CHECK(live_devices == 0);
        std::cout << current_scenario << ": worker/fixture/socket retired PASS\n";
    }
}

void scheduler_regressions(const TaskIds& baseline, std::size_t fds) {
    {
        Scenario scenario("scheduler/startup-held-manual-heartbeat-drop");
        Device d({{4, Fault::drop}});
        SchedulerGate gate(gt::SchedulerPoint::cycle_start);
        auto c = owner(d);
        ReleaseGate release{gate};
        gt::OwnerProbe::install(*c, gate.probe());
        CHECK(c->acquire(budget()));
        CHECK(gate.wait_held());
        CHECK_STATE(*c, d, gv::OwnerState::Owned);
        const auto start = gv::Clock::now();
        const auto beat = c->heartbeat(budget());
        const auto state = c->state();
        std::cout << "scheduler startup held: Owned -> " << name(state) << "; " << describe(beat)
                  << "; elapsed-ms=" << ms_since(start) << " caller-ms=1000 command-ms=50 interval-ms=100 "
                  << d.summary() << '\n';
        CHECK_THAT(!beat && beat.error().code == gv::ErrorCode::timeout && beat.error().transmitted,
            "manual heartbeat admitted on first attempt while scheduler is parked", describe(beat) << ' ' << d.summary());
        CHECK_STATE(*c, d, gv::OwnerState::OutcomeUnresolved);
        CHECK_ELAPSED_BELOW(start, 300ms, "manual heartbeat bounded despite parked scheduler", *c, d);
        // Deliberately do not release: shutdown's stop request must wake a
        // worker even before it enters the normal timed wait.
        const auto closing = gv::Clock::now();
        CHECK_OUTCOME(c->shutdown(), gv::CloseOutcome::unresolved, *c, d);
        CHECK_ELAPSED_BELOW(closing, 300ms, "stop wakes and joins parked scheduler", *c, d);
        CHECK(!gate.expired());
        retired(*c, d);
        CHECK_EVENTS(d, 5U);
        CHECK(d.releases == 0);
    }
    require_retirement(baseline, fds, "startup regression retired", 0, gv::Clock::now());
    {
        Scenario scenario("scheduler/stale-due-after-manual-refresh");
        Device d({}, 2s);
        SchedulerGate due(gt::SchedulerPoint::due_reached), next(gt::SchedulerPoint::cycle_start, 2);
        auto c = owner(d, {2s, 300ms, 100ms, 50ms});
        ReleaseGate release_due{due}, release_next{next};
        gt::OwnerProbe::install(*c, [a = due.probe(), b = next.probe()](auto point, auto stop) {
            a(point, stop); b(point, stop);
        });
        CHECK(c->acquire(budget()));
        CHECK(due.wait_held());
        const auto beat = c->heartbeat(budget());
        CHECK_THAT(beat, "manual refresh while old deadline is pending", describe(beat) << ' ' << d.summary());
        due.release();
        CHECK(next.wait_held());
        CHECK_EVENTS(d, 6U); // Claim (4), explicit refresh (2), no stale refresh.
        CHECK(d.refreshes == 1);
        CHECK_STATE(*c, d, gv::OwnerState::Owned);
        CHECK_OUTCOME(c->shutdown(), gv::CloseOutcome::released, *c, d);
        CHECK(!due.expired() && !next.expired());
        retired(*c, d);
        CHECK_EVENTS(d, 7U);
    }
    require_retirement(baseline, fds, "stale-deadline regression retired", 0, gv::Clock::now());
    {
        Scenario scenario("cleanup/unwind-parked-scheduler-and-pending-write");
        struct InjectedFailure {};
        const auto start = gv::Clock::now();
        try {
            Semantic s({{4, Fault::pending}});
            // Store the gate outside the owner's lifetime and release it before
            // joining the owner on the forced assertion path.
            SchedulerGate gate(gt::SchedulerPoint::cycle_start);
            auto c = std::move(s.owner);
            ReleaseGate release{gate};
            gt::OwnerProbe::install(*c, gate.probe());
            CHECK(c->acquire(budget()));
            CHECK(gate.wait_held());
            std::jthread writer([&](std::stop_token stop) { c->write_register(0x100, 29, budget(1s, stop)); });
            s.device.wait(5);
            throw InjectedFailure{};
        } catch (const InjectedFailure&) {
            require_retirement(baseline, fds, "forced assertion unwound", 0, gv::Clock::now());
            CHECK(live_devices == 0);
            CHECK(gv::Clock::now() - start < 1s);
        }
    }
    std::cout << "scheduler regressions: startup and stale deadline isolated; stopped or unwound workers joined, FDs/TIDs restored PASS\n";
}

void resources(const TaskIds& baseline, std::size_t fds) {
    Scenario scenario("resources");
    require_retirement(baseline, fds, "preceding fixtures destroyed", 0, gv::Clock::now());
    for (int i = 1; i <= 12; ++i) {
        {
            Device d; const auto before = entries("/proc/self/fd");
            auto c = owner(d); CHECK(entries("/proc/self/fd") == before + 1);
            CHECK(c->acquire(budget())); CHECK(c->shutdown() == gv::CloseOutcome::released);
            const auto shutdown_at = gv::Clock::now();
            const auto fixture_tid = d.worker_tid.load();
            auto with_fixture = baseline;
            CHECK(fixture_tid > 0 && with_fixture.insert(fixture_tid).second);
            require_retirement(with_fixture, before, "owner shutdown returned", i, shutdown_at);
            retired(*c, d);
            if (i == 1) {
                // Negative control: the actual UDP fixture is still live and is
                // not stopped until the scope ends, even if this check throws.
                const auto observed = observe_retirement(baseline, gv::Clock::now());
                CHECK(observed == with_fixture);
                CHECK(entries("/proc/self/fd") == fds + 1);
            }
        }
        require_retirement(baseline, fds, "owner and fixture destroyed", i, gv::Clock::now());
    }
}

void exhaustion(const TaskIds& baseline, std::size_t fds) {
    Scenario scenario("exhaustion");
    {
        Device d({}, 5s); auto c = owner(d, {5s, 1s, 500ms, 100ms}); CHECK(c->acquire(budget()));
        // Exhaust the actual client's allocator over real UDP, including any scheduler IDs.
        bool exhausted = false;
        const auto end = gv::Clock::now() + 45s;
        while (gv::Clock::now() < end) {
            auto r = c->read_register(0x100, budget());
            if (!r && r.error().code == gv::ErrorCode::busy) { std::this_thread::yield(); continue; }
            if (!r) { CHECK(r.error().code == gv::ErrorCode::id_exhausted || c->state() == gv::OwnerState::OutcomeUnresolved); exhausted = true; break; }
        }
        CHECK(exhausted); CHECK(c->shutdown() == gv::CloseOutcome::unresolved);
        auto events = d.snapshot(); CHECK(events.size() == 65535);
        for (std::size_t i = 0; i < events.size(); ++i) {
            CHECK(events[i].id == i + 1 && events[i].port == events[0].port);
        }
        retired(*c, d);
    }
    require_retirement(baseline, fds, "exhaustion owner and fixture destroyed", 0, gv::Clock::now());
    std::cout << "12 socket/worker lifetimes: baseline FDs and TIDs restored; retained fixture thread/socket detected; "
                 "real owned session 65535 commands IDs 1..65535, no reset/socket recreation PASS\n";
}
int main(int argc, char** argv) {
    try {
        const auto baseline = runtime_tasks();
        const auto fds = entries("/proc/self/fd");
        if (argc != 1) {
            CHECK(argc == 2);
            const std::string_view mode = argv[1];
            CHECK(mode == "scheduler-regressions" || mode == "idle-continuity-regression");
            if (mode == "scheduler-regressions") scheduler_regressions(baseline, fds);
            else idle_continuity(baseline, fds, true);
            return 0;
        }
        scheduler_regressions(baseline, fds);
        success(); competition(); transitions(); heartbeat_faults(); negative_acknowledgements(); scheduling();
        idle_continuity(baseline, fds, false);
        idle_continuity(baseline, fds, true);
        concurrency();
        termination_and_hostile(); resources(baseline, fds); exhaustion(baseline, fds); return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << "\nfixture cleanup: live devices after unwind=" << live_devices << '\n';
        return 1;
    }
}