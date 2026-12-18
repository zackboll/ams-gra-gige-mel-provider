#pragma once

// Controlled loopback GVCP device shared by the ControlOwner contract tests.
// Literal wire values and an independent codec: no client helpers are used.
#include "transport/gvcp_control_owner.hpp"

#include <arpa/inet.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <array>
#include <atomic>
#include <condition_variable>
#include <exception>
#include <functional>
#include <map>
#include <optional>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace gvcp_owner_fixture {
namespace gv = gige_mel::controlled_gvcp;
using namespace std::chrono_literals;
using Bytes = std::vector<std::byte>;

// Scenario identity for diagnostics. Set by Scenario, read by every failure.
inline thread_local std::string current_scenario = "<none>";
struct Scenario {
    std::string previous;
    explicit Scenario(std::string name) : previous(std::exchange(current_scenario, std::move(name))) {}
    ~Scenario() { current_scenario = previous; }
    Scenario(const Scenario&) = delete;
    Scenario& operator=(const Scenario&) = delete;
};
[[noreturn]] inline void fail(const char* file, int line, const std::string& what) {
    throw std::runtime_error(std::string(file) + ":" + std::to_string(line) + ": [" + current_scenario + "] " + what);
}
} // namespace gvcp_owner_fixture

// One invariant per CHECK; the message names the scenario and the expression.
#define CHECK(x) do { if (!(x)) ::gvcp_owner_fixture::fail(__FILE__, __LINE__, #x); } while (false)
// Same, with an invariant description and a lazily built observation string.
#define CHECK_THAT(x, invariant, observed) do { if (!(x)) { \
    std::ostringstream gvcp_detail_; gvcp_detail_ << invariant << " | " << #x << " | " << observed; \
    ::gvcp_owner_fixture::fail(__FILE__, __LINE__, gvcp_detail_.str()); } } while (false)

namespace gvcp_owner_fixture {
inline unsigned get16(const Bytes& b, std::size_t i) {
    return std::to_integer<unsigned>(b.at(i)) * 256 + std::to_integer<unsigned>(b.at(i + 1));
}
inline std::uint32_t get32(const Bytes& b, std::size_t i) { return (get16(b, i) << 16) | get16(b, i + 2); }
inline void set16(Bytes& b, std::size_t i, unsigned v) {
    b.at(i) = std::byte((v >> 8) & 255); b.at(i + 1) = std::byte(v & 255);
}
inline Bytes word(std::uint32_t v) {
    return {std::byte(v >> 24), std::byte((v >> 16) & 255), std::byte((v >> 8) & 255), std::byte(v & 255)};
}
inline Bytes ack(unsigned command, unsigned id, Bytes payload, unsigned status = 0) {
    Bytes b(8); set16(b, 0, status); set16(b, 2, command);
    set16(b, 4, static_cast<unsigned>(payload.size())); set16(b, 6, id);
    b.insert(b.end(), payload.begin(), payload.end()); return b;
}
inline gv::TransactionOptions budget(std::chrono::milliseconds duration = 1s, std::stop_token stop = {}) {
    return {gv::Clock::now() + duration, stop};
}
inline const char* name(gv::OwnerState s) {
    switch (s) {
    case gv::OwnerState::NotStarted: return "NotStarted";
    case gv::OwnerState::ClaimingControl: return "ClaimingControl";
    case gv::OwnerState::NotOwned: return "NotOwned";
    case gv::OwnerState::Owned: return "Owned";
    case gv::OwnerState::ControlLost: return "ControlLost";
    case gv::OwnerState::OutcomeUnresolved: return "OutcomeUnresolved";
    case gv::OwnerState::Closing: return "Closing";
    case gv::OwnerState::Closed: return "Closed";
    }
    return "<invalid>";
}
inline const char* name(gv::CloseOutcome o) {
    switch (o) {
    case gv::CloseOutcome::not_owned: return "not_owned";
    case gv::CloseOutcome::released: return "released";
    case gv::CloseOutcome::control_lost: return "control_lost";
    case gv::CloseOutcome::unresolved: return "unresolved";
    }
    return "<invalid>";
}
inline const char* name(gv::ErrorCode c) {
    switch (c) {
    case gv::ErrorCode::invalid_argument: return "invalid_argument";
    case gv::ErrorCode::busy: return "busy";
    case gv::ErrorCode::timeout: return "timeout";
    case gv::ErrorCode::cancelled: return "cancelled";
    case gv::ErrorCode::io: return "io";
    case gv::ErrorCode::device: return "device";
    case gv::ErrorCode::id_exhausted: return "id_exhausted";
    }
    return "<invalid>";
}
template<class T> std::string describe(const gv::Result<T>& r) {
    if (r) return "success";
    std::ostringstream s;
    s << "failure code=" << name(r.error().code) << " transmitted=" << r.error().transmitted
      << " device_status=0x" << std::hex << r.error().device_status;
    return s.str();
}
inline long long ms_since(gv::Clock::time_point t) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(gv::Clock::now() - t).count();
}

// QA-005 fixture isolation. Owner clients bind 127.0.0.1; fixtures bind this
// per-process 127/8 address instead. Delayed replies that a live fixture still
// sends to a retired client's 127.0.0.1:port can therefore never be delivered
// to a later fixture that reuses that ephemeral port number, and loopback
// traffic from other processes to 127.0.0.1 cannot reach a fixture either.
// The production client is unchanged and still requires a 127/8 destination.
inline std::uint32_t fixture_address() {
    const auto pid = static_cast<std::uint32_t>(getpid());
    return (127U << 24) | (((pid >> 8) % 254 + 1) << 16) | ((pid % 256) << 8) | 77U;
}
inline std::string fixture_ip() {
    in_addr a{}; a.s_addr = htonl(fixture_address());
    std::array<char, INET_ADDRSTRLEN> text{};
    return inet_ntop(AF_INET, &a, text.data(), text.size());
}

// Live fixture count: failure unwinding must return it to zero (joined workers).
inline std::atomic<int> live_devices{};

enum class Fault { good, drop, pending, stale, hostile_then_good, delay, negative };
struct Event {
    unsigned command, id; std::uint32_t address, value, ip; std::uint16_t port; bool accepted;
    long long at_us; // Monotonic receipt time relative to fixture creation.
};
struct Device {
    struct Scheduled { gv::Clock::time_point at; Bytes bytes; sockaddr_in peer; };
    int fd{-1}; std::uint16_t port{};
    const gv::Clock::time_point created{gv::Clock::now()};
    std::mutex mutex; std::condition_variable changed;
    std::vector<Event> events;
    std::vector<Scheduled> scheduled;
    std::map<std::size_t, Fault> faults;
    // Optional fault keyed by command and address (first match), independent of
    // how many automatic heartbeats preceded it.
    struct Match { unsigned command; std::uint32_t address; Fault fault; bool used; };
    std::optional<Match> match;
    std::map<std::uint32_t, Bytes> memory;
    std::uint32_t controller_ip{}; std::uint16_t controller_port{};
    std::uint32_t privilege{};
    gv::Clock::time_point expires{}, last_activity{};
    std::chrono::milliseconds lease;
    std::atomic<unsigned> claims{}, releases{}, losses{}, writes{}, refused{}, refreshes{};
    std::atomic<pid_t> worker_tid{};
    std::atomic<bool> worker_exited{};
    std::exception_ptr error;
    std::jthread worker;

    explicit Device(std::map<std::size_t, Fault> plan = {}, std::chrono::milliseconds expiry = 500ms)
        : faults(std::move(plan)), lease(expiry) {
        fd = socket(AF_INET, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0); CHECK(fd >= 0);
        sockaddr_in address{}; address.sin_family = AF_INET; address.sin_addr.s_addr = htonl(fixture_address());
        socklen_t size = sizeof(address);
        if (bind(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0 ||
            getsockname(fd, reinterpret_cast<sockaddr*>(&address), &size) != 0) {
            close(fd); fd = -1; CHECK_THAT(false, "fixture socket bound", fixture_ip());
        }
        port = ntohs(address.sin_port);
        try {
            worker = std::jthread([this, scenario = current_scenario](std::stop_token stop) {
                worker_tid = gettid();
                try {
                    Scenario scope(scenario);
                    run(stop);
                } catch (...) {
                    std::lock_guard lock(mutex); error = std::current_exception(); changed.notify_all();
                }
                worker_exited = true;
            });
        } catch (...) {
            close(fd);
            throw;
        }
        ++live_devices;
    }
    ~Device() { stop(); --live_devices; }
    Device(const Device&) = delete;
    Device& operator=(const Device&) = delete;
    // Join before closing: the worker never touches a closed or reused descriptor.
    void stop() { worker.request_stop(); if (worker.joinable()) worker.join(); if (fd >= 0) { close(fd); fd = -1; } }
    void expire() {
        if (privilege && gv::Clock::now() >= expires) {
            privilege = 0; controller_ip = 0; controller_port = 0; ++losses; changed.notify_all();
        }
    }
    void revoke() {
        std::lock_guard lock(mutex);
        // Another controller now owns the camera. Never release this identity.
        controller_port = 1; controller_ip = htonl(INADDR_LOOPBACK); privilege = 2;
        expires = gv::Clock::now() + lease; ++losses;
    }
    // Bounded wait for the n-th received command: a fixture event, not a sleep.
    void wait(std::size_t n) {
        std::unique_lock lock(mutex);
        const bool reached = changed.wait_for(lock, 2s, [&] { return events.size() >= n || error; });
        if (error) std::rethrow_exception(error);
        CHECK_THAT(reached, "fixture received the expected command within 2 s",
            "expected events>=" << n << " observed=" << events.size());
    }
    std::vector<Event> snapshot() {
        std::lock_guard lock(mutex); if (error) std::rethrow_exception(error); return events;
    }
    void set_fault_on(unsigned command, std::uint32_t address, Fault fault) {
        std::lock_guard lock(mutex); match = Match{command, address, fault, false};
    }
    // Bounded wait for an observable fixture condition (event, loss, drained replies).
    template<class P> bool wait_until(P predicate, std::chrono::milliseconds limit = 2s) {
        std::unique_lock lock(mutex);
        const bool reached = changed.wait_for(lock, limit, [&] { return predicate() || error; });
        if (error) std::rethrow_exception(error);
        return reached;
    }
    Bytes value(std::uint32_t a) { std::lock_guard lock(mutex); return memory[a]; }
    bool retains_controller() {
        std::lock_guard lock(mutex);
        return !events.empty() && privilege == 2 && controller_ip == events.back().ip &&
            controller_port == events.back().port && losses == 0;
    }
    // Diagnostic summary: configuration, counters and ordered command history.
    std::string summary() {
        std::lock_guard lock(mutex);
        std::ostringstream s;
        s << "fixture{lease_ms=" << lease.count() << " events=" << events.size() << " claims=" << claims
          << " releases=" << releases << " losses=" << losses << " writes=" << writes << " refused=" << refused
          << " refreshes=" << refreshes << " privilege=" << privilege << " worker_exited=" << worker_exited
          << " pending-replies=" << scheduled.size() << " error=";
        if (!error) s << "none";
        else try { std::rethrow_exception(error); } catch (const std::exception& e) { s << e.what(); } catch (...) { s << "unknown"; }
        s << " history=[";
        for (const auto& e : events) {
            s << " #" << e.id << ":0x" << std::hex << e.command << "@0x" << e.address << std::dec
              << (e.accepted ? "" : "(refused)") << "+" << e.at_us << "us";
        }
        s << " ]}";
        return s.str();
    }

    void handle(const Bytes& b, sockaddr_in peer) {
        CHECK_THAT(b.size() >= 12 && b[0] == std::byte{0x42} && b[1] == std::byte{1},
            "fixture received only GVCP commands", "size=" << b.size() << " source-port=" << ntohs(peer.sin_port));
        CHECK(get16(b, 4) == b.size() - 8);
        const auto command = get16(b, 2), id = get16(b, 6);
        const auto address = get32(b, 8), v = b.size() >= 16 ? get32(b, 12) : 0;
        CHECK(id != 0 && peer.sin_addr.s_addr == htonl(INADDR_LOOPBACK));
        bool owner = privilege && controller_ip == peer.sin_addr.s_addr && controller_port == peer.sin_port;
        bool accepted = true; Bytes payload;
        if (command == 0x80) {
            CHECK(b.size() == 12);
            if (address == 0xffff0000) payload = word(0x534f0039);
            else if (address == 0xffff0004) payload = word(owner ? 1 : 0);
            else if (address == 0xa00) {
                if (owner) { last_activity = gv::Clock::now(); expires = last_activity + lease; ++refreshes; }
                payload = word(privilege);
            } else { payload = memory[address]; payload.resize(4); }
        } else if (command == 0x82 && address == 0xa00) {
            if (v == 2 && !privilege) {
                controller_ip = peer.sin_addr.s_addr; controller_port = peer.sin_port; privilege = 2;
                last_activity = gv::Clock::now(); expires = last_activity + lease; ++claims;
            } else if (v == 0 && owner) {
                privilege = 0; controller_ip = 0; controller_port = 0; ++releases;
            } else accepted = false;
            payload = word(1);
        } else if (command == 0x82 || command == 0x86) {
            accepted = owner;
            if (accepted) { memory[address] = Bytes(b.begin() + 12, b.end()); ++writes; }
            payload = word(command == 0x82 ? 1 : address);
        } else {
            CHECK(command == 0x84 && v > 0 && v <= 508);
            payload = word(address); auto data = memory[address]; data.resize(v);
            payload.insert(payload.end(), data.begin(), data.end());
        }
        if (!accepted) ++refused;
        const auto index = events.size();
        const auto now = gv::Clock::now();
        events.push_back({command, id, address, v, peer.sin_addr.s_addr, peer.sin_port, accepted,
            std::chrono::duration_cast<std::chrono::microseconds>(now - created).count()});
        changed.notify_all();
        auto response = accepted ? ack(command + 1, id, payload) : ack(command + 1, id, {}, 0x8006);
        auto queue = [&](Bytes bytes, std::chrono::milliseconds delay = 0ms) {
            scheduled.push_back({now + delay, std::move(bytes), peer});
        };
        const auto it = faults.find(index); auto fault = it == faults.end() ? Fault::good : it->second;
        if (match && !match->used && match->command == command && match->address == address) {
            match->used = true; fault = match->fault;
        }
        switch (fault) {
        // Apply/observe the request normally, but return a correlated error.
        // A negative ACK alone cannot prove that ownership or effects changed.
        case Fault::negative: queue(ack(command + 1, id, {}, 0x8006)); return;
        case Fault::drop: return;
        case Fault::pending:
            for (int i = 0; i < 100; ++i) queue(ack(0x89, id, word(60000)), i * 3ms);
            return;
        case Fault::stale: set16(response, 6, id + 100); queue(response); return;
        case Fault::hostile_then_good: {
            auto bad = response; set16(bad, 6, id + 100); queue(bad);
            bad = response; set16(bad, 2, 0x90); queue(bad); queue(response, 2ms); return;
        }
        case Fault::delay: queue(response, 200ms); return;
        case Fault::good: queue(response); return;
        }
    }
    void run(std::stop_token stop_token) {
        while (!stop_token.stop_requested()) {
            pollfd event{fd, POLLIN, 0}; CHECK(poll(&event, 1, 1) >= 0);
            std::lock_guard lock(mutex); expire();
            if (event.revents & POLLIN) {
                Bytes b(2048); sockaddr_in peer{}; socklen_t size = sizeof(peer);
                auto n = recvfrom(fd, b.data(), b.size(), MSG_DONTWAIT, reinterpret_cast<sockaddr*>(&peer), &size);
                CHECK(n >= 0); b.resize(static_cast<std::size_t>(n)); handle(b, peer);
            }
            for (auto it = scheduled.begin(); it != scheduled.end();) {
                if (it->at > gv::Clock::now()) { ++it; continue; }
                CHECK(sendto(fd, it->bytes.data(), it->bytes.size(), MSG_DONTWAIT,
                    reinterpret_cast<const sockaddr*>(&it->peer), sizeof(it->peer)) == static_cast<ssize_t>(it->bytes.size()));
                it = scheduled.erase(it);
                if (scheduled.empty()) changed.notify_all();
            }
        }
    }
};
} // namespace gvcp_owner_fixture
