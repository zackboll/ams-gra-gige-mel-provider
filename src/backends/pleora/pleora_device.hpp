#pragma once

// Uninstalled native-operation boundary. A controlled implementation records
// native outcomes and uses real PvBuffer memory; it is not a wire receiver.
#include "pleora_stream.hpp"
#include "device_registers.hpp"

namespace gige_mel::backend::pleora {

struct Destination {
    std::uint32_t address{};
    std::uint16_t port{};
    bool operator==(const Destination&) const = default;
};
struct NativeSequencing {
    bool independent_retirement{};
    bool live_join{};
};

class NativeReceiver {
public:
    virtual ~NativeReceiver() = default;
    virtual Result<Destination> open(std::uint32_t channel, bool fixed) = 0;
    virtual Status prepare(std::size_t bytes, bool fixed) = 0;
    virtual Result<NativeBuffer> next(std::uint32_t ms) = 0;
    virtual Status release(PvBuffer*) = 0;
    virtual Status retire() = 0;
};

class NativeDevice {
public:
    // Destruction must synchronously retire any residual SDK resources and
    // callbacks. State holds its identity reservation through that boundary.
    virtual ~NativeDevice() = default;
    virtual device_features::IDeviceFeatures& features() = 0;
    virtual bool lost() const noexcept = 0; // receive-safe, no device I/O
    virtual bool connected() const = 0;     // serialized device operation
    virtual Status close() = 0;
    virtual bool locally_closed() const noexcept = 0; // independent of the diagnostic/remote result
    virtual NativeSequencing sequencing() const noexcept = 0;
    virtual Result<std::uint32_t> channel_count() = 0;
    virtual Result<std::int64_t> selector() = 0;
    virtual Status select(std::int64_t) = 0;
    virtual Result<Destination> destination(std::uint32_t channel) = 0;
    virtual Status destination(std::uint32_t channel, Destination) = 0;
    virtual Status streaming(bool enable) = 0;
    virtual Status acquisition(bool start) = 0;
    virtual std::unique_ptr<NativeReceiver> receiver() = 0;
    virtual Status prepare_host(HostPool& pool, const RunConfiguration& run,
                                const std::shared_ptr<std::atomic<std::size_t>>& charge) {
        return pool.prepare(run, charge);
    }
    virtual device_registers::Status registers(
        const std::function<device_registers::Status(device_registers::IDeviceRegisters&)>&,
        const profiles::ConnectionCheck&) = 0;
};

Result<std::shared_ptr<ICameraDevice>> admit_device(std::unique_ptr<NativeDevice>,
    std::shared_ptr<const profiles::ICameraProfile>, std::shared_ptr<void> reservation = {});

} // namespace gige_mel::backend::pleora