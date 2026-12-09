// Real-process tests for `get --no-dynamic-split`: the flag is a debugging/A-B switch (S7d). It
// must not change the resulting file, `probe` must reject it, and --help must document it. The flag
// itself is a one-line plumbing change; the split mechanics are covered by the S7b/S7c integration
// tests, so these tests stay fast and deterministic.

#include "support/child_process.h"
#include "support/http_test_server.h"

#include <cstddef>
#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace {

using flowget::test::CompletedRun;
using flowget::test::hash_of_file;
using flowget::test::hash_of_payload;
using flowget::test::HttpTestServer;
using flowget::test::make_payload;
using flowget::test::Request;
using flowget::test::Response;
using flowget::test::run_to_completion;
using flowget::test::TempDir;
using flowget::test::to_utf8;

constexpr std::size_t kPayloadSize = 8 * 1024 * 1024;
constexpr const char* kEtag = "\"process-split-v1\"";
constexpr const char* kLastModified = "Tue, 17 Nov 2026 10:00:00 GMT";

Response ranged_response(const std::string& payload) {
    Response response;
    response.status = 200;
    response.honor_range = true;
    response.body = payload;
    response.headers["ETag"] = kEtag;
    response.headers["Last-Modified"] = kLastModified;
    return response;
}

std::vector<std::string> get_args(const std::string& url, const std::string& output_path) {
    return {"get", url, "-o", output_path, "--connections", "8"};
}

TEST(ProcessDynamicSplit, FlagAndDefaultProduceTheSameHash) {
    const std::string payload = make_payload(kPayloadSize);
    HttpTestServer server([&payload](const Request&) { return ranged_response(payload); });

    const TempDir temp;
    const std::string url = server.url("/split.bin");
    const std::string default_path = to_utf8(temp.path() / "default.bin");
    const std::string disabled_path = to_utf8(temp.path() / "disabled.bin");

    const CompletedRun default_run =
        run_to_completion(get_args(url, default_path), temp.path(), "default");
    ASSERT_TRUE(default_run.exited);
    EXPECT_EQ(default_run.exit_code, 0) << default_run.err;
    EXPECT_EQ(hash_of_file(default_path), hash_of_payload(payload));

    std::vector<std::string> flagged = get_args(url, disabled_path);
    flagged.emplace_back("--no-dynamic-split");
    const CompletedRun flagged_run = run_to_completion(flagged, temp.path(), "disabled");
    ASSERT_TRUE(flagged_run.exited);
    EXPECT_EQ(flagged_run.exit_code, 0) << flagged_run.err;
    EXPECT_EQ(hash_of_file(disabled_path), hash_of_payload(payload));

    // Both runs asked the server for data; the flag only changes the split policy.
    EXPECT_GE(server.request_count(), 9U);
}

TEST(ProcessDynamicSplit, ProbeRejectsNoDynamicSplit) {
    HttpTestServer server([](const Request&) {
        Response response;
        response.body = "probe";
        return response;
    });

    const TempDir temp;
    const CompletedRun run = run_to_completion(
        {"probe", server.url("/probe.bin"), "--no-dynamic-split"}, temp.path(), "probe");
    ASSERT_TRUE(run.exited);
    EXPECT_EQ(run.exit_code, 2);
    EXPECT_NE(run.err.find("unknown option"), std::string::npos) << run.err;
    EXPECT_EQ(server.request_count(), 0U);
}

TEST(ProcessDynamicSplit, HelpDocumentsNoDynamicSplit) {
    const TempDir temp;
    const CompletedRun run = run_to_completion({"get", "--help"}, temp.path(), "help");
    ASSERT_TRUE(run.exited);
    EXPECT_EQ(run.exit_code, 0);
    EXPECT_NE(run.out.find("--no-dynamic-split"), std::string::npos) << run.out;
    EXPECT_NE(run.out.find("debugging/A-B only"), std::string::npos) << run.out;
}

} // namespace
