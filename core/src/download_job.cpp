#include <flowget/download.h>
#include <flowget/download_job.h>
#include <flowget/secret_mask.h>

#include <string>

namespace flowget {

const char* download_state_name(DownloadState state) noexcept {
    switch (state) {
    case DownloadState::queued:
        return "queued";
    case DownloadState::running:
        return "running";
    case DownloadState::paused:
        return "paused";
    case DownloadState::completed:
        return "completed";
    case DownloadState::failed:
        return "failed";
    case DownloadState::cancelled:
        return "cancelled";
    }
    return "unknown"; // unreachable: the switch covers every DownloadState value
}

std::optional<DownloadState> download_state_from_int(int value) noexcept {
    if (value < 0 || value >= kDownloadStateCount) {
        return std::nullopt;
    }
    return static_cast<DownloadState>(value);
}

bool download_state_is_terminal(DownloadState state) noexcept {
    return state == DownloadState::completed || state == DownloadState::cancelled;
}

bool is_valid_state_transition(DownloadState from, DownloadState to) noexcept {
    switch (from) {
    case DownloadState::queued:
        return to == DownloadState::running || to == DownloadState::paused ||
               to == DownloadState::cancelled;
    case DownloadState::running:
        return to == DownloadState::queued || to == DownloadState::paused ||
               to == DownloadState::completed || to == DownloadState::failed ||
               to == DownloadState::cancelled;
    case DownloadState::paused:
        return to == DownloadState::queued || to == DownloadState::cancelled;
    case DownloadState::completed:
        return false;
    case DownloadState::failed:
        return to == DownloadState::queued || to == DownloadState::cancelled;
    case DownloadState::cancelled:
        return false;
    }
    return false; // unreachable: the switch covers every DownloadState value
}

std::optional<ErrorCode> error_code_from_name(std::string_view name) noexcept {
    // ErrorCode is contiguous with internal as its last enumerator (error.h); walking the range
    // keeps this parser in step when a value is inserted before internal.
    for (int value = 0; value <= static_cast<int>(ErrorCode::internal); ++value) {
        const auto code = static_cast<ErrorCode>(value);
        if (name == error_code_name(code)) {
            return code;
        }
    }
    return std::nullopt;
}

DownloadState state_for_error_code(ErrorCode code) noexcept {
    switch (code) {
    case ErrorCode::ok:
        return DownloadState::completed;
    case ErrorCode::cancelled:
        return DownloadState::cancelled;
    case ErrorCode::invalid_argument:
    case ErrorCode::out_of_memory:
    case ErrorCode::not_found:
    case ErrorCode::unsupported:
    case ErrorCode::io:
    case ErrorCode::network:
    case ErrorCode::range_not_supported:
    case ErrorCode::checksum_mismatch:
    case ErrorCode::internal:
        return DownloadState::failed;
    }
    return DownloadState::failed; // unreachable: the switch covers every ErrorCode value
}

DownloadJobResult job_result_from_summary(const DownloadSummary& summary) {
    DownloadJobResult result;
    result.error_code = classify(summary);
    result.state = state_for_error_code(result.error_code);
    if (result.error_code != ErrorCode::ok) {
        result.error_message = describe_error(summary);
    }
    return result;
}

JobOptions mask_job_options_for_display(const JobOptions& options) {
    JobOptions masked = options;
    if (masked.proxy.has_value()) {
        *masked.proxy = mask_url_query(mask_url_userinfo(*masked.proxy));
    }
    for (auto& entry : masked.headers) {
        if (is_sensitive_header(entry.first)) {
            entry.second = "***";
        }
    }
    return masked;
}

} // namespace flowget
