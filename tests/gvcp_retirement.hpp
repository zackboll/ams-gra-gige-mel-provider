#pragma once

// Test-only Linux task/descriptor observations shared by the GVCP contracts.
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
#include <sstream>
#include <stdexcept>
#include <thread>
#include <unistd.h>

namespace gvcp_retirement {
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

inline std::size_t entries(const char* p) {
    return static_cast<std::size_t>(std::distance(std::filesystem::directory_iterator(p), std::filesystem::directory_iterator{}));
}

using TaskIds = std::set<pid_t>;
inline constexpr auto task_dir = "/proc/self/task";

inline TaskIds task_ids() {
    TaskIds ids;
    for (const auto& entry : std::filesystem::directory_iterator(task_dir))
        ids.insert(std::stoi(entry.path().filename().string()));
    return ids;
}

inline constexpr auto observation_limit = 20ms;

template<class Read, class MayWait, class Now, class Sleep>
TaskIds observe(const TaskIds& expected, Clock::time_point retired_at, Read read,
                MayWait may_wait, Now now, Sleep sleep) {
    // Linux wakes pthread_join at clear_child_tid, before unlinking the task
    // from /proc. The test budget covers that observation gap, not worker I/O
    // or cleanup. See GIGE-MEL-PAYLOAD-001-R1 validation for the measurements.
    const auto deadline = retired_at + observation_limit;
    for (;;) {
        auto actual = read();
        const auto at = now();
        if (actual == expected || at >= deadline || !may_wait(actual)) return actual;
        sleep(std::min(at + 100us, deadline));
    }
}

inline TaskIds observe_retirement(const TaskIds& expected, Clock::time_point retired_at) {
    // Retain the original ControlOwner observation policy; its scheduler TID
    // isn't exposed. Its fixture join and owner shutdown remain independent.
    return observe(expected, retired_at, task_ids, [](const TaskIds&) { return true; },
                   Clock::now, [](auto at) { std::this_thread::sleep_until(at); });
}

inline void task_status(std::ostream& out, pid_t id) {
    const auto path = std::filesystem::path(task_dir) / std::to_string(id);
    std::string comm, state, line;
    std::ifstream name(path / "comm"), status(path / "status");
    std::getline(name, comm);
    while (std::getline(status, line)) {
        if (line.starts_with("State:")) { state = line; break; }
    }
    out << " task " << id << " comm=" << (comm.empty() ? "<unavailable>" : comm)
        << ' ' << (state.empty() ? "State: <unavailable; task may have exited>" : state);
}

inline bool only_joined_extras(const TaskIds& expected, const TaskIds& joined, const TaskIds& actual) {
    return std::includes(actual.begin(), actual.end(), expected.begin(), expected.end()) &&
        std::all_of(actual.begin(), actual.end(), [&](auto id) { return expected.contains(id) || joined.contains(id); });
}

enum class Mismatch { worker, descriptors, identity, observation_timeout };
struct RetirementError : std::runtime_error {
    Mismatch reason;
    RetirementError(Mismatch why, const std::string& text) : std::runtime_error(text), reason(why) {}
};

// Worker evidence comes from a successful join/return check, not /proc.
// Workers still expected to be active belong to `expected`, not `joined`.
inline void require_checked(const TaskIds& expected, std::size_t fds, const char* boundary, int iteration,
                            Clock::time_point retired_at, const TaskIds& joined = {},
                            pid_t fixture_tid = 0, bool stop_and_join_completed = true) {
    const auto actual_fds = entries("/proc/self/fd");
    const auto may_wait = [&](const TaskIds& actual) { return only_joined_extras(expected, joined, actual); };
    const auto can_wait = stop_and_join_completed && actual_fds == fds;
    const auto actual = can_wait
        ? observe(expected, retired_at, task_ids, may_wait, Clock::now,
                  [](auto at) { std::this_thread::sleep_until(at); })
        : task_ids();
    if (can_wait && actual == expected) return;
    const auto elapsed = Clock::now() - retired_at;
    const bool expired = can_wait && actual != expected && may_wait(actual) && elapsed >= observation_limit;
    const auto reason = !stop_and_join_completed ? Mismatch::worker : actual_fds != fds ? Mismatch::descriptors :
        expired ? Mismatch::observation_timeout : Mismatch::identity;
    std::ostringstream out;
    out << boundary << " iteration=" << iteration << " elapsed-us="
        << std::chrono::duration_cast<std::chrono::microseconds>(elapsed).count()
        << " observation-expired=" << expired << " fixture-tid=" << fixture_tid
        << " required-stop-and-join-completed=" << stop_and_join_completed
        << " fds(expected/actual)=" << fds << '/' << actual_fds
        << " tasks(expected/actual)=" << expected.size() << '/' << actual.size();
    const auto list = [&](const char* label, const TaskIds& ids, const TaskIds& omit) {
        out << ' ' << label << '=';
        for (auto id : ids) if (!omit.contains(id)) out << id << ',';
    };
    list("expected", expected, {}); list("actual", actual, {}); list("joined", joined, {});
    list("new", actual, expected); list("missing", expected, actual);
    for (auto id : actual) if (!expected.contains(id)) task_status(out, id);
    if (fixture_tid && expected.contains(fixture_tid)) task_status(out, fixture_tid);
    throw RetirementError(reason, out.str());
}

inline void require_retirement(const TaskIds& expected, std::size_t fds, const char* boundary,
                        int iteration, Clock::time_point retired_at) {
    const auto actual_fds = entries("/proc/self/fd"); // Never wait for descriptor closure.
    const auto actual = observe_retirement(expected, retired_at);
    if (actual == expected && actual_fds == fds) return;

    std::cerr << boundary << " iteration=" << iteration << " elapsed-us="
              << std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - retired_at).count()
              << " fds(expected/actual)=" << fds << '/' << actual_fds << " expected task IDs:";
    for (const auto id : expected) std::cerr << ' ' << id;
    std::cerr << "; observed task IDs:";
    for (const auto id : actual) std::cerr << ' ' << id;
    std::cerr << '\n';
    for (const auto id : actual) {
        if (expected.contains(id)) continue;
        std::cerr << "unexpected";
        task_status(std::cerr, id);
        std::cerr << '\n';
    }
    throw std::runtime_error("GVCP resource retirement mismatch");
}

inline TaskIds runtime_tasks() {
    // Start the thread runtime before any test creates an owner or a fixture.
    // In particular, TSan may start its own persistent helper on first use.
    const auto fds = entries("/proc/self/fd");
    pid_t warmup_tid{};
    std::thread warmup([&] { warmup_tid = gettid(); });
    warmup.join();
    const auto joined_at = Clock::now();
    auto baseline = task_ids();
    baseline.erase(warmup_tid); // Never admit the joined warm-up task to the baseline.
    if (!baseline.contains(gettid())) throw std::runtime_error("current task missing from runtime baseline");
    require_checked(baseline, fds, "runtime warm-up joined", 0, joined_at, {warmup_tid});
    return baseline;
}

} // namespace gvcp_retirement
