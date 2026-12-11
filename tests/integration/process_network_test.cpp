// S8d: real-process checks for the network flags. The full stdout+stderr of the CLI is scanned, so
// a secret that leaks through any code path (option dump, error message, summary) fails here.

#include "support/child_process.h"
#include "support/http_test_server.h"

#include <cstddef>
#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include <gtest/gtest.h>

namespace {

using flowget::test::CompletedRun;
using flowget::test::HttpTestServer;
using flowget::test::make_payload;
using flowget::test::Request;
using flowget::test::Response;
using flowget::test::run_to_completion;
using flowget::test::TempDir;
using flowget::test::to_utf8;

Response ranged_response(const std::string& body) {
    Response response;
    response.honor_range = true;
    response.body = body;
    return response;
}

std::string base64(std::string_view input) {
    static constexpr std::string_view kTable =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    std::size_t index = 0;
    while (index + 2 < input.size()) {
        const auto first = static_cast<unsigned char>(input[index]);
        const auto second = static_cast<unsigned char>(input[index + 1]);
        const auto third = static_cast<unsigned char>(input[index + 2]);
        out += kTable[first >> 2U];
        out += kTable[((first & 0x03U) << 4U) | (second >> 4U)];
        out += kTable[((second & 0x0FU) << 2U) | (third >> 6U)];
        out += kTable[third & 0x3FU];
        index += 3;
    }
    const std::size_t remaining = input.size() - index;
    if (remaining == 1) {
        const auto first = static_cast<unsigned char>(input[index]);
        out += kTable[first >> 2U];
        out += kTable[(first & 0x03U) << 4U];
        out += "==";
    } else if (remaining == 2) {
        const auto first = static_cast<unsigned char>(input[index]);
        const auto second = static_cast<unsigned char>(input[index + 1]);
        out += kTable[first >> 2U];
        out += kTable[((first & 0x03U) << 4U) | (second >> 4U)];
        out += kTable[(second & 0x0FU) << 2U];
        out += '=';
    }
    return out;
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

} // namespace

TEST(ProcessNetwork, VerboseMasksSecrets) {
    const std::string payload = make_payload(2U * 1024U * 1024U);
    HttpTestServer server([&payload](const Request&) { return ranged_response(payload); });
    const TempDir temp;

    const CompletedRun verbose = run_to_completion({"get",
                                                    server.url("/verbose.bin"),
                                                    "-o",
                                                    to_utf8(temp.path() / "verbose.bin"),
                                                    "--cookie",
                                                    "sirli",
                                                    "--header",
                                                    "Authorization: Bearer abc",
                                                    "--verbose"},
                                                   temp.path(),
                                                   "verbose");
    ASSERT_TRUE(verbose.exited);
    ASSERT_EQ(verbose.exit_code, 0) << verbose.err;
    EXPECT_NE(verbose.err.find("Cookie"), std::string::npos) << verbose.err;
    EXPECT_NE(verbose.err.find("Authorization"), std::string::npos) << verbose.err;
    EXPECT_NE(verbose.err.find("***"), std::string::npos) << verbose.err;
    EXPECT_EQ(verbose.err.find("sirli"), std::string::npos) << verbose.err;
    EXPECT_EQ(verbose.err.find("abc"), std::string::npos) << verbose.err;
    EXPECT_EQ(verbose.out.find("sirli"), std::string::npos) << verbose.out;

    const CompletedRun quiet = run_to_completion({"get",
                                                  server.url("/quiet.bin"),
                                                  "-o",
                                                  to_utf8(temp.path() / "quiet.bin"),
                                                  "--cookie",
                                                  "sirli",
                                                  "--header",
                                                  "Authorization: Bearer abc"},
                                                 temp.path(),
                                                 "quiet");
    ASSERT_TRUE(quiet.exited);
    ASSERT_EQ(quiet.exit_code, 0) << quiet.err;
    EXPECT_EQ(quiet.err.find("Authorization"), std::string::npos) << quiet.err;
    EXPECT_EQ(quiet.err.find("sirli"), std::string::npos) << quiet.err;
}

TEST(ProcessNetwork, ProxyCredentialsAreSentAndNeverPrinted) {
    const std::string payload = make_payload(2U * 1024U * 1024U);
    RequestLog log;
    HttpTestServer proxy([&](const Request& request) {
        log.record(request);
        return ranged_response(payload);
    });
    const TempDir temp;

    const std::string user = "u";
    const std::string password = "s3cr3tProxy";
    const std::string expected = "Basic " + base64(user + ":" + password);
    const CompletedRun run =
        run_to_completion({"get",
                           "http://flowget-proxy.invalid:9/file.bin",
                           "-o",
                           to_utf8(temp.path() / "proxy.bin"),
                           "--proxy",
                           "http://" + user + ":" + password + "@" +
                               proxy.url("").substr(std::string{"http://"}.size()),
                           "--verbose"},
                          temp.path(),
                          "proxy");
    ASSERT_TRUE(run.exited);
    ASSERT_EQ(run.exit_code, 0) << run.err;

    const std::vector<Request> requests = log.snapshot();
    ASSERT_FALSE(requests.empty());
    for (const Request& request : requests) {
        const auto iterator = request.headers.find("proxy-authorization");
        ASSERT_NE(iterator, request.headers.end()) << request.target;
        EXPECT_EQ(iterator->second, expected) << request.target;
    }

    EXPECT_EQ(run.out.find(password), std::string::npos) << run.out;
    EXPECT_EQ(run.err.find(password), std::string::npos) << run.err;
    EXPECT_EQ(run.out.find(base64(user + ":" + password)), std::string::npos) << run.out;
    EXPECT_EQ(run.err.find(base64(user + ":" + password)), std::string::npos) << run.err;
}

TEST(ProcessNetwork, ProbeWithNetworkFlags) {
    const std::string payload = make_payload(256U * 1024U);
    RequestLog log;
    HttpTestServer proxy([&](const Request& request) {
        log.record(request);
        return ranged_response(payload);
    });
    const TempDir temp;

    const CompletedRun run = run_to_completion({"probe",
                                                "http://flowget-probe.invalid/p.bin",
                                                "--referer",
                                                "https://ref.example/",
                                                "--cookie",
                                                "a=b",
                                                "--proxy",
                                                proxy.url()},
                                               temp.path(),
                                               "probe");
    ASSERT_TRUE(run.exited);
    ASSERT_EQ(run.exit_code, 0) << run.err;

    const std::vector<Request> requests = log.snapshot();
    ASSERT_GE(requests.size(), 2U);
    for (const Request& request : requests) {
        EXPECT_EQ(request.target.rfind("http://flowget-probe.invalid/p.bin", 0), 0U)
            << request.target;
        const auto referer = request.headers.find("referer");
        ASSERT_NE(referer, request.headers.end()) << request.target;
        EXPECT_EQ(referer->second, "https://ref.example/") << request.target;
        const auto cookie = request.headers.find("cookie");
        ASSERT_NE(cookie, request.headers.end()) << request.target;
        EXPECT_EQ(cookie->second, "a=b") << request.target;
    }
}

TEST(ProcessNetwork, ErrorMessagesMaskUrlUserinfo) {
    const TempDir temp;
    const CompletedRun run = run_to_completion({"get",
                                                "https://kullanici:parola@gecersiz.invalid/x",
                                                "-o",
                                                to_utf8(temp.path() / "fail.bin")},
                                               temp.path(),
                                               "mask");
    ASSERT_TRUE(run.exited);
    EXPECT_EQ(run.exit_code, 1) << run.err;
    EXPECT_EQ(run.out.find("parola"), std::string::npos) << run.out;
    EXPECT_EQ(run.err.find("parola"), std::string::npos) << run.err;
}
