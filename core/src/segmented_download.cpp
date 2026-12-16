#include "segmented_download.h"

#include <flowget/connection_budget.h>
#include <flowget/http_range.h>
#include <flowget/rate_limiter.h>
#include <flowget/resume_state.h>
#include <flowget/retry_policy.h>
#include <flowget/secret_mask.h>
#include <flowget/storage.h>

#include "curl_common.h"
#include "download_util.h"
#include "resume_checkpoint.h"
#include "resume_sidecar.h"
#include "retry_input.h"
#include "stall_guard.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include <curl/curl.h>

namespace flowget::detail {
namespace {

using namespace std::chrono_literals;

// Storm cap: one server condition must not burn an unbounded number of attempts, even across
// segments (S6 plan §3). The floor keeps a two-segment download from having almost no budget.
constexpr int kMinRetryStormCap = 16;
constexpr int kRetryStormFactor = 4;

// One worker for one byte range. A unique_ptr keeps the address stable because libcurl stores the
// pointer in the easy handle's callbacks.
struct Transfer {
    explicit Transfer(std::chrono::milliseconds stall_timeout) : stall(stall_timeout) {}

    // The range actually requested: [range start + done, range end). `done_base` is the part that
    // was already on disk before this attempt.
    Segment segment;
    std::int64_t done_base = 0;
    std::size_t task_index = 0;
    IStorage* storage = nullptr;
    std::int64_t expected_total = -1;
    std::string expected_etag;
    // Absolute exclusive bound for body writes (S7b D3). It starts at the end of the requested
    // range and a split lowers it to `split_at`: the rest of the in-flight response is discarded.
    // `segment.length` stays untouched because the header checks describe the HTTP request.
    std::int64_t limit = 0;
    bool split_truncated = false;

    EasyHandle easy;
    bool added = false;
    CURLcode result = CURLE_OK;
    std::array<char, CURL_ERROR_SIZE> error_buffer{};

    // This transfer asked the server to prove byte identity with If-Range. A 200 then means the
    // representation changed; that is a resume invalidation, not a generic range failure.
    bool resume_expected = false;
    bool resume_invalidated = false;

    // Per-response metadata, reset by a new status line (redirect chain).
    long status = 0;
    bool headers_complete = false;
    std::int64_t content_length = -1;
    std::string content_range;
    std::string etag;
    // The final response carried an HTTP error status (>= 400). S6b2 drains its body instead of
    // writing it and hands the status to the retry policy; `retry_after` is the raw header value
    // and is parsed by the policy, not here.
    long error_status = 0;
    std::string retry_after;

    std::int64_t written = 0;
    std::string mismatch;
    std::string io_error;
    // Per-task watchdog: one stalled range must fail and retry even while other ranges stream. A
    // non-positive timeout disables it.
    StallGuard stall;
    // Non-null only when this download is rate limited; the limiter is shared by every transfer.
    RateLimiter* limiter = nullptr;
    // A limiter pause: libcurl keeps the chunk and redelivers it on CURLPAUSE_CONT, so `written`
    // must not move until that happens (S6c P1).
    bool paused = false;
    std::chrono::steady_clock::time_point pause_until;
};

// A policy decision after the engine's own integrity checks (S7b D2). `transfer` is the donor's
// active transfer, whose limit is lowered by apply_split.
struct SplitTarget {
    std::size_t donor = 0;
    std::int64_t split_at = 0;
    Transfer* transfer = nullptr;
};

// Per-task retry state. `done` is the in-memory resume point: it only advances from a finished
// attempt (and, without a validator, is reset to the start of the range per S6b2 alignment B).
// `high_water` is the greatest absolute offset the task ever reached; only its growth counts as
// progress, so a server that keeps re-sending the same prefix cannot reset the retry budget.
struct TaskState {
    TaskState(Segment range_in, std::int64_t done_in, RetryPolicy policy_in)
        : range(range_in), done(done_in), durable_done(done_in), high_water(done_in),
          policy(std::move(policy_in)) {}

    Segment range;
    // Where the next request starts. A retry may only use `durable_done`, never bytes this process
    // wrote after the last successful checkpoint (S6b2 alignment B).
    std::int64_t done = 0;
    std::int64_t durable_done = 0;
    std::int64_t high_water = 0;
    RetryPolicy policy;
    bool retry_pending = false;
    std::chrono::steady_clock::time_point retry_at;
};

struct ProgressState {
    const std::atomic<bool>* cancel = nullptr;
};

enum class VerdictKind {
    none,      // no transfer failed; the loop ended because every range is complete
    completed, // the whole range is on disk
    retry,     // the task waits until `retry_at`, the other tasks keep running
    fallback,  // semantic mismatch: the caller retries the file as one stream
    io,        // disk failure: terminal, the same write would fail again
    terminal,  // retry budget spent or a permanent transport failure
};

struct Verdict {
    VerdictKind kind = VerdictKind::none;
    HttpError error = HttpError::none;
    long status = 0;
    std::string message;
};

// State shared by every task of one download. The three budget layers of the plan live here: the
// per-task RetryPolicy (inside TaskState), the download-wide no-progress wall and the storm cap.
struct EngineState {
    ConnectionBudget* budget = nullptr;
    RetrySettings retry;
    const std::atomic<bool>* cancel = nullptr;
    // The probe already answered 2xx/416, which makes `prior_success` true from the first segment
    // (S6 plan §3). Any segment byte written raises it further; it never goes back down.
    bool prior_success = true;
    // Consecutive no-progress retries, not the lifetime total: real progress clears it (S6b2
    // alignment C layer 3). The storm cap must never end a long download that keeps moving.
    int retries_started = 0;
    int max_retries = 0;
    // Download-wide high-water and the mark at the last budget reset. Active transfers are counted
    // by the loop-level note_progress(), so bytes still streaming keep the wall alive.
    std::int64_t progress_high_water = 0;
    std::int64_t progress_mark = 0;
    std::chrono::steady_clock::time_point last_global_progress;
};

// Real download-wide progress restarts the storm budget and the no-progress wall. The same
// threshold as the per-task RetryPolicy keeps the two layers consistent (S6 plan §4).
void reset_storm_budget(EngineState& engine, std::chrono::steady_clock::time_point now) {
    engine.retries_started = 0;
    engine.last_global_progress = now;
}

long parse_status_line(std::string_view line) {
    const std::size_t space = line.find(' ');
    if (space == std::string_view::npos) {
        return 0;
    }
    const std::string_view code = line.substr(space + 1, 3);
    if (code.size() != 3) {
        return 0;
    }
    long value = 0;
    for (const char character : code) {
        if (character < '0' || character > '9') {
            return 0;
        }
        value = (value * 10) + (character - '0');
    }
    return value;
}

bool parse_int64(std::string_view text, std::int64_t& out) {
    if (text.empty()) {
        return false;
    }
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), out);
    return parsed.ec == std::errc{} && parsed.ptr == text.data() + text.size();
}

// Checks the headers of the final response before any body byte is written. A mismatch aborts the
// transfer with CURLE_WRITE_ERROR, and the caller turns the recorded reason into a fallback.
void validate_headers(Transfer& transfer) {
    transfer.headers_complete = true;

    // A redirect hop is not the response that carries the range; libcurl follows it and starts a
    // new header block, which resets the state below.
    if (transfer.status >= 300 && transfer.status < 400) {
        return;
    }
    // S6b2: an HTTP error is not a range mismatch. The engine classifies the status (retry,
    // throttle or the existing fallback) once the transfer ends; until then the body is drained,
    // not written.
    if (transfer.status >= 400) {
        return;
    }
    if (transfer.status != 206) {
        if (transfer.resume_expected && transfer.status == 200) {
            transfer.resume_invalidated = true;
        }
        transfer.mismatch =
            "server answered " + std::to_string(transfer.status) + " instead of 206";
        return;
    }

    const std::optional<ContentRange> range = parse_content_range(transfer.content_range);
    const std::int64_t last_expected = transfer.segment.offset + transfer.segment.length - 1;
    if (!range.has_value() || range->first != transfer.segment.offset ||
        range->last != last_expected) {
        transfer.mismatch = "Content-Range mismatch";
        return;
    }
    if (range->total >= 0 && transfer.expected_total >= 0 &&
        range->total != transfer.expected_total) {
        transfer.mismatch = "Content-Range total mismatch";
        return;
    }
    // Content-Length is optional (connection-close framing), but when present it must describe
    // exactly the requested range.
    if (transfer.content_length >= 0 && transfer.content_length != transfer.segment.length) {
        transfer.mismatch = "Content-Length mismatch";
        return;
    }
    if (!transfer.expected_etag.empty() && !transfer.etag.empty() &&
        transfer.etag != transfer.expected_etag) {
        transfer.mismatch = "ETag mismatch";
    }
}

std::size_t on_header(char* buffer, std::size_t size, std::size_t count, void* userdata) {
    auto& transfer = *static_cast<Transfer*>(userdata);
    const std::size_t total = size * count;
    transfer.stall.note_activity();
    const std::string_view line{buffer, total};

    if (line.starts_with("HTTP/")) {
        transfer.status = parse_status_line(line);
        transfer.headers_complete = false;
        transfer.content_length = -1;
        transfer.content_range.clear();
        transfer.etag.clear();
        transfer.error_status = transfer.status >= 400 ? transfer.status : 0;
        transfer.retry_after.clear();
        return total;
    }
    if (line == "\r\n") {
        validate_headers(transfer);
        return transfer.mismatch.empty() ? total : 0;
    }

    const std::size_t colon = line.find(':');
    if (colon == std::string_view::npos) {
        return total;
    }
    const std::string name = lowercase(trim(line.substr(0, colon)));
    const std::string_view value = trim(line.substr(colon + 1));
    if (name == "content-range") {
        transfer.content_range = std::string{value};
    } else if (name == "content-length") {
        std::int64_t length = -1;
        if (parse_int64(value, length)) {
            transfer.content_length = length;
        }
    } else if (name == "etag") {
        transfer.etag = std::string{value};
    } else if (name == "retry-after") {
        transfer.retry_after = std::string{value};
    }
    return total;
}

// Writes one already-validated prefix of a body chunk. Returns false after recording the reason in
// mismatch/io_error; a caller turns that into a short callback count.
bool write_chunk(Transfer& transfer, const char* buffer, std::size_t total) {
    const std::int64_t remaining = transfer.segment.length - transfer.written;
    if (remaining < 0 || static_cast<std::int64_t>(total) > remaining) {
        transfer.mismatch = "segment returned more bytes than requested";
        return false;
    }

    std::size_t written = 0;
    const StorageResult result = transfer.storage->write_at(
        transfer.segment.offset + transfer.written,
        // libcurl hands the body over as char*; IStorage takes bytes.
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): C callback boundary
        reinterpret_cast<const std::byte*>(buffer),
        total,
        written);
    if (!result.ok()) {
        transfer.io_error =
            "cannot write " + std::to_string(total) + " bytes at offset " +
            std::to_string(transfer.segment.offset + transfer.written) + ": " +
            (result.message.empty() ? storage_error_name(result.error) : result.message);
        return false;
    }
    if (written != total) {
        transfer.io_error = "short write of " + std::to_string(written) + " of " +
                            std::to_string(total) + " bytes at offset " +
                            std::to_string(transfer.segment.offset + transfer.written);
        return false;
    }
    // `done` may only count bytes the storage layer accepted: a failed write can leave part of the
    // buffer on disk, and claiming it in a checkpoint would skip that hole on the next run.
    transfer.written += static_cast<std::int64_t>(written);
    return true;
}

std::size_t on_body(char* buffer, std::size_t size, std::size_t count, void* userdata) {
    auto& transfer = *static_cast<Transfer*>(userdata);
    const std::size_t total = size * count;
    transfer.stall.note_activity();
    if (!transfer.mismatch.empty() || !transfer.io_error.empty()) {
        return 0;
    }
    if (transfer.error_status != 0) {
        // An error body is not the resource: accept and drop it so the status reaches the engine.
        // It consumes no rate-limiter tokens either (S6c P1).
        return total;
    }

    // Consume BEFORE writing: libcurl re-delivers the whole chunk after a PAUSE, so a byte written
    // before returning `paused` would land twice on resume.
    if (transfer.limiter != nullptr && !transfer.limiter->try_consume(total)) {
        transfer.paused = true;
        const auto wait = transfer.limiter->time_until_available();
        transfer.pause_until =
            std::chrono::steady_clock::now() +
            (wait > std::chrono::milliseconds::zero() ? wait : std::chrono::milliseconds{1});
        transfer.stall.note_paused();
        return CURL_WRITEFUNC_PAUSE;
    }

    // S7b D3: a split lowered the write limit. Keep the in-range prefix, drop the rest of the
    // chunk and return a short count; libcurl reports CURLE_WRITE_ERROR, which judge_transfer turns
    // into `completed` (the discarded bytes belong to the new task).
    const std::int64_t limit_left = transfer.limit - (transfer.segment.offset + transfer.written);
    if (limit_left < static_cast<std::int64_t>(total)) {
        transfer.split_truncated = true;
        if (limit_left <= 0) {
            return 0;
        }
        const auto keep = static_cast<std::size_t>(limit_left);
        if (!write_chunk(transfer, buffer, keep)) {
            return 0;
        }
        return keep;
    }

    return write_chunk(transfer, buffer, total) ? total : 0;
}

int on_xferinfo(void* userdata,
                curl_off_t /*dltotal*/,
                curl_off_t /*dlnow*/,
                curl_off_t /*ultotal*/,
                curl_off_t /*ulnow*/) {
    const auto& state = *static_cast<const ProgressState*>(userdata);
    if (state.cancel != nullptr && state.cancel->load(std::memory_order_relaxed)) {
        return 1;
    }
    return 0;
}

std::int64_t total_progress(const std::vector<TaskState>& states,
                            const std::vector<std::unique_ptr<Transfer>>& active) {
    std::int64_t total = 0;
    for (const TaskState& task : states) {
        total += task.done;
    }
    for (const auto& transfer : active) {
        total += transfer->written;
    }
    return total;
}

bool all_tasks_done(const std::vector<TaskState>& states) {
    return std::all_of(states.begin(), states.end(), [](const TaskState& task) {
        return task.done >= task.range.length;
    });
}

bool any_task_pending(const std::vector<TaskState>& states) {
    return std::any_of(
        states.begin(), states.end(), [](const TaskState& task) { return task.retry_pending; });
}

std::string storage_failure(const std::string& action, const StorageResult& result) {
    return action + ": " +
           (result.message.empty() ? storage_error_name(result.error) : result.message);
}

// Indices of `states` ordered by absolute offset. A split appends its new task (S7b D3), so the
// vector order is no longer the sidecar order; the sidecar requires contiguous, 0-based segments
// (parse_resume_state). This is the single place that computes the permutation: build_checkpoint
// and the durable_done back-mapping both use it (S7b D4).
std::vector<std::size_t> sorted_task_order(const std::vector<TaskState>& states) {
    std::vector<std::size_t> order(states.size());
    for (std::size_t index = 0; index < order.size(); ++index) {
        order[index] = index;
    }
    std::stable_sort(order.begin(), order.end(), [&states](std::size_t left, std::size_t right) {
        return states[left].range.offset < states[right].range.offset;
    });
    return order;
}

ResumeState build_checkpoint_state(const DownloadOptions& options,
                                   const ProbeResult& probe,
                                   std::int64_t total,
                                   const std::vector<TaskState>& states,
                                   const std::vector<std::unique_ptr<Transfer>>& active) {
    ResumeState state;
    // The sidecar identifies the user's request, not the CDN hop it resolved to: signed redirect
    // targets change between runs while the representation stays the same (tasks/todo.md S5).
    // Credentials in userinfo are masked so a password never lands in the sidecar (S8d 2b).
    state.url = mask_url_userinfo(options.url);
    state.total_bytes = total;
    state.etag = probe.etag;
    state.last_modified = probe.last_modified;
    const std::vector<std::size_t> order = sorted_task_order(states);
    std::vector<std::size_t> sorted_position(states.size());
    state.segments.resize(states.size());
    for (std::size_t position = 0; position < order.size(); ++position) {
        const TaskState& task = states[order[position]];
        state.segments[position] =
            ResumeSegment{task.range.offset, task.range.offset + task.range.length, task.done};
        sorted_position[order[position]] = position;
    }
    for (const auto& transfer : active) {
        ResumeSegment& segment = state.segments[sorted_position[transfer->task_index]];
        segment.done = transfer->done_base + transfer->written;
    }
    return state;
}

std::unique_ptr<Transfer> start_transfer(CURLM* multi,
                                         const DownloadOptions& options,
                                         const ProbeResult& probe,
                                         IStorage& storage,
                                         std::int64_t total,
                                         curl_slist* outgoing_headers,
                                         curl_slist* proxy_headers,
                                         ProgressState& progress_state,
                                         std::map<CURL*, Transfer*>& by_handle,
                                         std::size_t task_index,
                                         const SegmentTask& task,
                                         std::int64_t done,
                                         bool resume_expected) {
    auto transfer = std::make_unique<Transfer>(options.retry.stall_timeout);
    transfer->segment = Segment{task.range.offset + done, task.range.length - done};
    transfer->limit = transfer->segment.offset + transfer->segment.length;
    transfer->done_base = done;
    transfer->task_index = task_index;
    transfer->storage = &storage;
    transfer->expected_total = total;
    transfer->expected_etag = probe.etag;
    transfer->resume_expected = resume_expected;
    transfer->easy.reset(curl_easy_init());
    if (!transfer->easy) {
        return nullptr;
    }

    HttpRequest request;
    // The probe followed the redirect chain; segment requests must target the hop that actually
    // serves the representation (signed CDN URLs differ from the user's original URL).
    request.url = probe.effective_url.empty() ? options.url : probe.effective_url;
    request.user_agent = options.user_agent;
    request.proxy = options.proxy;
    request.stall_timeout = options.retry.stall_timeout;
    // Same limiter rules as the single stream: HTTP/1.1 pin (HTTP/2 pause can buffer 10 MB per
    // stream) and a receive buffer no larger than the bucket (S6c P1).
    if (options.rate_limiter && !options.rate_limiter->unlimited()) {
        request.http11_only = true;
        request.receive_buffer_size = limited_receive_buffer(*options.rate_limiter);
        transfer->limiter = options.rate_limiter.get();
    }
    request.range_start = transfer->segment.offset;
    request.range_length = transfer->segment.length;
    if (!configure_easy(transfer->easy.get(),
                        request,
                        transfer->error_buffer.data(),
                        outgoing_headers,
                        proxy_headers)) {
        return nullptr;
    }
    CURL* handle = transfer->easy.get();
    curl_easy_setopt(handle, CURLOPT_WRITEFUNCTION, on_body);
    curl_easy_setopt(handle, CURLOPT_WRITEDATA, transfer.get());
    curl_easy_setopt(handle, CURLOPT_HEADERFUNCTION, on_header);
    curl_easy_setopt(handle, CURLOPT_HEADERDATA, transfer.get());
    curl_easy_setopt(handle, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(handle, CURLOPT_XFERINFOFUNCTION, on_xferinfo);
    curl_easy_setopt(handle, CURLOPT_XFERINFODATA, &progress_state);
    by_handle.emplace(handle, transfer.get());

    if (curl_multi_add_handle(multi, handle) != CURLM_OK) {
        by_handle.erase(handle);
        return nullptr;
    }
    transfer->added = true;
    return transfer;
}

std::string describe_failure(const Transfer& transfer) {
    if (transfer.error_status != 0) {
        return "the server answered " + std::to_string(transfer.error_status);
    }
    if (transfer.error_buffer[0] != '\0') {
        return std::string{transfer.error_buffer.data()};
    }
    return curl_easy_strerror(transfer.result);
}

// Turns one finished transfer into the next step for its task. Progress is evaluated once, here, at
// the end of the attempt: only a >= 64 KiB growth of the task's high-water counts (alignment A).
Verdict judge_transfer(EngineState& engine, TaskState& task, const Transfer& transfer) {
    const auto now = std::chrono::steady_clock::now();
    const std::int64_t attempt_end = transfer.done_base + transfer.written;
    // The bytes this attempt accepted are on disk even when it failed; the final checkpoint and the
    // reported progress must include them. A retry may later rewind this to the durable offset.
    task.done = attempt_end;
    if (attempt_end > task.high_water) {
        const std::int64_t delta = attempt_end - task.high_water;
        task.high_water = attempt_end;
        task.policy.note_progress(delta);
        // The download-wide wall and storm budget are only reset by real progress, with the same
        // 64 KiB threshold as the per-task budget (alignment A/C). The loop-level note_progress()
        // repeats this for bytes that are still streaming.
        if (delta >= engine.retry.progress_reset_bytes) {
            reset_storm_budget(engine, now);
        }
    }
    if (transfer.written > 0) {
        engine.prior_success = true;
    }
    if (!transfer.io_error.empty()) {
        return Verdict{VerdictKind::io, HttpError::io, 0, transfer.io_error};
    }
    if (!transfer.mismatch.empty()) {
        return Verdict{VerdictKind::fallback, HttpError::none, 0, transfer.mismatch};
    }

    // S7b D3: the only expected short write is the split truncation. It reached the new limit and
    // has no disk/mismatch reason, so the donor's range is complete; it spends no retry budget and
    // never touches the connection throttle.
    if (transfer.split_truncated && transfer.written == transfer.limit - transfer.segment.offset) {
        Verdict completed;
        completed.kind = VerdictKind::completed;
        return completed;
    }

    if (transfer.error_status == 0 && transfer.result == CURLE_OK) {
        if (transfer.written == transfer.segment.length) {
            Verdict completed;
            completed.kind = VerdictKind::completed;
            return completed;
        }
        return Verdict{VerdictKind::fallback, HttpError::none, 0, "segment byte count mismatch"};
    }

    RetryInput input;
    if (transfer.error_status != 0) {
        input.error = HttpError::http_status;
        input.status = transfer.error_status;
    } else {
        input.error = map_curl_error(transfer.result);
        input.curl_code = transfer.result;
    }
    input.prior_success = engine.prior_success;
    input.cancel = engine.cancel != nullptr && engine.cancel->load(std::memory_order_relaxed);
    const RetryDecision decision = task.policy.on_failure(input, transfer.retry_after);

    if (!decision.retry) {
        if (transfer.error_status >= 400 && decision.retry_class == RetryClass::permanent) {
            // Pre-S6b2 semantics for statuses the table calls permanent: the caller falls back to a
            // single stream (404/403-first/416 and the rest of the non-retryable 4xx).
            return Verdict{VerdictKind::fallback,
                           HttpError::none,
                           transfer.error_status,
                           "server answered " + std::to_string(transfer.error_status) +
                               " instead of 206"};
        }
        return Verdict{
            VerdictKind::terminal, input.error, transfer.error_status, describe_failure(transfer)};
    }

    if (engine.retries_started >= engine.max_retries) {
        return Verdict{VerdictKind::terminal,
                       input.error,
                       transfer.error_status,
                       "the retry storm cap was reached"};
    }
    if (now - engine.last_global_progress > engine.retry.max_no_progress_wall) {
        return Verdict{VerdictKind::terminal,
                       input.error,
                       transfer.error_status,
                       "no progress across every segment for the retry wall"};
    }

    ++engine.retries_started;
    if (decision.retry_class == RetryClass::throttle) {
        engine.budget->on_throttle(decision.delay);
    }
    // Remember the attempt's end so the checkpoint published right after this verdict covers it.
    // The real retry offset is fixed once that checkpoint is durable (alignment B).
    task.done = attempt_end;
    task.retry_pending = true;
    task.retry_at = now + decision.delay;
    Verdict retry;
    retry.kind = VerdictKind::retry;
    return retry;
}

int nearest_retry_timeout(const std::vector<TaskState>& states) {
    const auto now = std::chrono::steady_clock::now();
    auto nearest = std::chrono::steady_clock::time_point::max();
    for (const TaskState& task : states) {
        if (task.retry_pending && task.retry_at < nearest) {
            nearest = task.retry_at;
        }
    }
    if (nearest == std::chrono::steady_clock::time_point::max() || nearest <= now) {
        return 50;
    }
    const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(nearest - now).count();
    // Cap the sleep so Ctrl+C during a long backoff still lands within the 2 s cancellation budget.
    return static_cast<int>(std::clamp<std::int64_t>(left, 1, 500));
}

// Everything one run_segmented call shares between its steps. Pointers are non-owning: the caller
// outlives the session. Splitting the engine into small methods keeps each step under the cognitive
// complexity threshold and makes the retry bookkeeping reviewable on its own.
struct Session {
    const DownloadOptions* options = nullptr;
    const ProbeResult* probe = nullptr;
    ProgressCallback on_progress;
    const std::atomic<bool>* cancel = nullptr;
    std::chrono::milliseconds checkpoint_interval = std::chrono::milliseconds::zero();
    CURLM* multi = nullptr;
    IStorage* storage = nullptr;
    curl_slist* headers = nullptr;
    // Proxy-Authorization travels through CURLOPT_PROXYHEADER only (S8d D2).
    curl_slist* proxy_headers = nullptr;
    ConnectionBudget* budget = nullptr;

    std::int64_t total = 0;
    std::int64_t base_done = 0;
    std::string if_range;
    bool checkpoint_enabled = false;
    std::string sidecar_path;

    std::vector<TaskState> states;
    EngineState engine;
    std::vector<std::unique_ptr<Transfer>> active;
    std::map<CURL*, Transfer*> by_handle;
    ProgressState progress_state;

    std::int64_t checkpointed_bytes = 0;
    std::string checkpoint_error;
    bool fatal_flush_failure = false;
    bool setup_failed = false;
    std::string setup_error;
    long applied_limit = 0;
    // A split changed the segment layout; the next checkpoint must publish even when the byte count
    // did not move (S7b D3/D4).
    bool layout_dirty = false;
    SplitPolicy* split_policy = nullptr;

    std::chrono::steady_clock::time_point last_report;
    std::int64_t last_seen_progress = 0;
    std::chrono::steady_clock::time_point next_checkpoint;
    int running = 0;
    std::string multi_error;
    bool resume_invalidated = false;
    Verdict abort_verdict;

    [[nodiscard]] std::int64_t current_progress() const {
        return total_progress(states, active);
    }

    [[nodiscard]] bool cancelled() const {
        return cancel != nullptr && cancel->load(std::memory_order_relaxed);
    }

    [[nodiscard]] bool all_done() const {
        return all_tasks_done(states) && active.empty();
    }

    [[nodiscard]] bool is_active(std::size_t index) const {
        return std::any_of(active.begin(), active.end(), [index](const auto& transfer) {
            return transfer->task_index == index;
        });
    }

    [[nodiscard]] Transfer* active_transfer(std::size_t index) const {
        for (const auto& transfer : active) {
            if (transfer->task_index == index) {
                return transfer.get();
            }
        }
        return nullptr;
    }

    // A task that start_ready would run but the budget has not started yet (S7b D2). A retry is
    // not "waiting": it has its own deadline and its own budget.
    [[nodiscard]] bool has_waiting_task() const {
        for (std::size_t index = 0; index < states.size(); ++index) {
            const TaskState& task = states[index];
            if (task.done < task.range.length && !task.retry_pending && !is_active(index)) {
                return true;
            }
        }
        return false;
    }

    // The S7b D2 gate: the policy is only asked when every one of these holds. The engine still
    // re-validates the returned decision in validated_split().
    [[nodiscard]] bool can_consider_split() const {
        if (split_policy == nullptr) {
            return false;
        }
        if (options->rate_limiter != nullptr && !options->rate_limiter->unlimited()) {
            return false;
        }
        if (states.size() >= static_cast<std::size_t>(kMaxConnections)) {
            return false;
        }
        if (cancelled() || abort_verdict.kind != VerdictKind::none || !multi_error.empty() ||
            setup_failed || fatal_flush_failure) {
            return false;
        }
        if (any_task_pending(states) || has_waiting_task()) {
            return false;
        }
        return budget->can_start(static_cast<int>(active.size()));
    }

    [[nodiscard]] std::vector<SplitCandidate> active_candidates() const {
        std::vector<SplitCandidate> candidates;
        candidates.reserve(active.size());
        for (const auto& transfer : active) {
            const TaskState& task = states[transfer->task_index];
            candidates.push_back(
                SplitCandidate{transfer->task_index,
                               task.range.offset + transfer->done_base + transfer->written,
                               task.range.offset + task.range.length});
        }
        return candidates;
    }

    // S7b D2 second half: a decision is applied only when the donor is a live transfer whose
    // headers are complete and whose split point lies strictly inside its current remaining range.
    // Everything else is silently ignored; the policy owns the min-piece/ETA rules.
    [[nodiscard]] std::optional<SplitTarget> validated_split(const SplitDecision& decision) const {
        if (decision.donor >= states.size()) {
            return std::nullopt;
        }
        Transfer* transfer = active_transfer(decision.donor);
        if (transfer == nullptr || !transfer->headers_complete || transfer->error_status != 0) {
            return std::nullopt;
        }
        if (!transfer->mismatch.empty() || !transfer->io_error.empty() || transfer->paused ||
            transfer->split_truncated) {
            return std::nullopt;
        }
        const TaskState& task = states[decision.donor];
        const std::int64_t position = task.range.offset + transfer->done_base + transfer->written;
        const std::int64_t end = task.range.offset + task.range.length;
        if (decision.split_at <= position || decision.split_at >= end) {
            return std::nullopt;
        }
        return SplitTarget{decision.donor, decision.split_at, transfer};
    }

    // S7b D3: lower the donor's write limit and shrink its range; append the new tail task. The
    // donor's in-flight request is not cancelled: it stops at the limit and judge_transfer counts
    // that short write as completed.
    void apply_split(const SplitTarget& target) {
        target.transfer->limit = target.split_at;
        TaskState& donor = states[target.donor];
        const std::int64_t donor_end = donor.range.offset + donor.range.length;
        const std::int64_t new_length = target.split_at - donor.range.offset;
        donor.range.length = new_length;
        if (donor.high_water > new_length) {
            donor.high_water = new_length;
        }
        if (donor.done > new_length) {
            donor.done = new_length;
        }
        const std::int64_t tail_length = donor_end - target.split_at;
        states.emplace_back(
            Segment{target.split_at, tail_length}, 0, make_retry_policy(options->retry));
        layout_dirty = true;
        // A split grows the task set: the storm ceiling must not shrink just because the initial
        // plan had fewer tasks (S7b D5).
        engine.max_retries = std::max(
            engine.max_retries,
            std::max(kMinRetryStormCap, kRetryStormFactor * static_cast<int>(states.size())));
        split_policy->on_split_applied();
    }

    // Called once per loop turn. Reports positions to the policy, then asks it for one decision.
    // Returns false only when the forced checkpoint after a split could not flush the data.
    bool consider_split() {
        if (split_policy == nullptr) {
            return true;
        }
        for (const auto& transfer : active) {
            const TaskState& task = states[transfer->task_index];
            split_policy->on_progress(transfer->task_index,
                                      task.range.offset + transfer->done_base + transfer->written);
        }
        if (!can_consider_split()) {
            return true;
        }
        const std::vector<SplitCandidate> candidates = active_candidates();
        const std::optional<SplitDecision> decision =
            split_policy->consider(candidates, budget->can_start(static_cast<int>(active.size())));
        if (!decision.has_value()) {
            return true;
        }
        const std::optional<SplitTarget> target = validated_split(*decision);
        if (!target.has_value()) {
            return true;
        }
        apply_split(*target);
        if (checkpoint() == CheckpointResult::data_flush_failed) {
            fatal_flush_failure = true;
            return false;
        }
        return true;
    }

    // Starts every task that is ready and fits the budget. Returns false when a transfer could not
    // be created (setup_failed).
    bool start_ready() {
        const auto now = std::chrono::steady_clock::now();
        for (std::size_t index = 0; index < states.size(); ++index) {
            TaskState& task = states[index];
            if (task.done >= task.range.length) {
                continue;
            }
            if (task.retry_pending && now < task.retry_at) {
                continue;
            }
            if (is_active(index)) {
                continue;
            }
            if (!budget->can_start(static_cast<int>(active.size()))) {
                return true;
            }
            const SegmentTask planned{task.range, task.done};
            auto transfer = start_transfer(multi,
                                           *options,
                                           *probe,
                                           *storage,
                                           total,
                                           headers,
                                           proxy_headers,
                                           progress_state,
                                           by_handle,
                                           index,
                                           planned,
                                           task.done,
                                           !if_range.empty() && task.done > 0);
            if (transfer == nullptr) {
                setup_failed = true;
                setup_error = "failed to start the segmented transfer";
                return false;
            }
            task.retry_pending = false;
            active.push_back(std::move(transfer));
            if (split_policy != nullptr) {
                split_policy->on_started(index, task.range.offset + task.done);
            }
        }
        return true;
    }

    CheckpointResult checkpoint() {
        if (!checkpoint_enabled) {
            return CheckpointResult::published;
        }
        const std::int64_t done_now = current_progress();
        if (!layout_dirty && done_now == checkpointed_bytes) {
            // Nothing new is durable since the last sidecar: skip the fsync. A split sets
            // layout_dirty, so the new offset layout is published even when no byte moved.
            return CheckpointResult::published;
        }
        std::string error;
        const ResumeState state = build_checkpoint_state(*options, *probe, total, states, active);
        const CheckpointResult result =
            publish_resume_checkpoint(*storage, sidecar_path, state, error);
        if (result == CheckpointResult::published) {
            checkpointed_bytes = done_now;
            layout_dirty = false;
            checkpoint_error.clear();
            // A retry may only resume from a published checkpoint (alignment B). Keep the exact
            // `done` the sidecar now carries, not the in-memory offset. The sidecar is sorted by
            // offset, so the back-mapping must use the same permutation (S7b D4).
            const std::vector<std::size_t> order = sorted_task_order(states);
            for (std::size_t position = 0; position < order.size(); ++position) {
                states[order[position]].durable_done = state.segments[position].done;
            }
        } else {
            checkpoint_error = std::move(error);
        }
        return result;
    }

    // Progress is reported from this thread at most every 100 ms; a 1-byte per-callback update
    // would make the UI the bottleneck of the download.
    void report(bool force) {
        if (on_progress == nullptr) {
            return;
        }
        const auto now = std::chrono::steady_clock::now();
        if (!force && now - last_report < 100ms) {
            return;
        }
        last_report = now;
        DownloadProgress update;
        update.bytes_written = current_progress();
        update.total_bytes = total;
        on_progress(update);
    }

    void fold_active() {
        for (auto& transfer : active) {
            states[transfer->task_index].done = transfer->done_base + transfer->written;
            if (transfer->added) {
                curl_multi_remove_handle(multi, transfer->easy.get());
                transfer->added = false;
            }
            by_handle.erase(transfer->easy.get());
        }
        active.clear();
    }

    void collect_finished(std::vector<Transfer*>& finished) const {
        int queued = 0;
        while (const CURLMsg* message = curl_multi_info_read(multi, &queued)) {
            if (message->msg != CURLMSG_DONE) {
                continue;
            }
            const auto iterator = by_handle.find(message->easy_handle);
            if (iterator == by_handle.end()) {
                continue;
            }
            Transfer& transfer = *iterator->second;
            // libcurl's CURLMsg::data is a union by design; `result` is the documented member after
            // CURLMSG_DONE and has no variant equivalent.
            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-union-access): documented union member
            transfer.result = message->data.result;
            curl_multi_remove_handle(multi, message->easy_handle);
            transfer.added = false;
            finished.push_back(&transfer);
        }
    }

    // Folds every finished transfer and judges it. Returns false when a verdict aborts the run.
    bool process_finished(const std::vector<Transfer*>& finished) {
        // The bytes a finished attempt accepted are on disk even if another verdict aborts the
        // download. Fold every finished transfer before any of them leaves the active list.
        for (Transfer* transfer : finished) {
            states[transfer->task_index].done = transfer->done_base + transfer->written;
        }
        for (Transfer* transfer : finished) {
            if (transfer->resume_invalidated) {
                resume_invalidated = true;
            }
            TaskState& task = states[transfer->task_index];
            const Verdict verdict = judge_transfer(engine, task, *transfer);
            if (verdict.kind == VerdictKind::completed) {
                if (split_policy != nullptr) {
                    split_policy->on_finished(transfer->task_index);
                }
                continue;
            }
            if (verdict.kind == VerdictKind::retry) {
                if (split_policy != nullptr) {
                    split_policy->on_retry_pending(transfer->task_index, task.retry_at);
                }
                continue;
            }
            abort_verdict = verdict;
            return false;
        }
        return true;
    }

    // A transfer that received no byte for its stall timeout is finished here: libcurl has no
    // per-transfer low-speed abort any more (S6c P2). judge_transfer then retries it with the
    // normal budget, even while the other ranges keep streaming.
    void expire_stalled(std::vector<Transfer*>& finished) {
        for (auto& transfer : active) {
            if (!transfer->added || transfer->paused || !transfer->stall.expired()) {
                continue;
            }
            curl_multi_remove_handle(multi, transfer->easy.get());
            transfer->added = false;
            transfer->result = CURLE_OPERATION_TIMEDOUT;
            finished.push_back(transfer.get());
        }
    }

    // Resume every transfer whose limiter deadline has passed. Called once per loop turn, before
    // curl_multi_perform, never from the write callback.
    void refresh_pauses() {
        const auto now = std::chrono::steady_clock::now();
        for (auto& transfer : active) {
            if (!transfer->paused) {
                continue;
            }
            transfer->stall.note_paused();
            if (now < transfer->pause_until) {
                continue;
            }
            // Clear the flag BEFORE resuming: curl_easy_pause may invoke the callback
            // synchronously, and a second PAUSE from it must win (S6c P1).
            transfer->paused = false;
            static_cast<void>(curl_easy_pause(transfer->easy.get(), CURLPAUSE_CONT));
        }
    }

    void remove_finished(const std::vector<Transfer*>& finished) {
        for (Transfer* transfer : finished) {
            by_handle.erase(transfer->easy.get());
            std::erase_if(
                active, [transfer](const auto& candidate) { return candidate.get() == transfer; });
        }
    }

    // Called once per loop turn, never from the write callback: bytes that an active transfer has
    // already accepted count as download-wide progress even before its attempt ends. That keeps the
    // no-progress wall and the storm budget from firing while other segments are streaming.
    void note_progress() {
        const auto now = std::chrono::steady_clock::now();
        const std::int64_t progress_now = current_progress();
        if (progress_now > last_seen_progress) {
            last_seen_progress = progress_now;
            budget->on_progress();
            apply_connection_limit();
        }
        if (progress_now > engine.progress_high_water) {
            engine.progress_high_water = progress_now;
        }
        if (engine.progress_high_water - engine.progress_mark >=
            engine.retry.progress_reset_bytes) {
            engine.progress_mark = engine.progress_high_water;
            reset_storm_budget(engine, now);
            // The per-task wall is a layer-1 budget, but a retry must not die while the download
            // as a whole is still moving (the specified WallDoesNotFireWhileOtherSegmentsStream
            // case). Only the wall moves; attempt/wait budgets stay per task.
            for (TaskState& task : states) {
                task.policy.note_download_progress();
            }
        }
    }

    void apply_connection_limit() {
        const auto limit = static_cast<long>(budget->limit());
        if (limit == applied_limit) {
            return;
        }
        applied_limit = limit;
        static_cast<void>(curl_multi_setopt(multi, CURLMOPT_MAX_HOST_CONNECTIONS, applied_limit));
        static_cast<void>(curl_multi_setopt(multi, CURLMOPT_MAX_TOTAL_CONNECTIONS, applied_limit));
    }

    // One checkpoint for the whole finished batch. A retry may only resume from data a checkpoint
    // made durable, so the retry offset is fixed after the publish, never from the in-memory end of
    // the failed attempt (alignment B). Returns false on a fatal data flush failure.
    bool checkpoint_after_batch(const std::vector<Transfer*>& finished) {
        if (finished.empty()) {
            return true;
        }
        if (checkpoint() == CheckpointResult::data_flush_failed) {
            fatal_flush_failure = true;
            return false;
        }
        for (TaskState& task : states) {
            if (task.retry_pending) {
                task.done = checkpoint_enabled ? task.durable_done : 0;
            }
        }
        return true;
    }

    bool periodic_checkpoint() {
        const auto now = std::chrono::steady_clock::now();
        if (now < next_checkpoint) {
            return true;
        }
        next_checkpoint = now + checkpoint_interval;
        if (checkpoint() == CheckpointResult::data_flush_failed) {
            fatal_flush_failure = true;
            return false;
        }
        return true;
    }

    [[nodiscard]] bool is_stuck() const {
        if (running != 0 || !active.empty()) {
            return false;
        }
        // A task the budget has not started yet is not stuck: the next loop turn starts it.
        // Since S7b D5 the local budget follows `options.connections`, so a resumed split layout
        // can legitimately have more tasks than workers.
        return !any_task_pending(states) && !has_waiting_task();
    }

    // The next loop wake-up is the nearest of: the 50 ms cancellation slice while transfers run,
    // the nearest retry deadline, and the nearest rate-limiter pause.
    [[nodiscard]] int next_poll_timeout() const {
        int timeout = running == 0 ? nearest_retry_timeout(states) : 50;
        const auto now = std::chrono::steady_clock::now();
        for (const auto& transfer : active) {
            if (!transfer->paused) {
                continue;
            }
            const auto left =
                std::chrono::ceil<std::chrono::milliseconds>(transfer->pause_until - now).count();
            timeout = std::min(timeout, static_cast<int>(std::clamp<std::int64_t>(left, 1, 500)));
        }
        return timeout;
    }

    void poll() const {
        static_cast<void>(curl_multi_poll(multi, nullptr, 0, next_poll_timeout(), nullptr));
    }
};

enum class LoopExit {
    done,
    cancelled,
    setup_failed,
    multi_error,
    aborted,
    fatal_flush,
    stuck,
};

LoopExit run_event_loop(Session& session) {
    while (true) {
        if (session.cancelled()) {
            return LoopExit::cancelled;
        }
        if (!session.start_ready()) {
            return LoopExit::setup_failed;
        }
        if (session.all_done()) {
            return LoopExit::done;
        }

        session.refresh_pauses();
        const CURLMcode multi_code = curl_multi_perform(session.multi, &session.running);
        if (multi_code != CURLM_OK) {
            session.multi_error = curl_multi_strerror(multi_code);
            return LoopExit::multi_error;
        }

        std::vector<Transfer*> finished;
        session.collect_finished(finished);
        session.expire_stalled(finished);
        const bool keep_going = session.process_finished(finished);
        session.remove_finished(finished);
        if (!keep_going) {
            session.fold_active();
            return LoopExit::aborted;
        }

        session.report(false);
        session.note_progress();
        if (!session.checkpoint_after_batch(finished)) {
            return LoopExit::fatal_flush;
        }
        if (!session.periodic_checkpoint()) {
            return LoopExit::fatal_flush;
        }
        // S7b: one decision per loop turn, after the regular checkpoint. A split forces its own
        // checkpoint immediately so the new layout is durable before any more bytes move.
        if (!session.consider_split()) {
            return LoopExit::fatal_flush;
        }
        if (session.all_done()) {
            return LoopExit::done;
        }
        if (session.is_stuck()) {
            return LoopExit::stuck;
        }
        session.poll();
    }
}

// Maps the event loop exit and the abort verdict onto the caller-visible failure. Returns nullopt
// only when every range is complete, so the success path can finalize the file. Keeping this out of
// run_segmented holds both functions below the cognitive-complexity gate (S6b2 alignment E).
std::optional<SegmentedOutcome> failure_outcome(Session& session, LoopExit exit) {
    SegmentedOutcome outcome;
    DownloadSummary& summary = outcome.summary;
    summary.bytes_written = session.current_progress();

    // Cancel, transport/disk failures and a terminal retry verdict keep the partial file, so
    // publish whatever is durable before returning. The pre-S6b2 engine checkpointed every finished
    // segment; without this, a terminal verdict would lose the last attempt's bytes. A data flush
    // failure is terminal: the sidecar must not claim those bytes.
    const bool cancelled_now = session.cancelled();
    const bool write_failed = session.abort_verdict.kind == VerdictKind::io;
    const bool retry_exhausted = session.abort_verdict.kind == VerdictKind::terminal;
    if (!session.fatal_flush_failure && (cancelled_now || write_failed || retry_exhausted ||
                                         !session.multi_error.empty() || session.setup_failed)) {
        if (session.checkpoint() == CheckpointResult::data_flush_failed) {
            session.fatal_flush_failure = true;
        }
    }

    if (cancelled_now && !session.fatal_flush_failure) {
        summary.http.error = HttpError::aborted;
        summary.message = "download cancelled";
        return outcome;
    }
    if (session.fatal_flush_failure) {
        summary.http.error = HttpError::io;
        summary.message = session.checkpoint_error.empty() ? "cannot flush the downloaded data"
                                                           : session.checkpoint_error;
        return outcome;
    }
    if (!session.multi_error.empty()) {
        summary.http.error = HttpError::internal;
        summary.message = session.multi_error;
        return outcome;
    }
    if (session.setup_failed) {
        summary.http.error = HttpError::internal;
        summary.message = std::move(session.setup_error);
        return outcome;
    }
    if (write_failed) {
        summary.http.error = HttpError::io;
        summary.message = std::move(session.abort_verdict.message);
        return outcome;
    }
    if (session.abort_verdict.kind == VerdictKind::fallback) {
        outcome.resume_invalidated = session.resume_invalidated;
        outcome.fallback_reason = std::move(session.abort_verdict.message);
        return outcome;
    }
    if (session.abort_verdict.kind == VerdictKind::terminal) {
        summary.http.error = session.abort_verdict.error;
        summary.http.response.status = session.abort_verdict.status;
        summary.message = std::move(session.abort_verdict.message);
        return outcome;
    }
    if (exit == LoopExit::stuck || !all_tasks_done(session.states)) {
        summary.http.error = HttpError::internal;
        summary.message = "a segment did not finish";
        return outcome;
    }
    return std::nullopt;
}

bool validate_plan(const std::vector<SegmentTask>& tasks,
                   const ProbeResult& probe,
                   std::int64_t& total,
                   std::int64_t& base_done,
                   bool& resumed,
                   std::string& error) {
    for (const SegmentTask& task : tasks) {
        if (task.range.offset < 0 || task.range.length < 0 || task.done < 0 ||
            task.done > task.range.length) {
            error = "invalid segment task";
            return false;
        }
        total += task.range.length;
        base_done += task.done;
        resumed = resumed || task.done > 0;
    }
    if (probe.content_length >= 0 && total != probe.content_length) {
        error = "the segment plan does not cover the probed size";
        return false;
    }
    return true;
}

} // namespace

SegmentedOutcome run_segmented(const DownloadOptions& options,
                               const ProbeResult& probe,
                               const std::vector<SegmentTask>& tasks,
                               const ProgressCallback& on_progress,
                               const std::atomic<bool>* cancel,
                               const SegmentedSettings& settings) {
    SegmentedOutcome outcome;
    DownloadSummary& summary = outcome.summary;

    // A resumed attempt must never truncate: the bytes already on disk are the whole point.
    std::int64_t total = 0;
    std::int64_t base_done = 0;
    bool resumed = false;
    std::string plan_error;
    if (!validate_plan(tasks, probe, total, base_done, resumed, plan_error)) {
        summary.http.error = HttpError::internal;
        summary.message = std::move(plan_error);
        return outcome;
    }

    std::string filesystem_error;
    if (!ensure_parent_directory(options.output_path, filesystem_error)) {
        summary.http.error = HttpError::io;
        summary.message = std::move(filesystem_error);
        return outcome;
    }

    const std::unique_ptr<IStorage> storage =
        settings.storage_factory != nullptr ? settings.storage_factory() : make_platform_storage();
    if (storage == nullptr) {
        summary.http.error = HttpError::internal;
        summary.message = "storage allocation failed";
        return outcome;
    }
    const OpenMode mode = resumed ? OpenMode::read_write : OpenMode::read_write_truncate;
    const StorageResult opened = storage->open(options.output_path, mode);
    if (!opened.ok()) {
        summary.http.error = HttpError::io;
        summary.message = storage_failure("cannot open " + options.output_path, opened);
        return outcome;
    }

    const StorageResult preallocated = storage->preallocate(total);
    if (storage_error_is_fatal(preallocated.error)) {
        summary.http.error = HttpError::io;
        summary.message = storage_failure("cannot reserve space", preallocated);
        return outcome;
    }

    const MultiHandle multi{curl_multi_init()};
    if (!multi) {
        summary.http.error = HttpError::internal;
        summary.message = "libcurl multi handle allocation failed";
        return outcome;
    }

    // If-Range makes a server that changed the representation answer 200 instead of a stale 206;
    // the status check then turns that into a resume invalidation or a fallback instead of a
    // mixed-version file.
    const std::string if_range = select_if_range(probe.etag, probe.last_modified);
    std::map<std::string, std::string> request_headers = options.headers;
    if (!if_range.empty()) {
        request_headers["If-Range"] = if_range;
    }

    // One list shared by every easy handle; it must outlive all transfers.
    const std::optional<HeaderList> outgoing_headers = make_header_list(request_headers);
    const std::optional<HeaderList> proxy_headers = make_proxy_header_list(request_headers);
    if (!outgoing_headers.has_value() || !proxy_headers.has_value()) {
        summary.http.error = HttpError::internal;
        summary.message = "failed to build request headers";
        return outcome;
    }

    // The budget is the real gate on concurrency; the multi connection limits below are only a
    // safety belt. It follows the caller's requested connections, not the plan size: a resumed
    // split layout may have more tasks than connections (S7b D5).
    ConnectionBudget local_budget{std::clamp(options.connections, 1, kMaxConnections)};
    ConnectionBudget& budget =
        settings.connection_budget != nullptr ? *settings.connection_budget : local_budget;

    Session session;
    session.options = &options;
    session.probe = &probe;
    session.on_progress = on_progress;
    session.cancel = cancel;
    session.checkpoint_interval = settings.checkpoint_interval;
    session.multi = multi.get();
    session.storage = storage.get();
    session.headers = outgoing_headers->get();
    session.proxy_headers = proxy_headers->get();
    session.budget = &budget;
    session.split_policy = settings.split_policy;
    session.total = total;
    session.base_done = base_done;
    session.if_range = if_range;
    // Without a strong validator a later run cannot prove byte identity, so writing a sidecar would
    // only produce a file the next run must reject.
    session.checkpoint_enabled = !if_range.empty() && !tasks.empty();
    session.sidecar_path =
        session.checkpoint_enabled ? resume_sidecar_path(options.output_path) : std::string{};
    session.progress_state.cancel = cancel;
    session.checkpointed_bytes = base_done;
    session.applied_limit = static_cast<long>(budget.limit());
    session.engine.budget = &budget;
    session.engine.retry = options.retry;
    session.engine.cancel = cancel;
    session.engine.progress_high_water = base_done;
    session.engine.progress_mark = base_done;
    session.engine.last_global_progress = std::chrono::steady_clock::now();
    session.states.reserve(tasks.size());
    for (const SegmentTask& task : tasks) {
        session.states.emplace_back(task.range, task.done, make_retry_policy(options.retry));
    }
    session.engine.max_retries =
        std::max(kMinRetryStormCap, kRetryStormFactor * static_cast<int>(session.states.size()));
    session.active.reserve(tasks.size());
    session.last_report = std::chrono::steady_clock::now();
    session.last_seen_progress = session.current_progress();
    session.next_checkpoint = std::chrono::steady_clock::now() + settings.checkpoint_interval;

    session.apply_connection_limit();
    if (!session.start_ready()) {
        session.fold_active();
        summary.http.error = HttpError::internal;
        summary.message = std::move(session.setup_error);
        return outcome;
    }
    summary.connections = static_cast<int>(session.active.size());

    const LoopExit exit = run_event_loop(session);

    if (!session.active.empty()) {
        session.fold_active();
    }
    if (auto failure = failure_outcome(session, exit)) {
        return std::move(*failure);
    }
    summary.bytes_written = session.current_progress();

    // Synthesise the response from the probe: the individual 206s describe the same representation
    // that the caller asked for, and a 206 status is what a range-capable server answered.
    const StorageResult flushed = storage->flush();
    if (!flushed.ok()) {
        summary.http.error = HttpError::io;
        summary.message = storage_failure("cannot flush the downloaded file", flushed);
        return outcome;
    }
    static_cast<void>(storage->close());

    if (session.checkpoint_enabled) {
        // The output is complete; a stale sidecar would only make the next run re-verify it. A
        // failure here is not fatal: the next run deletes it through the "already complete" path.
        forget_sidecar_after_success(session.sidecar_path, cancel);
    }

    summary.http.error = HttpError::none;
    summary.http.response.status = 206;
    summary.http.response.content_length = total;
    summary.http.response.effective_url = probe.effective_url;
    summary.http.response.etag = probe.etag;
    summary.http.response.last_modified = probe.last_modified;
    summary.http.response.accept_ranges = probe.accept_ranges;
    summary.http.response.content_type = probe.content_type;
    summary.http.response.content_disposition = probe.content_disposition;
    if (total > 0) {
        summary.http.response.content_range =
            "bytes 0-" + std::to_string(total - 1) + "/" + std::to_string(total);
    }
    summary.bytes_written = total;
    session.report(true);
    return outcome;
}

} // namespace flowget::detail
