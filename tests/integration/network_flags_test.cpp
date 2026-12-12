// S8d: network flags on the core path. These tests run against the in-process server, so proxy and
// header propagation are exercised without a real network or an external proxy.

#include <flowget/download.h>
#include <flowget/downloader.h>
#include <flowget/error.h>
#include <flowget/http_client.h>
#include <flowget/probe.h>

#include "support/http_test_server.h"
#include "support/temp_dir.h"

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

namespace {

using flowget::DownloadOptions;
using flowget::DownloadSummary;
using flowget::HttpClient;
using flowget::ProbeOptions;
using flowget::ProbeResult;
using flowget::test::HttpTestServer;
using flowget::test::Request;
using flowget::test::Response;
using flowget::test::TempDir;

std::string to_utf8(const std::filesystem::path& path) {
    const std::u8string value = path.u8string();
    return std::string{value.begin(), value.end()};
}

std::string make_payload(std::size_t size, std::uint64_t seed = 0x9e3779b97f4a7c15ULL) {
    std::string payload(size, '\0');
    std::uint64_t state = seed;
    for (char& byte : payload) {
        state ^= state << 13;
        state ^= state >> 7;
        state ^= state << 17;
        byte = static_cast<char>(state & 0xFFU);
    }
    return payload;
}

Response ranged_response(const std::string& body) {
    Response response;
    response.honor_range = true;
    response.body = body;
    return response;
}

// Records every request the fixture served, including the proxy absolute-form target.
class RequestLog {
public:
    void record(const Request& request) {
        const std::lock_guard<std::mutex> lock(mutex_);
        requests_.push_back(request);
    }

    [[nodiscard]] std::vector<Request> snapshot() const {
        const std::lock_guard<std::mutex> lock(mutex_);
        return requests_;
    }

private:
    mutable std::mutex mutex_;
    std::vector<Request> requests_;
};

bool has_header(const Request& request, std::string_view name, std::string_view value) {
    const auto iterator = request.headers.find(std::string{name});
    return iterator != request.headers.end() && iterator->second == std::string{value};
}

void expect_headers_on_every_request(const std::vector<Request>& requests,
                                     std::size_t minimum_count) {
    ASSERT_GE(requests.size(), minimum_count);
    for (const Request& request : requests) {
        EXPECT_TRUE(has_header(request, "referer", "https://ref.example/")) << request.target;
        EXPECT_TRUE(has_header(request, "cookie", "a=b; c=d")) << request.target;
    }
}

// Runs one download against `server` and returns its summary. Kept small so each scenario below
// states only what makes it different.
DownloadSummary download_with(DownloadOptions options) {
    HttpClient client;
    flowget::Downloader downloader{client};
    return downloader.download(options);
}

std::optional<std::string> read_env(const char* name) {
#ifdef _WIN32
    char* buffer = nullptr;
    std::size_t size = 0;
    if (_dupenv_s(&buffer, &size, name) == 0 && buffer != nullptr) {
        std::string value{buffer};
        std::free(buffer);
        return value;
    }
    return std::nullopt;
#else
    if (const char* value = std::getenv(name)) {
        return std::string{value};
    }
    return std::nullopt;
#endif
}

class ScopedEnv {
public:
    ScopedEnv(const char* name, const char* value) : name_(name) {
        previous_ = read_env(name);
#ifdef _WIN32
        static_cast<void>(_putenv_s(name, value));
#else
        static_cast<void>(setenv(name, value, 1));
#endif
    }

    ~ScopedEnv() {
#ifdef _WIN32
        static_cast<void>(
            _putenv_s(name_.c_str(), previous_.has_value() ? previous_->c_str() : ""));
#else
        if (previous_.has_value()) {
            static_cast<void>(setenv(name_.c_str(), previous_->c_str(), 1));
        } else {
            static_cast<void>(unsetenv(name_.c_str()));
        }
#endif
    }

    ScopedEnv(const ScopedEnv&) = delete;
    ScopedEnv& operator=(const ScopedEnv&) = delete;
    ScopedEnv(ScopedEnv&&) = delete;
    ScopedEnv& operator=(ScopedEnv&&) = delete;

private:
    std::string name_;
    std::optional<std::string> previous_;
};

} // namespace

TEST(NetworkFlags, RefererAndCookieAreSentOnEveryRequest) {
    const std::string payload = make_payload(2U * 1024U * 1024U);
    const std::map<std::string, std::string> headers = {{"Referer", "https://ref.example/"},
                                                        {"Cookie", "a=b; c=d"}};
    const TempDir temp;

    // Probe: HEAD + the authoritative ranged GET.
    {
        RequestLog log;
        HttpTestServer server([&](const Request& request) {
            log.record(request);
            return ranged_response(payload);
        });
        ProbeOptions options;
        options.url = server.url("/probe.bin");
        options.headers = headers;
        HttpClient client;
        const ProbeResult result = flowget::probe(client, options);
        ASSERT_TRUE(result.ok()) << result.message;
        expect_headers_on_every_request(log.snapshot(), 2U);
    }

    // Single stream: connections == 1 skips the probe.
    {
        RequestLog log;
        HttpTestServer server([&](const Request& request) {
            log.record(request);
            return ranged_response(payload);
        });
        DownloadOptions options;
        options.url = server.url("/single.bin");
        options.output_path = to_utf8(temp.path() / "single.bin");
        options.connections = 1;
        options.headers = headers;
        const DownloadSummary summary = download_with(options);
        ASSERT_TRUE(summary.ok()) << flowget::describe_error(summary);
        expect_headers_on_every_request(log.snapshot(), 1U);
    }

    // Segmented: probe followed by one request per planned segment.
    {
        RequestLog log;
        HttpTestServer server([&](const Request& request) {
            log.record(request);
            return ranged_response(payload);
        });
        DownloadOptions options;
        options.url = server.url("/segmented.bin");
        options.output_path = to_utf8(temp.path() / "segmented.bin");
        options.connections = 4;
        options.dynamic_split = false;
        options.headers = headers;
        const DownloadSummary summary = download_with(options);
        ASSERT_TRUE(summary.ok()) << flowget::describe_error(summary);
        expect_headers_on_every_request(log.snapshot(), 2U);
        EXPECT_GE(summary.connections, 2);
    }
}

TEST(NetworkFlags, ProxyIsUsedForProbeAndSegments) {
    const std::string payload = make_payload(2U * 1024U * 1024U);
    const TempDir temp;
    RequestLog log;
    // The target host does not resolve; only the proxy can serve the bytes. A request that skips
    // the proxy therefore fails instead of silently reaching a direct listener.
    HttpTestServer proxy([&](const Request& request) {
        log.record(request);
        return ranged_response(payload);
    });

    DownloadOptions options;
    options.url = "http://flowget-proxy.invalid:9/file.bin";
    options.output_path = to_utf8(temp.path() / "proxied.bin");
    options.connections = 4;
    options.dynamic_split = false;
    options.proxy = proxy.url();
    const DownloadSummary summary = download_with(options);
    ASSERT_TRUE(summary.ok()) << flowget::describe_error(summary);

    const std::vector<Request> requests = log.snapshot();
    ASSERT_GE(requests.size(), 2U);
    for (const Request& request : requests) {
        EXPECT_EQ(request.target.rfind("http://flowget-proxy.invalid:9/file.bin", 0), 0U)
            << request.target;
    }
}

TEST(NetworkFlags, EmptyProxyDisablesEnvironmentProxy) {
    const std::string payload = make_payload(256U * 1024U);
    const TempDir temp;
    RequestLog log;
    HttpTestServer server([&](const Request& request) {
        log.record(request);
        return ranged_response(payload);
    });

    ScopedEnv http_proxy{"http_proxy", server.url("").c_str()};
    ScopedEnv no_proxy_upper{"NO_PROXY", ""};
    ScopedEnv no_proxy_lower{"no_proxy", ""};

    // Unset: the environment proxy applies, so libcurl sends the absolute-form request target.
    {
        DownloadOptions options;
        options.url = server.url("/env.bin");
        options.output_path = to_utf8(temp.path() / "env.bin");
        options.connections = 1;
        const DownloadSummary summary = download_with(options);
        ASSERT_TRUE(summary.ok()) << flowget::describe_error(summary);
    }
    {
        const std::vector<Request> requests = log.snapshot();
        ASSERT_EQ(requests.size(), 1U);
        EXPECT_EQ(requests.front().target, server.url("/env.bin"));
    }

    // Empty string: proxying is off even though http_proxy is set; the target is origin-form.
    {
        DownloadOptions options;
        options.url = server.url("/direct.bin");
        options.output_path = to_utf8(temp.path() / "direct.bin");
        options.connections = 1;
        options.proxy = std::string{};
        const DownloadSummary summary = download_with(options);
        ASSERT_TRUE(summary.ok()) << flowget::describe_error(summary);
    }
    {
        const std::vector<Request> requests = log.snapshot();
        ASSERT_EQ(requests.size(), 2U);
        EXPECT_EQ(requests.back().target, "/direct.bin");
    }
}

TEST(NetworkFlags, ProxyAuthorizationHeaderReachesTheProxy) {
    const std::string payload = make_payload(512U * 1024U);
    const TempDir temp;
    RequestLog log;
    // Same trick as ProxyIsUsedForProbeAndSegments: the target host cannot resolve, so the bytes
    // can only arrive through the proxy.
    HttpTestServer proxy([&](const Request& request) {
        log.record(request);
        return ranged_response(payload);
    });

    DownloadOptions options;
    options.url = "http://flowget-proxy.invalid:9/proxy-auth.bin";
    options.output_path = to_utf8(temp.path() / "proxy-auth.bin");
    options.connections = 1;
    options.proxy = proxy.url();
    // S8d D2 sent this entry through CURLOPT_PROXYHEADER; this test proves it actually arrives.
    options.headers = {{"Proxy-Authorization", "Basic cHJveHktc2VjcmV0"}};

    const DownloadSummary summary = download_with(options);
    ASSERT_TRUE(summary.ok()) << flowget::describe_error(summary);

    const std::vector<Request> requests = log.snapshot();
    ASSERT_FALSE(requests.empty());
    for (const Request& request : requests) {
        EXPECT_TRUE(has_header(request, "proxy-authorization", "Basic cHJveHktc2VjcmV0"))
            << request.target;
    }
}

TEST(NetworkFlags, CrossHostRedirectDoesNotLeakSecrets) {
    const std::string payload = make_payload(64U * 1024U);
    const TempDir temp;
    RequestLog log;
    std::uint16_t port = 0;
    HttpTestServer server([&](const Request& request) {
        log.record(request);
        Response response;
        if (request.target == "/start") {
            response.status = 302;
            response.headers["Location"] = "http://localhost:" + std::to_string(port) + "/landing";
            return response;
        }
        return ranged_response(payload);
    });
    port = server.port();

    DownloadOptions options;
    options.url = server.url("/start");
    options.output_path = to_utf8(temp.path() / "redirect.bin");
    options.connections = 1;
    options.headers = {{"Cookie", "session=secret"},
                       {"Authorization", "Bearer secret-token"},
                       {"Proxy-Authorization", "Basic c2VjcmV0"}};
    const DownloadSummary summary = download_with(options);
    ASSERT_TRUE(summary.ok()) << flowget::describe_error(summary);

    const std::vector<Request> requests = log.snapshot();
    ASSERT_GE(requests.size(), 2U);
    bool saw_start = false;
    bool saw_landing = false;
    for (const Request& request : requests) {
        if (request.target == "/start") {
            saw_start = true;
            EXPECT_TRUE(has_header(request, "cookie", "session=secret"));
            EXPECT_TRUE(has_header(request, "authorization", "Bearer secret-token"));
        } else {
            saw_landing = true;
            // D2: a cross-host redirect must not forward user-supplied credentials.
            EXPECT_EQ(request.headers.count("cookie"), 0U) << request.target;
            EXPECT_EQ(request.headers.count("authorization"), 0U) << request.target;
            EXPECT_EQ(request.headers.count("proxy-authorization"), 0U) << request.target;
        }
    }
    EXPECT_TRUE(saw_start);
    EXPECT_TRUE(saw_landing);
}
