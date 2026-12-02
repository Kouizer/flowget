#include <flowget/http_client.h>

#include "curl_common.h"
#include "stall_guard.h"

#include <array>
#include <charconv>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>

#include <curl/curl.h>

namespace flowget {
namespace {

struct RequestContext {
    const BodySink* sink = nullptr;
    const std::atomic<bool>* cancel = nullptr;
    const std::function<void(const HttpResponse&)>* on_response = nullptr;
    std::map<std::string, std::string> headers;
    std::int64_t bytes_received = 0;
    long status = 0;
    bool response_announced = false;
    // No header or body byte for `stall_timeout` aborts the transfer. Header callbacks alone count:
    // a server that sends headers and then goes silent is stalled just like one that never answers.
    std::optional<detail::StallGuard> stall;
};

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

std::int64_t parse_content_length(const std::map<std::string, std::string>& headers) {
    const auto iterator = headers.find("content-length");
    if (iterator == headers.end()) {
        return -1;
    }
    std::int64_t value = -1;
    const std::string& text = iterator->second;
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
    if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size()) {
        return -1;
    }
    return value;
}

// Fills the header-only view of a response. The effective URL and the final Content-Length are only
// known after the transfer, so the callback sees what the headers already prove.
HttpResponse response_from_headers(const RequestContext& context) {
    HttpResponse response;
    response.status = context.status;
    response.content_length = parse_content_length(context.headers);
    response.etag = detail::header_value(context.headers, "etag");
    response.last_modified = detail::header_value(context.headers, "last-modified");
    response.accept_ranges = detail::header_value(context.headers, "accept-ranges");
    response.content_range = detail::header_value(context.headers, "content-range");
    response.content_type = detail::header_value(context.headers, "content-type");
    response.content_disposition = detail::header_value(context.headers, "content-disposition");
    response.retry_after = detail::header_value(context.headers, "retry-after");
    return response;
}

// Redirects and informational responses are not the resource; only the response that carries the
// body may reach on_response.
bool is_final_response(long status) {
    return status >= 200 && (status < 300 || status >= 400);
}

std::size_t on_header(char* buffer, std::size_t size, std::size_t count, void* userdata) {
    auto* context = static_cast<RequestContext*>(userdata);
    const std::size_t total = size * count;
    if (context->stall.has_value()) {
        context->stall->note_activity();
    }
    const std::string_view line{buffer, total};

    // A new status line starts the headers of a new response (redirect chain): keep only the final
    // response's headers, because those describe the body we are writing.
    if (line.starts_with("HTTP/")) {
        context->headers.clear();
        context->status = parse_status_line(line);
        context->response_announced = false;
        return total;
    }

    if (line == "\r\n") {
        if (!context->response_announced && context->on_response != nullptr &&
            is_final_response(context->status)) {
            context->response_announced = true;
            (*context->on_response)(response_from_headers(*context));
        }
        return total;
    }

    const std::size_t colon = line.find(':');
    if (colon == std::string_view::npos) {
        return total;
    }

    const std::string key = detail::lowercase(detail::trim(line.substr(0, colon)));
    const std::string value{detail::trim(line.substr(colon + 1))};
    if (!key.empty() && context->headers.find(key) == context->headers.end()) {
        context->headers.emplace(key, value);
    }
    return total;
}

// libcurl's curl_write_callback fixes the first parameter as `char*`; the body is only read here.
// NOLINTNEXTLINE(readability-non-const-parameter): required by the libcurl callback signature
std::size_t on_body(char* buffer, std::size_t size, std::size_t count, void* userdata) {
    auto* context = static_cast<RequestContext*>(userdata);
    const std::size_t total = size * count;
    if (context->stall.has_value()) {
        context->stall->note_activity();
    }
    if (context->sink == nullptr) {
        return total;
    }
    // libcurl hands the body over as char*; BodySink takes std::byte* because the bytes are opaque.
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): C callback boundary
    const auto* bytes = reinterpret_cast<const std::byte*>(buffer);
    const SinkOutcome outcome = (*context->sink)(bytes, total);
    if (outcome.status != SinkStatus::accepted) {
        // No sink produces `pause` yet; honouring the pause comes with the rate-limiter commit.
        // Returning a short count aborts the transfer (CURLE_WRITE_ERROR).
        return 0;
    }
    context->bytes_received += static_cast<std::int64_t>(total);
    return total;
}

int on_progress(void* userdata,
                curl_off_t /*dltotal*/,
                curl_off_t /*dlnow*/,
                curl_off_t /*ultotal*/,
                curl_off_t /*ulnow*/) {
    auto* context = static_cast<RequestContext*>(userdata);
    if (context->cancel != nullptr && context->cancel->load(std::memory_order_relaxed)) {
        return 1;
    }
    return 0;
}

// Turns the finished easy handle into the caller-visible result. Kept out of get() so the transfer
// loop and this assembly stay below the cognitive-complexity gate (S6c).
HttpResult finish_result(CURL* handle,
                         CURLcode transfer_code,
                         const RequestContext& context,
                         bool cancelled,
                         const char* error_buffer) {
    HttpResult result;
    result.curl_code = static_cast<int>(transfer_code);

    long status = 0;
    static_cast<void>(curl_easy_getinfo(handle, CURLINFO_RESPONSE_CODE, &status));
    result.response.status = status;

    curl_off_t content_length = -1;
    static_cast<void>(
        curl_easy_getinfo(handle, CURLINFO_CONTENT_LENGTH_DOWNLOAD_T, &content_length));
    result.response.content_length = static_cast<std::int64_t>(content_length);

    char* effective_url = nullptr;
    static_cast<void>(curl_easy_getinfo(handle, CURLINFO_EFFECTIVE_URL, &effective_url));
    if (effective_url != nullptr) {
        result.response.effective_url = effective_url;
    }

    result.response.etag = detail::header_value(context.headers, "etag");
    result.response.last_modified = detail::header_value(context.headers, "last-modified");
    result.response.accept_ranges = detail::header_value(context.headers, "accept-ranges");
    result.response.content_range = detail::header_value(context.headers, "content-range");
    result.response.content_type = detail::header_value(context.headers, "content-type");
    result.response.content_disposition =
        detail::header_value(context.headers, "content-disposition");
    result.response.retry_after = detail::header_value(context.headers, "retry-after");

    if (transfer_code == CURLE_OK) {
        if (status >= 400) {
            result.error = HttpError::http_status;
            result.message = "HTTP status " + std::to_string(status);
        }
        return result;
    }

    if (cancelled &&
        (transfer_code == CURLE_WRITE_ERROR || transfer_code == CURLE_ABORTED_BY_CALLBACK)) {
        result.error = HttpError::aborted;
        result.message = "transfer cancelled";
        return result;
    }

    result.error = detail::map_curl_error(transfer_code);
    if (error_buffer[0] != '\0') {
        result.message = error_buffer;
    } else {
        result.message = curl_easy_strerror(transfer_code);
    }
    return result;
}

class CurlTransport final : public HttpTransport {
public:
    CurlTransport() {
        detail::ensure_global_init();
    }

    HttpResult get(const HttpRequest& request,
                   const BodySink& sink,
                   const std::atomic<bool>* cancel) override {
        HttpResult result;
        RequestContext context;
        context.sink = &sink;
        context.cancel = cancel;
        context.on_response = request.on_response ? &request.on_response : nullptr;
        if (request.stall_timeout > std::chrono::milliseconds::zero()) {
            context.stall.emplace(request.stall_timeout);
        }

        const detail::MultiHandle multi{curl_multi_init()};
        const detail::EasyHandle easy{curl_easy_init()};
        if (!multi || !easy) {
            result.error = HttpError::internal;
            result.message = "libcurl handle allocation failed";
            return result;
        }

        std::optional<detail::HeaderList> outgoing_headers =
            detail::make_header_list(request.headers);
        if (!outgoing_headers.has_value()) {
            result.error = HttpError::internal;
            result.message = "failed to build request headers";
            return result;
        }

        std::array<char, CURL_ERROR_SIZE> error_buffer{};
        CURL* handle = easy.get();
        if (!detail::configure_easy(
                handle, request, error_buffer.data(), outgoing_headers->get())) {
            result.error = HttpError::internal;
            result.message = "invalid byte range";
            return result;
        }
        curl_easy_setopt(handle, CURLOPT_WRITEFUNCTION, on_body);
        curl_easy_setopt(handle, CURLOPT_WRITEDATA, &context);
        curl_easy_setopt(handle, CURLOPT_HEADERFUNCTION, on_header);
        curl_easy_setopt(handle, CURLOPT_HEADERDATA, &context);
        curl_easy_setopt(handle, CURLOPT_NOPROGRESS, 0L);
        curl_easy_setopt(handle, CURLOPT_XFERINFOFUNCTION, on_progress);
        curl_easy_setopt(handle, CURLOPT_XFERINFODATA, &context);

        if (curl_multi_add_handle(multi.get(), handle) != CURLM_OK) {
            result.error = HttpError::internal;
            result.message = "failed to register the transfer";
            return result;
        }

        int running = 0;
        CURLcode transfer_code = CURLE_OK;
        while (true) {
            // The loop checks cancellation itself: a PAUSE'd transfer may not invoke xferinfo, so
            // relying on the callback alone would delay Ctrl+C until the transfer resumed (S6c P5).
            if (cancel != nullptr && cancel->load(std::memory_order_relaxed)) {
                transfer_code = CURLE_ABORTED_BY_CALLBACK;
                break;
            }
            if (context.stall.has_value() && context.stall->expired()) {
                transfer_code = CURLE_OPERATION_TIMEDOUT;
                break;
            }
            const CURLMcode multi_code = curl_multi_perform(multi.get(), &running);
            if (multi_code != CURLM_OK) {
                result.error = HttpError::internal;
                result.message = curl_multi_strerror(multi_code);
                break;
            }
            if (running == 0) {
                break;
            }
            // 50 ms poll interval bounds cancellation latency without busy-waiting.
            static_cast<void>(curl_multi_poll(multi.get(), nullptr, 0, 50, nullptr));
        }

        int queued = 0;
        while (const CURLMsg* message = curl_multi_info_read(multi.get(), &queued)) {
            if (message->msg == CURLMSG_DONE) {
                // libcurl's CURLMsg::data is a union by design; `result` is the documented member
                // after CURLMSG_DONE and has no variant equivalent.
                // NOLINTNEXTLINE(cppcoreguidelines-pro-type-union-access): documented union member
                transfer_code = message->data.result;
            }
        }
        curl_multi_remove_handle(multi.get(), handle);

        // A transport-level multi failure already carries the error; otherwise assemble the result
        // from the easy handle.
        if (result.error != HttpError::none) {
            return result;
        }
        const bool cancelled = cancel != nullptr && cancel->load(std::memory_order_relaxed);
        return finish_result(handle, transfer_code, context, cancelled, error_buffer.data());
    }
};

} // namespace

std::unique_ptr<HttpTransport> make_curl_transport() {
    return std::make_unique<CurlTransport>();
}

} // namespace flowget
