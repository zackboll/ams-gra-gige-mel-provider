#include "deployment.hpp"
#include "provider_internal.hpp"

#include <nlohmann/json.hpp>

#include <array>
#include <cerrno>
#include <fcntl.h>
#include <set>
#include <sys/stat.h>
#include <unistd.h>

namespace gige_mel::selection {
namespace {
namespace b = backend;
using Json = nlohmann::json;

b::Result<std::string> read_snapshot(std::string_view path) {
    if (path.empty()) return b::Error{b::ErrorCode::not_found, "deployment configuration is not set"};
    if (path.front() != '/' || path.size() > 4095 || path.find('\0') != path.npos)
        return b::Error{b::ErrorCode::invalid_argument, "deployment configuration requires a bounded absolute path"};
    // Open once so atomic replacement cannot switch the file mid-read. Do not
    // wait for a FIFO writer; reject anything but a regular file on that fd.
    const struct File {
        int fd;
        ~File() { if (fd >= 0) ::close(fd); }
    } file{::open(std::string(path).c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK)};
    struct stat info{};
    if (file.fd < 0 || ::fstat(file.fd, &info) != 0 || !S_ISREG(info.st_mode))
        return b::Error{b::ErrorCode::io_error, "cannot open deployment configuration as a regular file"};
    std::string input(deployment_max_bytes + 1, '\0');
    std::size_t size = 0;
    while (size < input.size()) {
        const auto count = ::read(file.fd, input.data() + size, input.size() - size);
        if (count == 0) break;
        if (count < 0) {
            if (errno == EINTR) continue;
            return b::Error{b::ErrorCode::io_error, "cannot read deployment configuration"};
        }
        size += static_cast<std::size_t>(count);
    }
    if (size > deployment_max_bytes)
        return b::Error{b::ErrorCode::invalid_argument, "deployment configuration exceeds 65536 bytes"};
    input.resize(size);
    return input;
}

bool valid_id(std::string_view value) {
    return !value.empty() && value.size() <= deployment_max_id_bytes && value.find('\0') == value.npos;
}

// Throw to stop the parser, not to discard a member (which could silently
// admit an altered document). The byte and depth limits bound the DOM.
struct Invalid { const char* reason; };

std::string get_id(const Json& row, const char* key) {
    const auto& value = row.at(key);
    if (!value.is_string() || !valid_id(value.get_ref<const std::string&>()))
        throw Invalid{"instance, backend, profile and device_id must be nonempty NUL-free strings of at most 255 bytes"};
    return value.get<std::string>();
}

SessionSelection parse_row(const Json& row) {
    if (!row.is_object()) throw Invalid{"each instances entry must be an object"};
    SessionSelection request{get_id(row, "backend"), get_id(row, "device_id"), get_id(row, "profile"), {}};
    auto& settings = request.settings;
    settings.instance = get_id(row, "instance");
    settings.device_id = request.device_id;
    if (settings.instance == legacy_instance) throw Invalid{"deployment configuration uses the reserved synthetic instance"};
    for (auto it = row.begin(); it != row.end(); ++it) {
        const auto& key = it.key();
        if (key == "instance" || key == "backend" || key == "profile" || key == "device_id") continue;
        if (key == "maximum_registered_buffers") {
            // Do not narrow a floating, negative or oversized token.
            if (!it->is_number_unsigned() || it->get<std::uint64_t>() > 256)
                throw Invalid{"maximum_registered_buffers must be an integer in [1, 256]"};
            settings.maximum_registered_buffers = it->get<std::size_t>();
        } else if (key == "horizontal_radians_per_pixel" || key == "vertical_radians_per_pixel") {
            if (!it->is_number()) throw Invalid{"angular pitches must be finite positive JSON numbers"};
            auto& pitch = key == "horizontal_radians_per_pixel" ? settings.horizontal_radians_per_pixel
                                                               : settings.vertical_radians_per_pixel;
            pitch = it->get<double>();
        } else if (key == "timestamp_domain") {
            if (*it == "host_monotonic") settings.timestamp_domain = b::ClockDomain::host_monotonic;
            else if (*it == "device") settings.timestamp_domain = b::ClockDomain::device;
            else if (*it == "utc") settings.timestamp_domain = b::ClockDomain::utc;
            else throw Invalid{"timestamp_domain must be host_monotonic, device or utc"};
        } else {
            throw Invalid{"unknown deployment instance member"};
        }
    }
    if (!provider_detail::valid_provider_settings(settings))
        throw Invalid{"invalid provider settings (buffer limit or angular pitch out of range)"};
    return request;
}

b::Result<std::vector<SessionSelection>> parse_snapshot(const std::string& input) try {
    if (input.find('\0') != input.npos || input.starts_with("\xef\xbb\xbf"))
        throw Invalid{"deployment configuration contains a NUL byte or UTF-8 BOM"};
    std::array<std::set<std::string>, 3> members;
    const auto doc = Json::parse(input, [&](int depth, Json::parse_event_t event, Json& value) {
        using Event = Json::parse_event_t;
        if ((event == Event::object_start || event == Event::array_start) && depth >= 3)
            throw Invalid{"deployment configuration exceeds allowed nesting"};
        if (event == Event::object_start) members.at(static_cast<std::size_t>(depth)).clear();
        if (event == Event::key) {
            const auto& key = value.get_ref<const std::string&>();
            if (key.size() > deployment_max_id_bytes || key.find('\0') != key.npos)
                throw Invalid{"invalid deployment member name"};
            if (!members.at(static_cast<std::size_t>(depth - 1)).insert(key).second)
                throw Invalid{"duplicate decoded deployment member"};
        }
        return true;
    });
    if (!doc.is_object() || doc.size() != 3 || !doc.contains("schema") ||
        !doc.contains("version") || !doc.contains("instances"))
        throw Invalid{"expected exactly schema, version and instances at the deployment root"};
    const auto& rows = doc.at("instances");
    if (!doc.at("schema").is_string() || !doc.at("version").is_number_integer() ||
        !rows.is_array() || rows.empty() || rows.size() > deployment_max_instances)
        throw Invalid{"expected a string schema, integer version and 1 to 64 instances"};
    std::vector<SessionSelection> snapshot;
    snapshot.reserve(rows.size());
    std::set<std::string> names;
    for (const auto& row : rows) {
        auto request = parse_row(row);
        if (!names.insert(request.settings.instance).second) throw Invalid{"duplicate deployment instance name"};
        snapshot.push_back(std::move(request));
    }
    // Check the numeric type above, and compare in its original integer range.
    const auto& version = doc.at("version");
    const bool v1 = version.is_number_unsigned() ? version.get<std::uint64_t>() == 1
                                                 : version.get<std::int64_t>() == 1;
    if (doc.at("schema") != "gige-mel.deployment" || !v1)
        return b::Error{b::ErrorCode::unsupported, "unsupported deployment schema or version"};
    return snapshot;
} catch (const Invalid& error) {
    return b::Error{b::ErrorCode::invalid_argument, error.reason};
} catch (const Json::exception&) {
    return b::Error{b::ErrorCode::invalid_argument, "malformed JSON or missing required deployment member"};
}

} // namespace

b::Result<SelectedSession> resolve_deployment(const BackendCatalog& catalog, std::string_view path,
                                             std::string_view instance) {
    if (!valid_id(instance) || instance == legacy_instance)
        return b::Error{b::ErrorCode::invalid_argument, "invalid named deployment instance request"};
    auto input = read_snapshot(path);
    if (!input) return input.error();
    auto snapshot = parse_snapshot(input.value());
    if (!snapshot) return snapshot.error();
    for (auto& row : snapshot.value()) {
        if (row.settings.instance != instance) continue;
        auto selected = select_session(catalog, std::move(row));
        if (selected) return selected;
        // Catalog/native errors may contain caller-supplied IDs. Keep the
        // category but don't propagate arbitrary text to the factory log.
        const auto code = selected.error().code;
        switch (code) {
        case b::ErrorCode::not_found: return b::Error{code, "selected deployment backend is unavailable"};
        case b::ErrorCode::unsupported: return b::Error{code, "selected deployment profile is unknown or incompatible"};
        default: return b::Error{code, "could not construct the selected deployment session"};
        }
    }
    return b::Error{b::ErrorCode::not_found, "deployment instance is not configured"};
}

} // namespace gige_mel::selection