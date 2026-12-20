#pragma once

// Test-only, bounded loopback camera. This supplies wire traffic, not SDK
// objects. Aravis discovers, controls and receives from it normally.
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <thread>
#include <vector>

namespace aravis_multistream_wire {

inline constexpr std::uint32_t ccp = 0xa00, selector = 0x1000, acquisition = 0x1004;
// MSTREAM-007: device-wide timing registers (not indexed by the stream
// selector). Rate is integer Hz; exposure is integer nanoseconds. GenICam
// exposes them as Float AcquisitionFrameRate [Hz] and ExposureTime [us].
inline constexpr std::uint32_t rate_register = 0x1008, exposure_register = 0x100c;
inline constexpr std::uint32_t bank = 0x1100, bank_stride = 0x40;
inline constexpr std::uint32_t port(unsigned ch) { return 0xd00 + ch * 0x40; }
inline constexpr std::uint32_t destination(unsigned ch) { return port(ch) + 0x18; }
inline constexpr std::uint32_t idle_destination(unsigned ch) { return 0x7f00000a + ch; }
inline constexpr std::uint32_t mono8 = 0x01080001, mono16 = 0x01100007, float32 = 0x0120012f;

struct Image {
    std::uint32_t width{13}, height{3}, format{float32}, payload{156}, endian{0};
};
inline constexpr std::array auxiliary_images{Image{13, 3, float32, 196, 0}, Image{}};
inline constexpr std::uint16_t primary_purpose = 21, auxiliary_purpose = 47;
std::uint32_t sample(unsigned channel, std::uint64_t frame, std::size_t pixel, std::uint32_t format);

class Camera {
public:
    struct Write { std::uint32_t address, value; bool applied; bool acquiring; bool ack_sent; };
    enum class Sequencing { live, stopped_only };
    enum class Fault { none, ignore_select_one, ignore_restore_zero, ignore_port_one, ignore_clear_one, reject_stop, drop_stop_ack,
                       reject_exposure, quantize_exposure };
    enum class Traffic { normal, paused, wrong_format, short_payload, incomplete, duplicate_purpose, wrong_purpose };
    enum class ProfileNodes { multistream, installed_demo, installed_demo_triggered };
    struct Timing {
        std::array<std::uint16_t, 2> initial_block{101, 1001};
        std::uint64_t (*leader_ticks)(unsigned channel, std::uint16_t block){};
    };
    explicit Camera(std::array<Image, 2> images = {Image{}, Image{9, 5, mono16, 90, 0}}, bool multipart = false);
    Camera(std::array<Image, 2> images, bool multipart, Timing timing, Sequencing sequencing = Sequencing::live,
           ProfileNodes nodes = ProfileNodes::multistream);
    ~Camera();
    Camera(const Camera&) = delete;
    Camera& operator=(const Camera&) = delete;
    std::vector<Write> writes() const;
    void fault(Fault f) { fault_.store(f); }
    void traffic(unsigned ch, Traffic t) { traffic_.at(ch).store(t); }
    void deny_frequency_read() { deny_frequency_.store(true); }
    std::uint32_t reg(std::uint32_t address) const;
    void set(std::uint32_t address, std::uint32_t value);
    std::uint64_t emitted(unsigned ch) const { return emitted_.at(ch).load(); }

private:
    struct Socket {
        int fd{-1};
        ~Socket();
        void bind(std::uint32_t ip, std::uint16_t port);
    } control_, discovery_, data_[2];

    void serve(std::stop_token stop);
    void handle(int fd);
    void emit(unsigned channel, std::uint16_t frame);
    void emit_multipart(std::uint16_t frame, Traffic, std::uint32_t address, std::uint16_t port);
    enum class Ack { accepted, rejected, dropped };
    Ack write(std::uint32_t address, std::uint32_t value);
    const std::array<Image, 2> images_;
    const bool multipart_;
    const Timing timing_;
    const Sequencing sequencing_;
    const ProfileNodes nodes_;
    mutable std::mutex mutex_;
    std::vector<std::byte> memory_;
    std::vector<Write> writes_;
    std::atomic<Fault> fault_{Fault::none};
    std::atomic<bool> deny_frequency_{false};
    std::array<std::atomic<Traffic>, 2> traffic_{};
    std::array<std::atomic<std::uint64_t>, 2> emitted_{};
    std::jthread thread_;
};
} // namespace aravis_multistream_wire