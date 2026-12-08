#pragma once

#include <gige_mel/backend.hpp>
#include <exception>
#include <new>

namespace gige_mel::backend::pleora {

inline Error copy_error(const Error& error) noexcept {
    try { return error; }
    catch (...) { return Error{error.code, {}}; }
}

// Commit failure before formatting it. No diagnostic (including a copy for
// the caller) is required to fence setup or to continue local teardown.
class Cleanup {
public:
    bool failed() const noexcept { return code_.has_value(); }

    void add(ErrorCode code, std::string_view step, std::string_view detail = {}) noexcept {
        const bool secondary = failed();
        if (!secondary) code_ = code;
        try {
            if (secondary && !message_.empty()) message_ += "; cleanup: ";
            message_ += step;
            if (!step.empty() && !detail.empty()) message_ += ": ";
            message_ += detail;
        } catch (...) {} // retain the code and any text already available
    }

    void add(const Cleanup& other) noexcept {
        if (other.failed()) add(*other.code_, {}, other.message_);
    }

    template<class Operation> bool attempt(std::string_view step, Operation&& operation) noexcept {
        try {
            auto status = operation();
            if (status) return true;
            add(status.error().code, step, status.error().message);
        } catch (const std::bad_alloc&) {
            add(ErrorCode::resource_exhausted, step, "diagnostic or native allocation failed");
        } catch (const std::exception& e) {
            add(ErrorCode::io_error, step, e.what());
        } catch (...) {
            add(ErrorCode::io_error, step, "native operation threw");
        }
        return false;
    }

    Status status() const noexcept {
        if (!failed()) return {};
        try { return Error{*code_, message_.empty() ? std::string("eBUS cleanup failed") : message_}; }
        catch (...) { return Error{*code_, {}}; } // valid error even without storage for text
    }

private:
    std::optional<ErrorCode> code_;
    std::string message_;
};

} // namespace gige_mel::backend::pleora