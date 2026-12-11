#ifndef FLOWGET_ERROR_H
#define FLOWGET_ERROR_H

#include <flowget/flowget.h>

#include <string>

namespace flowget {

struct DownloadSummary;
struct ProbeResult;

// One engine-wide failure taxonomy (S8b). The names are stable and identical to
// `flowget_status_name`; `to_flowget_status` is a one-to-one mapping onto the C ABI enum, so a new
// value must be added in both places or the build/test goes red.
//
// `out_of_memory` exists because the exception boundary maps `std::bad_alloc` onto it. `busy`,
// `unknown` and `range_not_supported` are part of the enum but not produced yet:
//   - range_not_supported: a server that ignores Range falls back to one stream, not an error.
//   - checksum_mismatch: produced by the S8c post-download gate when `checksum_mismatch` is set.
//     classify() checks that flag first, before the HTTP error table.
enum class ErrorCode {
    ok = 0,
    invalid_argument,
    out_of_memory,
    not_found,
    unsupported,
    cancelled,
    io,
    network,
    range_not_supported,
    checksum_mismatch,
    internal,
};

// Stable short name, spelled exactly like the matching `flowget_status_name` answer.
const char* error_code_name(ErrorCode code);

// One-to-one mapping onto the C ABI enum. Every ErrorCode has exactly one flowget_status.
flowget_status to_flowget_status(ErrorCode code);

// Single classification point for a finished (or failed) download. Derived from the summary only;
// `DownloadSummary` deliberately gains no field.
ErrorCode classify(const DownloadSummary& summary);

// Same mapping for a probe result (D2: "probe sonucu için aynı eşleme").
ErrorCode classify(const ProbeResult& result);

// Single message point used by the CLI: the old inline wording
// (`!message.empty() ? message : http.message`, else `http_error_name(error)`) lives here.
std::string describe_error(const DownloadSummary& summary);
std::string describe_error(const ProbeResult& result);

// Message the exception boundary stores for `std::bad_alloc`. classify() maps this prefix onto
// `out_of_memory` without adding a field to DownloadSummary. Kept short enough for the small-string
// optimisation, so composing it cannot throw while handling an allocation failure.
inline constexpr const char* kOutOfMemoryMessage = "out of memory";

} // namespace flowget

#endif /* FLOWGET_ERROR_H */
