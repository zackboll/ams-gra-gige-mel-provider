#include "control.hpp"
#include "channel_core.hpp"
#include "channels.hpp"
#include "capabilities.hpp"
#include "software_identity.hpp"
#include "tasking.hpp"
#include "test_hooks.hpp"
#include <gige_mel/static_defect_list.hpp>
#include <irmel/library/stacked-image/StackedImageListener.h>
#include <algorithm>

namespace gige_mel {
namespace [[gnu::visibility("hidden")]] provider_detail {
namespace {

std::optional<ir::BadPixelList> admit_bad_pixel_list(const backend::ImageProductDescriptor& product,
                                                     const backend::StaticDefectList& source) {
    using State = backend::StaticDefectListState;
    const auto& c = product.configuration;
    if (source.product != product.id || source.configuration != c || source.representation != product.representation ||
        c.offset_x != 0 || c.offset_y != 0) return std::nullopt;
    if (source.state == State::known_empty && source.pixels.empty()) return ir::BadPixelList{};
    const auto count = source.pixels.size();
    // The pinned size counts bytes of the native vector elements, not a wire format.
    constexpr auto max = std::numeric_limits<std::uint32_t>::max();
    if (source.state != State::populated || count == 0 || count > backend::max_static_defect_pixels ||
        count > max / sizeof(ir::BadPixel)) return std::nullopt;
    std::vector<std::uint64_t> coordinates;
    coordinates.reserve(count);
    for (const auto& pixel : source.pixels) {
        if (pixel.row >= c.height || pixel.column >= c.width || pixel.reason != backend::StaticDefectReason::unknown)
            return std::nullopt;
        coordinates.push_back((static_cast<std::uint64_t>(pixel.row) << 32) | pixel.column);
    }
    std::ranges::sort(coordinates);
    if (std::ranges::adjacent_find(coordinates) != coordinates.end()) return std::nullopt;

    std::vector<ir::BadPixel> pixels;
    pixels.reserve(count);
    for (const auto& pixel : source.pixels) pixels.emplace_back(pixel.row, pixel.column, ir::BadPixelReason::Unknown);
    return ir::BadPixelList{static_cast<std::uint32_t>(count * sizeof(ir::BadPixel)),
                            static_cast<std::uint32_t>(count), pixels};
}

backend::Status validate_image_agreements(const backend::StreamTopology& topology,
    const std::vector<ImageRepresentationAgreement>& agreements) {
    const auto fail = [](std::string message, backend::ImageProductId id) {
        return backend::Error{backend::ErrorCode::unsupported,
                              std::move(message) + " for image product " + std::to_string(id.value)};
    };
    for (const auto& agreement : agreements) {
        const auto product = std::find_if(topology.products.begin(), topology.products.end(),
            [&](const auto& p) { return p.id == agreement.product; });
        if (product == topology.products.end() || product->representation != backend::float32 ||
            agreement.expected != product->representation)
            return fail("unknown or mismatched Float32 publication agreement", agreement.product);
    }
    for (const auto& product : topology.products) {
        if (product.representation != backend::float32) continue;
        const auto count = std::count_if(agreements.begin(), agreements.end(),
            [&](const auto& a) { return a.product == product.id; });
        if (count != 1) return fail(count == 0 ? "missing Float32 publication agreement" :
                                   "ambiguous Float32 publication agreement", product.id);
    }
    return {};
}

backend::Status validate_coordination(backend::ImageReceiverCoordination coordination,
                                      const backend::StreamTopology& topology,
                                      const backend::IPreparedAcquisitionRetirement* retirement) {
    using Policy = backend::ImageReceiverCoordination;
    if (coordination == Policy::IndependentReceivers) return {};
    if ((coordination != Policy::PreparedAllReceivers && coordination != Policy::PreparedWholeGroup) ||
        topology.streams.size() < 2)
        return backend::Error{backend::ErrorCode::unsupported,
            "Prepared Image coordination requires a known policy and a fixed multi-transport topology"};
    if (coordination == Policy::PreparedWholeGroup && !retirement)
        return backend::Error{backend::ErrorCode::unsupported, "Prepared whole-group coordination requires a retirement companion"};
    constexpr std::size_t max_receivers = 8;
    constexpr int max_products_per_receiver = 4;
    if (topology.streams.size() > max_receivers || topology.products.size() > max_receivers * max_products_per_receiver ||
        std::any_of(topology.streams.begin(), topology.streams.end(), [&](const auto& stream) {
            return std::count_if(topology.products.begin(), topology.products.end(),
                [&](const auto& product) { return product.source == stream.id; }) > max_products_per_receiver;
        }))
        return backend::Error{backend::ErrorCode::resource_exhausted, "Prepared Image topology exceeds receiver or product limits"};
    return {};
}

} // namespace

ControlImpl::ControlImpl(std::shared_ptr<Runtime> runtime) : runtime_(std::move(runtime)) {}

ControlImpl::~ControlImpl() {
    std::lock_guard operation(runtime_->operations);
    if (runtime_->prepared_images) {
        for (const auto& channel : channels_) channel->close_image_admission_locked();
        runtime_->begin_prepared_retirement_locked();
    }
    for (const auto& channel : channels_) channel->detach_locked();
    runtime_->finish_prepared_retirement_locked();
    retire_tasking(*runtime_);
    runtime_->control_owned = false;
}

void ControlImpl::standby_locked() {
    // Close every Image gate before a slow admitted listener delays Standby.
    for (const auto& channel : channels_) channel->close_image_admission_locked();
    runtime_->begin_prepared_retirement_locked();
    for (const auto& channel : channels_) {
        if (channel->type() == ir::ChannelType::IRSTImage || channel->type() == ir::ChannelType::StackedImage) {
            channel->stop_auxiliary_locked();
            channel->stop_locked();
        }
    }
    runtime_->finish_prepared_retirement_locked();
}

ir::Return ControlImpl::init(const std::string& aperture_config_id) {
    if (in_provider_callback()) return ir::Return::Fail;
    std::lock_guard operation(runtime_->operations);
    if (!aperture_config_id.empty() && aperture_config_id != "mono8-bootstrap") return ir::Return::NotSupported;
    try {
        if (!runtime_->initialized) {
            auto opened = runtime_->backend->open(runtime_->settings.device_id);
            if (!opened) { runtime_->report(opened.error().message); return ir::Return::Fail; }
            auto device = std::move(opened).value();
            if (!device) { runtime_->report("backend returned no camera device"); return ir::Return::Fail; }
            struct CloseOnFailure {
                std::shared_ptr<backend::ICameraDevice>& device;
                ~CloseOnFailure() { try { if (device) (void)device->close(); } catch (...) {} }
            } close_on_failure{device};
            auto discovered = device->stream_topology();
            if (!discovered) { runtime_->report(discovered.error().message); return ir::Return::Fail; }
            auto topology = std::move(discovered).value();
            auto coordination = backend::ImageReceiverCoordination::IndependentReceivers;
            if (const auto* source = dynamic_cast<const backend::IImageReceiverCoordination*>(device.get()))
                coordination = source->image_receiver_coordination();
            auto* retirement = dynamic_cast<backend::IPreparedAcquisitionRetirement*>(device.get());
            if (const auto valid = validate_coordination(coordination, topology, retirement); !valid) {
                runtime_->report(valid.error().message);
                return ir::Return::Fail;
            }
            if (const auto valid = backend::validate_stream_topology(topology); !valid) {
                runtime_->report(valid.error().message);
                return ir::Return::Fail;
            }
            const bool legacy = topology.streams.size() == 1 && topology.products.size() == 1 &&
                topology.streams.front().id == backend::StreamId{} &&
                topology.products.front().id == backend::ImageProductId{};
            const auto caps = device->capabilities();
            if (!std::all_of(topology.products.begin(), topology.products.end(), valid_product_layout) ||
                (legacy && (caps.representation != topology.products.front().representation ||
                    !valid_layout(topology.products.front().configuration, caps)))) {
                runtime_->report("backend topology does not satisfy the MEL Image representation or layout");
                return ir::Return::Fail;
            }
            if (const auto agreement = validate_image_agreements(topology, runtime_->image_agreements); !agreement) {
                runtime_->report(agreement.error().message);
                return ir::Return::Fail;
            }
            auto* timing_device = dynamic_cast<backend::IMultiImageTimingConfiguration*>(device.get());
            backend::ImageTimingSupport timing_support;
            std::shared_ptr<const backend::ImageTimingSnapshot> actual_timing;
            if (timing_device) {
                timing_support = timing_device->image_timing_support();
                if (const auto valid = backend::validate_image_timing_support(topology, timing_support); !valid) {
                    runtime_->report(valid.error().message);
                    return ir::Return::Fail;
                }
                auto actual = timing_device->read_image_timing();
                if (!actual) { runtime_->report(actual.error().message); return ir::Return::Fail; }
                if (const auto valid = backend::validate_image_timing(topology, timing_support, actual.value()); !valid) {
                    runtime_->report(valid.error().message);
                    return ir::Return::Fail;
                }
                actual_timing = std::make_shared<const backend::ImageTimingSnapshot>(std::move(actual).value());
            }
            Runtime::BadPixelLists bad_pixel_lists;
            if (legacy) {
                if (caps.known_empty_defect_map) bad_pixel_lists.emplace_back(topology.products.front().id, ir::BadPixelList{});
            } else if (!timing_device && topology.products.size() <= 32) {
                if (const auto* source = dynamic_cast<const backend::IStaticDefectListSource*>(device.get())) {
                    for (const auto& product : topology.products) {
                        if (auto list = admit_bad_pixel_list(product, source->static_defect_list(product.id)))
                            bad_pixel_lists.emplace_back(product.id, std::move(*list));
                    }
                }
            }
            std::vector<std::shared_ptr<ImageTransport>> receivers;
            if (coordination == backend::ImageReceiverCoordination::IndependentReceivers)
                receivers.resize(topology.streams.size());
            backend::LosSupport los;
            backend::StackSupport stacks;
            backend::TaskExecutionSupport tasks;
            if (auto* source = dynamic_cast<backend::ITaskExecutionSource*>(device.get())) {
                tasks = source->task_execution_support();
                if (!backend::valid_task_support(tasks)) tasks = {};
            }
            if (auto* source = dynamic_cast<backend::IStackedImageSource*>(device.get())) {
                stacks = source->stacked_image_support();
                if (!backend::valid_stack_support(stacks)) stacks = {};
            }
            if (legacy) {
                if (auto* source = dynamic_cast<backend::ILineOfSightSource*>(device.get()))
                    los = source->line_of_sight_support();
            }
            if (los.frame != backend::LosFrame::sensor_frd_intrinsic_zyx ||
                los.time_domain != backend::LosTimeDomain::source_relative ||
                los.epoch != backend::LosEpoch::declared_source_origin ||
                los.source_id.empty() || los.provenance.empty() || los.epoch_meaning.empty()) {
                los.euler = false;
                los.report = false;
            }
            {
                std::lock_guard lock(runtime_->state_mutex);
                if (legacy) runtime_->configuration = topology.products.front().configuration;
                runtime_->navigation_sink = dynamic_cast<backend::INavigationSink*>(device.get());
                runtime_->device = std::move(device);
                runtime_->topology = std::move(topology);
                runtime_->timing_device = timing_device;
                runtime_->timing_support = std::move(timing_support);
                runtime_->actual_timing = std::move(actual_timing);
                runtime_->image_receivers = std::move(receivers);
                runtime_->image_coordination = coordination;
                if (coordination == backend::ImageReceiverCoordination::PreparedWholeGroup)
                    runtime_->prepared_retirement = retirement;
                runtime_->legacy_image = legacy;
                runtime_->camera_capabilities = caps;
                runtime_->bad_pixel_lists = std::move(bad_pixel_lists);
                runtime_->los_support = std::move(los);
                runtime_->stack_support = std::move(stacks);
                runtime_->task_support = std::move(tasks);
                runtime_->configuration_valid = true;
                runtime_->initialized = true;
            }
        }
        if (capabilities_.empty()) {
            std::vector<ir::ChannelCapability> candidate;
            mel::UCI_ID c2_id, health_id;
            std::array<std::uint8_t, mel::UUID_SIZE> c2_uuid{};
            c2_uuid.back() = 2;
            c2_id.setUUID(c2_uuid);
            c2_id.setDescriptiveLabel(runtime_->settings.instance + "/c2");
            auto health_uuid = c2_uuid;
            health_uuid.back() = 3;
            health_id.setUUID(health_uuid);
            health_id.setDescriptiveLabel(runtime_->settings.instance + "/health");
            for (const auto& product : runtime_->topology.products) {
                candidate.push_back(capability(*runtime_, ir::ChannelType::IRSTImage,
                    image_identity(*runtime_, product.id), nullptr, &product));
                if (candidate.size() == 1) GIGE_MEL_DISCOVERY_SEAM(after_first_entry);
            }
            candidate.push_back(capability(*runtime_, ir::ChannelType::CommandAndControl, c2_id));
            candidate.push_back(capability(*runtime_, ir::ChannelType::HealthAndStatus, health_id));
            if (runtime_->task_support.virtual_stare) {
                auto uuid = health_uuid;
                uuid.back() = 5;
                candidate.push_back(capability(*runtime_, ir::ChannelType::Scheduling,
                    mel::UCI_ID(uuid, runtime_->settings.instance + "/scheduling")));
            }
            if (runtime_->stack_support.supported) {
                auto uuid = health_uuid;
                uuid.back() = 4;
                candidate.push_back(capability(*runtime_, ir::ChannelType::StackedImage,
                    mel::UCI_ID(uuid, runtime_->settings.instance + "/stacked-image")));
            }
            GIGE_MEL_DISCOVERY_SEAM(before_publication);
            capabilities_.swap(candidate);
        }
        return ir::Return::Success;
    } catch (const std::exception& error) {
        runtime_->report(error.what());
        return ir::Return::Fail;
    }
}

const std::vector<ir::ChannelCapability>& ControlImpl::getCapabilities() const { return capabilities_; }

mel::VersionInfo ControlImpl::getVersionInfo() const {
    // API version 4 / numeric library version 1 are unchanged local fields;
    // the text carries the provider software version.
    return mel::VersionInfo(4, 1, ProviderSoftware::name, std::string(ProviderSoftware::version_text) +
        " experimental scalar image-stream profile against pinned MEL 4.0; not full MEL conformance");
}

std::shared_ptr<ir::Channel> ControlImpl::attachChannel(const ir::Config& config) {
    if (in_provider_callback()) return {};
    std::lock_guard operation(runtime_->operations);
    if (!runtime_->initialized) return {};
    const auto type = config.getChannelType();
    if (type != ir::ChannelType::IRSTImage && type != ir::ChannelType::CommandAndControl &&
        type != ir::ChannelType::HealthAndStatus && type != ir::ChannelType::StackedImage &&
        type != ir::ChannelType::Scheduling) return {};
    const auto found = std::find_if(capabilities_.begin(), capabilities_.end(), [&](const auto& cap) {
        return cap.getChanID().getUUID() == config.getChanID().getUUID() && cap.getChannelTypes().front() == type &&
            ((type != ir::ChannelType::StackedImage && type != ir::ChannelType::Scheduling) || cap.getChanID() == config.getChanID());
    });
    if (found == capabilities_.end()) return {};
    if (std::any_of(channels_.begin(), channels_.end(), [&](const auto& channel) {
        return channel->type() == type && (type != ir::ChannelType::IRSTImage ||
            channel->channel_uuid() == config.getChanID().getUUID());
    })) return {};
    if (type == ir::ChannelType::IRSTImage && !config.getImgLstnr()) return {};
    if (type == ir::ChannelType::StackedImage &&
        !std::dynamic_pointer_cast<ir::StackedImageListener>(config.getImgLstnr())) return {};
    std::shared_ptr<ChannelCore> channel;
    if (type == ir::ChannelType::IRSTImage) {
        const auto product = std::find_if(runtime_->topology.products.begin(), runtime_->topology.products.end(),
            [&](const auto& p) { return image_identity(*runtime_, p.id).getUUID() == config.getChanID().getUUID(); });
        if (product == runtime_->topology.products.end()) return {};
        channel = make_image_channel(runtime_, config, *product);
    }
    else if (type == ir::ChannelType::StackedImage) channel = make_stacked_image_channel(runtime_, config);
    else if (type == ir::ChannelType::CommandAndControl) channel = make_c2_channel(runtime_, config);
    else if (type == ir::ChannelType::Scheduling) channel = make_scheduling_channel(runtime_, config);
    else channel = make_health_channel(runtime_, config);
    channels_.push_back(channel);
    if (type == ir::ChannelType::IRSTImage && runtime_->legacy_image) runtime_->legacy_image_channel = channel;
    return channel;
}

ir::Return ControlImpl::detachChannel(std::shared_ptr<ir::Channel> channel) {
    if (in_provider_callback()) return ir::Return::Fail;
    const auto control_pin = runtime_->control.load().lock();
    if (!control_pin) return ir::Return::Fail;
    std::lock_guard operation(runtime_->operations);
    const auto found = std::find(channels_.begin(), channels_.end(), channel);
    if (found == channels_.end()) return ir::Return::BadPointer;
    (*found)->detach_locked();
    if ((*found)->type() == ir::ChannelType::IRSTImage && runtime_->legacy_image) runtime_->legacy_image_channel.reset();
    channels_.erase(found);
    return ir::Return::Success;
}

} // namespace provider_detail
} // namespace gige_mel
