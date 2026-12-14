#pragma once

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <string_view>

namespace deployment_fixture {

class File final {
public:
    File() {
        auto pattern = (std::filesystem::temp_directory_path() / "gige-mel-deployment-XXXXXX").string();
        if (!::mkdtemp(pattern.data())) throw std::runtime_error("mkdtemp failed");
        dir_ = std::move(pattern);
    }
    ~File() {
        std::error_code ignored;
        std::filesystem::remove_all(dir_, ignored);
    }
    File(const File&) = delete;
    File& operator=(const File&) = delete;

    std::string path() const { return dir_ + "/deployment.json"; }
    void replace(std::string_view text) const {
        const auto staging = path() + ".new";
        std::ofstream output(staging, std::ios::binary);
        output.write(text.data(), static_cast<std::streamsize>(text.size()));
        output.close();
        if (!output) throw std::runtime_error("writing deployment fixture failed");
        std::filesystem::rename(staging, path());
    }
private:
    std::string dir_;
};

inline std::string row(std::string_view instance = "camera-test-a", std::string_view backend = "synthetic",
                       std::string_view profile = "mono_free_running_v1", std::string_view device = "synthetic-0",
                       std::string_view extra = "") {
    // Fixture takes raw JSON string contents so callers can exercise escapes.
    return "{\"instance\":\"" + std::string(instance) + "\",\"backend\":\"" + std::string(backend) +
        "\",\"profile\":\"" + std::string(profile) + "\",\"device_id\":\"" + std::string(device) +
        "\"" + std::string(extra) + "}";
}

inline std::string document(std::string_view rows, std::string_view version = "1",
                            std::string_view schema = "gige-mel.deployment") {
    return "{\"schema\":\"" + std::string(schema) + "\",\"version\":" + std::string(version) +
        ",\"instances\":[" + std::string(rows) + "]}";
}

} // namespace deployment_fixture