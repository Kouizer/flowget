#include <flowget/http_filename.h>
#include <flowget/http_range.h>
#include <flowget/probe.h>

#include "exception_boundary.h"
#include "retry_input.h"
#include "retry_wait.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>

namespace flowget {
namespace {

constexpr const char* kFallbackFilename = "download.bin";
// libcurl delivers the body in chunks; this keeps a server that ignores `Range` from streaming a
// whole file into memory, without affecting the 1-byte 206 path.
constexpr std::int64_t kDefaultBodyLimit = std::int64_t{64} * 1024;

HttpRequest make_request(const ProbeOptions& options, HttpMethod method) {
    HttpRequest request;
    request.url = options.url;
    request.method = method;
    request.user_agent = options.user_agent;
    request.headers = options.headers;
    request.proxy = options.proxy;
    return request;
}

// Later answers win: the ranged GET describes the same resource right before the download, so its
// headers are fresher than the HEAD answer.
void apply_headers(ProbeResult& result, const HttpResponse& response) {
    if (!response.etag.empty()) {
        result.etag = response.etag;
    }
    if (!response.last_modified.empty()) {
        result.last_modified = response.last_modified;
    }
    if (!response.accept_ranges.empty()) {
        result.accept_ranges = response.accept_ranges;
    }
    if (!response.content_type.empty()) {
        result.content_type = response.content_type;
    }
    if (!response.content_disposition.empty()) {
        result.content_disposition = response.content_disposition;
    }
}

std::string effective_url_or(const HttpResponse& response, const ProbeOptions& options) {
    return response.effective_url.empty() ? options.url : response.effective_url;
}

enum class RangedAttemptOutcome {
    // The answer describes the resource (success, a bounded abort of an ignored Range, or 416).
    meaningful,
    // The policy gave up; the last failure is the probe outcome.
    failed,
    // Ctrl+C arrived during a backoff wait.
    cancelled,
};

struct RangedAttempt {
    HttpResult result;
    RangedAttemptOutcome outcome = RangedAttemptOutcome::failed;
};

// Only the authoritative ranged GET is retried (S6 plan §2): the HEAD in probe() is metadata and
// stays best-effort. A permanent answer (404, a first-request 403, ...) leaves the loop on the
// first failure, so the reported result is exactly what the single request produced before S6.
RangedAttempt fetch_ranged(HttpClient& client,
                           const HttpRequest& request,
                           std::int64_t limit,
                           const RetrySettings& retry,
                           bool prior_success,
                           const std::atomic<bool>* cancel) {
    RetryPolicy policy = make_retry_policy(retry);
    RangedAttempt attempt;
    for (;;) {
        std::int64_t accepted = 0;
        const BodySink sink = [&accepted, limit](const std::byte* /*data*/, std::size_t size) {
            accepted += static_cast<std::int64_t>(size);
            return accepted <= limit ? SinkOutcome::accept() : SinkOutcome::aborted();
        };
        attempt.result = client.get(request, sink, cancel);
        const bool cancelled = cancel != nullptr && cancel->load(std::memory_order_relaxed);
        // The sink only fails after the limit, so a non-cancelled write abort means "the server
        // ignored Range and we stopped it", not a real error.
        const bool sink_aborted =
            attempt.result.error == HttpError::aborted && !cancelled && accepted > limit;
        // 416 is a meaningful answer (the representation is empty or 0-0 lies outside it). The
        // transport reports every 4xx as http_status, so unwrap this one case here.
        const bool range_unsatisfiable =
            attempt.result.error == HttpError::http_status && attempt.result.response.status == 416;
        if (attempt.result.ok() || sink_aborted || range_unsatisfiable) {
            attempt.outcome = RangedAttemptOutcome::meaningful;
            return attempt;
        }

        const RetryInput input = detail::make_retry_input(attempt.result, prior_success, cancelled);
        const RetryDecision decision =
            policy.on_failure(input, attempt.result.response.retry_after);
        if (!decision.retry) {
            attempt.outcome = RangedAttemptOutcome::failed;
            return attempt;
        }
        const auto deadline = std::chrono::steady_clock::now() + decision.delay;
        if (!detail::wait_until(deadline, cancel)) {
            attempt.outcome = RangedAttemptOutcome::cancelled;
            return attempt;
        }
    }
}

} // namespace

const char* range_support_name(RangeSupport support) {
    switch (support) {
    case RangeSupport::unknown:
        return "unknown";
    case RangeSupport::supported:
        return "supported";
    case RangeSupport::ignored:
        return "ignored";
    case RangeSupport::unsatisfiable:
        return "unsatisfiable";
    }
    return "unknown";
}

namespace {

ProbeResult
probe_impl(HttpClient& client, const ProbeOptions& options, const std::atomic<bool>* cancel) {
    ProbeResult result;
    std::int64_t head_length = -1;

    // HEAD is an optimisation, never a requirement: signed URLs answer 403 to it, some servers
    // stall or drop it. Any failure is ignored and the ranged GET below still decides the probe
    // outcome.
    if (options.head_timeout_ms > 0) {
        HttpRequest head_request = make_request(options, HttpMethod::head);
        head_request.timeout_ms = options.head_timeout_ms;
        const HttpResult head = client.get(head_request, {}, cancel);
        if (head.ok() && head.response.status < 400) {
            result.head_used = true;
            apply_headers(result, head.response);
            head_length = head.response.content_length;
        }
        const bool cancelled = cancel != nullptr && cancel->load(std::memory_order_relaxed);
        if (cancelled) {
            result.error = HttpError::aborted;
            result.message = "probe cancelled";
            result.effective_url = options.url;
            return result;
        }
    }

    // The ranged GET is the authoritative request. The sink accepts a bounded prefix and then
    // returns false, which aborts the transfer with CURLE_WRITE_ERROR; that abort is expected and
    // handled below, since it is how a server without range support is detected cheaply.
    const std::int64_t limit = std::max<std::int64_t>(
        options.body_limit_bytes > 0 ? options.body_limit_bytes : kDefaultBodyLimit, 1);

    HttpRequest range_request = make_request(options, HttpMethod::get);
    range_request.headers["Range"] = "bytes=0-0";
    range_request.timeout_ms = options.range_timeout_ms;

    const RangedAttempt ranged =
        fetch_ranged(client, range_request, limit, options.retry, result.head_used, cancel);
    if (ranged.outcome == RangedAttemptOutcome::cancelled) {
        result.error = HttpError::aborted;
        result.message = "probe cancelled";
        result.effective_url = options.url;
        return result;
    }
    if (ranged.outcome == RangedAttemptOutcome::failed) {
        result.error = ranged.result.error;
        result.message = ranged.result.message.empty() ? http_error_name(ranged.result.error)
                                                       : ranged.result.message;
        result.status = ranged.result.response.status;
        result.effective_url = effective_url_or(ranged.result.response, options);
        result.retry_after = ranged.result.response.retry_after;
        return result;
    }

    const HttpResponse& response = ranged.result.response;
    result.status = response.status;
    result.retry_after = response.retry_after;
    apply_headers(result, response);
    result.effective_url = effective_url_or(response, options);

    if (response.status >= 400 && response.status != 416) {
        result.error = HttpError::http_status;
        result.message = "HTTP status " + std::to_string(response.status);
        return result;
    }

    switch (response.status) {
    case 206:
        result.range_support = RangeSupport::supported;
        break;
    case 200:
        result.range_support = RangeSupport::ignored;
        break;
    case 416:
        result.range_support = RangeSupport::unsatisfiable;
        break;
    default:
        result.range_support = RangeSupport::unknown;
        break;
    }

    // A 206 announces one byte through Content-Length, so the real size can only come from
    // Content-Range (or, failing that, from HEAD).
    const std::optional<ContentRange> range = parse_content_range(response.content_range);
    std::int64_t total = -1;
    if (response.status == 200) {
        total = response.content_length;
    }
    if (total < 0 && range.has_value()) {
        total = range->total;
    }
    if (total < 0) {
        total = head_length;
    }
    result.content_length = total;

    result.suggested_filename = filename_from_content_disposition(result.content_disposition);
    if (result.suggested_filename.empty()) {
        result.suggested_filename = filename_from_url(result.effective_url);
    }
    if (result.suggested_filename.empty()) {
        result.suggested_filename = kFallbackFilename;
    }
    return result;
}

} // namespace

// Exception boundary of the probe entry point (ADR-0002): the optional HEAD and the retried ranged
// GET are inside, but a thrown exception must never reach a C ABI consumer or the CLI.
ProbeResult
probe(HttpClient& client, const ProbeOptions& options, const std::atomic<bool>* cancel) {
    return detail::guard_entry([&] { return probe_impl(client, options, cancel); },
                               [](bool out_of_memory, const std::string& detail) {
                                   return detail::probe_failure(out_of_memory, detail);
                               });
}

} // namespace flowget
