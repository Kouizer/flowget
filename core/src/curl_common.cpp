#include "curl_common.h"

#include <algorithm>
#include <cctype>
#include <limits>
#include <mutex>
#include <string>
#include <utility>

namespace flowget::detail {
namespace {

// Converts request.timeout_ms into a `long` without overflowing it on LLP64, where long is 32-bit.
long clamp_timeout(std::int64_t timeout_ms) {
    constexpr auto kMaxTimeout = static_cast<std::int64_t>(std::numeric_limits<long>::max());
    return static_cast<long>(std::min<std::int64_t>(timeout_ms, kMaxTimeout));
}

} // namespace

std::string lowercase(std::string_view text) {
    std::string result{text};
    std::transform(result.begin(), result.end(), result.begin(), [](unsigned char character) {
        return static_cast<char>(std::tolower(character));
    });
    return result;
}

std::string_view trim(std::string_view text) {
    const auto is_space = [](unsigned char character) { return std::isspace(character) != 0; };
    while (!text.empty() && is_space(static_cast<unsigned char>(text.front()))) {
        text.remove_prefix(1);
    }
    while (!text.empty() && is_space(static_cast<unsigned char>(text.back()))) {
        text.remove_suffix(1);
    }
    return text;
}

void ensure_global_init() {
    static std::once_flag flag;
    std::call_once(flag, [] { static_cast<void>(curl_global_init(CURL_GLOBAL_DEFAULT)); });
}

HttpError map_curl_error(CURLcode code) {
    switch (code) {
    case CURLE_OK:
        return HttpError::none;
    case CURLE_URL_MALFORMAT:
    case CURLE_UNSUPPORTED_PROTOCOL:
        return HttpError::invalid_url;
    case CURLE_COULDNT_RESOLVE_HOST:
    case CURLE_COULDNT_CONNECT:
    case CURLE_COULDNT_RESOLVE_PROXY:
    case CURLE_PROXY:
    case CURLE_GOT_NOTHING:
    case CURLE_PARTIAL_FILE:
    case CURLE_RECV_ERROR:
    case CURLE_SEND_ERROR:
        return HttpError::connect;
    case CURLE_OPERATION_TIMEDOUT:
        return HttpError::timeout;
    case CURLE_SSL_CONNECT_ERROR:
    case CURLE_PEER_FAILED_VERIFICATION:
    case CURLE_SSL_CERTPROBLEM:
    case CURLE_SSL_CIPHER:
    case CURLE_SSL_CACERT_BADFILE:
        return HttpError::tls;
    case CURLE_ABORTED_BY_CALLBACK:
    case CURLE_WRITE_ERROR:
        return HttpError::aborted;
    default:
        return HttpError::internal;
    }
}

std::string header_value(const std::map<std::string, std::string>& headers, std::string_view name) {
    const auto iterator = headers.find(lowercase(name));
    return iterator == headers.end() ? std::string{} : iterator->second;
}

namespace {

bool append_header(HeaderList& list, const std::string& name, const std::string& value) {
    std::string line{name};
    line.append(": ").append(value);
    // curl_slist_append takes ownership only on success; release first so a failed append frees
    // whatever was already built instead of leaking it.
    curl_slist* head = list.release();
    curl_slist* appended = curl_slist_append(head, line.c_str());
    if (appended == nullptr) {
        list.reset(head);
        return false;
    }
    list.reset(appended);
    return true;
}

bool is_proxy_authorization(std::string_view name) {
    return lowercase(name) == "proxy-authorization";
}

} // namespace

std::optional<HeaderList> make_header_list(const std::map<std::string, std::string>& headers) {
    HeaderList list;
    for (const auto& [name, value] : headers) {
        if (is_proxy_authorization(name)) {
            continue;
        }
        if (!append_header(list, name, value)) {
            return std::nullopt;
        }
    }
    return list;
}

std::optional<HeaderList>
make_proxy_header_list(const std::map<std::string, std::string>& headers) {
    HeaderList list;
    for (const auto& [name, value] : headers) {
        if (!is_proxy_authorization(name)) {
            continue;
        }
        if (!append_header(list, name, value)) {
            return std::nullopt;
        }
    }
    return list;
}

bool configure_easy(CURL* handle,
                    const HttpRequest& request,
                    char* error_buffer,
                    curl_slist* outgoing_headers,
                    curl_slist* proxy_headers) {
    const bool ranged = request.range_start >= 0 || request.range_length >= 0;
    if (ranged) {
        const bool open_ended = request.range_start >= 0 && request.range_length == -1;
        if (request.range_start < 0 || (!open_ended && request.range_length <= 0) ||
            (!open_ended && request.range_start > std::numeric_limits<std::int64_t>::max() -
                                                      (request.range_length - 1))) {
            return false;
        }
    }

    curl_easy_setopt(handle, CURLOPT_URL, request.url.c_str());
    if (request.method == HttpMethod::head) {
        curl_easy_setopt(handle, CURLOPT_NOBODY, 1L);
    }
    if (request.timeout_ms > 0) {
        curl_easy_setopt(handle, CURLOPT_TIMEOUT_MS, clamp_timeout(request.timeout_ms));
    }
    curl_easy_setopt(handle, CURLOPT_FOLLOWLOCATION, request.follow_redirects ? 1L : 0L);
    curl_easy_setopt(handle, CURLOPT_MAXREDIRS, 10L);
    // Byte offsets must refer to the payload, not to a compressed stream (ADR-0001).
    curl_easy_setopt(handle, CURLOPT_ACCEPT_ENCODING, "identity");
    // A proxy CONNECT response must not look like the resource response to the header consumer:
    // the resume decision keys off the final status line.
    curl_easy_setopt(handle, CURLOPT_SUPPRESS_CONNECT_HEADERS, 1L);
    curl_easy_setopt(handle, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(handle, CURLOPT_TCP_KEEPALIVE, 1L);
    curl_easy_setopt(handle, CURLOPT_CONNECTTIMEOUT, 15L);
    // LOW_SPEED_* is gone on purpose: libcurl compares an average speed and excludes a paused
    // transfer from its timeout, which cannot distinguish throttling from a dead peer. The engine's
    // StallGuard covers "no byte at all arrived" instead (S6c P2).
    curl_easy_setopt(handle, CURLOPT_USERAGENT, request.user_agent.c_str());
    if (request.proxy.has_value()) {
        // An engaged empty string is libcurl's "use no proxy", which also overrides http_proxy,
        // https_proxy and NO_PROXY for this handle (S8d D1).
        curl_easy_setopt(handle, CURLOPT_PROXY, request.proxy->c_str());
    }
    curl_easy_setopt(handle, CURLOPT_ERRORBUFFER, error_buffer);
    const std::size_t buffer_size =
        request.receive_buffer_size > 0 ? request.receive_buffer_size : kReceiveBufferSize;
    const auto max_buffer = static_cast<std::size_t>(std::numeric_limits<long>::max());
    curl_easy_setopt(handle,
                     CURLOPT_BUFFERSIZE,
                     static_cast<long>(std::min<std::size_t>(buffer_size, max_buffer)));
    if (request.http11_only) {
        curl_easy_setopt(handle, CURLOPT_HTTP_VERSION, CURL_HTTP_VERSION_1_1);
    }
    if (outgoing_headers != nullptr) {
        curl_easy_setopt(handle, CURLOPT_HTTPHEADER, outgoing_headers);
    }
    if (proxy_headers != nullptr) {
        // The proxy credential list must never be appended to an origin request: libcurl's redirect
        // stripping covers Authorization and Cookie, but not Proxy-Authorization (S8d D2).
        curl_easy_setopt(handle, CURLOPT_PROXYHEADER, proxy_headers);
        curl_easy_setopt(handle, CURLOPT_HEADEROPT, CURLHEADER_SEPARATE);
    }

    if (ranged) {
        // HTTP/1.1 + a fresh connection per segment: HTTP/2 would multiplex the ranges onto one
        // connection and a reused idle connection would make them sequential. See curl_common.h.
        curl_easy_setopt(handle, CURLOPT_HTTP_VERSION, CURL_HTTP_VERSION_1_1);
        curl_easy_setopt(handle, CURLOPT_FRESH_CONNECT, 1L);
        const std::string range =
            request.range_length < 0
                ? std::to_string(request.range_start) + "-"
                : std::to_string(request.range_start) + "-" +
                      std::to_string(request.range_start + request.range_length - 1);
        curl_easy_setopt(handle, CURLOPT_RANGE, range.c_str());
    }
    return true;
}

} // namespace flowget::detail
