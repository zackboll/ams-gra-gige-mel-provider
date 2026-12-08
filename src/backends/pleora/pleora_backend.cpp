#include "pleora_backend.hpp"
#include "pleora_features.hpp"
#include "pleora_license.hpp"
#include "pleora_device.hpp"
#include "pleora_cleanup.hpp"
#include "pleora_private.hpp"
#include "pleora_registers.hpp"

#include <PvDeviceGEV.h>
#include <PvDeviceEventSink.h>
#include <PvDeviceInfoGEV.h>
#include <PvPipeline.h>
#include <PvStreamGEV.h>
#include <PvSystem.h>
#include <PvBaseLib.h>
#include <PvVersion.h>
#include <PvGenBoolean.h>

#include <atomic>
#include <arpa/inet.h>
#include <map>
#include <mutex>
#include <new>
#include <stdexcept>
#include <thread>
#include <type_traits>

namespace gige_mel::backend::pleora {
namespace {
std::mutex ownership_mutex;
std::map<std::string, std::weak_ptr<void>, std::less<>> ownership;
static_assert(std::is_nothrow_destructible_v<PvPipeline> && std::is_nothrow_destructible_v<PvStreamGEV> &&
              std::is_nothrow_destructible_v<PvDeviceGEV>);

struct Link final : PvDeviceEventSink {
    std::atomic<bool> lost{false};
    void OnLinkDisconnected(PvDevice*) override { lost.store(true); }
};

class Receiver final : public NativeReceiver {
public:
    explicit Receiver(PvString ip) : ip_(std::move(ip)) {}
    Result<Destination> open(std::uint32_t channel, bool fixed) override {
        stream_ = std::make_unique<PvStreamGEV>();
        auto opened = fixed ? stream_->Open(ip_, 0, static_cast<std::uint16_t>(channel), PvString(), native_slots)
                            : stream_->Open(ip_);
        if (auto s = checked(opened, "stream open"); !s) return s.error();
        if (fixed) {
            auto* parameters = stream_->GetParameters();
            auto* resend = parameters ? parameters->GetBoolean("RequestMissingPackets") : nullptr;
            if (!resend) return Error{ErrorCode::unsupported, "eBUS fixed receiver resend policy unavailable"};
            if (auto s = checked(resend->SetValue(false), "disable fixed receiver resend"); !s) return s.error();
            bool enabled = true;
            if (auto s = checked(resend->GetValue(enabled), "read fixed receiver resend policy"); !s) return s.error();
            if (enabled) return Error{ErrorCode::io_error, "eBUS fixed receiver resend remained enabled"};
        }
        in_addr address{};
        const auto local = stream_->GetLocalIPAddress();
        const auto port = stream_->GetLocalPort();
        if (inet_pton(AF_INET, local.GetAscii(), &address) != 1 || !address.s_addr || !port)
            return Error{ErrorCode::io_error, "eBUS stream returned an invalid local endpoint"};
        return Destination{ntohl(address.s_addr), port};
    }
    Status prepare(std::size_t bytes, bool fixed) override {
        pipeline_ = std::make_unique<PvPipeline>(stream_.get());
        pipeline_->SetHandleBufferTooSmall(false);
        pipeline_->SetBufferSize(static_cast<std::uint32_t>(bytes));
        if (auto s = checked(pipeline_->SetBufferCount(native_slots), "SetBufferCount"); !s) return s;
        if (auto s = checked(pipeline_->Start(), "pipeline start"); !s) return s;
        if (fixed) {
            using namespace std::chrono_literals;
            const auto deadline = std::chrono::steady_clock::now() + 250ms;
            while (stream_->GetQueuedBufferCount() < native_slots) {
                if (std::chrono::steady_clock::now() >= deadline)
                    return Error{ErrorCode::resource_exhausted, "eBUS native receive pool did not become ready"};
                std::this_thread::sleep_for(1ms);
            }
        }
        return {};
    }
    Result<NativeBuffer> next(std::uint32_t ms) override {
        PvBuffer* buffer = nullptr;
        PvResult operation;
        auto result = checked(pipeline_->RetrieveNextBuffer(&buffer, ms, &operation), "RetrieveNextBuffer");
        if (!result) return result.error();
        return NativeBuffer{buffer, operation};
    }
    Status release(PvBuffer* buffer) override { return checked(pipeline_->ReleaseBuffer(buffer), "ReleaseBuffer"); }
    Status retire() noexcept override {
        Cleanup status;
        if (pipeline_) {
            status.attempt("eBUS pipeline retirement", [&] {
                return pipeline_->IsStarted() ? checked(pipeline_->Stop(), "pipeline stop") : Status{};
            });
            // The pinned SDK types are nothrow-destructible. Destroy the
            // pipeline (which borrows the stream) before closing the stream.
            pipeline_.reset();
        }
        if (stream_) {
            status.attempt("eBUS stream retirement", [&] {
                return stream_->IsOpen() ? checked(stream_->Close(), "stream close") : Status{};
            });
            stream_.reset();
        }
        return status.status();
    }
private:
    const PvString ip_;
    std::unique_ptr<PvStreamGEV> stream_;
    std::unique_ptr<PvPipeline> pipeline_;
};

class EbusDevice final : public NativeDevice {
public:
    EbusDevice() : device_(std::make_unique<PvDeviceGEV>()) {}
    ~EbusDevice() override { (void)close(); }
    Status connect(const PvDeviceInfoGEV* selected) {
        if (auto s = configure_device_policy(*device_); !s) return s;
        if (auto s = checked(device_->Connect(selected, PvAccessExclusive), "exclusive Connect"); !s) return s;
        registration_attempted_ = true;
        if (auto s = checked(device_->RegisterEventSink(&link_), "register link sink"); !s) return s;
        features_.emplace(*device_->GetParameters());
        return {};
    }
    Features& features() override { return *features_; }
    bool lost() const noexcept override { return link_.lost.load(); }
    bool connected() const override { return device_ && device_->IsConnected(); }
    bool locally_closed() const noexcept override { return !device_; }
    Status close() noexcept override {
        if (!device_) return close_fault_.status();
        if (std::exchange(registration_attempted_, false))
            close_fault_.attempt("eBUS event sink", [&] { return checked(device_->UnregisterEventSink(&link_), "unregister link sink"); });
        features_.reset();
        close_fault_.attempt("eBUS disconnect", [&] {
            return device_->IsConnected() ? checked(device_->Disconnect(), "Disconnect") : Status{};
        });
        device_.reset(); // native callback source dies before link_ and the identity reservation
        return close_fault_.status();
    }
    NativeSequencing sequencing() const noexcept override {
        // Neither independent active retirement nor live join is established
        // by the pinned SDK signatures or controlled PvBuffer qualification.
        return {};
    }
    Result<std::uint32_t> channel_count() override { return read_register(0x904); }
    Result<std::int64_t> selector() override { return features().read_selector("GevStreamChannelSelector"); }
    Status select(std::int64_t value) override { return features().write_selector("GevStreamChannelSelector", value); }
    Result<Destination> destination(std::uint32_t channel) override {
        const std::int64_t port_address = 0xd00 + 0x40 * static_cast<std::int64_t>(channel);
        auto port = read_register(port_address);
        if (!port) return port.error();
        auto address = read_register(port_address + 0x18);
        if (!address) return address.error();
        return Destination{address.value(), static_cast<std::uint16_t>(port.value() & 0xffffu)};
    }
    Status destination(std::uint32_t channel, Destination d) override {
        if (d == Destination{}) return checked(device_->ResetStreamDestination(channel), "ResetStreamDestination");
        const in_addr address{htonl(d.address)};
        char ip[INET_ADDRSTRLEN];
        if (!inet_ntop(AF_INET, &address, ip, sizeof ip)) return Error{ErrorCode::io_error, "Invalid eBUS IPv4 destination"};
        return checked(device_->SetStreamDestination(PvString(ip), d.port, channel), "SetStreamDestination");
    }
    Status streaming(bool enable) override {
        return enable ? checked(device_->StreamEnable(), "StreamEnable") : checked(device_->StreamDisable(), "StreamDisable");
    }
    Status acquisition(bool start) override { return features().command(start ? "AcquisitionStart" : "AcquisitionStop"); }
    std::unique_ptr<NativeReceiver> receiver() override { return std::make_unique<Receiver>(device_->GetIPAddress()); }
    device_registers::Status registers(
        const std::function<device_registers::Status(device_registers::IDeviceRegisters&)>& operation,
        const profiles::ConnectionCheck& guard) override {
        Registers registers(*device_, guard);
        return operation(registers);
    }
private:
    Result<std::uint32_t> read_register(std::int64_t address) {
        std::uint32_t value = 0;
        if (auto s = checked(device_->ReadRegister(address, value), "read GigE bootstrap register"); !s) return s.error();
        return value;
    }
    Link link_;
    std::unique_ptr<PvDeviceGEV> device_;
    std::optional<Features> features_;
    bool registration_attempted_{false};
    Cleanup close_fault_;
};

class Backend final : public ICameraBackend {
public:
    Backend(Options options, std::shared_ptr<const profiles::ICameraProfile> profile)
        : options_(std::move(options)), profile_(std::move(profile)) {}
    std::string_view id() const noexcept override { return backend_id; }
    Result<std::vector<DeviceInfo>> enumerate() override {
        if (compiled_version() != runtime_version())
            return Error{ErrorCode::unsupported, "eBUS header/runtime version mismatch; no discovery attempted"};
        PvSystem system;
        system.SetDetectionTimeout(1000);
        if (auto s = checked(system.Find(), "discovery"); !s) return s.error();
        std::map<std::string, DeviceInfo> found;
        for (std::uint32_t i = 0; i < system.GetDeviceCount(); ++i) {
            auto* info = dynamic_cast<const PvDeviceInfoGEV*>(system.GetDeviceInfo(i));
            if (!info) continue;
            const std::string mac = info->GetMACAddress().GetAscii();
            if (!mac.empty()) found.emplace(mac, DeviceInfo{std::string(backend_id), mac, info->GetDisplayID().GetAscii()});
        }
        std::vector<DeviceInfo> devices;
        for (auto& [mac, info] : found) devices.push_back(std::move(info));
        return devices;
    }
    Result<std::shared_ptr<ICameraDevice>> open(std::string_view id) override {
        bool mac_valid = id.size() == 17;
        for (std::size_t i = 0; mac_valid && i < id.size(); ++i)
            mac_valid = i % 3 == 2 ? id[i] == ':'
                : (id[i] >= '0' && id[i] <= '9') || (id[i] >= 'a' && id[i] <= 'f');
        if (!mac_valid)
            return Error{ErrorCode::invalid_argument, "eBUS open requires exact discovered MAC address"};
        if (compiled_version() != runtime_version())
            return Error{ErrorCode::unsupported, "eBUS header/runtime version mismatch; no open attempted"};
        std::shared_ptr<void> reservation;
        {
            std::lock_guard lock(ownership_mutex);
            auto& held = ownership[std::string(id)];
            if (!held.expired()) return Error{ErrorCode::busy, "eBUS camera already owned in this process"};
            reservation = std::make_shared<int>(0);
            held = reservation;
        }
        PvSystem system;
        system.SetDetectionTimeout(1000);
        if (auto s = checked(system.Find(), "open discovery"); !s) return s.error();
        const PvDeviceInfoGEV* selected = nullptr;
        for (std::uint32_t i = 0; i < system.GetDeviceCount(); ++i) {
            auto* info = dynamic_cast<const PvDeviceInfoGEV*>(system.GetDeviceInfo(i));
            if (info && id == info->GetMACAddress().GetAscii()) { selected = info; break; }
        }
        if (!selected) return Error{ErrorCode::not_found, "eBUS exact MAC not discovered"};
        const LicenseStatus license{selected->IsLicenseValid(), selected->GetLicenseMessage().GetAscii()};
        std::unique_ptr<EbusDevice> device;
        auto connected = connect_with_license(license, options_, [&]() -> Status {
            device = std::make_unique<EbusDevice>();
            return device->connect(selected);
        });
        if (!connected) return connected.error();
        auto& features = device->features();
        if (options_.diagnostic) {
            const auto report = [&](std::string_view name, const std::string& value) {
                options_.diagnostic(std::string(name) + "=" + value);
            };
            report("license valid after Connect", selected->IsLicenseValid() ? "true" : "false");
            report("license message after Connect", selected->GetLicenseMessage().GetAscii());
            for (const auto* name : {"DeviceVendorName", "DeviceModelName", "DeviceID",
                                     "DeviceFirmwareVersion", "PixelFormat", "AcquisitionMode"}) {
                auto value = features.read_string_or_enum(name);
                report(name, value ? value.value() : value.error().message);
            }
        }
        return admit_device(std::move(device), profile_, std::move(reservation));
    }
private:
    Options options_;
    const std::shared_ptr<const profiles::ICameraProfile> profile_;
};
}

std::shared_ptr<ICameraBackend> make_backend(Options options) {
    return make_backend(profiles::make_mono_free_running_profile(), std::move(options));
}
std::shared_ptr<ICameraBackend> make_backend(std::shared_ptr<const profiles::ICameraProfile> profile, Options options) {
    if (!profile) throw std::invalid_argument("Pleora requires a camera profile");
    return std::make_shared<Backend>(std::move(options), std::move(profile));
}
std::string compiled_version() {
    return std::to_string(VERSION_MAJOR) + "." + std::to_string(VERSION_MINOR) + "." +
           std::to_string(VERSION_SUB) + "." + std::to_string(VERSION_BUILD);
}
std::string runtime_version() {
    return std::to_string(PvGetVersionMajor()) + "." + std::to_string(PvGetVersionMinor()) + "." +
           std::to_string(PvGetVersionSub()) + "." + std::to_string(PvGetVersionBuild());
}
Status configure_device_policy(PvDeviceGEV& device) {
    auto* parameters = device.GetCommunicationParameters();
    auto* recovery = parameters ? parameters->GetBoolean("LinkRecoveryEnabled") : nullptr;
    if (!recovery) return Error{ErrorCode::unsupported, "eBUS LinkRecoveryEnabled policy unavailable"};
    if (auto s = checked(recovery->SetValue(false), "disable automatic link recovery"); !s) return s;
    bool enabled = true;
    if (auto s = checked(recovery->GetValue(enabled), "read automatic link recovery"); !s) return s;
    if (enabled) return Error{ErrorCode::io_error, "eBUS automatic link recovery remained enabled"};
    return {};
}
} // namespace gige_mel::backend::pleora
