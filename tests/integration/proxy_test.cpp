// S9e Adim 6: proxy verification against local fake proxies (no real TLS). Each fake proxy records
// the wire request, validates the proxy credential when configured and, for HTTP/SOCKS5, relays a
// real download to the in-process origin server. The leak test asserts that proxy userinfo, a job
// Authorization header and a query token never reach summaries, manager/DB error messages, logs or
// the sidecar.

#include <flowget/db/database.h>
#include <flowget/db/log_repository.h>
#include <flowget/db/settings_repository.h>
#include <flowget/download.h>
#include <flowget/download_manager.h>
#include <flowget/downloader.h>
#include <flowget/error.h>
#include <flowget/http_client.h>
#include <flowget/proxy_url.h>
#include <flowget/resume_state.h>
#include <flowget/secret_mask.h>
#include <flowget/sha256.h>

#include "support/fake_proxy.h"
#include "support/http_test_server.h"
#include "support/temp_dir.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

namespace {

using flowget::DownloadManager;
using flowget::DownloadOptions;
using flowget::DownloadState;
using flowget::DownloadSummary;
using flowget::ErrorCode;
using flowget::HttpClient;
using flowget::HttpError;
using flowget::JobSnapshot;
using flowget::ManagerOptions;
using flowget::NewJob;
using flowget::db::Database;
using flowget::db::DbResult;
using flowget::db::JobId;
using flowget::db::LogEvent;
using flowget::db::LogRepository;
using flowget::db::LogSettings;
using flowget::db::NetworkSettings;
using flowget::db::Statement;
using flowget::db::StepOutcome;
using flowget::test::ConnectRecordingProxy;
using flowget::test::HttpForwardProxy;
using flowget::test::HttpTestServer;
using flowget::test::ProxyRequest;
using flowget::test::RawCaptureListener;
using flowget::test::Request;
using flowget::test::Response;
using flowget::test::Socks5ConnectRequest;
using flowget::test::Socks5Proxy;
using flowget::test::TempDir;

constexpr const char* kSecret = "S3CR3T-xyz";
// base64("kullanici:S3CR3T-xyz") and base64("proxy-secret").
constexpr const char* kUserinfoAuth = "Basic a3VsbGFuaWNpOlMzQ1IzVC14eXo=";
constexpr const char* kHeaderAuth = "Basic cHJveHktc2VjcmV0";

std::string to_utf8(const std::filesystem::path& path) {
    const std::u8string value = path.u8string();
    return std::string{value.begin(), value.end()};
}

std::filesystem::path from_utf8(std::string_view utf8) {
    return std::filesystem::path{std::u8string{utf8.begin(), utf8.end()}};
}

std::string read_file(const std::string& utf8_path) {
    std::ifstream file{from_utf8(utf8_path), std::ios::binary};
    EXPECT_TRUE(file.is_open()) << utf8_path;
    return std::string{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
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

std::string sha256_of(const std::string& bytes) {
    return flowget::Sha256::hex_digest(bytes.data(), bytes.size());
}

DownloadSummary download_with(DownloadOptions options) {
    HttpClient client;
    flowget::Downloader downloader{client};
    return downloader.download(options);
}

void configure_fast_failure(DownloadOptions& options) {
    options.retry.base_backoff = std::chrono::milliseconds{1};
    options.retry.backoff_cap = std::chrono::milliseconds{1};
    options.retry.retry_after_floor = std::chrono::milliseconds{1};
    options.retry.max_consecutive_no_progress_attempts = 1;
}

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

bool has_header(const std::map<std::string, std::string>& headers,
                std::string_view name,
                std::string_view value) {
    const auto iterator = headers.find(std::string{name});
    return iterator != headers.end() && iterator->second == value;
}

bool wait_state(DownloadManager& manager, JobId id, DownloadState state) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{10};
    while (std::chrono::steady_clock::now() < deadline) {
        const std::optional<JobSnapshot> snapshot = manager.snapshot(id);
        if (snapshot.has_value() && snapshot->job.state == state) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds{1});
    }
    return false;
}

std::vector<std::string> raw_column(const std::filesystem::path& db_path, std::string_view sql) {
    std::unique_ptr<Database> database;
    const DbResult opened = Database::open(to_utf8(db_path), database);
    EXPECT_TRUE(opened.ok()) << opened.error().message;
    if (!opened.ok()) {
        return {};
    }
    Statement statement;
    const DbResult prepared = database->prepare(sql, statement);
    EXPECT_TRUE(prepared.ok()) << prepared.error().message;
    if (!prepared.ok()) {
        return {};
    }
    std::vector<std::string> values;
    while (statement.step() == StepOutcome::row) {
        values.push_back(statement.column_text(0));
    }
    return values;
}

std::vector<LogEvent> read_events(const std::filesystem::path& db_path) {
    std::unique_ptr<Database> database;
    const DbResult opened = Database::open(to_utf8(db_path), database);
    EXPECT_TRUE(opened.ok()) << opened.error().message;
    if (!opened.ok()) {
        return {};
    }
    std::unique_ptr<LogRepository> logs;
    const DbResult created = LogRepository::create(*database, LogSettings{}, logs);
    EXPECT_TRUE(created.ok()) << created.error().message;
    if (!created.ok()) {
        return {};
    }
    std::vector<LogEvent> events;
    const DbResult listed = logs->list(1000, 0, std::nullopt, events);
    EXPECT_TRUE(listed.ok()) << listed.error().message;
    return events;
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

// Clears NO_PROXY for the duration of one test: libcurl bypasses an explicit proxy for loopback
// targets when the environment lists them, and the fake proxies need every request to reach them.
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

class FakeProxy : public ::testing::Test {
protected:
    ScopedEnv no_proxy_upper_{"NO_PROXY", ""};
    ScopedEnv no_proxy_lower_{"no_proxy", ""};
};

// Returns the origin request target expected by a plain HTTP proxy for `port` and `path`.
std::string absolute_target(std::uint16_t port, std::string_view path) {
    return "http://127.0.0.1:" + std::to_string(port) + std::string{path};
}

TEST_F(FakeProxy, HttpForwardProxyRelaysDownloadWithProxyUserinfoAuth) {
    const std::string payload = make_payload(256U * 1024U);
    const std::string expected_hash = sha256_of(payload);
    const TempDir temp;
    RequestLog origin_log;
    HttpTestServer origin([&](const Request& request) {
        origin_log.record(request);
        Response response;
        response.body = payload;
        return response;
    });
    HttpForwardProxy proxy(kUserinfoAuth);

    DownloadOptions options;
    options.url = absolute_target(origin.port(), "/yol");
    options.output_path = to_utf8(temp.path() / "http-userinfo.bin");
    options.connections = 1;
    options.expected_sha256 = expected_hash;
    options.proxy =
        std::string{"http://kullanici:"} + kSecret + "@127.0.0.1:" + std::to_string(proxy.port());
    const DownloadSummary summary = download_with(options);
    ASSERT_TRUE(summary.ok()) << flowget::describe_error(summary);
    EXPECT_TRUE(summary.checksum_verified);

    const std::string downloaded = read_file(options.output_path);
    EXPECT_EQ(downloaded, payload);
    EXPECT_EQ(sha256_of(downloaded), expected_hash);

    const std::vector<ProxyRequest> requests = proxy.requests();
    ASSERT_FALSE(requests.empty());
    EXPECT_EQ(requests.front().method, "GET");
    for (const ProxyRequest& request : requests) {
        EXPECT_EQ(request.target, absolute_target(origin.port(), "/yol"));
    }
    bool saw_auth = false;
    for (const ProxyRequest& request : requests) {
        if (has_header(request.headers, "proxy-authorization", kUserinfoAuth)) {
            saw_auth = true;
        }
    }
    EXPECT_TRUE(saw_auth);

    const std::vector<Request> origin_requests = origin_log.snapshot();
    ASSERT_EQ(origin_requests.size(), std::size_t{1});
    EXPECT_EQ(origin_requests.front().target, "/yol");
    EXPECT_EQ(origin_requests.front().headers.count("proxy-authorization"), 0U);
}

TEST_F(FakeProxy, ExplicitProxyAuthorizationHeaderReachesHttpProxyOnly) {
    const std::string payload = make_payload(128U * 1024U, 0x123456789abcdef0ULL);
    const std::string expected_hash = sha256_of(payload);
    const TempDir temp;
    RequestLog origin_log;
    HttpTestServer origin([&](const Request& request) {
        origin_log.record(request);
        Response response;
        response.body = payload;
        return response;
    });
    HttpForwardProxy proxy(kHeaderAuth);

    DownloadOptions options;
    options.url = absolute_target(origin.port(), "/header-auth.bin");
    options.output_path = to_utf8(temp.path() / "http-header.bin");
    options.connections = 1;
    options.expected_sha256 = expected_hash;
    options.proxy = "http://127.0.0.1:" + std::to_string(proxy.port());
    options.headers = {{"Proxy-Authorization", kHeaderAuth}};
    const DownloadSummary summary = download_with(options);
    ASSERT_TRUE(summary.ok()) << flowget::describe_error(summary);
    EXPECT_TRUE(summary.checksum_verified);
    EXPECT_EQ(sha256_of(read_file(options.output_path)), expected_hash);

    const std::vector<ProxyRequest> requests = proxy.requests();
    ASSERT_FALSE(requests.empty());
    bool saw_auth = false;
    for (const ProxyRequest& request : requests) {
        EXPECT_EQ(request.target, absolute_target(origin.port(), "/header-auth.bin"));
        if (has_header(request.headers, "proxy-authorization", kHeaderAuth)) {
            saw_auth = true;
        }
    }
    EXPECT_TRUE(saw_auth);

    const std::vector<Request> origin_requests = origin_log.snapshot();
    ASSERT_EQ(origin_requests.size(), std::size_t{1});
    EXPECT_EQ(origin_requests.front().target, "/header-auth.bin");
    EXPECT_EQ(origin_requests.front().headers.count("proxy-authorization"), 0U);
}

TEST_F(FakeProxy, HttpsConnectRecordsRequestAndFailsWithNetworkError) {
    const TempDir temp;

    // Explicit Proxy-Authorization header: routed through CURLOPT_PROXYHEADER only.
    {
        ConnectRecordingProxy proxy(kHeaderAuth);
        DownloadOptions options;
        options.url = "https://hedef.invalid:443/x";
        options.output_path = to_utf8(temp.path() / "connect-header.bin");
        options.connections = 1;
        options.proxy = "http://127.0.0.1:" + std::to_string(proxy.port());
        options.headers = {{"Proxy-Authorization", kHeaderAuth}};
        configure_fast_failure(options);
        const DownloadSummary summary = download_with(options);
        EXPECT_FALSE(summary.ok());
        EXPECT_EQ(flowget::classify(summary), ErrorCode::network);
        EXPECT_TRUE(summary.http.error == HttpError::tls ||
                    summary.http.error == HttpError::connect)
            << static_cast<int>(summary.http.error);
        EXPECT_EQ(summary.message.find(kSecret), std::string::npos);
        EXPECT_EQ(flowget::describe_error(summary).find(kSecret), std::string::npos);

        const std::vector<ProxyRequest> requests = proxy.requests();
        ASSERT_FALSE(requests.empty());
        const ProxyRequest& last = requests.back();
        EXPECT_EQ(last.method, "CONNECT");
        EXPECT_EQ(last.target, "hedef.invalid:443");
        ASSERT_TRUE(has_header(last.headers, "host", "hedef.invalid:443"));
        ASSERT_TRUE(has_header(last.headers, "proxy-authorization", kHeaderAuth));
    }

    // Proxy URL userinfo: libcurl turns it into Basic Proxy-Authorization on CONNECT.
    {
        ConnectRecordingProxy proxy(kUserinfoAuth);
        DownloadOptions options;
        options.url = "https://hedef.invalid:443/x";
        options.output_path = to_utf8(temp.path() / "connect-userinfo.bin");
        options.connections = 1;
        options.proxy = std::string{"http://kullanici:"} + kSecret +
                        "@127.0.0.1:" + std::to_string(proxy.port());
        configure_fast_failure(options);
        const DownloadSummary summary = download_with(options);
        EXPECT_FALSE(summary.ok());
        EXPECT_EQ(flowget::classify(summary), ErrorCode::network);
        EXPECT_EQ(summary.message.find(kSecret), std::string::npos);
        EXPECT_EQ(flowget::describe_error(summary).find(kSecret), std::string::npos);

        const std::vector<ProxyRequest> requests = proxy.requests();
        ASSERT_FALSE(requests.empty());
        bool saw_auth = false;
        for (const ProxyRequest& request : requests) {
            EXPECT_EQ(request.method, "CONNECT");
            EXPECT_EQ(request.target, "hedef.invalid:443");
            ASSERT_TRUE(has_header(request.headers, "host", "hedef.invalid:443"));
            if (has_header(request.headers, "proxy-authorization", kUserinfoAuth)) {
                saw_auth = true;
            }
        }
        EXPECT_TRUE(saw_auth);
    }
}

TEST_F(FakeProxy, Socks5hProxyRelaysDownloadWithRemoteDnsAndUserPass) {
    const std::string payload = make_payload(192U * 1024U, 0x0f1e2d3c4b5a6978ULL);
    const std::string expected_hash = sha256_of(payload);
    const TempDir temp;
    HttpTestServer origin([&](const Request&) {
        Response response;
        response.body = payload;
        return response;
    });
    Socks5Proxy proxy("kullanici", kSecret);

    DownloadOptions options;
    options.url = "http://flowget-proxy.invalid:" + std::to_string(origin.port()) + "/socks5h.bin";
    options.output_path = to_utf8(temp.path() / "socks5h.bin");
    options.connections = 1;
    options.expected_sha256 = expected_hash;
    options.proxy = std::string{"socks5h://kullanici:"} + kSecret +
                    "@127.0.0.1:" + std::to_string(proxy.port());
    const DownloadSummary summary = download_with(options);
    ASSERT_TRUE(summary.ok()) << flowget::describe_error(summary);
    EXPECT_TRUE(summary.checksum_verified);
    EXPECT_EQ(sha256_of(read_file(options.output_path)), expected_hash);

    const auto greetings = proxy.greetings();
    ASSERT_FALSE(greetings.empty());
    const auto& methods = greetings.front().methods;
    EXPECT_NE(std::find(methods.begin(), methods.end(), std::uint8_t{0x02}), methods.end());

    const auto authentications = proxy.authentications();
    ASSERT_FALSE(authentications.empty());
    EXPECT_EQ(authentications.back().username, "kullanici");
    EXPECT_EQ(authentications.back().password, kSecret);

    const auto connects = proxy.connect_requests();
    ASSERT_FALSE(connects.empty());
    const Socks5ConnectRequest& connect = connects.back();
    EXPECT_EQ(connect.address_type, std::uint8_t{0x03});
    EXPECT_EQ(connect.address, "flowget-proxy.invalid");
    EXPECT_EQ(connect.port, origin.port());
}

TEST_F(FakeProxy, Socks5ProxySendsLocalIpv4AddressWithoutAuth) {
    const std::string payload = make_payload(96U * 1024U, 0xabcdef0123456789ULL);
    const std::string expected_hash = sha256_of(payload);
    const TempDir temp;
    HttpTestServer origin([&](const Request&) {
        Response response;
        response.body = payload;
        return response;
    });
    Socks5Proxy proxy;

    DownloadOptions options;
    options.url = "http://127.0.0.1:" + std::to_string(origin.port()) + "/socks5.bin";
    options.output_path = to_utf8(temp.path() / "socks5.bin");
    options.connections = 1;
    options.expected_sha256 = expected_hash;
    options.proxy = "socks5://127.0.0.1:" + std::to_string(proxy.port());
    const DownloadSummary summary = download_with(options);
    ASSERT_TRUE(summary.ok()) << flowget::describe_error(summary);
    EXPECT_TRUE(summary.checksum_verified);
    EXPECT_EQ(sha256_of(read_file(options.output_path)), expected_hash);

    const auto greetings = proxy.greetings();
    ASSERT_FALSE(greetings.empty());
    const auto& methods = greetings.front().methods;
    EXPECT_NE(std::find(methods.begin(), methods.end(), std::uint8_t{0x00}), methods.end());
    EXPECT_TRUE(proxy.authentications().empty());

    const auto connects = proxy.connect_requests();
    ASSERT_FALSE(connects.empty());
    const Socks5ConnectRequest& connect = connects.back();
    EXPECT_EQ(connect.address_type, std::uint8_t{0x01});
    EXPECT_EQ(connect.address, "127.0.0.1");
    EXPECT_EQ(connect.port, origin.port());
}

TEST_F(FakeProxy, LeakTestDirectDownloadSurfacesHideProxyUserinfoHeaderAndQuery) {
    const TempDir temp;
    const std::uint16_t closed_port = flowget::test::unused_loopback_port();
    DownloadOptions options;
    options.url = std::string{"http://127.0.0.1:9/file.bin?token="} + kSecret;
    options.output_path = to_utf8(temp.path() / "leak-direct.bin");
    options.connections = 1;
    options.proxy =
        std::string{"http://kullanici:"} + kSecret + "@127.0.0.1:" + std::to_string(closed_port);
    options.headers = {{"Authorization", std::string{"Bearer "} + kSecret}};
    configure_fast_failure(options);

    const DownloadSummary summary = download_with(options);
    ASSERT_FALSE(summary.ok());
    EXPECT_EQ(flowget::classify(summary), ErrorCode::network);
    EXPECT_EQ(summary.message.find(kSecret), std::string::npos);
    EXPECT_EQ(summary.http.message.find(kSecret), std::string::npos);
    EXPECT_EQ(flowget::describe_error(summary).find(kSecret), std::string::npos);

    const std::string sidecar = flowget::resume_sidecar_path(options.output_path);
    EXPECT_FALSE(std::filesystem::exists(from_utf8(sidecar)));
    if (std::filesystem::exists(from_utf8(sidecar))) {
        EXPECT_EQ(read_file(sidecar).find(kSecret), std::string::npos);
    }
}

TEST_F(FakeProxy, LeakTestManagerSurfacesHideProxyUserinfoHeaderAndQuery) {
    const TempDir temp;
    const std::uint16_t closed_port = flowget::test::unused_loopback_port();
    const std::filesystem::path db_path = temp.path() / "leak-manager.db";

    ManagerOptions manager_options;
    manager_options.db_path = to_utf8(db_path);
    manager_options.max_concurrent = 1;
    DownloadManager manager(std::move(manager_options));
    ASSERT_TRUE(manager.start().ok());

    NetworkSettings network;
    network.max_no_progress_attempts = 1;
    ASSERT_TRUE(manager.set_network_settings(network).ok());

    NewJob job;
    job.url = std::string{"http://127.0.0.1:9/file.bin?token="} + kSecret;
    job.output_path = to_utf8(temp.path() / "leak-manager.bin");
    job.options.proxy =
        std::string{"http://kullanici:"} + kSecret + "@127.0.0.1:" + std::to_string(closed_port);
    job.options.headers = {{"Authorization", std::string{"Bearer "} + kSecret}};
    job.options.connections = 1;

    JobId id = 0;
    ASSERT_TRUE(manager.enqueue(job, id).ok());
    ASSERT_TRUE(wait_state(manager, id, DownloadState::failed));

    const std::optional<JobSnapshot> snapshot = manager.snapshot(id);
    ASSERT_TRUE(snapshot.has_value());
    EXPECT_EQ(snapshot->job.error_code, ErrorCode::network);
    EXPECT_EQ(snapshot->job.error_message.find(kSecret), std::string::npos);
    manager.stop();

    const std::vector<std::string> raw_errors =
        raw_column(db_path, "SELECT error_message FROM downloads ORDER BY id ASC");
    ASSERT_FALSE(raw_errors.empty());
    for (const std::string& message : raw_errors) {
        EXPECT_EQ(message.find(kSecret), std::string::npos);
    }

    const std::vector<LogEvent> events = read_events(db_path);
    ASSERT_FALSE(events.empty());
    bool saw_failed = false;
    for (const LogEvent& event : events) {
        EXPECT_EQ(event.message.find(kSecret), std::string::npos);
        if (event.message.find("job failed: code=network") != std::string::npos) {
            saw_failed = true;
        }
    }
    EXPECT_TRUE(saw_failed);
    for (const std::string& message :
         raw_column(db_path, "SELECT message FROM log_events ORDER BY id ASC")) {
        EXPECT_EQ(message.find(kSecret), std::string::npos);
    }

    const std::string sidecar = flowget::resume_sidecar_path(job.output_path);
    EXPECT_FALSE(std::filesystem::exists(from_utf8(sidecar)));
    if (std::filesystem::exists(from_utf8(sidecar))) {
        EXPECT_EQ(read_file(sidecar).find(kSecret), std::string::npos);
    }
}

TEST_F(FakeProxy, HttpsProxyIsAcceptedAndAttemptsTlsToProxy) {
    RawCaptureListener proxy;
    const TempDir temp;
    DownloadOptions options;
    options.url = "http://127.0.0.1:9/file.bin";
    options.output_path = to_utf8(temp.path() / "https-proxy.bin");
    options.connections = 1;
    options.proxy = "https://127.0.0.1:" + std::to_string(proxy.port());
    configure_fast_failure(options);
    ASSERT_TRUE(flowget::is_valid_proxy_url(*options.proxy));

    const DownloadSummary summary = download_with(options);
    EXPECT_FALSE(summary.ok());
    EXPECT_EQ(flowget::classify(summary), ErrorCode::network);
    const std::vector<std::string> captured = proxy.captured();
    ASSERT_FALSE(captured.empty());
    // A TLS handshake record starts with 0x16 (handshake) and legacy record version 0x03 0x01+.
    const std::string& first = captured.front();
    ASSERT_GE(first.size(), std::size_t{3});
    EXPECT_EQ(static_cast<unsigned char>(first[0]), 0x16U);
    EXPECT_EQ(static_cast<unsigned char>(first[1]), 0x03U);
}

TEST_F(FakeProxy, Socks4ProxyIsAcceptedAndSendsConnectPacket) {
    const TempDir temp;
    HttpTestServer origin([](const Request&) {
        Response response;
        response.body = "unused";
        return response;
    });
    RawCaptureListener proxy;
    DownloadOptions options;
    options.url = "http://127.0.0.1:" + std::to_string(origin.port()) + "/socks4.bin";
    options.output_path = to_utf8(temp.path() / "socks4.bin");
    options.connections = 1;
    options.proxy = "socks4://127.0.0.1:" + std::to_string(proxy.port());
    configure_fast_failure(options);
    ASSERT_TRUE(flowget::is_valid_proxy_url(*options.proxy));

    const DownloadSummary summary = download_with(options);
    EXPECT_FALSE(summary.ok());
    EXPECT_EQ(flowget::classify(summary), ErrorCode::network);
    const std::vector<std::string> captured = proxy.captured();
    ASSERT_FALSE(captured.empty());
    const std::string& first = captured.front();
    ASSERT_GE(first.size(), std::size_t{9});
    EXPECT_EQ(static_cast<unsigned char>(first[0]), 0x04U); // VN: SOCKS4
    EXPECT_EQ(static_cast<unsigned char>(first[1]), 0x01U); // CD: CONNECT
    const std::uint16_t port = static_cast<std::uint16_t>(
        (static_cast<std::uint8_t>(first[2]) << 8U) | static_cast<std::uint8_t>(first[3]));
    EXPECT_EQ(port, origin.port());
    EXPECT_EQ(static_cast<unsigned char>(first[4]), 127U);
    EXPECT_EQ(static_cast<unsigned char>(first[5]), 0U);
    EXPECT_EQ(static_cast<unsigned char>(first[6]), 0U);
    EXPECT_EQ(static_cast<unsigned char>(first[7]), 1U);
    EXPECT_EQ(static_cast<unsigned char>(first[8]), 0U); // empty USERID terminator
}

} // namespace
