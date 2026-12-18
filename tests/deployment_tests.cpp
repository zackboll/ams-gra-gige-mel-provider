#include "selection/session_manager.hpp"
#include "support/deployment_fixture.hpp"
#include <irmel/library/image/ImageChannel.h>
#include <irmel/library/irmel-types/ImageListener.h>

#include <algorithm>
#include <future>
#include <iostream>
#include <sys/stat.h>

namespace s = gige_mel::selection;
namespace b = gige_mel::backend;
namespace ir = ams::iface::irmel;
using namespace deployment_fixture;
#define CHECK(x) do { if (!(x)) throw std::runtime_error(#x); } while (false)

namespace {
struct Calls {
    unsigned created{}, destroyed{}, enumerated{}, opened{};
    std::string opened_id;
};

class RecordingBackend final : public b::ICameraBackend {
public:
    explicit RecordingBackend(Calls& calls) : calls_(calls) { ++calls_.created; }
    ~RecordingBackend() override { ++calls_.destroyed; }
    std::string_view id() const noexcept override { return "recording"; }
    b::Result<std::vector<b::DeviceInfo>> enumerate() override {
        ++calls_.enumerated;
        return std::vector<b::DeviceInfo>{};
    }
    b::Result<std::shared_ptr<b::ICameraDevice>> open(std::string_view id) override {
        ++calls_.opened;
        calls_.opened_id = id;
        return b::Error{b::ErrorCode::disconnected, "recorded open failure"};
    }
private:
    Calls& calls_;
};

void invalid_snapshots(const File& file, const s::BackendCatalog& catalog) {
    using E = b::ErrorCode;
    const auto reject = [&](std::string_view text, E code = E::invalid_argument) {
        file.replace(text);
        const auto result = s::resolve_deployment(catalog, file.path(), "camera-test-a");
        if (result || result.error().code != code)
            throw std::runtime_error("unexpected validation result for test input: " + std::string(text.substr(0, 200)));
        CHECK(result.error().message.size() < 160);
    };
    const auto good = document(row());
    reject("");
    reject(good.substr(0, good.size() - 1));
    reject(good + "{}");
    reject(good + "// comment");
    reject(good + std::string(1, '\0'));
    reject("\xef\xbb\xbf" + good);
    reject(std::string(s::deployment_max_bytes - good.size() + 1, ' ') + good);
    reject("[" + good + "]");
    reject("{\"\\u0076ersion\":1," + good.substr(1));
    reject("{\"extra\":true," + good.substr(1));
    reject(document(""));
    reject(document("null"));
    reject(document("{\"instance\":\"camera-test-a\"}"));
    reject(document(row() + "," + row("camera-test-\\u0061")));
    reject(document(row() + "," + row("syntheti\\u0063")));
    reject(document(row("camera-test-a", "synthetic", "mono_free_running_v1", "synthetic-0", ",\"devi\\u0063e_id\":\"x\"")));
    reject(document(row(), "4"), E::unsupported);
    reject(document(row(), "-1"), E::unsupported);
    reject(document(row(), "18446744073709551615"), E::unsupported);
    reject(document(row(), "1.0"));
    reject(document(row(), "1", "other"), E::unsupported);
    reject(document(row("", "synthetic")));
    reject(document(row("camera-test-a", "")));
    reject(document(row("camera-test-a", "synthetic", "")));
    reject(document(row("camera-test-a", "synthetic", "mono_free_running_v1", "dev\\u0000ice")));
    reject(document(row("camera-test-a", "synthetic", "mono_free_running_v1", "\xff")));
    reject(document(row(std::string(s::deployment_max_id_bytes + 1, 'x'))));
    for (const auto extra : {",\"maximum_registered_buffers\":0", ",\"maximum_registered_buffers\":257",
                             ",\"maximum_registered_buffers\":-1", ",\"maximum_registered_buffers\":1.0",
                             ",\"maximum_registered_buffers\":18446744073709551616",
                             ",\"horizontal_radians_per_pixel\":0", ",\"vertical_radians_per_pixel\":-1",
                             ",\"horizontal_radians_per_pixel\":\"1\"", ",\"vertical_radians_per_pixel\":1e999",
                             ",\"timestamp_domain\":\"unspecified\"", ",\"timestamp_domain\":\"utc\\u0000\"",
                             ",\"timestamp_domain\":null", ",\"width\":64", ",\"image_agreements\":[]",
                             ",\"profile_module\":\"/file.so\"", ",\"\\u0000\":0"}) {
        // Invalid non-selected rows must still block selection.
        reject(document(row() + "," + row("other", "synthetic", "mono_free_running_v1", "synthetic-0", extra)));
    }
    std::string rows = row();
    for (std::size_t i = 1; i < s::deployment_max_instances; ++i) rows += ',' + row("other-" + std::to_string(i));
    const auto bounded = document(rows);
    file.replace(std::string(s::deployment_max_bytes - bounded.size(), ' ') + bounded);
    CHECK(s::resolve_deployment(catalog, file.path(), "camera-test-a"));
    reject(document(rows + ',' + row("too-many")));
    reject(document(row("camera-test-a", "Synthetic")), E::not_found);
    reject(document(row("camera-test-a", "synthetic", "mono8-bootstrap")), E::unsupported);
    reject(document(row("camera-test-a ")), E::not_found);
    file.replace(document(row() + ',' + row(" " + std::string(s::deployment_max_id_bytes - 1, 'x'), "synthetic",
                          "mono_free_running_v1", " device ID ", ",\"timestamp_domain\":\"utc\"")));
    const auto exact = s::resolve_deployment(catalog, file.path(), " " + std::string(s::deployment_max_id_bytes - 1, 'x'));
    CHECK(exact && exact.value().device_id == " device ID " && exact.value().settings.timestamp_domain == b::ClockDomain::utc);
    CHECK(!s::resolve_deployment(catalog, file.path(), std::string{"camera-test-a\0", 14}));
}

void module_snapshots(const File& file, const s::BackendCatalog& catalog) {
    const auto native = [](std::string_view extra) {
        return row("module", "aravis", "cognex_cic_5000r_v1", " Exact Device ", extra);
    };
    const auto module = native(",\"profile_module\":\"/missing/module.so\"");
    file.replace(document(row() + ',' + module, "2"));
    CHECK(s::resolve_deployment(catalog, file.path(), "camera-test-a"));
    const auto selected = s::read_deployment(file.path(), "module");
    CHECK(selected && selected.value().profile_module == "/missing/module.so" &&
          selected.value().session.device_id == " Exact Device ");
    CHECK(!s::resolve_deployment(catalog, file.path(), "module"));
    const auto reject = [&](const std::string& text) {
        file.replace(text);
        CHECK(!s::read_deployment(file.path(), "camera-test-a"));
    };
    reject(document(row() + ',' + module));
    reject(document(row() + ',' + module, "2", "unknown"));
    reject(document(row() + ',' + module, "4"));
    reject(document(row() + ',' + row("syntheti\\u0063"), "2"));
    // Version 2 keeps rejecting agreements, including a structurally valid list.
    reject(document(row() + ',' + native(",\"image_agreements\":[{\"product_id\":1,"
                                         "\"representation\":\"ieee754_binary32_le\"}]"), "2"));
    reject(document(row("camera-test-a", "synthetic", "mono_free_running_v1", "synthetic-0",
                        ",\"image_agreements\":[{\"product_id\":1,\"representation\":\"ieee754_binary32_le\"}]")));
    for (const auto* extra : {",\"profile_module\":\"\"", ",\"profile_module\":\"relative.so\"",
                              ",\"profile_module\":\"/mod\\u0000ule.so\"", ",\"profile_module\":null",
                              ",\"profile_module\":\"/a\",\"profile_m\\u006fdule\":\"/b\"",
                              ",\"profile_module\":\"/a\",\"unknown\":0", ",\"image_agreements\":[]"})
        reject(document(row() + ',' + native(extra), "2"));
    const auto path = "/" + std::string(s::deployment_max_path_bytes - 1, 'x');
    file.replace(document(native(",\"profile_module\":\"" + path + "\""), "2"));
    CHECK(s::read_deployment(file.path(), "module").value().profile_module == path);
    reject(document(row() + ',' + native(",\"profile_module\":\"" + path + "x\""), "2"));
}

void recording_contract(const File& file, s::BackendCatalog& catalog) {
    Calls calls;
    CHECK(catalog.register_backend("recording", std::string(s::mono_free_running_v1),
                                  [&]() -> std::shared_ptr<b::ICameraBackend> { return std::make_shared<RecordingBackend>(calls); }));
    file.replace(document(row("camera-test-a", "recording") + ',' +
        row("other", "aravis", "module", "not-opened", ",\"profile_module\":\"relative\""), "2"));
    CHECK(!s::resolve_deployment(catalog, file.path(), "camera-test-a") && calls.created == 0);
    file.replace(document(row() + ',' + row("other", "recording"), "2"));
    CHECK(s::resolve_deployment(catalog, file.path(), "camera-test-a") && calls.created == 0);
    file.replace(document(row("camera-test-a", "recording", "mono_free_running_v1", " Exact Device ",
        ",\"maximum_registered_buffers\":256,\"horizontal_radians_per_pixel\":0.002,"
        "\"vertical_radians_per_pixel\":3e-3,\"timestamp_domain\":\"device\"") + ',' + row("other", "unavailable")));
    for (unsigned i = 1; i <= 2; ++i) {
        auto selected = s::resolve_deployment(catalog, file.path(), "camera-test-a");
        CHECK(selected);
        auto session = std::move(selected).value();
        CHECK(session.settings.maximum_registered_buffers == 256);
        CHECK(session.settings.horizontal_radians_per_pixel == 0.002 && session.settings.vertical_radians_per_pixel == 0.003);
        CHECK(session.settings.timestamp_domain == b::ClockDomain::device);
        auto manager = gige_mel::make_api_manager(std::move(session.settings), std::move(session.backend));
        auto control = ir::getControl("camera-test-a", manager);
        CHECK(control && control->getCapabilities().empty());
        CHECK(calls.created == i && calls.destroyed == i - 1 && calls.opened == i - 1 && calls.enumerated == 0);
        CHECK(control->init("wrong-aperture") == ir::Return::NotSupported && calls.opened == i - 1);
        CHECK(control->init("") == ir::Return::Fail);
        CHECK(control->getCapabilities().empty() && calls.opened == i && calls.enumerated == 0);
        CHECK(calls.opened_id == " Exact Device ");
    }
    CHECK(calls.destroyed == 2 && calls.opened == 2 && calls.enumerated == 0);
}

class ReleaseListener final : public ir::ImageListener {
public:
    void onImage(const ir::Channel&, const ir::FrameHeader&, std::shared_ptr<ir::Buffer> buffer) override {
        const auto result = buffer->release();
        if (!done_) { done_ = true; released.set_value(result); }
    }
    std::promise<ir::Return> released;
private:
    bool done_{}; // Only accessed by this Image worker.
};

void independent_statistics(const File& file) {
    using namespace std::chrono_literals;
    CHECK(::setenv(s::deployment_config_env, file.path().c_str(), 1) == 0);
    file.replace(document(row()));
    auto first = getAPI_Manager("camera-test-a");
    auto second = getAPI_Manager("camera-test-a");
    CHECK(first && second && first != second);
    std::vector<std::byte> storage;
    auto control = ir::getControl("camera-test-a", first);
    auto peer = ir::getControl("camera-test-a", second);
    CHECK(control && peer && control->init("") == ir::Return::Success && peer->init("") == ir::Return::Success);
    const auto& caps = control->getCapabilities();
    const auto image = std::find_if(caps.begin(), caps.end(), [](const auto& cap) {
        const auto& types = cap.getChannelTypes();
        return std::find(types.begin(), types.end(), ir::ChannelType::IRSTImage) != types.end();
    });
    CHECK(image != caps.end());
    auto listener = std::make_shared<ReleaseListener>();
    auto released = listener->released.get_future();
    ir::Config config;
    config.setChanID(image->getChanID());
    config.setChannelType(ir::ChannelType::IRSTImage);
    config.setPlatform(image->getPlatform());
    config.setSensorLocation(image->getSensorLocation());
    config.setImgLstnr(listener);
    auto channel = control->attachChannel(config);
    CHECK(channel);
    auto image_channel = std::dynamic_pointer_cast<ir::ImageChannel>(channel);
    CHECK(image_channel);
    auto slot = ir::getBuffer("camera-test-a", first);
    storage.resize(image->getBufferSize());
    CHECK(slot && slot->init(storage.data(), storage.size(), 0) == ir::Return::Success);
    CHECK(channel->registerBuffer(slot) == ir::Return::Success && channel->enable() == ir::Return::Success);
    CHECK(released.wait_for(3s) == std::future_status::ready && released.get() == ir::Return::Success);
    CHECK(channel->disable() == ir::Return::Success);
    CHECK(gige_mel::provider_statistics(first).delivered_frames >= 1);
    CHECK(gige_mel::provider_statistics(second).delivered_frames == 0);
    config.setImgLstnr(std::make_shared<ReleaseListener>());
    auto peer_image = peer->attachChannel(config);
    CHECK(peer_image);
    ir::CameraCommand command;
    command.setWidth(32);
    command.setHeight(48);
    command.setFrameRate(30);
    command.setIntegrationTime(1ms);
    command.setImageType(ir::ImageType::Staring);
    command.setNumberOfStages(0);
    command.setColumnOffset(0);
    command.setRowOffset(0);
    auto result = image_channel->send(command).get();
    CHECK(result && result.get() && result.get()->getCommandSuccess());
    CHECK(channel->getCapabilities().getWidth() == 32 && peer_image->getCapabilities().getWidth() == 64);
    CHECK(channel->unregisterBuffer(slot) == ir::Return::Success && control->detachChannel(channel) == ir::Return::Success);
    CHECK(peer->detachChannel(peer_image) == ir::Return::Success);
    CHECK(::unsetenv(s::deployment_config_env) == 0);
}

void no_float_agreement(const File& file) {
    s::BackendCatalog catalog;
    auto mixed = b::make_synthetic_mixed_image_backend();
    const std::string id{mixed->id()};
    CHECK(catalog.register_backend(id, std::string(s::mono_free_running_v1),
                                   [] { return b::make_synthetic_mixed_image_backend(); }));
    file.replace(document(row("camera-test-a", id, "mono_free_running_v1", "synthetic-mixed-0"), "2"));
    auto selected = s::resolve_deployment(catalog, file.path(), "camera-test-a");
    CHECK(selected);
    auto session = std::move(selected).value();
    auto manager = gige_mel::make_api_manager(std::move(session.settings), std::move(session.backend));
    auto control = ir::getControl("camera-test-a", manager);
    CHECK(control && control->init("") == ir::Return::Fail && control->getCapabilities().empty());
    CHECK(gige_mel::provider_statistics(manager).last_error.find("missing Float32 publication agreement") != std::string::npos);
}

#include "deployment_agreement_tests.inc"
} // namespace

int main() {
    try {
        File file;
        auto catalog = s::make_synthetic_catalog();
        CHECK(catalog);
        const auto unavailable = s::resolve_deployment(catalog.value(), file.path(), "camera-test-a");
        CHECK(!unavailable && unavailable.error().code == b::ErrorCode::io_error);
        CHECK(!s::resolve_deployment(catalog.value(), "relative.json", "camera-test-a"));
        CHECK(::mkfifo(file.path().c_str(), 0600) == 0);
        CHECK(!s::resolve_deployment(catalog.value(), file.path(), "camera-test-a"));
        invalid_snapshots(file, catalog.value());
        module_snapshots(file, catalog.value());
        recording_contract(file, catalog.value());
        independent_statistics(file);
        no_float_agreement(file);
        deployment_v3::valid_snapshots(file);
        deployment_v3::invalid_snapshots(file);
        deployment_v3::no_construction(file);
        deployment_v3::common_factory(file);
        deployment_v3::mixed_fixture(file);
        std::cout << "Deployment validation and no-I/O binding passed\n";
    } catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}