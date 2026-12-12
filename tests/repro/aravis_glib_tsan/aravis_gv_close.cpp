// GIGE-MEL-QA-001: minimal native Aravis 0.8.36 GigE open/close lifecycle on
// IPv4 loopback, using only public Aravis interfaces. No MEL, provider,
// adapter, profile, Pleora or project test-support code.
//
//   ArvGvFakeCamera("lo") -> arv_update_device_list -> arv_open_device(id)
//   [optional register I/O on main while the heartbeat polls]
//   g_object_unref(device)  (main thread: the SDK finalizer cancels the
//                            heartbeat GCancellable, joins the heartbeat thread)
//
// Modes (fixed iteration count, never retry-until-pass; invalid input exits 2):
//   open-close        open, wait > one heartbeat period, last unref
//   open-io-close     as above, plus main-thread register reads
//   project-race      NEGATIVE CONTROL: open-close plus a deliberate
//                     unsynchronized project-owned counter written by the
//                     main thread and by a "control-lost"-style project
//                     thread. Must be reported under every configuration.
// Uses fixed UDP port 3956 on 127.0.0.1: serialize with other loopback tests.
#include <arv.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>
#include <thread>

namespace {

constexpr const char* serial = "QA001REPRO";
long racy = 0; // project-owned; unsynchronized only in project-race mode

[[noreturn]] void die(const char* what, GError* error) {
    std::fprintf(stderr, "REPRO_FAIL %s: %s\n", what, error ? error->message : "(no error)");
    std::exit(1);
}

std::string find_device_id() {
    arv_update_device_list();
    for (unsigned i = 0; i < arv_get_n_devices(); ++i) {
        const char* sn = arv_get_device_serial_nbr(i);
        if (sn && std::string_view(sn) == serial) return arv_get_device_id(i);
    }
    return {};
}

int run(std::string_view mode, int iterations) {
    arv_disable_interface("Fake"); // only the GigE loopback simulator is discovered
    arv_gv_interface_set_discovery_interface_name("lo");
    ArvGvFakeCamera* camera = arv_gv_fake_camera_new("lo", serial);
    if (!camera || !arv_gv_fake_camera_is_running(camera)) die("fake camera on lo:3956", nullptr);
    const std::string id = find_device_id();
    if (id.empty()) die("loopback discovery", nullptr);
    for (int i = 0; i < iterations; ++i) {
        GError* error = nullptr;
        ArvDevice* device = arv_open_device(id.c_str(), &error);
        if (!device) die("arv_open_device", error);
        std::thread project;
        if (mode == "project-race") project = std::thread([] { ++racy; });
        // Longer than one 50 ms Debug heartbeat period, so the heartbeat
        // thread has created its GCancellable descriptor and is polling.
        std::this_thread::sleep_for(std::chrono::milliseconds(120));
        if (mode == "open-io-close") {
            for (int r = 0; r < 4; ++r) {
                guint32 value = 0;
                if (!arv_device_read_register(device, 0x0a00, &value, &error)) die("read CCP", error);
            }
        }
        if (mode == "project-race") ++racy;
        g_object_unref(device); // last reference: finalizer cancels + joins heartbeat
        if (project.joinable()) project.join();
    }
    g_object_unref(camera);
    arv_shutdown();
    std::printf("REPRO_COMPLETE aravis_gv_close %.*s %d\n", static_cast<int>(mode.size()), mode.data(), iterations);
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    if (argc != 3) return 2;
    const std::string_view mode = argv[1];
    if (mode != "open-close" && mode != "open-io-close" && mode != "project-race") return 2;
    char* end = nullptr;
    const long n = std::strtol(argv[2], &end, 10);
    if (!end || *end || n < 1 || n > 1000) return 2;
    return run(mode, static_cast<int>(n));
}