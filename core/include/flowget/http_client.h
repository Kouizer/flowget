#ifndef FLOWGET_HTTP_CLIENT_H
#define FLOWGET_HTTP_CLIENT_H

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>

namespace flowget {

// Stable error taxonomy of the HTTP layer. The C ABI maps these onto `flowget_status`; nothing in
// core throws across a boundary (ADR-0002).
enum class HttpError {
    none = 0,
    invalid_url,
    connect,
    tls,
    timeout,
    aborted,
    http_status,
    io,
    internal,
};

const char* http_error_name(HttpError error);

enum class HttpMethod {
    get = 0,
    // HEAD: metadata only. Some servers answer 403/405 to HEAD (signed URLs that only allow GET) or
    // never answer at all, so callers must be able to fall back to GET without treating that as a
    // failure.
    head,
};

struct HttpResponse {
    long status = 0;
    // -1 when the server did not announce a length (chunked or connection-close framing).
    std::int64_t content_length = -1;
    std::string effective_url;
    std::string etag;
    std::string last_modified;
    std::string accept_ranges;
    // "Content-Range" of a 206/416 response, e.g. "bytes 0-0/12345" or "bytes */0"; empty when the
    // header was absent. Parsing lives in http_range.h.
    std::string content_range;
    std::string content_type;
    std::string content_disposition;
    // Raw `Retry-After` header value (delta-seconds or HTTP-date), empty when absent. Only the
    // transport fills it; parsing and the 60 s cap live in retry_policy.h.
    std::string retry_after;
};

struct HttpRequest {
    std::string url;
    HttpMethod method = HttpMethod::get;
    std::string user_agent = "FlowGet/0.1.0";
    // Extra request headers, e.g. "referer", "cookie", "authorization".
    std::map<std::string, std::string> headers;
    // Proxy override (S8d). Unset keeps libcurl's environment behaviour; an empty string disables
    // proxying even when http_proxy/https_proxy are set.
    std::optional<std::string> proxy;
    bool follow_redirects = true;
    // Hard limit for the whole transfer, redirects included. 0 keeps the transport defaults
    // (connect timeout + the stall guard). Used by probing, where a stalled server must not block.
    std::int64_t timeout_ms = 0;
    // Pin the request to HTTP/1.1 even when it carries no Range. The rate limiter sets this: HTTP/2
    // pause can buffer up to 10 MB per stream and would defeat throttling (S6 plan §9.3).
    bool http11_only = false;
    // libcurl receive buffer in bytes; 0 keeps the 256 KiB default. The rate limiter shrinks it so
    // a single callback cannot overshoot a slow bucket by many seconds of debt (S6c P1).
    std::size_t receive_buffer_size = 0;
    // No header or body byte for this long aborts the transfer with HttpError::timeout (S6c P2).
    // Deliberate rate-limiter pauses do not count. Zero disables the guard.
    std::chrono::milliseconds stall_timeout{90'000};
    // Optional byte range: `range_length` bytes starting at `range_start`. Both -1 means "no Range
    // header". `range_length == -1` with a non-negative `range_start` asks for the open-ended
    // suffix `bytes=start-`, which is what a single-stream resume sends. A ranged request is pinned
    // to HTTP/1.1 on a fresh connection. The segmented engine sets one closed range per connection.
    std::int64_t range_start = -1;
    std::int64_t range_length = -1;
    // Called once, when the final (non-redirect, non-1xx) response headers are complete and before
    // the first body byte. Fields that only libcurl knows after the transfer (`effective_url`)
    // are empty here. The callback must not throw; the body sink decides what to do with the bytes.
    std::function<void(const HttpResponse&)> on_response;
};

// Result of one body callback (S6 plan §9.4). `pause` means "not a single byte was taken" and is
// mapped onto CURL_WRITEFUNC_PAUSE by the transport; it must never be returned after writing part
// of the buffer, because libcurl re-delivers the whole chunk on resume.
enum class SinkStatus { accepted, abort, pause };

struct SinkOutcome {
    SinkStatus status = SinkStatus::accepted;
    // Only meaningful for `pause`: how long the engine should wait before continuing. Zero lets
    // the engine pick its own minimum slice.
    std::chrono::milliseconds pause_for{0};

    static SinkOutcome accept() {
        return SinkOutcome{};
    }

    static SinkOutcome aborted() {
        return SinkOutcome{SinkStatus::abort, std::chrono::milliseconds{0}};
    }

    static SinkOutcome paused(std::chrono::milliseconds duration) {
        return SinkOutcome{SinkStatus::pause, duration};
    }
};

// Body callback. Bytes are delivered in arrival order and are only valid for the duration of the
// call. There is deliberately no conversion from bool: every caller states accepted/abort/pause.
using BodySink = std::function<SinkOutcome(const std::byte* data, std::size_t size)>;

struct HttpResult {
    HttpError error = HttpError::none;
    // Raw libcurl code, kept for logs and bug reports. 0 when the request was never started.
    int curl_code = 0;
    std::string message;
    HttpResponse response;

    [[nodiscard]] bool ok() const {
        return error == HttpError::none;
    }
};

// The transport is an internal interface so that the underlying stack can be replaced without
// touching the download engine (ADR-0001). v1 ships exactly one implementation (libcurl multi).
class HttpTransport {
public:
    HttpTransport() = default;
    virtual ~HttpTransport() = default;
    HttpTransport(const HttpTransport&) = delete;
    HttpTransport& operator=(const HttpTransport&) = delete;
    HttpTransport(HttpTransport&&) = delete;
    HttpTransport& operator=(HttpTransport&&) = delete;

    // Performs one request synchronously on the calling thread. `cancel` is polled; when it turns
    // true the transfer aborts with HttpError::aborted within ~50 ms.
    virtual HttpResult
    get(const HttpRequest& request, const BodySink& sink, const std::atomic<bool>* cancel) = 0;
};

std::unique_ptr<HttpTransport> make_curl_transport();

// Thin facade over the transport; owns it. One instance can serve any number of sequential
// requests. Constructing it initializes libcurl once per process.
class HttpClient {
public:
    HttpClient();
    ~HttpClient();
    HttpClient(const HttpClient&) = delete;
    HttpClient& operator=(const HttpClient&) = delete;
    HttpClient(HttpClient&&) noexcept;
    HttpClient& operator=(HttpClient&&) noexcept;

    HttpResult get(const HttpRequest& request,
                   const BodySink& sink,
                   const std::atomic<bool>* cancel = nullptr);

private:
    std::unique_ptr<HttpTransport> transport_;
};

} // namespace flowget

#endif /* FLOWGET_HTTP_CLIENT_H */
