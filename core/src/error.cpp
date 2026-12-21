#include <flowget/download.h>
#include <flowget/error.h>
#include <flowget/http_client.h>
#include <flowget/probe.h>
#include <flowget/secret_mask.h>

#include <string>

namespace flowget {
namespace {

// Shared by the download and probe paths. The message-only rule is download-specific and stays in
// the DownloadSummary overload.
ErrorCode classify_http(HttpError error, long status) {
    switch (error) {
    case HttpError::none:
        return ErrorCode::ok;
    case HttpError::invalid_url:
        return ErrorCode::invalid_argument;
    case HttpError::connect:
    case HttpError::tls:
    case HttpError::timeout:
        return ErrorCode::network;
    case HttpError::aborted:
        return ErrorCode::cancelled;
    case HttpError::http_status:
        return (status == 404 || status == 410) ? ErrorCode::not_found : ErrorCode::network;
    case HttpError::io:
        return ErrorCode::io;
    case HttpError::internal:
        return ErrorCode::internal;
    }
    return ErrorCode::internal; // unreachable: the switch covers every HttpError value
}

} // namespace

const char* error_code_name(ErrorCode code) {
    switch (code) {
    case ErrorCode::ok:
        return "ok";
    case ErrorCode::invalid_argument:
        return "invalid_argument";
    case ErrorCode::out_of_memory:
        return "out_of_memory";
    case ErrorCode::not_found:
        return "not_found";
    case ErrorCode::unsupported:
        return "unsupported";
    case ErrorCode::cancelled:
        return "cancelled";
    case ErrorCode::io:
        return "io";
    case ErrorCode::network:
        return "network";
    case ErrorCode::range_not_supported:
        return "range_not_supported";
    case ErrorCode::checksum_mismatch:
        return "checksum_mismatch";
    case ErrorCode::internal:
        return "internal";
    }
    return "unknown"; // unreachable: the switch covers every ErrorCode value
}

// No `default:` on purpose: adding an enum value must make this function fail to compile with
// -Wswitch instead of silently mapping the new value onto some unrelated status.
flowget_status to_flowget_status(ErrorCode code) {
    switch (code) {
    case ErrorCode::ok:
        return FLOWGET_STATUS_OK;
    case ErrorCode::invalid_argument:
        return FLOWGET_STATUS_INVALID_ARGUMENT;
    case ErrorCode::out_of_memory:
        return FLOWGET_STATUS_OUT_OF_MEMORY;
    case ErrorCode::not_found:
        return FLOWGET_STATUS_NOT_FOUND;
    case ErrorCode::unsupported:
        return FLOWGET_STATUS_UNSUPPORTED;
    case ErrorCode::cancelled:
        return FLOWGET_STATUS_CANCELLED;
    case ErrorCode::io:
        return FLOWGET_STATUS_IO;
    case ErrorCode::network:
        return FLOWGET_STATUS_NETWORK;
    case ErrorCode::range_not_supported:
        return FLOWGET_STATUS_RANGE_NOT_SUPPORTED;
    case ErrorCode::checksum_mismatch:
        return FLOWGET_STATUS_CHECKSUM_MISMATCH;
    case ErrorCode::internal:
        return FLOWGET_STATUS_INTERNAL;
    }
    return FLOWGET_STATUS_UNKNOWN; // unreachable: the switch covers every ErrorCode value
}

ErrorCode classify(const DownloadSummary& summary) {
    // The explicit mismatch flag wins over every HTTP/message rule below: the download itself
    // succeeded, but the finished file is not the representation the caller asked for.
    if (summary.checksum_mismatch) {
        return ErrorCode::checksum_mismatch;
    }
    // The exception boundary records std::bad_alloc this way; DownloadSummary gains no field.
    if (summary.message.starts_with(kOutOfMemoryMessage)) {
        return ErrorCode::out_of_memory;
    }
    if (summary.http.error == HttpError::none) {
        // A failure outside the HTTP layer (path handling, disk, sidecar removal) carries only
        // `message`; the same shape without a message is a successful download.
        return summary.message.empty() ? ErrorCode::ok : ErrorCode::io;
    }
    return classify_http(summary.http.error, summary.http.response.status);
}

ErrorCode classify(const ProbeResult& result) {
    return classify_http(result.error, result.status);
}

std::string describe_error(const DownloadSummary& summary) {
    // Exactly the pre-S8b CLI wording: the summary's own message wins, then the HTTP detail, then
    // the stable error name.
    std::string message;
    if (!summary.message.empty()) {
        message = summary.message;
    } else if (!summary.http.message.empty()) {
        message = summary.http.message;
    } else {
        message = http_error_name(summary.http.error);
    }
    // One gate for every surfaced failure: URL userinfo/query values and sensitive header values
    // must not leak through an error line (S8d D3, ADR-0009).
    return mask_sensitive_headers_in_text(mask_urls_in_text(message));
}

std::string describe_error(const ProbeResult& result) {
    return mask_sensitive_headers_in_text(
        mask_urls_in_text(result.message.empty() ? http_error_name(result.error) : result.message));
}

} // namespace flowget
