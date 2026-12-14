// A linked or dynamically loaded MEL consumer, using only installed headers.
#include <irmel/library/irmel-types/Buffer.h>
#include <irmel/library/irmel-types/Control.h>
#include <irmel/library/irmel-types/FrameHeader.h>
#include <irmel/library/irmel-types/ImageListener.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <vector>
#ifdef GIGE_MEL_DYNAMIC_CONSUMER
#include <dlfcn.h>
#include <filesystem>
#endif

namespace ir = ams::iface::irmel;
using namespace std::chrono_literals;

namespace {

void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

#ifdef GIGE_MEL_DYNAMIC_CONSUMER
class SharedLibrary {
public:
    explicit SharedLibrary(const std::filesystem::path& path) : path_(path) {
        require(path.is_absolute(), "Use an absolute provider library path");
        handle_ = ::dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
        if (!handle_) throw std::runtime_error(::dlerror());
    }
    ~SharedLibrary() { ::dlclose(handle_); }
    SharedLibrary(const SharedLibrary&) = delete;
    SharedLibrary& operator=(const SharedLibrary&) = delete;

    template<class Function> Function symbol(const char* name) const {
        ::dlerror();
        auto* address = ::dlsym(handle_, name);
        const auto* error = ::dlerror();
        require(!error && address, "Missing upstream MEL factory");
        Dl_info info{};
        require(::dladdr(address, &info) && info.dli_fname && std::filesystem::equivalent(path_, info.dli_fname),
                "Factory did not resolve to the requested provider");
        return reinterpret_cast<Function>(address);
    }
private:
    std::filesystem::path path_;
    void* handle_{};
};
#endif

class Listener final : public ir::ImageListener {
public:
    Listener(std::uint32_t width, std::uint32_t height, const std::vector<std::byte>& storage)
        : width_(width), height_(height), storage_(storage) {}

    void onImage(const ir::Channel&, const ir::FrameHeader& header,
                 std::shared_ptr<ir::Buffer> buffer) override {
        std::lock_guard lock(mutex_);
        try {
            if (!complete_) {
                require(buffer && header.getFormat() == ir::PixelFormat::Mono &&
                            header.getBitsPerPixel() == 8 && header.getNumBands() == 1 &&
                            header.getWidth() == width_ && header.getHeight() == height_,
                        "Unexpected frame layout");
                const auto bytes = std::uint64_t{width_} * height_;
                const auto* pixels = static_cast<const std::byte*>(buffer->getImageAddress());
                require(pixels && pixels == buffer->getBufferAddress() && buffer->getSize() > 0 &&
                            pixels == storage_.data() && buffer->getContext() == 17 &&
                            bytes <= storage_.size() && bytes <= static_cast<std::uint64_t>(buffer->getSize()),
                        "Invalid frame address or size");
                frame_id_ = header.getFrameID();
                image_.assign(pixels, pixels + static_cast<std::size_t>(bytes));
            }
            require(header.getIntegrationTime().count() > 0 && header.getSystemTime().count() > 0,
                    "Missing synthetic frame timing metadata");
        } catch (...) {
            failed_ = true;
        }
        // Even an unwanted extra frame or a failed copy must release its slot.
        try {
            if (!buffer || buffer->release() != ir::Return::Success) failed_ = true;
        } catch (...) {
            failed_ = true;
        }
        // Wait for two successful deliveries through the single registered
        // slot; the second demonstrates that release returned it to the pool.
        complete_ = ++deliveries_ >= 2 || failed_;
        ready_.notify_one();
    }

    void wait() {
        std::unique_lock lock(mutex_);
        require(ready_.wait_for(lock, 3s, [this] { return complete_; }), "No frame within three seconds");
    }

    // Called only after disable has joined the acquisition worker.
    void report() const {
        require(!failed_ && !image_.empty(), "Image validation, copy or release failed");
        std::cout << "Captured and released frame " << frame_id_ << ": " << width_ << 'x' << height_
                  << " Mono8, " << image_.size() << " bytes copied\n";
    }

private:
    const std::uint32_t width_, height_;
    const std::vector<std::byte>& storage_;
    std::mutex mutex_;
    std::condition_variable ready_;
    bool complete_{}, failed_{};
    unsigned deliveries_{};
    std::uint32_t frame_id_{};
    std::vector<std::byte> image_;
};

struct CaptureSession {
    // Reverse destruction order also keeps host storage valid on partial setup.
    std::vector<std::byte> storage;
    std::shared_ptr<API_Manager> manager;
    std::shared_ptr<ir::Control> control;
    std::shared_ptr<Listener> listener;
    std::shared_ptr<ir::Buffer> buffer;
    std::shared_ptr<ir::Channel> channel;
    bool registered{};

    void close() {
        if (!channel) return;
        require(channel->disable() == ir::Return::Success, "Could not disable Image channel");
        if (registered) {
            require(channel->unregisterBuffer(buffer) == ir::Return::Success, "Could not unregister buffer");
            registered = false;
        }
        require(control->detachChannel(channel) == ir::Return::Success, "Could not detach Image channel");
        channel.reset();
    }

    ~CaptureSession() {
        try { close(); } catch (...) {
            // Best effort on errors; Control destruction also stops/detaches
            // attached channels. Do not destroy host storage before that drain.
            try { if (channel) (void)control->detachChannel(channel); } catch (...) {}
        }
    }
};
} // namespace

int main(int argc, char** argv) {
#ifdef GIGE_MEL_DYNAMIC_CONSUMER
    if (argc != 4 || (std::string_view(argv[3]) != "capture-synthetic" &&
                      std::string_view(argv[3]) != "offline" && std::string_view(argv[3]) != "reject")) {
        std::cerr << "Usage: " << argv[0] << " /absolute/provider.so instance {capture-synthetic|offline|reject}\n";
        return 2;
    }
    const std::string instance = argv[2];
#else
    if (argc > 2) {
        std::cerr << "Usage: " << argv[0] << " [instance]\n";
        return 2;
    }
    const std::string instance = argc == 2 ? argv[1] : "synthetic";
#endif
    try {
#ifdef GIGE_MEL_DYNAMIC_CONSUMER
        // First declared, last destroyed: all sessions and deleters retire
        // before the library. The offline modes never call Control::init.
        const SharedLibrary library(argv[1]);
        const auto get_manager = library.symbol<decltype(&getAPI_Manager)>("getAPI_Manager");
        const auto get_control = library.symbol<decltype(&ir::getControl)>("getControl");
        const auto get_buffer = library.symbol<decltype(&ir::getBuffer)>("getBuffer");
        const std::string_view mode = argv[3];
        std::cout << "Resolved all factories in " << argv[1] << '\n';
#else
        const auto get_manager = &getAPI_Manager;
        const auto get_control = &ir::getControl;
        const auto get_buffer = &ir::getBuffer;
#endif
        CaptureSession session;
        session.manager = get_manager(instance);
#ifdef GIGE_MEL_DYNAMIC_CONSUMER
        if (mode == "reject") {
            require(!session.manager, "Unexpected manager for rejected instance");
            std::cout << "Rejected instance without fallback\n";
            return 0;
        }
#endif
        require(session.manager != nullptr, "Could not create the requested manager");
        session.control = get_control(instance, session.manager);
        require(session.control != nullptr, "Could not create Control");
        session.buffer = get_buffer(instance, session.manager);
        require(session.buffer != nullptr, "Could not create Buffer");
#ifdef GIGE_MEL_DYNAMIC_CONSUMER
        if (mode == "offline") {
            require(session.control->getCapabilities().empty(), "Pre-init capabilities must be empty");
            require(!get_control(instance + "-other", session.manager) &&
                    !get_buffer(instance + "-other", session.manager), "Wrong-name factory lookup succeeded");
            std::cout << "Selected manager, Control and Buffer without init or capabilities\n";
            return 0;
        }
#endif
        require(session.control->init("") == ir::Return::Success, "Control initialization failed");

        const auto& capabilities = session.control->getCapabilities();
        const auto image = std::find_if(capabilities.begin(), capabilities.end(), [](const auto& cap) {
            const auto& types = cap.getChannelTypes();
            return std::find(types.begin(), types.end(), ir::ChannelType::IRSTImage) != types.end();
        });
        require(image != capabilities.end(), "No advertised Image channel");

        session.listener = std::make_shared<Listener>(image->getWidth(), image->getHeight(), session.storage);
        ir::Config config;
        config.setChanID(image->getChanID());
        config.setChannelType(ir::ChannelType::IRSTImage);
        config.setPlatform(image->getPlatform());
        config.setSensorLocation(image->getSensorLocation());
        config.setImgLstnr(session.listener);
        session.channel = session.control->attachChannel(config);
        require(session.channel != nullptr, "Could not attach advertised Image channel");

        const auto layout = session.channel->getCapabilities();
        const auto bytes = std::uint64_t{layout.getWidth()} * layout.getHeight();
        require(layout.getFormat() == ir::PixelFormat::Mono && layout.getBitDepth() == 8 &&
                    layout.getNumberOfBands() == 1 && layout.getRowPitch() == layout.getWidth() &&
                    layout.getWidth() == image->getWidth() && layout.getHeight() == image->getHeight() &&
                    bytes > 0 && bytes <= layout.getBufferSize() && bytes == layout.getImageSize(),
                "Example requires tightly packed Mono8");

        session.storage.resize(layout.getBufferSize());
        require(session.buffer->init(session.storage.data(), session.storage.size(), 17) == ir::Return::Success,
                "Buffer initialization failed");
        require(session.channel->registerBuffer(session.buffer) == ir::Return::Success, "Buffer registration failed");
        session.registered = true;
        require(session.channel->enable() == ir::Return::Success, "Could not enable Image channel");
        session.listener->wait();
        session.close();
        session.listener->report();
    } catch (const std::exception& error) {
        std::cerr << argv[0] << ": " << error.what() << '\n';
        return 1;
    }
}