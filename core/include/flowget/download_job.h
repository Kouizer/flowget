#ifndef FLOWGET_DOWNLOAD_JOB_H
#define FLOWGET_DOWNLOAD_JOB_H

#include <flowget/error.h>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace flowget {

struct DownloadSummary;

// Job-level state stored in downloads.state (schema v1 CHECK and the S9b model share the numbers).
// 6 and 7 stay reserved for a forward migration. The names are also the user-visible state names.
enum class DownloadState : int {
    queued = 0,
    running = 1,
    paused = 2,
    completed = 3,
    failed = 4,
    cancelled = 5,
};

inline constexpr int kDownloadStateCount = 6;

const char* download_state_name(DownloadState state) noexcept;
std::optional<DownloadState> download_state_from_int(int value) noexcept;

// completed and cancelled are terminal: no transition leaves them.
bool download_state_is_terminal(DownloadState state) noexcept;

// The single transition table. running -> queued covers startup recovery and explicit requeue;
// failed -> queued is an explicit retry. Same-state transitions are rejected so a caller cannot
// silently bump updated_at without a real state change.
bool is_valid_state_transition(DownloadState from, DownloadState to) noexcept;

// S8b mapping. Unknown strings return nullopt; callers decide whether a bad database value is an
// error. The accepted spelling is exactly error_code_name(ErrorCode).
std::optional<ErrorCode> error_code_from_name(std::string_view name) noexcept;

// ok -> completed; cancelled -> cancelled; every other code -> failed. No default: a new ErrorCode
// becomes a compile error here (-Wswitch).
DownloadState state_for_error_code(ErrorCode code) noexcept;

// Result of mapping a finished DownloadSummary (S8b) onto a persistent job outcome. `error_message`
// is already masked by describe_error (ADR-0009) and stays empty for a successful job.
struct DownloadJobResult {
    DownloadState state = DownloadState::completed;
    ErrorCode error_code = ErrorCode::ok;
    std::string error_message;
};

DownloadJobResult job_result_from_summary(const DownloadSummary& summary);

// Persistent per-job request options (schema v4, S9e). Zero/empty/absent fields mean "not set":
// the default OptionsProvider falls back to the global setting, then the built-in default.
// `proxy` follows DownloadOptions::proxy: nullopt = no per-job choice, "" = explicitly disabled,
// otherwise a validated proxy URL. Header names are case-insensitive; enqueue stores them
// lowercase with the last spelling of a duplicate winning (same rule as the CLI header map).
struct JobOptions {
    std::string user_agent;
    std::optional<std::string> proxy;
    int connections = 0;
    std::string expected_sha256;
    std::vector<std::pair<std::string, std::string>> headers;
};

// Returns a copy safe for display: sensitive header values (authorization, cookie, ...) become
// "***" and the proxy URL has its userinfo and query values masked. The input is left untouched.
[[nodiscard]] JobOptions mask_job_options_for_display(const JobOptions& options);

// One row of the queue. Timestamps are Unix milliseconds (UTC), matching the schema.
struct DownloadJob {
    std::int64_t id = 0;
    std::string url;
    std::string output_path;
    DownloadState state = DownloadState::queued;
    int priority = 0;
    std::int64_t created_at_ms = 0;
    std::int64_t updated_at_ms = 0;
    ErrorCode error_code = ErrorCode::ok;
    // Masked message; only failed/cancelled jobs carry one.
    std::string error_message;
    // Per-download throttle in bytes per second; 0 means unlimited (schema v3).
    std::uint64_t rate_limit_bps = 0;
};

// Input for a new queued job (id/timestamps/state are assigned by the repository). `options` are
// validated and written in the same transaction as the job row.
struct NewJob {
    std::string url;
    std::string output_path;
    int priority = 0;
    std::uint64_t rate_limit_bps = 0;
    JobOptions options{};
};

// One state transition inside a batch. Changing to a non-error state requires error_code == ok and
// an empty message; failed requires a non-ok/non-cancelled code; cancelled requires the cancelled
// code.
struct JobUpdate {
    std::int64_t id = 0;
    DownloadState state = DownloadState::queued;
    ErrorCode error_code = ErrorCode::ok;
    std::string error_message;
    std::int64_t updated_at_ms = 0;
};

} // namespace flowget

#endif /* FLOWGET_DOWNLOAD_JOB_H */
