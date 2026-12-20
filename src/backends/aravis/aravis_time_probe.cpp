// Bounded native timestamp investigation (GIGE-MEL-010 and TIME-001A). Shared by
// the diagnostic `time-probe` command (production GigE backend) and the tests
// (private Fake backend): the SAME routine. It OBSERVES SDK timestamp facts
// and never qualifies them: every record states timestamp_qualified=false,
// and the production FrameDescriptor timestamp stays FrameTimestamp{}.
// No SDK include is needed here.
//
// GIGE-MEL-010-R1 (schema version 2):
//  - the diagnostic's own tick-frequency read is reported as exactly that: a
//    separate read before stream creation, never proof of the value the SDK
//    stream sampled during its own construction, so the stream's actual
//    GigE timestamp path is reported as "unverified";
//  - strings are exact well-formed UTF-8; malformed input is an error;
//  - the exclusive output and the native device/stream are RAII-owned, so
//    exceptions also clean up.
#include "profiles/native_frame_policy.hpp"
#include "aravis_selected_time_probe.hpp"

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <exception>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace gige_mel::backend::aravis {
namespace {

Error fail(ErrorCode code, std::string message) { return Error{code, std::move(message)}; }

std::string hex_byte(unsigned char byte) {
    char text[8];
    std::snprintf(text, sizeof text, "0x%02x", static_cast<unsigned>(byte));
    return text;
}

Error malformed(std::size_t offset, std::string_view bytes, const char* reason) {
    std::string seen;
    for (const char c : bytes) seen += (seen.empty() ? "" : " ") + hex_byte(static_cast<unsigned char>(c));
    return fail(ErrorCode::io_error, "not well-formed UTF-8 at byte " + std::to_string(offset) + " (" + seen + "): " + reason);
}

std::string_view interface_name(NativeInterface native_interface) {
    switch (native_interface) {
    case NativeInterface::gige_vision: return "gige_vision";
    case NativeInterface::fake: return "fake";
    case NativeInterface::other: break;
    }
    return "other";
}

using Members = std::vector<std::pair<std::string_view, std::string_view>>;

// One JSON object built from already-encoded members. The first string that
// cannot be encoded exactly is remembered with its field name; done() then
// returns that error instead of a line.
class Line {
public:
    explicit Line(std::string_view record) : record_(record) { str("record", record); }
    Line() = default; // nested object with fixed member keys
    Line& raw(std::string_view key, std::string_view encoded) {
        if (error_) return *this;
        auto name = time_probe_json_string(key);
        if (!name) return note(key, name.error());
        text_ += (text_.empty() ? "{" : ",") + name.value() + ":" + std::string(encoded);
        return *this;
    }
    Line& str(std::string_view key, std::string_view value) {
        if (error_) return *this;
        auto encoded = time_probe_json_string(value);
        if (!encoded) return note(key, encoded.error());
        return raw(key, encoded.value());
    }
    Line& u64(std::string_view key, std::uint64_t value) { return raw(key, std::to_string(value)); }
    Line& optional_u64(std::string_view key, std::optional<std::uint64_t> value) {
        return value ? u64(key, *value) : null(key);
    }
    Line& boolean(std::string_view key, bool value) { return raw(key, value ? "true" : "false"); }
    Line& null(std::string_view key) { return raw(key, "null"); }
    // Object of string members; member values are named "key.member".
    template <class Pairs> Line& strings(std::string_view key, const Pairs& members) {
        if (error_) return *this;
        std::string out = "{";
        for (const auto& [name, value] : members) {
            auto encoded_name = time_probe_json_string(name);
            if (!encoded_name) return note(std::string(key) + "." + std::string(name), encoded_name.error());
            auto encoded_value = time_probe_json_string(value);
            if (!encoded_value) return note(std::string(key) + "." + std::string(name), encoded_value.error());
            out += (out.size() > 1 ? "," : "") + encoded_name.value() + ":" + encoded_value.value();
        }
        return raw(key, out + "}");
    }
    Result<std::string> done() const {
        if (error_) return *error_;
        return text_ + "}\n";
    }
    // Only for nested objects whose members were all encoded without str().
    std::string numeric_object() const { return text_ + "}"; }

private:
    Line& note(std::string_view key, const Error& error) {
        error_ = fail(error.code, "time-probe report field '" + std::string(record_) + "." + std::string(key) + "' is " +
                                      error.message + "; the value is never substituted and no report is written");
        return *this;
    }
    std::string_view record_;
    std::string text_;
    std::optional<Error> error_;
};

std::string configuration_object(const CameraConfiguration& c) {
    return "{\"width\":" + std::to_string(c.width) + ",\"height\":" + std::to_string(c.height) +
           ",\"offset_x\":" + std::to_string(c.offset_x) + ",\"offset_y\":" + std::to_string(c.offset_y) +
           ",\"frame_rate_hz\":" + std::to_string(c.frame_rate_hz) +
           ",\"exposure_ns\":" + std::to_string(c.exposure.count()) + "}";
}

std::string representation_object(const PixelRepresentation& p) {
    return Line{}.u64("pfnc", profiles::native_pfnc(p)).u64("storage_bits", p.sample.storage_bits)
        .optional_u64("significant_bits", p.sample.significant_bits).u64("components_per_pixel", p.components_per_pixel)
        .u64("encoding", static_cast<unsigned>(p.sample.encoding)).u64("byte_order", static_cast<unsigned>(p.sample.byte_order))
        .u64("alignment", static_cast<unsigned>(p.sample.alignment)).u64("layout", static_cast<unsigned>(p.layout)).numeric_object();
}

// ---- Timestamp provenance, from the pinned SDK source only (never inferred
// from the observed values, their intervals or magnitudes, and never from the
// diagnostic's separate tick-frequency read).

constexpr std::string_view unverified_path = "unverified";

std::string_view actual_stream_timestamp_path(NativeInterface native_interface) {
    return native_interface == NativeInterface::fake ? "pinned_fake_fill_host_wall_clock" : unverified_path;
}

std::string_view actual_stream_timestamp_path_basis(NativeInterface native_interface) {
    switch (native_interface) {
    case NativeInterface::fake:
        return "pinned SDK source: the in-process Fake stream fills every buffer with arv_fake_camera_fill_buffer() "
               "(src/arvfakestream.c:93; src/arvfakecamera.c:786-787); no GigE stream is constructed";
    case NativeInterface::gige_vision:
        return "not established by this diagnostic: the SDK stream chose its branch from its own tick-frequency "
               "read during stream construction, which this diagnostic cannot observe; neither "
               "diagnostic_tick_frequency_hz nor observed timestamp values, intervals or magnitudes identify it";
    case NativeInterface::other: break;
    }
    return "unknown native device type";
}

std::string_view buffer_timestamp_source(NativeInterface native_interface) {
    switch (native_interface) {
    case NativeInterface::fake: return "pinned SDK Fake fill: g_get_real_time() * 1000 (src/arvfakecamera.c:786)";
    case NativeInterface::gige_vision:
        return "conditional on the tick frequency the SDK stream read during its own construction (see "
               "sdk_stream_timestamp_paths); which branch this stream took is unverified";
    case NativeInterface::other: break;
    }
    return "unknown native device type";
}

const Members& gige_stream_timestamp_paths() {
    static const Members paths{
        {"stream_construction_frequency_source",
         "read once by the SDK itself while constructing the stream: arv_gv_device_get_timestamp_tick_frequency("
         "gv_device, NULL) (src/arvgvstream.c:1613, stored at :1640); a read error is ignored and yields 0"},
        {"stream_construction_frequency_nonzero",
         "GVSP leader ticks converted to nanoseconds by arv_gvsp_timestamp_to_ns() (src/arvgvstream.c:480-482); "
         "unchecked arithmetic; a conversion proves no integration start, epoch, UTC, PTP, continuity or accuracy"},
        {"stream_construction_frequency_zero",
         "the SDK substitutes its host reception wall-clock time g_get_real_time() * 1000 (src/arvgvstream.c:484); "
         "not camera time"},
    };
    return paths;
}

std::string_view diagnostic_tick_frequency_read(NativeInterface native_interface) {
    switch (native_interface) {
    case NativeInterface::gige_vision:
        return "separate read by this diagnostic through arv_gv_device_get_timestamp_tick_frequency() (GVBS "
               "0x093C/0x0940) before stream creation; NOT the value the SDK stream sampled during its own "
               "construction, which may differ or fail; not proof of the stream's timestamp path";
    case NativeInterface::fake: return "not read: the in-process Fake device is not an ArvGvDevice";
    case NativeInterface::other: break;
    }
    return "not read: no supported accessor for this device type";
}

std::string_view system_timestamp_source(NativeInterface native_interface) {
    switch (native_interface) {
    case NativeInterface::gige_vision:
        return "host g_get_real_time() * 1000 when the SDK processes the GVSP leader (src/arvgvstream.c:458)";
    case NativeInterface::fake: return "same value as the buffer timestamp (src/arvfakecamera.c:787)";
    case NativeInterface::other: break;
    }
    return "unknown native device type";
}

// ---- Exception-safe ownership.

// Owns ONLY a pathname this call created with fopen("wx"). Until commit()
// has written, flushed and closed it successfully, destruction (ordinary
// return or exception unwinding) closes the descriptor once and removes the
// path. A pre-existing file is never owned, so never removed. Never throws.
class ExclusiveOutput {
public:
    explicit ExclusiveOutput(const std::string& path) noexcept
        : path_(path), file_(std::fopen(path.c_str(), "wx")), error_number_(file_ ? 0 : errno), owned_(file_ != nullptr) {}
    ~ExclusiveOutput() { discard(); }
    ExclusiveOutput(const ExclusiveOutput&) = delete;
    ExclusiveOutput& operator=(const ExclusiveOutput&) = delete;

    [[nodiscard]] bool owned() const noexcept { return owned_; }
    [[nodiscard]] int error_number() const noexcept { return error_number_; }
    void write(std::string_view bytes) noexcept {
        written_ = written_ && file_ && std::fwrite(bytes.data(), 1, bytes.size(), file_) == bytes.size();
    }
    // Flush and close exactly once; only a complete success retains the file.
    [[nodiscard]] bool commit() noexcept {
        if (!file_) return false;
        const bool flushed = std::fflush(file_) == 0;
        const bool closed = std::fclose(std::exchange(file_, nullptr)) == 0;
        committed_ = written_ && flushed && closed;
        return committed_;
    }

private:
    void discard() noexcept {
        if (file_) (void)std::fclose(std::exchange(file_, nullptr));
        if (owned_ && !committed_) (void)std::remove(path_.c_str());
        owned_ = false;
    }
    const std::string& path_; // the caller's argument; outlives this guard
    std::FILE* file_;
    int error_number_;
    bool owned_;
    bool written_{true};
    bool committed_{false};
};

// Owns an opened logical device and, once created, its stream. finish()
// runs the established cleanup exactly once: stop() (noexcept; retires the
// native stream and pool through the adapter's contract) and destruction of
// the stream wrapper, then close() of the device. A close failure (e.g. a
// failed AcquisitionStop) is reported in cleanup_error, never replacing an
// earlier one. Never throws; the destructor is the backstop.
class NativeSession {
public:
    explicit NativeSession(std::shared_ptr<ICameraDevice> device) noexcept : device_(std::move(device)) {}
    ~NativeSession() {
        std::optional<Error> unreported; // only reached if a handler itself failed
        finish(unreported);
    }
    NativeSession(const NativeSession&) = delete;
    NativeSession& operator=(const NativeSession&) = delete;

    [[nodiscard]] ICameraDevice& device() const noexcept { return *device_; }
    void adopt(std::unique_ptr<IFrameStream> stream) noexcept { stream_ = std::move(stream); }
    [[nodiscard]] IFrameStream& stream() const noexcept { return *stream_; }

    void finish(std::optional<Error>& cleanup_error) noexcept {
        if (stream_) {
            stream_->stop();
            stream_.reset();
        }
        if (!device_) return;
        try {
            const auto owned = std::move(device_); // never closed twice by this owner
            if (auto closed = owned->close(); !closed && !cleanup_error) cleanup_error = closed.error();
        } catch (const std::exception& error) {
            note(cleanup_error, error.what());
        } catch (...) {
            note(cleanup_error, "unknown exception");
        }
    }

private:
    static void note(std::optional<Error>& cleanup_error, const char* what) noexcept {
        try {
            if (!cleanup_error) cleanup_error = fail(ErrorCode::io_error, std::string("device close threw: ") + what);
        } catch (...) {
            // Out of memory while describing it; the device was still released.
        }
    }
    std::shared_ptr<ICameraDevice> device_;
    std::unique_ptr<IFrameStream> stream_;
};

// Exception path: native cleanup first (the primary error and any cleanup
// error are kept separately), then the output guard removes the file.
void abandon(TimeProbeOutcome& outcome, std::optional<NativeSession>& session, const char* what) noexcept {
    const bool opened = session.has_value();
    if (session) session->finish(outcome.cleanup_error);
    try {
        if (!outcome.error)
            outcome.error = fail(ErrorCode::io_error, std::string("time probe failed: ") + what +
                                                          (opened ? "; the device was stopped and closed" : "") +
                                                          "; the output was removed");
    } catch (...) {
        // Out of memory while describing it; resources and output still released.
    }
}

TimeProbeOutcome probe(ICameraBackend& backend, std::string_view device_id, std::uint32_t frames,
                       const std::string& output_path, std::chrono::milliseconds deadline,
                       const TimeProbeTestFaults* faults) {
    TimeProbeOutcome outcome;
    // Strict argument validation, then exclusive output creation, all before
    // any device I/O.
    if (device_id.empty()) { outcome.error = fail(ErrorCode::invalid_argument, "DEVICE_ID must not be empty"); return outcome; }
    if (auto id = time_probe_json_string(device_id); !id) {
        outcome.error = fail(ErrorCode::invalid_argument,
                             "DEVICE_ID is recorded exactly, so it must be well-formed UTF-8; it is " + id.error().message);
        return outcome;
    }
    if (frames < 1 || frames > time_probe_max_frames) {
        outcome.error = fail(ErrorCode::invalid_argument, "COUNT must be in [1, " + std::to_string(time_probe_max_frames) + "]");
        return outcome;
    }
    if (deadline <= std::chrono::milliseconds::zero() || deadline > time_probe_max_deadline) {
        outcome.error = fail(ErrorCode::invalid_argument, "the receive deadline must be in (0, " +
                                                              std::to_string(time_probe_max_deadline.count()) + "] ms");
        return outcome;
    }
    if (output_path.empty()) { outcome.error = fail(ErrorCode::invalid_argument, "OUTPUT path must not be empty"); return outcome; }
    ExclusiveOutput output(output_path); // exclusive: never overwrite
    if (!output.owned()) {
        outcome.error = fail(ErrorCode::io_error, "cannot create output '" + output_path + "' exclusively: " +
                                                      std::strerror(output.error_number()) + "; no device I/O was performed");
        return outcome;
    }
    // From here the guard removes this call's output on every path that does
    // not commit it - ordinary returns and exceptions alike.
    const auto checkpoint = [faults](std::string_view stage) {
        if (faults && faults->checkpoint) faults->checkpoint(stage);
    };
    std::optional<NativeSession> session; // declared outside the try: the handlers finish it
    try {
        auto opened = backend.open(device_id);
        if (!opened) { outcome.error = opened.error(); return outcome; }
        session.emplace(std::move(opened).value());
        checkpoint("opened");

        TimeProbeReport report;
        report.device_id = std::string(device_id);
        report.compiled_sdk_version = compiled_version();
        report.runtime_sdk_version = runtime_version();
        const auto acquire = [&]() -> Status {
            auto& device = session->device();
            auto configuration = device.configuration();
            if (!configuration) return configuration.error();
            report.configuration = configuration.value();
            auto context = read_timing_context(device);
            if (!context) return context.error();
            report.context = std::move(context).value();
            auto created = device.create_stream();
            if (!created) return created.error();
            session->adopt(std::move(created).value()); // owned before start
            auto& stream = session->stream();
            if (auto started = stream.start(1); !started) return started.error();
            checkpoint("started");
            const auto end = std::chrono::steady_clock::now() + deadline; // ONE overall deadline
            while (report.frames.size() < frames) {
                const auto now = std::chrono::steady_clock::now();
                const auto remaining = now >= end ? std::chrono::milliseconds::zero()
                                                  : std::chrono::ceil<std::chrono::milliseconds>(end - now);
                auto received = receive_with_native_timestamps(stream, remaining);
                if (!received)
                    return fail(received.error().code, received.error().message + " (after " +
                                                           std::to_string(report.frames.size()) + " of " +
                                                           std::to_string(frames) + " frames)");
                const auto& observed = received.value();
                report.frames.push_back({observed.native, observed.frame.descriptor().timestamp.valid});
                // `received` (the lease and its SDK buffer) is released here.
            }
            report.statistics = stream.statistics();
            return {};
        };
        if (auto acquired = acquire(); !acquired) outcome.error = acquired.error();
        session->finish(outcome.cleanup_error); // stop, retire, close - before any output
        if (outcome.error || outcome.cleanup_error) return outcome;

        checkpoint("render");
        auto lines = render_time_probe_report(report, deadline, frames);
        if (!lines) {
            outcome.error = fail(lines.error().code, lines.error().message + "; the output was removed");
            return outcome;
        }
        for (const auto& line : lines.value()) {
            if (line.size() > time_probe_max_line_bytes) {
                outcome.error = fail(ErrorCode::io_error, "a report line exceeds " + std::to_string(time_probe_max_line_bytes) +
                                                              " bytes; the output was removed");
                return outcome;
            }
        }
        std::size_t bytes = 0;
        for (std::size_t i = 0; i < lines.value().size(); ++i) {
            output.write(lines.value()[i]);
            bytes += lines.value()[i].size();
            if (i == 0) checkpoint("written"); // the header line is in the file; the rest is not
        }
        if (!output.commit()) {
            outcome.error = fail(ErrorCode::io_error, "writing output '" + output_path + "' failed; the partial file was removed");
            return outcome;
        }
        report.output_bytes = bytes;
        report.output_lines = lines.value().size();
        outcome.report = std::move(report);
    } catch (const std::exception& error) {
        abandon(outcome, session, error.what());
    } catch (...) {
        abandon(outcome, session, "unknown exception");
    }
    return outcome;
}

// Use the camera-wide close coordinator directly. Calling stop() on the last
// wrapper first could cause close() to retry an uncertain AcquisitionStop.
struct SelectedSession {
    std::shared_ptr<ICameraDevice> device;
    std::vector<std::unique_ptr<IFrameStream>> receivers;
    ~SelectedSession() { std::optional<Error> ignored; finish(ignored); }
    void finish(std::optional<Error>& cleanup_error) noexcept {
        if (!device) return;
        for (const auto& receiver : receivers) if (receiver) receiver->request_stop();
        const auto owned = std::move(device);
        try {
            auto closed = detail::close_timing_session(*owned);
            if (!closed) {
                // Set a no-allocation failure sentinel before copying diagnostics.
                cleanup_error.emplace(Error{closed.error().code, {}});
                cleanup_error->message = closed.error().message;
            }
        } catch (...) {
            if (!cleanup_error) cleanup_error.emplace(Error{ErrorCode::io_error, {}});
            try { throw; }
            catch (const std::exception& e) {
                try { cleanup_error->message = std::string("selected device cleanup threw: ") + e.what(); } catch (...) {}
            } catch (...) {}
        }
        receivers.clear();
    }
};

constexpr auto selected_poll_slice = std::chrono::milliseconds{5};

struct ProductObservations {
    ImageProductDescriptor declaration;
    std::size_t count{};
};

struct ReceiverObservations {
    StreamId source;
    std::vector<ProductObservations> products; // bounded by the selected topology
    std::optional<NativePayloadTimestampObservation> current;
    std::size_t payload_count{}, missing_buffer{}, missing_system{};
    std::size_t siblings{};
    std::size_t product_mask{};
    StreamStatistics statistics;

    bool complete(std::size_t requested) const noexcept {
        return payload_count == requested && siblings == products.size();
    }
};

Status collect(const SelectedTimeProbeRequest& request, SelectedSession& session,
               std::vector<ReceiverObservations>& receivers, std::vector<NativeTimestampObservation>& observations) {
    using Clock = std::chrono::steady_clock;
    const auto end = Clock::now() + request.receive_deadline;
    std::size_t remaining = receivers.size();
    while (remaining && Clock::now() < end) {
        for (std::size_t i = 0; i < receivers.size(); ++i) {
            auto& receiver = receivers[i];
            if (receiver.complete(request.payloads_per_transport)) continue;
            const auto now = Clock::now();
            if (now >= end) break;
            const auto slice = std::min(selected_poll_slice, std::chrono::ceil<std::chrono::milliseconds>(end - now));
            auto received = receive_with_native_timestamps(*session.receivers[i], slice);
            if (!received) {
                if (received.error().code == ErrorCode::timeout) continue;
                return fail(received.error().code, "Transport " + std::to_string(receiver.source.value) +
                    ": " + received.error().message);
            }
            if (Clock::now() >= end) break; // a late return is not counted
            const auto& [lease, observation] = received.value();
            const auto& payload = observation.payload;
            const auto& d = lease.descriptor();
            const auto product = std::ranges::find_if(receiver.products, [&](const auto& p) {
                return p.declaration.id == observation.product;
            });
            if (payload.source != receiver.source || d.source != receiver.source ||
                !payload.stream_generation || payload.stream_generation != d.stream_generation ||
                payload.native_frame_id != d.native_frame_id || !payload.occurrence || d.timestamp.valid ||
                observation.configuration_generation != request.configuration_generation ||
                d.configuration_generation != observation.configuration_generation || d.product != observation.product ||
                product == receiver.products.end() || observation.configuration != product->declaration.configuration ||
                observation.representation != product->declaration.representation ||
                (product->declaration.row_stride_bytes && observation.source_row_stride != *product->declaration.row_stride_bytes))
                return fail(ErrorCode::io_error, "Timing observation did not match the selected source, generation or product");
            if (!receiver.current || receiver.current->occurrence != payload.occurrence) {
                if ((receiver.current && (receiver.siblings != receiver.products.size() ||
                     payload.stream_generation != receiver.current->stream_generation ||
                     payload.occurrence <= receiver.current->occurrence)) ||
                    receiver.payload_count >= request.payloads_per_transport)
                    return fail(ErrorCode::io_error, "Unexpected payload boundary or missing declared sibling observations");
                receiver.current = payload;
                ++receiver.payload_count;
                receiver.missing_buffer += !payload.sdk_buffer_timestamp_ns;
                receiver.missing_system += !payload.sdk_system_timestamp_ns;
                receiver.siblings = receiver.product_mask = 0;
            } else if (*receiver.current != payload) {
                return fail(ErrorCode::io_error, "Sibling payload observations differ");
            }
            const auto bit = std::size_t{1} << (product - receiver.products.begin());
            if (receiver.product_mask & bit || observations.size() == selected_probe_max_components)
                return fail(ErrorCode::io_error, "Duplicate product observation or component limit reached");
            receiver.product_mask |= bit;
            ++receiver.siblings;
            ++product->count;
            observations.push_back(observation); // never retain lease or bytes in the report
            if (receiver.complete(request.payloads_per_transport)) --remaining;
        }
    }
    if (remaining) {
        std::string message = "Overall receive deadline expired; missing observations:";
        for (const auto& r : receivers) {
            const auto missing = request.payloads_per_transport - r.payload_count;
            if (missing) message += " transport " + std::to_string(r.source.value) + " payloads=" + std::to_string(missing) + ";";
            for (const auto& p : r.products) if (p.count != request.payloads_per_transport)
                message += " product " + std::to_string(p.declaration.id.value) + " images=" +
                           std::to_string(request.payloads_per_transport - p.count) + ";";
        }
        return fail(ErrorCode::timeout, std::move(message));
    }
    for (std::size_t i = 0; i < receivers.size(); ++i) receivers[i].statistics = session.receivers[i]->statistics();
    return {};
}

void append_json(std::string& array, std::string_view encoded) {
    if (array.size() > 1) array += ',';
    array += encoded;
}

Line& parent_key(Line& line, const NativePayloadTimestampObservation& p) {
    return line.u64("transport_id", p.source.value).u64("receiver_generation", p.stream_generation)
        .u64("payload_occurrence", p.occurrence);
}

Status write_selected(ExclusiveOutput& output, const SelectedTimeProbeRequest& request,
                      const SelectedTimingContext& context, const std::vector<ReceiverObservations>& receivers,
                      const std::vector<NativeTimestampObservation>& observations, std::size_t& bytes,
                      const TimeProbeTestFaults* faults) {
    const auto write = [&](const Line& line) -> Status {
        auto text = line.done();
        if (!text) return text.error();
        const auto len = text.value().size();
        if (len > time_probe_max_line_bytes || len > selected_probe_max_report_bytes - bytes)
            return fail(ErrorCode::resource_exhausted, "Selected timing report exceeds a line or report byte limit");
        output.write(text.value());
        bytes += len;
        return {};
    };
    const auto& timing = context.timing;
    std::string selected = "[", unavailable = "[";
    for (const auto& r : receivers) append_json(selected, std::to_string(r.source.value));
    for (auto field : context.unavailable_identity_fields) {
        auto encoded = time_probe_json_string(field);
        if (!encoded) return encoded.error();
        append_json(unavailable, encoded.value());
    }
    Line header("session");
    header.str("schema", "gige-mel.aravis-selected-timing").u64("schema_version", 1)
        .str("provider_version", GIGE_MEL_ARAVIS_PROVIDER_VERSION)
        .str("backend", backend_id).str("device_id", request.device_id).str("profile_id", context.profile_id)
        .str("compiled_sdk_version", compiled_version()).str("runtime_sdk_version", runtime_version())
        .str("interface", interface_name(timing.native_interface)).str("native_device_type", timing.native_device_type)
        .strings("identity", timing.identity).raw("unavailable_identity_fields", unavailable + "]")
        .optional_u64("diagnostic_tick_frequency_hz", timing.tick_frequency_hz)
        .str("diagnostic_tick_frequency_status", context.frequency_read_failed ? "read_failed" :
             timing.tick_frequency_hz ? "observed" : "not_available")
        .str("diagnostic_tick_frequency_read", diagnostic_tick_frequency_read(timing.native_interface))
        .str("sdk_system_timestamp_source", system_timestamp_source(timing.native_interface))
        .str("sdk_buffer_timestamp_source", buffer_timestamp_source(timing.native_interface))
        .raw("selected_transports", selected + "]").u64("configuration_generation", request.configuration_generation)
        .u64("requested_payloads_per_transport", request.payloads_per_transport)
        .u64("receive_deadline_ms", static_cast<std::uint64_t>(request.receive_deadline.count()))
        .u64("max_transports", maximum_image_transports).u64("max_payloads_per_transport", time_probe_max_frames)
        .u64("max_components_per_payload", profiles::max_native_image_components).u64("max_components", selected_probe_max_components)
        .u64("max_line_bytes", time_probe_max_line_bytes).u64("max_report_bytes", selected_probe_max_report_bytes)
        .u64("max_identity_bytes", selected_probe_max_identity_bytes)
        .boolean("timestamp_qualified", false).str("qualification_reason", timestamp_qualification_reason());
    if (request.provider_source_revision.empty()) header.null("provider_source_revision");
    else header.str("provider_source_revision", request.provider_source_revision);
    if (auto status = write(header); !status) return status;
    if (faults && faults->checkpoint) faults->checkpoint("written");
    for (const auto& r : receivers) for (const auto& p : r.products) {
        const auto& d = p.declaration;
        Line line("product");
        line.u64("transport_id", r.source.value).u64("product_id", d.id.value)
            .raw("configuration", configuration_object(d.configuration)).raw("representation", representation_object(d.representation))
            .optional_u64("declared_source_stride", d.row_stride_bytes).optional_u64("declared_source_span", d.span_bytes);
        if (auto status = write(line); !status) return status;
    }
    // A receiver's observations may interleave with peers. Keep one last
    // emitted occurrence per receiver, never associate via native block ID.
    std::array<std::uint64_t, maximum_image_transports> emitted{};
    for (const auto& o : observations) {
        const auto& p = o.payload;
        const auto receiver = std::ranges::find(receivers, p.source, &ReceiverObservations::source);
        auto& last = emitted[static_cast<std::size_t>(receiver - receivers.begin())];
        const auto path = p.path == TimestampPath::unverified ? unverified_path : "pinned_fake_fill_host_wall_clock";
        if (last != p.occurrence) {
            last = p.occurrence;
            std::string products = "[";
            for (const auto& declared : receiver->products) append_json(products, std::to_string(declared.declaration.id.value));
            Line line("payload");
            parent_key(line, p).u64("native_block_id", p.native_frame_id).optional_u64("native_channel", p.native_channel)
                .str("payload_category", p.category == profiles::NativePayload::multipart ? "multipart" : "image")
                .optional_u64("sdk_buffer_timestamp_ns", p.sdk_buffer_timestamp_ns)
                .optional_u64("sdk_system_timestamp_ns", p.sdk_system_timestamp_ns)
                .null("raw_device_ticks")
                .str("actual_stream_timestamp_path", path).raw("product_ids", products + "]")
                .boolean("timestamp_qualified", false);
            if (auto status = write(line); !status) return status;
        }
        Line line("component");
        parent_key(line, p).u64("product_id", o.product.value).u64("native_component_id", o.native_component.value)
            .str("native_component_namespace", o.native_component.kind == profiles::ComponentIdentityKind::data_purpose ?
                 "gvsp_data_purpose_id" : "plain_image_field")
            .u64("configuration_generation", o.configuration_generation).raw("configuration", configuration_object(o.configuration))
            .u64("source_row_stride", o.source_row_stride).raw("representation", representation_object(o.representation))
            .str("timestamp_provenance", "parent SDK payload only; no component timing established")
            .boolean("descriptor_timestamp_valid", false).boolean("timestamp_qualified", false);
        if (auto status = write(line); !status) return status;
    }
    std::string transport_counts = "[", product_counts = "[";
    for (const auto& r : receivers) {
        append_json(transport_counts, Line{}.u64("transport_id", r.source.value).u64("payloads", r.payload_count)
            .u64("missing_sdk_buffer_timestamp", r.missing_buffer).u64("missing_sdk_system_timestamp", r.missing_system)
            .u64("delivered_frames", r.statistics.delivered_frames).u64("incomplete_frames", r.statistics.incomplete_frames)
            .u64("timeout_count", r.statistics.timeout_count).u64("pool_starvation_events", r.statistics.pool_starvation_events).numeric_object());
        for (const auto& p : r.products) append_json(product_counts,
            Line{}.u64("product_id", p.declaration.id.value).u64("images", p.count).numeric_object());
    }
    return write(Line("summary").raw("transports", transport_counts + "]").raw("products", product_counts + "]")
        .u64("missing_payloads", 0).u64("missing_logical_images", 0)
        .str("deadline_outcome", "completed").str("cleanup_outcome", "succeeded").boolean("timestamp_qualified", false));
}

SelectedTimeProbeOutcome selected_probe(ICameraBackend& backend, const SelectedTimeProbeRequest& request,
                                        const std::string& output_path, const TimeProbeTestFaults* faults) {
    SelectedTimeProbeOutcome outcome;
    try {
        if (backend.id() != backend_id || request.device_id.empty() ||
            request.device_id.size() > selected_probe_max_identity_bytes || request.device_id.find('\0') != std::string_view::npos ||
            request.provider_source_revision.size() > selected_probe_max_identity_bytes ||
            output_path.empty() || output_path.size() >= 4096 || output_path.find('\0') != std::string::npos ||
            request.transports.size() > maximum_image_transports || !request.payloads_per_transport ||
            request.payloads_per_transport > time_probe_max_frames || request.receive_deadline.count() <= 0 ||
            request.receive_deadline > time_probe_max_deadline || !request.configuration_generation) {
            outcome.error = fail(ErrorCode::invalid_argument, "Invalid selected timing arguments or limits");
            return outcome;
        }
        if (auto valid = validate_stream_selection(request.transports); !valid) { outcome.error = valid.error(); return outcome; }
        if (auto valid = time_probe_json_string(request.device_id); !valid) {
            outcome.error = fail(ErrorCode::invalid_argument, "DEVICE_ID must be exact UTF-8: " + valid.error().message);
            return outcome;
        }
        if (auto valid = time_probe_json_string(request.provider_source_revision); !valid) {
            outcome.error = fail(ErrorCode::invalid_argument, "Source revision must be exact UTF-8: " + valid.error().message);
            return outcome;
        }
        ExclusiveOutput output(output_path);
        if (!output.owned()) {
            outcome.error = fail(ErrorCode::io_error, "Cannot create timing output exclusively: " +
                std::string(std::strerror(output.error_number())) + "; no device I/O performed");
            return outcome;
        }
        SelectedSession session;
        const auto checkpoint = [faults](std::string_view stage) {
            if (faults && faults->checkpoint) faults->checkpoint(stage);
        };
        try {
            SelectedTimingContext context;
            std::vector<ReceiverObservations> receivers;
            std::vector<NativeTimestampObservation> observations;
            const auto acquire = [&]() -> Status {
                auto opened = backend.open(request.device_id);
                if (!opened) return opened.error();
                session.device = std::move(opened).value();
                if (!session.device) return fail(ErrorCode::io_error, "Aravis returned no open device");
                checkpoint("opened");
                if (const auto* coordination = dynamic_cast<const IImageReceiverCoordination*>(session.device.get());
                    coordination && coordination->image_receiver_coordination() == ImageReceiverCoordination::PreparedWholeGroup)
                    return fail(ErrorCode::unsupported, "Selected timing does not support whole-group retirement");
                auto topology = session.device->stream_topology();
                if (!topology) return topology.error();
                const auto& t = topology.value();
                if (t.streams.size() > maximum_image_transports ||
                    t.products.size() > maximum_image_transports * profiles::max_native_image_components)
                    return fail(ErrorCode::resource_exhausted, "Timing topology exceeds diagnostic limits");
                if (auto valid = validate_stream_topology(t); !valid) return valid.error();
                auto timing = detail::read_selected_timing_context(*session.device);
                if (!timing) return timing.error();
                context = std::move(timing).value();
                receivers.reserve(request.transports.size());
                std::size_t products = 0;
                for (auto id : request.transports) {
                    if (std::ranges::find(t.streams, id, &TransportStreamDescriptor::id) == t.streams.end())
                        return fail(ErrorCode::invalid_argument, "Unknown selected timing transport " + std::to_string(id.value));
                    auto& r = receivers.emplace_back();
                    r.source = id;
                    for (const auto& p : t.products) if (p.source == id) r.products.push_back({p});
                    if (r.products.size() > profiles::max_native_image_components)
                        return fail(ErrorCode::resource_exhausted, "Timing transport has too many image products");
                    products += r.products.size();
                }
                const auto capacity = products * request.payloads_per_transport;
                if (capacity > selected_probe_max_components)
                    return fail(ErrorCode::resource_exhausted, "Too many requested component observations");
                observations.reserve(capacity);
                auto started = session.device->start_acquisition(request.transports, request.configuration_generation);
                if (!started) return started.error();
                session.receivers = std::move(started).value();
                if (session.receivers.size() != receivers.size() ||
                    std::ranges::any_of(session.receivers, [](const auto& r) { return !r; }))
                    return fail(ErrorCode::io_error, "Selected start returned an invalid receiver set");
                checkpoint("started");
                return collect(request, session, receivers, observations);
            };
            if (auto acquired = acquire(); !acquired) outcome.error = acquired.error();
            session.finish(outcome.cleanup_error);
            if (outcome.error || outcome.cleanup_error) return outcome;
            checkpoint("render");
            std::size_t bytes = 0;
            if (auto written = write_selected(output, request, context, receivers, observations, bytes, faults); !written)
                outcome.error = written.error();
            else if (!output.commit()) outcome.error = fail(ErrorCode::io_error, "Writing selected timing report failed");
            else outcome.output_bytes = bytes;
        } catch (...) {
            session.finish(outcome.cleanup_error);
            throw;
        }
    } catch (...) {
        if (outcome.error) return outcome;
        outcome.error.emplace(Error{ErrorCode::io_error, {}});
        try { throw; }
        catch (const std::exception& e) {
            try { outcome.error->message = std::string("Selected timing observation failed: ") + e.what(); } catch (...) {}
        } catch (...) {}
    }
    return outcome;
}

} // namespace

Result<std::string> time_probe_json_string(std::string_view text) {
    std::string out = "\"";
    std::size_t i = 0;
    while (i < text.size()) {
        const auto lead = static_cast<unsigned char>(text[i]);
        if (lead < 0x80) {
            switch (lead) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (lead < 0x20 || lead == 0x7f) { // U+0000-U+001F (incl. NUL) and DEL: exact \u escapes
                    char escaped[8];
                    std::snprintf(escaped, sizeof escaped, "\\u%04x", static_cast<unsigned>(lead));
                    out += escaped;
                } else {
                    out += static_cast<char>(lead);
                }
            }
            ++i;
            continue;
        }
        // Well-formed sequences, Unicode Table 3-7: the second byte's range
        // depends on the lead byte, which excludes overlong forms (E0, F0),
        // UTF-16 surrogates (ED) and code points above U+10FFFF (F4).
        std::size_t length = 0;
        unsigned char low = 0x80, high = 0xbf;
        const char* second_reason = "invalid continuation byte";
        if (lead >= 0xc2 && lead <= 0xdf) length = 2;
        else if (lead == 0xe0) { length = 3; low = 0xa0; second_reason = "overlong encoding"; }
        else if ((lead >= 0xe1 && lead <= 0xec) || lead == 0xee || lead == 0xef) length = 3;
        else if (lead == 0xed) { length = 3; high = 0x9f; second_reason = "UTF-16 surrogate code point"; }
        else if (lead == 0xf0) { length = 4; low = 0x90; second_reason = "overlong encoding"; }
        else if (lead >= 0xf1 && lead <= 0xf3) length = 4;
        else if (lead == 0xf4) { length = 4; high = 0x8f; second_reason = "code point above U+10FFFF"; }
        else if (lead <= 0xbf) return malformed(i, text.substr(i, 1), "continuation byte without a lead byte");
        else if (lead <= 0xc1) return malformed(i, text.substr(i, 1), "overlong encoding");
        else return malformed(i, text.substr(i, 1), "byte that never occurs in UTF-8 (0xF5-0xFF)");
        for (std::size_t k = 1; k < length; ++k) {
            if (i + k >= text.size()) return malformed(i, text.substr(i), "truncated sequence");
            const auto byte = static_cast<unsigned char>(text[i + k]);
            const bool first = k == 1;
            const bool in_range = first ? (byte >= low && byte <= high) : (byte >= 0x80 && byte <= 0xbf);
            if (!in_range) {
                const bool continuation = byte >= 0x80 && byte <= 0xbf;
                return malformed(i, text.substr(i, k + 1),
                                 first && continuation ? second_reason : "invalid continuation byte");
            }
        }
        out.append(text.substr(i, length)); // valid text is copied unchanged
        i += length;
    }
    return out + "\"";
}

Result<std::vector<std::string>> render_time_probe_report(const TimeProbeReport& r, std::chrono::milliseconds deadline,
                                                          std::uint32_t requested) {
    const auto native = r.context.native_interface;
    // The diagnostic frequency read exists exactly for an ArvGvDevice: a failed
    // read is an error before this point (read_timing_context), never an
    // absent value; any other device type has no supported accessor.
    if (native == NativeInterface::gige_vision && !r.context.tick_frequency_hz)
        return fail(ErrorCode::invalid_state, "time-probe report: a GigE Vision timing context lacks the diagnostic "
                                              "tick-frequency read result; a failed read is an error, never reported "
                                              "as an absent frequency");
    if (native != NativeInterface::gige_vision && r.context.tick_frequency_hz)
        return fail(ErrorCode::invalid_state, "time-probe report: a tick frequency is reported only for an ArvGvDevice, "
                                              "not for " + std::string(interface_name(native)));
    const auto iface = interface_name(native);
    const auto path = actual_stream_timestamp_path(native);
    std::vector<std::string> lines;
    const auto add = [&lines](const Line& line) -> Status {
        auto text = line.done();
        if (!text) return text.error();
        lines.push_back(std::move(text).value());
        return {};
    };
    Line header("header");
    header.str("schema", "gige-mel.aravis-time-probe").u64("schema_version", time_probe_schema_version);
    header.str("device_id", r.device_id).str("interface", iface).str("native_device_type", r.context.native_device_type);
    header.str("compiled_sdk_version", r.compiled_sdk_version).str("runtime_sdk_version", r.runtime_sdk_version);
    header.strings("identity", r.context.identity);
    if (r.context.tick_frequency_hz) header.u64("diagnostic_tick_frequency_hz", *r.context.tick_frequency_hz);
    else header.null("diagnostic_tick_frequency_hz");
    header.str("diagnostic_tick_frequency_read", diagnostic_tick_frequency_read(native));
    header.str("actual_stream_timestamp_path", path);
    header.str("actual_stream_timestamp_path_basis", actual_stream_timestamp_path_basis(native));
    if (native == NativeInterface::gige_vision) header.strings("sdk_stream_timestamp_paths", gige_stream_timestamp_paths());
    else header.null("sdk_stream_timestamp_paths");
    header.str("sdk_buffer_timestamp_source", buffer_timestamp_source(native));
    header.str("sdk_system_timestamp_source", system_timestamp_source(native));
    header.str("timing_origin", timing_origin(native));
    header.raw("configuration", configuration_object(r.configuration));
    header.u64("requested_frames", requested).u64("receive_deadline_ms", static_cast<std::uint64_t>(deadline.count()));
    header.str("timestamp_units", "SDK-reported unsigned 64-bit nanoseconds, written unconverted");
    header.boolean("timestamp_qualified", false).str("qualification_reason", timestamp_qualification_reason());
    if (auto added = add(header); !added) return added.error();
    std::uint64_t index = 0;
    for (const auto& f : r.frames) {
        Line line("frame");
        line.u64("index", index++);
        line.str("device_id", r.device_id).str("interface", iface);
        line.str("compiled_sdk_version", r.compiled_sdk_version).str("runtime_sdk_version", r.runtime_sdk_version);
        const auto& payload = f.native.payload;
        const auto& c = f.native.configuration;
        if (!payload.sdk_buffer_timestamp_ns || !payload.sdk_system_timestamp_ns)
            return fail(ErrorCode::invalid_state, "Legacy time-probe requires both SDK timestamp observations");
        line.u64("stream_generation", payload.stream_generation).u64("native_frame_id", payload.native_frame_id);
        line.u64("width", c.width).u64("height", c.height);
        line.u64("offset_x", c.offset_x).u64("offset_y", c.offset_y);
        line.u64("sdk_buffer_timestamp_ns", *payload.sdk_buffer_timestamp_ns);
        line.u64("sdk_system_timestamp_ns", *payload.sdk_system_timestamp_ns);
        line.str("actual_stream_timestamp_path", path);
        line.boolean("descriptor_timestamp_valid", f.descriptor_timestamp_valid);
        line.boolean("timestamp_qualified", false).str("qualification_reason", timestamp_qualification_reason());
        if (auto added = add(line); !added) return added.error();
    }
    Line summary("summary");
    summary.u64("frames", r.frames.size());
    summary.u64("delivered_frames", r.statistics.delivered_frames).u64("incomplete_frames", r.statistics.incomplete_frames);
    summary.u64("timeout_count", r.statistics.timeout_count).u64("pool_starvation_events", r.statistics.pool_starvation_events);
    summary.boolean("timestamp_qualified", false);
    if (auto added = add(summary); !added) return added.error();
    return lines;
}

std::string_view timing_origin(NativeInterface native_interface) {
    switch (native_interface) {
    case NativeInterface::fake:
        return "pinned Aravis 0.8.36 private Fake device: both SDK timestamps are the host wall clock "
               "(g_get_real_time) sampled when the SDK fills the buffer; not camera time, not exposure start, "
               "not host-monotonic";
    case NativeInterface::gige_vision:
        return "unverified: GigE Vision device timestamp origin, event meaning, epoch, synchronization and "
               "accuracy are not established without a camera-specific timing profile";
    case NativeInterface::other: break;
    }
    return "unverified: unknown native device type";
}

std::string_view timestamp_qualification_reason() {
    return "observation only: no camera timing profile establishes the timestamp event (integration start), "
           "epoch, clock domain or continuity; the adapter's FrameDescriptor timestamp remains invalid";
}

TimeProbeOutcome time_probe(ICameraBackend& backend, std::string_view device_id, std::uint32_t frames,
                            const std::string& output_path, std::chrono::milliseconds deadline) {
    return probe(backend, device_id, frames, output_path, deadline, nullptr);
}

TimeProbeOutcome time_probe_with_faults_for_testing(ICameraBackend& backend, std::string_view device_id,
                                                    std::uint32_t frames, const std::string& output_path,
                                                    std::chrono::milliseconds deadline,
                                                    const TimeProbeTestFaults& faults) {
    return probe(backend, device_id, frames, output_path, deadline, &faults);
}

SelectedTimeProbeOutcome observe_selected_timing(ICameraBackend& backend, const SelectedTimeProbeRequest& request,
                                                 const std::string& output_path) {
    return selected_probe(backend, request, output_path, nullptr);
}

SelectedTimeProbeOutcome observe_selected_timing_with_faults_for_testing(ICameraBackend& backend,
    const SelectedTimeProbeRequest& request, const std::string& output_path, const TimeProbeTestFaults& faults) {
    return selected_probe(backend, request, output_path, &faults);
}

} // namespace gige_mel::backend::aravis
