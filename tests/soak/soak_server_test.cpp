#include <flowget/http_client.h>

#include "soak/soak_content.h"
#include "soak/soak_server.h"
#include "support/http_test_server.h"

#include <cstdint>
#include <memory>
#include <string>

#include <gtest/gtest.h>

namespace flowget::soak {
namespace {

flowget::HttpResult fetch(const std::string& url,
                          flowget::HttpMethod method,
                          std::int64_t range_start,
                          std::int64_t range_length,
                          std::string& body) {
    flowget::HttpClient client;
    flowget::HttpRequest request;
    request.url = url;
    request.method = method;
    request.range_start = range_start;
    request.range_length = range_length;
    body.clear();
    return client.get(request, [&body](const std::byte* data, std::size_t size) {
        body.append(reinterpret_cast<const char*>(data), size);
        return flowget::SinkOutcome::accept();
    });
}

TEST(SoakServerParse, ParsesTargetAndBuildsUrl) {
    const SoakTarget target{11, 22, 5000, SoakBehavior::flaky};
    const std::string url = make_soak_url("http://127.0.0.1:9999/", target);
    const std::size_t path = url.find("/soak?");
    ASSERT_NE(path, std::string::npos);
    std::string error;
    const auto parsed = parse_soak_target(std::string_view(url).substr(path), error);
    ASSERT_TRUE(parsed.has_value()) << error;
    EXPECT_EQ(parsed->job_id, 11U);
    EXPECT_EQ(parsed->file_id, 22U);
    EXPECT_EQ(parsed->size, 5000U);
    EXPECT_EQ(parsed->behavior, SoakBehavior::flaky);
    EXPECT_STREQ(soak_behavior_name(SoakBehavior::notfound), "notfound");

    for (const char* bad : {"/soak?job=1&file=2&size=5000",
                            "/soak?job=1&file=2&size=0&behavior=ok",
                            "/soak?job=1&file=2&size=abc&behavior=ok",
                            "/soak?job=1&file=2&size=5000&behavior=odd",
                            "/soak?job=1&file=2&size=5000&behavior=ok&extra=1",
                            "/file?job=1&file=2&size=5000&behavior=ok",
                            "/soak?junk"}) {
        error.clear();
        EXPECT_FALSE(parse_soak_target(bad, error).has_value()) << bad;
        EXPECT_FALSE(error.empty()) << bad;
    }
}

class SoakServer : public ::testing::Test {
protected:
    void SetUp() override {
        server_ = std::make_unique<test::HttpTestServer>(
            [this](const test::Request& request) { return handler_.handle(request); });
        base_url_ = "http://127.0.0.1:" + std::to_string(server_->port());
    }

    SoakHandler handler_;
    std::unique_ptr<test::HttpTestServer> server_;
    std::string base_url_;
};

TEST_F(SoakServer, OkJobServesFullRangeHeadAndProbe) {
    const SoakTarget target{1, 1001, 5000, SoakBehavior::ok};
    const std::string url = make_soak_url(base_url_, target);
    std::string body;

    const auto full = fetch(url, flowget::HttpMethod::get, -1, -1, body);
    ASSERT_TRUE(full.ok()) << full.message;
    EXPECT_EQ(full.response.status, 200L);
    EXPECT_EQ(full.response.content_length, 5000);
    EXPECT_EQ(full.response.accept_ranges, "bytes");
    EXPECT_EQ(body, content_bytes(1001, 0, 5000));

    const auto ranged = fetch(url, flowget::HttpMethod::get, 100, 150, body);
    ASSERT_TRUE(ranged.ok()) << ranged.message;
    EXPECT_EQ(ranged.response.status, 206L);
    EXPECT_EQ(ranged.response.content_range, "bytes 100-249/5000");
    EXPECT_EQ(body, content_bytes(1001, 100, 150));

    const auto head = fetch(url, flowget::HttpMethod::head, -1, -1, body);
    ASSERT_TRUE(head.ok()) << head.message;
    EXPECT_EQ(head.response.status, 200L);
    EXPECT_EQ(head.response.content_length, 5000);
    EXPECT_TRUE(body.empty());

    const auto probe = fetch(url, flowget::HttpMethod::get, 0, 1, body);
    ASSERT_TRUE(probe.ok()) << probe.message;
    EXPECT_EQ(probe.response.status, 206L);
    EXPECT_EQ(body, content_bytes(1001, 0, 1));

    const auto unsatisfiable = fetch(url, flowget::HttpMethod::get, 5000, 10, body);
    EXPECT_FALSE(unsatisfiable.ok());
    EXPECT_EQ(unsatisfiable.response.status, 416L);
    EXPECT_EQ(handler_.failed_requests(), 0U);
}

TEST_F(SoakServer, NotFoundAndBadTargetsReturn404) {
    SoakTarget target{2, 1002, 500, SoakBehavior::notfound};
    std::string body;
    const auto missing =
        fetch(make_soak_url(base_url_, target), flowget::HttpMethod::get, -1, -1, body);
    EXPECT_FALSE(missing.ok());
    EXPECT_EQ(missing.response.status, 404L);

    const auto bad = fetch(base_url_ + "/soak?job=x", flowget::HttpMethod::get, -1, -1, body);
    EXPECT_FALSE(bad.ok());
    EXPECT_EQ(bad.response.status, 404L);

    const auto wrong_path = fetch(base_url_ + "/other", flowget::HttpMethod::get, -1, -1, body);
    EXPECT_FALSE(wrong_path.ok());
    EXPECT_EQ(wrong_path.response.status, 404L);
}

TEST_F(SoakServer, FlakyJobFailsDataRequestsThenServes) {
    EXPECT_EQ(SoakHandler::flaky_failure_count(3), 2);
    EXPECT_EQ(SoakHandler::flaky_failure_count(4), 1);

    const SoakTarget target{3, 55, 5000, SoakBehavior::flaky};
    const std::string url = make_soak_url(base_url_, target);
    std::string body;

    // Probe requests are metadata and must not consume the per-job failure budget.
    const auto head = fetch(url, flowget::HttpMethod::head, -1, -1, body);
    ASSERT_TRUE(head.ok()) << head.message;
    const auto probe = fetch(url, flowget::HttpMethod::get, 0, 1, body);
    ASSERT_TRUE(probe.ok()) << probe.message;

    const auto first = fetch(url, flowget::HttpMethod::get, 0, 1000, body);
    EXPECT_FALSE(first.ok());
    EXPECT_EQ(first.response.status, 503L);

    const auto second = fetch(url, flowget::HttpMethod::get, 0, 1000, body);
    EXPECT_FALSE(second.ok());
    EXPECT_LT(body.size(), 1000U);
    EXPECT_GT(body.size(), 0U);

    const auto third = fetch(url, flowget::HttpMethod::get, 0, 1000, body);
    ASSERT_TRUE(third.ok()) << third.message;
    EXPECT_EQ(third.response.status, 206L);
    EXPECT_EQ(body, content_bytes(55, 0, 1000));
    EXPECT_EQ(handler_.failed_requests(), 2U);

    // A different flaky job has its own counter (job 4: one failure).
    const SoakTarget other{4, 56, 1000, SoakBehavior::flaky};
    const std::string other_url = make_soak_url(base_url_, other);
    const auto other_probe = fetch(other_url, flowget::HttpMethod::get, 0, 1, body);
    ASSERT_TRUE(other_probe.ok()) << other_probe.message;
    const auto other_first = fetch(other_url, flowget::HttpMethod::get, -1, -1, body);
    EXPECT_FALSE(other_first.ok());
    EXPECT_EQ(other_first.response.status, 503L);
    const auto other_second = fetch(other_url, flowget::HttpMethod::get, -1, -1, body);
    ASSERT_TRUE(other_second.ok()) << other_second.message;
    EXPECT_EQ(body, content_bytes(56, 0, 1000));
}

} // namespace
} // namespace flowget::soak
