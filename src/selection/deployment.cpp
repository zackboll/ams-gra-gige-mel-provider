#include "deployment.hpp"
#include "provider_internal.hpp"

#include <nlohmann/json.hpp>

#include <array>
#include <cerrno>
#include <fcntl.h>
#include <limits>
#include <set>
#include <sys/stat.h>
#include <unistd.h>

namespace gige_mel::selection {
namespace {
namespace b = backend;
using Json = nlohmann::json;

bool valid_absolute_path(std::string_view path) {
    return path.starts_with('/') && path.size() <= deployment_max_path_bytes && path.find('\0') == path.npos;
}

b::Result<std::string> read_snapshot(std::string_view path) {
    if (path.empty()) return b::Error{b::ErrorCode::not_found, "deployment configuration is not set"};
    if (!valid_absolute_path(path))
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

// Version 3 image_agreements: an array of exactly-two-member objects. Only a
// nonnegative JSON integer token in the uint32_t range is a product ID; the
// parser types fractional, exponent-form and overflowing tokens as floats.
std::vector<ImageRepresentationAgreement> parse_agreements(const Json& value) {
    if (!value.is_array() || value.size() > deployment_max_image_agreements)
        throw Invalid{"image_agreements must be an array of at most 64 entries"};
    std::vector<ImageRepresentationAgreement> agreements;
    agreements.reserve(value.size());
    std::set<std::uint32_t> products;
    for (const auto& entry : value) {
        if (!entry.is_object() || entry.size() != 2 || !entry.contains("product_id") || !entry.contains("representation"))
            throw Invalid{"each image agreement requires exactly product_id and representation"};
        const auto& id = entry.at("product_id");
        if (!id.is_number_unsigned() || id.get<std::uint64_t>() > std::numeric_limits<std::uint32_t>::max())
            throw Invalid{"image agreement product_id must be an integer in [0, 4294967295]"};
        const auto& token = entry.at("representation");
        if (!token.is_string() || token.get_ref<const std::string&>() != float32_agreement_token)
            throw Invalid{"image agreement representation must be ieee754_binary32_le"};
        const auto product = static_cast<std::uint32_t>(id.get<std::uint64_t>());
        if (!products.insert(product).second) throw Invalid{"duplicate image agreement product_id"};
        agreements.push_back({b::ImageProductId{product}, b::float32});
    }
    return agreements;
}

DeploymentInstance parse_row(const Json& row, bool allow_module, bool allow_agreements) {
    if (!row.is_object()) throw Invalid{"each instances entry must be an object"};
    DeploymentInstance entry{{get_id(row, "backend"), get_id(row, "device_id"), get_id(row, "profile"), {}}, {}};
    auto& settings = entry.session.settings;
    settings.instance = get_id(row, "instance");
    settings.device_id = entry.session.device_id;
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
        } else if (allow_module && key == "profile_module") {
            if (!it->is_string() || !valid_absolute_path(it->get_ref<const std::string&>()))
                throw Invalid{"profile_module requires a NUL-free absolute path of at most 4095 bytes"};
            entry.profile_module = it->get<std::string>();
        } else if (allow_agreements && key == "image_agreements") {
            entry.session.image_agreements = parse_agreements(*it);
        } else {
            throw Invalid{"unknown deployment instance member"};
        }
    }
    if (!provider_detail::valid_provider_settings(settings))
        throw Invalid{"invalid provider settings (buffer limit or angular pitch out of range)"};
    return entry;
}

b::Result<DeploymentInstance> parse_snapshot(const std::string& input, std::string_view instance) try {
    if (input.find('\0') != input.npos || input.starts_with("\xef\xbb\xbf"))
        throw Invalid{"deployment configuration contains a NUL byte or UTF-8 BOM"};
    // Depths: root object 0, instances array 1, instance object 2. Version 3
    // adds exactly one shape below an instance member: an array at depth 3
    // whose entries are objects at depth 4. Nothing deeper is admitted.
    std::array<std::set<std::string>, 5> members;
    const auto doc = Json::parse(input, [&](int depth, Json::parse_event_t event, Json& value) {
        using Event = Json::parse_event_t;
        if ((event == Event::object_start && (depth == 3 || depth >= 5)) ||
            (event == Event::array_start && depth >= 4))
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
    // Compare in the original integer range; no narrowing of large versions.
    const auto& version = doc.at("version");
    const auto is_version = [&](int v) {
        return version.is_number_unsigned() ? version.get<std::uint64_t>() == static_cast<std::uint64_t>(v)
                                            : version.get<std::int64_t>() == v;
    };
    // Version 3 inherits version 2; versions 1 and 2 are unchanged.
    const bool v2 = is_version(2), v3 = is_version(3);
    std::optional<DeploymentInstance> selected;
    std::set<std::string> names;
    for (const auto& row : rows) {
        auto entry = parse_row(row, v2 || v3, v3);
        const auto& name = entry.session.settings.instance;
        if (!names.insert(name).second) throw Invalid{"duplicate deployment instance name"};
        if (name == instance) selected = std::move(entry);
    }
    if (doc.at("schema") != "gige-mel.deployment" || !(is_version(1) || v2 || v3))
        return b::Error{b::ErrorCode::unsupported, "unsupported deployment schema or version"};
    if (!selected) return b::Error{b::ErrorCode::not_found, "deployment instance is not configured"};
    return std::move(*selected);
} catch (const Invalid& error) {
    return b::Error{b::ErrorCode::invalid_argument, error.reason};
} catch (const Json::exception&) {
    return b::Error{b::ErrorCode::invalid_argument, "malformed JSON or missing required deployment member"};
}

} // namespace

b::Result<DeploymentInstance> read_deployment(std::string_view path, std::string_view instance) {
    if (!valid_id(instance) || instance == legacy_instance)
        return b::Error{b::ErrorCode::invalid_argument, "invalid named deployment instance request"};
    auto input = read_snapshot(path);
    if (!input) return input.error();
    return parse_snapshot(input.value(), instance);
}

b::Result<SelectedSession> select_deployment(const BackendCatalog& catalog, SessionSelection request) {
    auto selected = select_session(catalog, std::move(request));
    if (selected) return selected;
    // Catalog/native/module errors can contain arbitrary diagnostic text.
    const auto code = selected.error().code;
    switch (code) {
    case b::ErrorCode::not_found: return b::Error{code, "selected deployment backend is unavailable"};
    case b::ErrorCode::unsupported: return b::Error{code, "selected deployment profile is unknown or incompatible"};
    default: return b::Error{code, "could not construct the selected deployment session"};
    }
}

b::Result<SelectedSession> resolve_deployment(const BackendCatalog& catalog, std::string_view path,
                                             std::string_view instance) {
    auto entry = read_deployment(path, instance);
    if (!entry) return entry.error();
    if (entry.value().profile_module)
        return b::Error{b::ErrorCode::unsupported, "external deployment profiles require a native backend"};
    return select_deployment(catalog, std::move(entry).value().session);
}

} // namespace gige_mel::selection