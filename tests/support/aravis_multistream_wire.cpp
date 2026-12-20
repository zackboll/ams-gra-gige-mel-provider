#include "aravis_multistream_wire.hpp"
#include "float32_bits.hpp"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <span>
#include <stdexcept>
#include <string>

namespace aravis_multistream_wire {
namespace {
using namespace std::chrono_literals;
constexpr std::uint32_t loopback = 0x7f000001, xml_address = 0x2000;
constexpr std::uint16_t gvcp_port = 3956, packet_size = 1500;
constexpr std::size_t image_block = packet_size - 36; // IP + UDP + standard GVSP header

template<class UInt> UInt get(std::span<const std::byte> s, std::size_t p) {
    UInt value{};
    for (std::size_t i = 0; i < sizeof(UInt); ++i)
        value = static_cast<UInt>((static_cast<std::uint32_t>(value) << 8) | std::to_integer<unsigned>(s[p + i]));
    return value;
}
template<class UInt> void put(std::span<std::byte> s, std::size_t p, UInt value) {
    for (std::size_t i = 0; i < sizeof(UInt); ++i) {
        s[p + sizeof(UInt) - 1 - i] = static_cast<std::byte>(value & 0xff);
        value = static_cast<UInt>(value >> 8);
    }
}
sockaddr_in endpoint(std::uint32_t ip, std::uint16_t port) {
    sockaddr_in ep{};
    ep.sin_family = AF_INET;
    ep.sin_port = htons(port);
    ep.sin_addr.s_addr = htonl(ip);
    return ep;
}
void send(int fd, const sockaddr_in& ep, std::span<const std::byte> bytes) {
    // No fixture traffic to non-loopback addresses, even with failed setup.
    if ((ntohl(ep.sin_addr.s_addr) >> 24) != 127) return;
    (void)::sendto(fd, bytes.data(), bytes.size(), 0, reinterpret_cast<const sockaddr*>(&ep), sizeof ep);
}
std::string xml(Camera::ProfileNodes nodes) {
    std::string s = R"xml(<?xml version="1.0" encoding="UTF-8"?>
<RegisterDescription ModelName="TwoGvsp" VendorName="ProjectFixture" StandardNameSpace="None"
 SchemaMajorVersion="1" SchemaMinorVersion="1" SchemaSubMinorVersion="0" MajorVersion="1" MinorVersion="0" SubMinorVersion="0"
 ProductGuid="0" VersionGuid="0" xmlns="http://www.genicam.org/GenApi/Version_1_1">
 <Category Name="Root"><pFeature>Width</pFeature></Category>
 <Port Name="Device"/>
 <String Name="DeviceVendorName"><Value>ProjectFixture</Value></String>
 <String Name="DeviceModelName"><Value>TwoGvsp</Value></String>
 <Integer Name="ArvGevStreamChannelSelector"><pValue>SelectorReg</pValue><Min>0</Min><Max>1</Max></Integer>
 <IntSwissKnife Name="ImageBank"><pVariable Name="S">ArvGevStreamChannelSelector</pVariable><Formula>S * 64</Formula></IntSwissKnife>
 <Integer Name="TLParamsLocked"><Value>0</Value></Integer>
 <String Name="AcquisitionMode"><Value>Continuous</Value></String>
 <Integer Name="RateValue"><pValue>RateReg</pValue><Min>1</Min><Max>200</Max></Integer>
 <Integer Name="ExposureValue"><pValue>ExposureReg</pValue><Min>1000</Min><Max>1000000000</Max></Integer>
 <Converter Name="AcquisitionFrameRate"><FormulaTo>FROM</FormulaTo><FormulaFrom>TO</FormulaFrom>
  <pValue>RateValue</pValue><Unit>Hz</Unit></Converter>
 <Converter Name="ExposureTime"><FormulaTo>ROUND(FROM * 1000)</FormulaTo><FormulaFrom>TO / 1000.0</FormulaFrom>
  <pValue>ExposureValue</pValue><Unit>us</Unit></Converter>
 <Command Name="AcquisitionStart"><pValue>AcquisitionReg</pValue><CommandValue>1</CommandValue></Command>
 <Command Name="AcquisitionStop"><pValue>AcquisitionReg</pValue><CommandValue>0</CommandValue></Command>
 <Enumeration Name="PixelFormat"><EnumEntry Name="Mono16"><Value>17825799</Value></EnumEntry>
 <EnumEntry Name="Mono32f"><Value>18874671</Value></EnumEntry><pValue>FormatReg</pValue></Enumeration>
 <Enumeration Name="DeviceStreamChannelEndianness"><EnumEntry Name="LittleEndian"><Value>0</Value></EnumEntry>
 <EnumEntry Name="BigEndian"><Value>1</Value></EnumEntry><pValue>EndianReg</pValue></Enumeration>
)xml";
    const auto demo = nodes != Camera::ProfileNodes::multistream;
    if (demo) {
        // Only the legacy timing aliases are implemented in this fixture map.
        for (const auto name : {"AcquisitionFrameRate", "ExposureTime"})
            s.insert(s.find(name) + std::string_view(name).size(), "Abs");
        const auto format = s.find("<EnumEntry Name=\"Mono16\">");
        s.insert(format, "<EnumEntry Name=\"Mono8\"><Value>17301505</Value></EnumEntry>");
        s += R"xml(<Integer Name="SensorWidth"><Value>64</Value></Integer>
 <Integer Name="SensorHeight"><Value>64</Value></Integer>
 <IntSwissKnife Name="PayloadSize"><pVariable Name="W">Width</pVariable><pVariable Name="H">Height</pVariable><Formula>W * H</Formula></IntSwissKnife>
)xml";
        if (nodes == Camera::ProfileNodes::installed_demo_triggered)
            s += "<String Name=\"TriggerMode\"><Value>On</Value></String>\n";
    }
    const auto add = [&](std::string_view name, std::uint32_t addr, bool indexed, bool writable) {
        s += "<IntReg Name=\"" + std::string(name) + "\"><Address>" + std::to_string(addr) + "</Address>";
        if (indexed) s += "<pAddress>ImageBank</pAddress>";
        s += std::string("<Length>4</Length><AccessMode>") + (writable ? "RW" : "RO") +
            "</AccessMode><pPort>Device</pPort><Cachable>NoCache</Cachable><Sign>Unsigned</Sign>"
            "<Endianess>BigEndian</Endianess></IntReg>\n";
    };
    add("SelectorReg", selector, false, true);
    add("AcquisitionReg", acquisition, false, true);
    add("RateReg", rate_register, false, true);
    add("ExposureReg", exposure_register, false, true);
    constexpr std::array names{"Width", "Height", "FormatReg", "PayloadSize", "EndianReg", "OffsetX", "OffsetY"};
    for (std::size_t i = 0; i < names.size(); ++i) {
        const std::string_view name = names[i];
        const auto addr = bank + static_cast<std::uint32_t>(i * 4);
        if (demo && name == "PayloadSize") continue;
        if (demo && (i < 2 || i >= 5)) {
            const auto reg = std::string(name) + "Reg";
            s += "<Integer Name=\"" + std::string(name) + "\"><pValue>" + reg + "</pValue><Min>" +
                (i < 2 ? "1" : "0") + "</Min><Max>" + (i < 2 ? "64" : "63") + "</Max><Inc>1</Inc></Integer>\n";
            add(reg, addr, true, true);
        } else {
            add(name, addr, true, false);
        }
    }
    return s + "</RegisterDescription>";
}
} // namespace

std::uint32_t sample(unsigned channel, std::uint64_t frame, std::size_t pixel, std::uint32_t format) {
    if (format == mono16) return static_cast<std::uint16_t>(0x9210 + pixel * 83 + frame * 13);
    return float32_fixture::bits[(pixel + frame) % float32_fixture::bits.size()] ^ (channel ? 0x80000000u : 0u);
}

Camera::Socket::~Socket() { if (fd >= 0) ::close(fd); }
void Camera::Socket::bind(std::uint32_t ip, std::uint16_t port) {
    fd = ::socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    const auto ep = endpoint(ip, port);
    if (fd < 0 || ::bind(fd, reinterpret_cast<const sockaddr*>(&ep), sizeof ep) != 0)
        throw std::runtime_error("Cannot bind controlled multi-stream GVCP/GVSP socket");
}

Camera::Camera(std::array<Image, 2> images, bool multipart) : Camera(images, multipart, Timing{}) {}

Camera::Camera(std::array<Image, 2> images, bool multipart, Timing timing, Sequencing sequencing, ProfileNodes nodes)
    : images_(images), multipart_(multipart), timing_(timing), sequencing_(sequencing), nodes_(nodes), memory_(32768) {
    const auto text = [&](std::size_t address, std::string_view value) {
        std::transform(value.begin(), value.end(), memory_.begin() + static_cast<std::ptrdiff_t>(address),
                       [](char c) { return static_cast<std::byte>(c); });
    };
    auto description = xml(nodes_);
    const std::string_view model = nodes_ != ProfileNodes::multistream ? "InstalledProfileDemo" :
        multipart_ ? "AuxGvsp" : "TwoGvsp";
    if (model != "TwoGvsp") {
        for (auto pos = description.find("TwoGvsp"); pos != std::string::npos;
             pos = description.find("TwoGvsp", pos + model.size())) description.replace(pos, 7, model);
    }
    text(xml_address, description);
    char url[128];
    std::snprintf(url, sizeof url, "Local:TwoGvsp.xml;%x;%zx", xml_address, description.size());
    text(0x200, url);
    set(0, 0x00020000);
    set(0x0c, 0x02003003);
    set(0x24, loopback);
    set(0x34, 0xff000000);
    text(0x48, "ProjectFixture");
    text(0x68, model);
    text(0xd8, "MSTREAM003");
    set(0x600, 1);
    set(0x904, nodes_ == ProfileNodes::multistream ? 2 : 1);
    set(0x938, 3000);
    set(0x940, 1000000000);
    set(rate_register, 50);
    set(exposure_register, 1000000);
    control_.bind(loopback, gvcp_port);
    // Global broadcast is needed by pinned discovery. Respond only to a
    // loopback peer and only from the loopback control endpoint.
    discovery_.bind(0xffffffff, gvcp_port);
    for (unsigned i = 0; i < images_.size(); ++i) {
        const auto& g = images_[i];
        const auto base = bank + i * bank_stride;
        set(base, g.width); set(base + 4, g.height); set(base + 8, g.format);
        set(base + 12, g.payload); set(base + 16, g.endian);
        set(port(i) + 4, packet_size);
        set(destination(i), idle_destination(i));
        const auto source_port = static_cast<std::uint16_t>(4765 + i);
        data_[i].bind(loopback, source_port);
        set(port(i) + 0x1c, source_port);
    }
    thread_ = std::jthread([this](std::stop_token stop) { serve(stop); });
}
Camera::~Camera() = default; // thread joins before memory and sockets retire

std::vector<Camera::Write> Camera::writes() const { std::lock_guard lock(mutex_); return writes_; }
void Camera::set(std::uint32_t address, std::uint32_t value) {
    std::lock_guard lock(mutex_);
    put(std::span(memory_), address, value);
}
std::uint32_t Camera::reg(std::uint32_t address) const {
    std::lock_guard lock(mutex_);
    return get<std::uint32_t>(memory_, address);
}
Camera::Ack Camera::write(std::uint32_t address, std::uint32_t value) {
    std::lock_guard lock(mutex_);
    if (address > xml_address - 4) return Ack::rejected;
    const auto f = fault_.load();
    const bool acquiring = get<std::uint32_t>(memory_, acquisition) != 0;
    const bool stop = address == acquisition && value == 0;
    const bool channel_change = address == selector || address == port(0) || address == port(1) ||
        address == destination(0) || address == destination(1);
    const bool ignore = (f == Fault::ignore_select_one && address == selector && value == 1) ||
        (f == Fault::ignore_restore_zero && address == selector && value == 0) ||
        (f == Fault::ignore_port_one && address == port(1) && value != 0) ||
        (f == Fault::ignore_clear_one && address == port(1) && value == 0);
    const bool allowed = (address == ccp || get<std::uint32_t>(memory_, ccp) != 0) &&
        !(sequencing_ == Sequencing::stopped_only && acquiring && channel_change) && !(stop && f == Fault::reject_stop) &&
        !(address == exposure_register && f == Fault::reject_exposure) &&
        !((address == rate_register || address == exposure_register) && acquiring); // fixture: stopped-only timing
    const bool drop = allowed && stop && f == Fault::drop_stop_ack;
    writes_.push_back({address, value, allowed && !ignore, acquiring, !drop});
    // Quantization model: a device that stores exposure in 10 us steps.
    const auto stored = address == exposure_register && f == Fault::quantize_exposure ? value / 10000 * 10000 : value;
    if (allowed && !ignore) put(std::span(memory_), address, stored);
    return drop ? Ack::dropped : allowed ? Ack::accepted : Ack::rejected;
}

void Camera::handle(int fd) {
    std::array<std::byte, 2048> request{}, response{};
    sockaddr_in peer{};
    socklen_t peer_size = sizeof peer;
    const auto n = ::recvfrom(fd, request.data(), request.size(), 0, reinterpret_cast<sockaddr*>(&peer), &peer_size);
    if (n < 8 || (ntohl(peer.sin_addr.s_addr) >> 24) != 127 || request[0] != std::byte{0x42}) return;
    const auto type = get<std::uint16_t>(request, 2);
    const auto length = get<std::uint16_t>(request, 4);
    if (n != 8 + length || (fd == discovery_.fd && type != 2)) return;
    const auto id = get<std::uint16_t>(request, 6);
    const auto address = get<std::uint32_t>(request, 8);
    std::uint16_t bytes{};
    if (type == 2 && length == 0) {
        bytes = 0xf8;
        std::lock_guard lock(mutex_);
        std::copy_n(memory_.begin(), bytes, response.begin() + 8);
    } else if (type == 0x80 && length == 4 && address <= memory_.size() - 4) {
        bytes = 4;
        if (address == 0x93c && deny_frequency_.load()) put(std::span(response), 0, std::uint16_t{0x8006});
        put(std::span(response), 8, reg(address));
    } else if (type == 0x84 && length == 8) {
        const auto count = get<std::uint16_t>(request, 14);
        if (count > response.size() - 12 || address > memory_.size() || count > memory_.size() - address) return;
        bytes = static_cast<std::uint16_t>(count + 4);
        put(std::span(response), 8, address);
        std::lock_guard lock(mutex_);
        std::copy_n(memory_.begin() + address, count, response.begin() + 12);
    } else if ((type == 0x82 || type == 0x86) && length == 8) {
        bytes = 4;
        const auto ack = write(address, get<std::uint32_t>(request, 12));
        if (ack == Ack::dropped) return;
        if (ack == Ack::rejected) put(std::span(response), 0, std::uint16_t{0x8006});
        put(std::span(response), 8, type == 0x86 ? address : std::uint32_t{1});
    } else return;
    put(std::span(response), 2, static_cast<std::uint16_t>(type + 1));
    put(std::span(response), 4, bytes);
    put(std::span(response), 6, id);
    send(control_.fd, peer, std::span(response).first(8 + bytes));
}

void Camera::emit(unsigned ch, std::uint16_t frame) {
    const auto mode = traffic_[ch].load();
    const auto mapped_port = static_cast<std::uint16_t>(reg(port(ch)));
    if (!mapped_port || mode == Traffic::paused) return;
    if (multipart_ && ch == 0) {
        emit_multipart(frame, mode, reg(destination(ch)), mapped_port);
        return;
    }
    const auto ep = endpoint(reg(destination(ch)), mapped_port);
    auto g = images_[ch];
    std::uint32_t x{}, y{};
    if (nodes_ != ProfileNodes::multistream) {
        const auto base = bank + ch * bank_stride;
        g.width = reg(base);
        g.height = reg(base + 4);
        x = reg(base + 20);
        y = reg(base + 24);
    }
    if (g.width > 256 || g.height > 64) return; // oversized plans are negative tests, not traffic
    const auto dispatch = [&](std::uint32_t type, std::uint32_t block, std::span<std::byte> packet) {
        put(packet, 2, frame);
        put(packet, 4, (type << 24) | block);
        send(data_[ch].fd, ep, packet);
    };
    std::array<std::byte, 44> leader{};
    put(std::span(leader), 10, std::uint16_t{1}); // plain image
    put(std::span(leader), 12, timing_.leader_ticks ? timing_.leader_ticks(ch, frame) : std::uint64_t{frame} * 10000);
    put(std::span(leader), 20, mode == Traffic::wrong_format ? mono8 : g.format);
    put(std::span(leader), 24, g.width);
    put(std::span(leader), 28, g.height);
    put(std::span(leader), 32, x);
    put(std::span(leader), 36, y);
    dispatch(1, 0, leader);
    const unsigned width_bytes = g.format == mono8 ? 1u : g.format == mono16 ? 2u : 4u;
    auto extent = g.width * g.height * width_bytes;
    if (mode == Traffic::short_payload && extent >= width_bytes) extent -= width_bytes;
    std::uint32_t block = 1;
    for (std::size_t pos = 0; pos < extent; pos += image_block, ++block) {
        if (mode == Traffic::incomplete) continue;
        std::array<std::byte, image_block + 8> packet{};
        const auto count = std::min(image_block, static_cast<std::size_t>(extent) - pos);
        for (std::size_t i = 0; i < count; ++i) {
            const auto offset = pos + i;
            const auto value = sample(ch, frame, offset / width_bytes, g.format);
            packet[8 + i] = static_cast<std::byte>((value >> (8 * (offset % width_bytes))) & 0xffu);
        }
        dispatch(3, block, std::span(packet).first(8 + count));
    }
    std::array<std::byte, 16> trailer{};
    put(std::span(trailer), 8, std::uint32_t{1});
    put(std::span(trailer), 12, g.height);
    dispatch(2, block, trailer);
    ++emitted_[ch];
}

void Camera::emit_multipart(std::uint16_t frame, Traffic mode, std::uint32_t address, std::uint16_t port_number) {
    // Independent encoder: 20-byte extended-ID GVSP header; multipart leader
    // (12 byte prefix + 48 per part), two type-7 packets, then trailer.
    const auto ep = endpoint(address, port_number);
    const auto dispatch = [&](std::span<std::byte> packet, std::uint32_t info, std::uint32_t sequence) {
        put(packet, 4, 0x80000000u | info);
        put(packet, 12, static_cast<std::uint32_t>(frame));
        put(packet, 16, sequence);
        send(data_[0].fd, ep, packet);
    };
    std::array<std::byte, 128> leader{};
    put(std::span(leader), 22, std::uint16_t{10});
    put(std::span(leader), 24, timing_.leader_ticks ? timing_.leader_ticks(0, frame) : std::uint64_t{frame} * 10000);
    const auto describe = [&](std::size_t i, std::uint32_t bytes, std::uint32_t format, std::uint16_t purpose,
                              std::uint32_t width, std::uint32_t height, std::uint16_t pad) {
        auto part = std::span(leader).subspan(32 + i * 48, 48);
        put(part, 0, std::uint16_t{1});
        put(part, 4, bytes);
        put(part, 8, format);
        part[14] = std::byte{9}; // same Source ID, unrelated to Data Purpose ID
        put(part, 20, purpose);
        put(part, 24, width);
        put(part, 28, height);
        put(part, 40, pad);
    };
    describe(0, 168, float32, primary_purpose, 13, 3, 4);
    describe(1, 28, mode == Traffic::wrong_format ? 0x01100005u : mono16,
             mode == Traffic::duplicate_purpose ? primary_purpose : mode == Traffic::wrong_purpose ? 77 : auxiliary_purpose,
             5, 2, 4);
    dispatch(leader, 0x01000002, 0);
    std::array<std::byte, 196> primary{};
    std::array<std::byte, 56> auxiliary{};
    const auto fill = [&](std::span<std::byte> packet, unsigned index, std::uint32_t offset, unsigned width,
                          unsigned height, unsigned word, unsigned stride) {
        packet[20] = static_cast<std::byte>(index);
        put(packet, 24, offset);
        std::fill(packet.begin() + 28, packet.end(), std::byte{0xee});
        for (unsigned y = 0; y < height; ++y) for (unsigned x = 0; x < width; ++x) {
            constexpr std::array<std::uint32_t, 10> raw{0, 1, 0xff, 0x100, 0xfff, 0x1000, 0x7fff, 0x8000, 0xfffe, 0xffff};
            const auto v = index ? raw[y * width + x] : sample(0, frame, y * width + x, float32);
            for (unsigned i = 0; i < word; ++i)
                packet[28 + stride * y + word * x + i] = static_cast<std::byte>((v >> (8 * i)) & 0xff);
        }
    };
    fill(primary, 0, 0, 13, 3, 4, 56);
    fill(auxiliary, 1, 168, 5, 2, 2, 14);
    dispatch(primary, 0x07000000, 1);
    if (mode != Traffic::incomplete)
        dispatch(std::span(auxiliary).first(mode == Traffic::short_payload ? 51 : 56), 0x07000000, 2);
    std::array<std::byte, 28> trailer{};
    put(std::span(trailer), 20, std::uint32_t{10});
    dispatch(trailer, 0x02000000, 3);
    ++emitted_[0];
}

void Camera::serve(std::stop_token stop) {
    using Clock = std::chrono::steady_clock;
    std::array<pollfd, 2> fds{{{control_.fd, POLLIN, 0}, {discovery_.fd, POLLIN, 0}}};
    std::array next{Clock::now(), Clock::now() + 7ms};
    auto frame = timing_.initial_block;
    while (!stop.stop_requested()) {
        if (::poll(fds.data(), fds.size(), 2) > 0)
            for (const auto& fd : fds) if ((fd.revents & POLLIN) != 0) handle(fd.fd);
        const auto now = Clock::now();
        for (unsigned i = 0; i < next.size(); ++i) if (now >= next[i]) {
            if (reg(ccp) && reg(acquisition)) {
                emit(i, frame[i]);
                if (++frame[i] == 0) frame[i] = 1;
            }
            // Fixed test traffic pacing, independent of the timing registers.
            // Register readback and frozen metadata do not qualify cadence.
            next[i] = now + 20ms;
        }
    }
}
} // namespace aravis_multistream_wire