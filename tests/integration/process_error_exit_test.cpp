// S8b: the CLI exit codes that existed before the error model must not change. The Ctrl+C case
// (130) stays covered by ProcessResume.InterruptExitsWith130AndResumes and the rate-limit interrupt
// test, which are unchanged by this slice.

#include "support/child_process.h"
#include "support/http_test_server.h"

#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace {

using flowget::test::CompletedRun;
using flowget::test::HttpTestServer;
using flowget::test::Request;
using flowget::test::Response;
using flowget::test::run_to_completion;
using flowget::test::TempDir;
using flowget::test::to_utf8;

TEST(ProcessErrorExit, MissingResourceExitsWithOne) {
    HttpTestServer server([](const Request&) {
        Response response;
        response.status = 404;
        response.body = "missing";
        return response;
    });

    const TempDir temp;
    const CompletedRun run = run_to_completion(
        {"get", server.url("/missing.bin"), "-o", to_utf8(temp.path() / "missing.bin")},
        temp.path(),
        "missing");
    ASSERT_TRUE(run.exited);
    EXPECT_EQ(run.exit_code, 1);
    EXPECT_NE(run.err.find("HTTP status 404"), std::string::npos) << run.err;
}

TEST(ProcessErrorExit, InvalidUrlExitsWithOne) {
    const TempDir temp;
    // "http://" is rejected by libcurl before any DNS or connect attempt (invalid_url, permanent).
    const CompletedRun run = run_to_completion(
        {"get", "http://", "-o", to_utf8(temp.path() / "out.bin")}, temp.path(), "invalid-url");
    ASSERT_TRUE(run.exited);
    EXPECT_EQ(run.exit_code, 1) << run.err;
    EXPECT_NE(run.err.find("URL rejected"), std::string::npos) << run.err;
}

TEST(ProcessErrorExit, ConnectionRefusedExitsWithOne) {
    // Port 1 on loopback is not served; connect failures are retried with backoff, so this test is
    // allowed a few seconds (the retry budget is bounded by S6).
    const TempDir temp;
    const CompletedRun run = run_to_completion(
        {"get", "http://127.0.0.1:1/refused.bin", "-o", to_utf8(temp.path() / "out.bin")},
        temp.path(),
        "refused");
    ASSERT_TRUE(run.exited);
    EXPECT_EQ(run.exit_code, 1) << run.err;
}

} // namespace
