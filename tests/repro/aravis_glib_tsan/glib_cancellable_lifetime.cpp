// GIGE-MEL-QA-001: minimal GLib/GIO GCancellable poll-descriptor lifetime,
// using only public GLib/GIO interfaces. It reproduces the ordering used by the
// Aravis 0.8.36 GigE heartbeat (arv_gv_device_heartbeat_thread) and finalizer
// (arv_gv_device_finalize), without Aravis, MEL, Pleora or project code:
//
//   worker: g_cancellable_make_pollfd -> g_poll(timeout) loop until cancelled
//           -> g_cancellable_release_fd -> return
//   main:   g_cancellable_cancel -> g_thread_join -> g_object_unref
//
// Every descriptor operation is ordered by the GCancellable's private GMutex
// (make_pollfd/cancel/release_fd), and the join orders worker exit before
// unref. This is correct GLib usage.
//
// The harness's OWN start handshake deliberately uses std::mutex /
// std::condition_variable (intercepted pthread primitives), not GMutex/GCond:
// a stock GLib GMutex is an uninstrumented futex, so a GMutex handshake would
// itself be reported and confound the descriptor result (observed in the
// superseded first campaign). Only GLib-internal synchronization varies
// between the stock and instrumented configurations.
//
// Modes (fixed iteration count, never retry-until-pass; invalid input exits 2):
//   cancel-join      the Aravis ordering above
//   cancel-before    cancel before the worker creates its descriptor
//   project-race     NEGATIVE CONTROL: the same lifecycle plus a deliberate
//                    unsynchronized project-owned counter written by both
//                    threads. Must be reported under every configuration.
//   project-fd-conflict
//                    NEGATIVE CONTROL at the investigated boundary: a project
//                    thread write()s the SDK-owned GCancellable descriptor
//                    WITHOUT the GCancellable lock, then completion is
//                    signalled only through a relaxed atomic (no
//                    happens-before), so the SDK's later close() in
//                    g_cancellable_release_fd is unordered with the project
//                    access. This is a genuine ownership violation and must be
//                    reported even with fully instrumented GLib.
#include <gio/gio.h>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string_view>
#include <thread>
#include <unistd.h>

namespace {

struct Shared {
    GCancellable* cancellable{};
    std::mutex started_mutex;
    std::condition_variable started_cond;
    bool started{false};
    int fd{-1}; // published under started_mutex
    bool project_race{false};
    long racy{0}; // written without synchronization only in project-race mode
};

gpointer worker(gpointer data) {
    auto* s = static_cast<Shared*>(data);
    GPollFD fd{};
    const gboolean use_poll = g_cancellable_make_pollfd(s->cancellable, &fd);
    {
        std::lock_guard lock(s->started_mutex);
        s->started = true;
        s->fd = use_poll ? fd.fd : -1;
    }
    s->started_cond.notify_one();
    do {
        if (use_poll) g_poll(&fd, 1, 50);
        else g_usleep(50000);
        if (s->project_race) ++s->racy;
    } while (!g_cancellable_is_cancelled(s->cancellable));
    if (use_poll) g_cancellable_release_fd(s->cancellable);
    return nullptr;
}

int run(std::string_view mode, int iterations) {
    for (int i = 0; i < iterations; ++i) {
        Shared s;
        s.cancellable = g_cancellable_new();
        s.project_race = mode == "project-race";
        if (mode == "cancel-before") g_cancellable_cancel(s.cancellable);
        GThread* thread = g_thread_new("repro_heartbeat", worker, &s);
        {
            std::unique_lock lock(s.started_mutex);
            s.started_cond.wait(lock, [&] { return s.started; });
        }
        if (s.project_race) ++s.racy;
        std::thread project;
        std::atomic<bool> project_done{false};
        if (mode == "project-fd-conflict") {
            const int descriptor = s.fd;
            project = std::thread([descriptor, &project_done] {
                const std::uint64_t one = 1;
                (void)!::write(descriptor, &one, sizeof one); // SDK-owned; no GCancellable lock
                project_done.store(true, std::memory_order_relaxed);
            });
            while (!project_done.load(std::memory_order_relaxed)) std::this_thread::yield();
        }
        g_cancellable_cancel(s.cancellable);
        g_thread_join(thread);
        if (project.joinable()) project.join();
        g_object_unref(s.cancellable);
    }
    std::printf("REPRO_COMPLETE glib_cancellable_lifetime %.*s %d\n", static_cast<int>(mode.size()), mode.data(),
                iterations);
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    if (argc != 3) return 2;
    const std::string_view mode = argv[1];
    if (mode != "cancel-join" && mode != "cancel-before" && mode != "project-race" && mode != "project-fd-conflict")
        return 2;
    char* end = nullptr;
    const long n = std::strtol(argv[2], &end, 10);
    if (!end || *end || n < 1 || n > 100000) return 2;
    return run(mode, static_cast<int>(n));
}