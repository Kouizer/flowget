// S8c: the real CLI must expose `get --sha256`, return 3 on a mismatch and 2 for a malformed
// digest before touching the network. `probe` has no hash flag.

#include "support/child_process.h"
#include "support/http_test_server.h"

#include <cstddef>
#include <filesystem>
#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace {

using flowget::test::CompletedRun;
using flowget::test::hash_of_payload;
using flowget::test::HttpTestServer;
using flowget::test::make_payload;
using flowget::test::Request;
using flowget::test::Response;
using flowget::test::run_to_completion;
using flowget::test::TempDir;
using flowget::test::to_utf8;

constexpr std::size_t kPayloadSize = 2U * 1024U * 1024U;
constexpr const char* kZeroHash =
    "0000000000000000000000000000000000000000000000000000000000000000";

Response ranged_response(const std::string& payload) {
    Response response;
    response.status = 200;
    response.honor_range = true;
    response.body = payload;
    return response;
}

TEST(ProcessHash, CorrectHashExitsWithZero) {
    const std::string payload = make_payload(kPayloadSize);
    HttpTestServer server([&payload](const Request&) { return ranged_response(payload); });

    const TempDir temp;
    const std::string output_path = to_utf8(temp.path() / "good.bin");
    const CompletedRun run = run_to_completion(
        {"get", server.url("/good.bin"), "-o", output_path, "--sha256", hash_of_payload(payload)},
        temp.path(),
        "good");
    ASSERT_TRUE(run.exited);
    EXPECT_EQ(run.exit_code, 0) << run.err;
    EXPECT_NE(run.out.find("sha256 verified"), std::string::npos) << run.out;
    EXPECT_NE(run.err.find("Verifying SHA-256"), std::string::npos) << run.err;
}

TEST(ProcessHash, WrongHashExitsWithThree) {
    const std::string payload = make_payload(kPayloadSize);
    HttpTestServer server([&payload](const Request&) { return ranged_response(payload); });

    const TempDir temp;
    const std::string output_path = to_utf8(temp.path() / "wrong.bin");
    const CompletedRun run = run_to_completion(
        {"get", server.url("/wrong.bin"), "-o", output_path, "--sha256", kZeroHash},
        temp.path(),
        "wrong");
    ASSERT_TRUE(run.exited);
    EXPECT_EQ(run.exit_code, 3) << run.err;
    EXPECT_NE(run.err.find("SHA-256 mismatch"), std::string::npos) << run.err;
}

TEST(ProcessHash, InvalidHashExitsWithTwoWithoutARequest) {
    const std::string payload = make_payload(kPayloadSize);
    HttpTestServer server([&payload](const Request&) { return ranged_response(payload); });

    const TempDir temp;
    const std::string output_path = to_utf8(temp.path() / "invalid.bin");
    const CompletedRun run =
        run_to_completion({"get", server.url("/invalid.bin"), "-o", output_path, "--sha256", "zz"},
                          temp.path(),
                          "invalid");
    ASSERT_TRUE(run.exited);
    EXPECT_EQ(run.exit_code, 2) << run.err;
    EXPECT_EQ(server.request_count(), 0U);
    EXPECT_FALSE(std::filesystem::exists(flowget::test::from_utf8(output_path)));
}

TEST(ProcessHash, ProbeRejectsSha256) {
    const TempDir temp;
    const CompletedRun run = run_to_completion(
        {"probe", "https://example.test/a", "--sha256", kZeroHash}, temp.path(), "probe-sha256");
    ASSERT_TRUE(run.exited);
    EXPECT_EQ(run.exit_code, 2) << run.err;
    EXPECT_NE(run.err.find("--sha256"), std::string::npos) << run.err;
}

TEST(ProcessHash, GetHelpDocumentsSha256AndExitThree) {
    const TempDir temp;
    const CompletedRun run = run_to_completion({"get", "--help"}, temp.path(), "help");
    ASSERT_TRUE(run.exited);
    EXPECT_EQ(run.exit_code, 0) << run.err;
    EXPECT_NE(run.out.find("--sha256"), std::string::npos) << run.out;
    EXPECT_NE(run.out.find("  3    "), std::string::npos) << run.out;
}

} // namespace
