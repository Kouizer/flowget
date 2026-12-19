#include <flowget/download.h>
#include <flowget/download_job.h>
#include <flowget/error.h>
#include <flowget/secret_mask.h>

#include <array>
#include <string>

#include <gtest/gtest.h>

namespace {

using flowget::DownloadJobResult;
using flowget::DownloadState;
using flowget::DownloadSummary;
using flowget::ErrorCode;
using flowget::HttpError;

constexpr std::array<ErrorCode, 11> kAllCodes = {
    ErrorCode::ok,
    ErrorCode::invalid_argument,
    ErrorCode::out_of_memory,
    ErrorCode::not_found,
    ErrorCode::unsupported,
    ErrorCode::cancelled,
    ErrorCode::io,
    ErrorCode::network,
    ErrorCode::range_not_supported,
    ErrorCode::checksum_mismatch,
    ErrorCode::internal,
};

TEST(DownloadJob, StateNamesAndIntsAreStable) {
    EXPECT_STREQ(flowget::download_state_name(DownloadState::queued), "queued");
    EXPECT_STREQ(flowget::download_state_name(DownloadState::running), "running");
    EXPECT_STREQ(flowget::download_state_name(DownloadState::paused), "paused");
    EXPECT_STREQ(flowget::download_state_name(DownloadState::completed), "completed");
    EXPECT_STREQ(flowget::download_state_name(DownloadState::failed), "failed");
    EXPECT_STREQ(flowget::download_state_name(DownloadState::cancelled), "cancelled");

    for (int value = 0; value < flowget::kDownloadStateCount; ++value) {
        const auto state = flowget::download_state_from_int(value);
        ASSERT_TRUE(state.has_value());
        EXPECT_EQ(static_cast<int>(state.value()), value);
    }
    EXPECT_FALSE(flowget::download_state_from_int(-1).has_value());
    EXPECT_FALSE(flowget::download_state_from_int(flowget::kDownloadStateCount).has_value());
}

TEST(DownloadJob, TransitionTableMatchesTheContract) {
    constexpr std::array<DownloadState, 6> kStates = {
        DownloadState::queued,
        DownloadState::running,
        DownloadState::paused,
        DownloadState::completed,
        DownloadState::failed,
        DownloadState::cancelled,
    };
    const auto allowed = [](DownloadState from, DownloadState to) {
        if (from == DownloadState::queued) {
            return to == DownloadState::running || to == DownloadState::paused ||
                   to == DownloadState::cancelled;
        }
        if (from == DownloadState::running) {
            return to == DownloadState::queued || to == DownloadState::paused ||
                   to == DownloadState::completed || to == DownloadState::failed ||
                   to == DownloadState::cancelled;
        }
        if (from == DownloadState::paused) {
            return to == DownloadState::queued || to == DownloadState::cancelled;
        }
        if (from == DownloadState::failed) {
            return to == DownloadState::queued || to == DownloadState::cancelled;
        }
        return false;
    };

    for (const DownloadState from : kStates) {
        EXPECT_EQ(flowget::download_state_is_terminal(from),
                  from == DownloadState::completed || from == DownloadState::cancelled);
        for (const DownloadState to : kStates) {
            EXPECT_EQ(flowget::is_valid_state_transition(from, to), allowed(from, to))
                << flowget::download_state_name(from) << " -> " << flowget::download_state_name(to);
        }
    }
}

TEST(DownloadJob, ErrorCodesRoundTripThroughTheirStableNames) {
    for (const ErrorCode code : kAllCodes) {
        const char* name = flowget::error_code_name(code);
        const auto parsed = flowget::error_code_from_name(name);
        ASSERT_TRUE(parsed.has_value()) << name;
        EXPECT_EQ(parsed.value(), code);
    }
    EXPECT_FALSE(flowget::error_code_from_name("").has_value());
    EXPECT_FALSE(flowget::error_code_from_name("not_a_code").has_value());
    EXPECT_FALSE(flowget::error_code_from_name("NETWORK").has_value());
}

TEST(DownloadJob, StateForErrorCodeMapsOkCancelledAndEverythingElse) {
    for (const ErrorCode code : kAllCodes) {
        const DownloadState state = flowget::state_for_error_code(code);
        if (code == ErrorCode::ok) {
            EXPECT_EQ(state, DownloadState::completed);
        } else if (code == ErrorCode::cancelled) {
            EXPECT_EQ(state, DownloadState::cancelled);
        } else {
            EXPECT_EQ(state, DownloadState::failed) << flowget::error_code_name(code);
        }
    }
}

TEST(DownloadJob, SummaryMappingUsesS8bClassifyAndMasksTheMessage) {
    DownloadSummary ok;
    const DownloadJobResult success = flowget::job_result_from_summary(ok);
    EXPECT_EQ(success.state, DownloadState::completed);
    EXPECT_EQ(success.error_code, ErrorCode::ok);
    EXPECT_TRUE(success.error_message.empty());

    DownloadSummary failed;
    failed.http.error = HttpError::connect;
    failed.message = "cannot reach http://kullanici:parola@host/file?token=raw";
    const DownloadJobResult failure = flowget::job_result_from_summary(failed);
    EXPECT_EQ(failure.state, DownloadState::failed);
    EXPECT_EQ(failure.error_code, ErrorCode::network);
    EXPECT_NE(failure.error_message.find("http://***@host"), std::string::npos);
    EXPECT_EQ(failure.error_message.find("parola"), std::string::npos);

    DownloadSummary cancelled;
    cancelled.http.error = HttpError::aborted;
    const DownloadJobResult stop = flowget::job_result_from_summary(cancelled);
    EXPECT_EQ(stop.state, DownloadState::cancelled);
    EXPECT_EQ(stop.error_code, ErrorCode::cancelled);

    DownloadSummary mismatch;
    mismatch.checksum_mismatch = true;
    mismatch.message = "checksum mismatch";
    const DownloadJobResult hash_failure = flowget::job_result_from_summary(mismatch);
    EXPECT_EQ(hash_failure.state, DownloadState::failed);
    EXPECT_EQ(hash_failure.error_code, ErrorCode::checksum_mismatch);
    EXPECT_EQ(hash_failure.error_message, "checksum mismatch");
}

TEST(DownloadJob, MaskJobOptionsForDisplayHidesSensitiveHeadersAndProxySecrets) {
    flowget::JobOptions options;
    options.user_agent = "FlowGet-Test/1";
    options.proxy = "http://user:S3CR3T-xyz@proxy.test:8080/path?token=S3CR3T-xyz#frag";
    options.connections = 4;
    options.expected_sha256 = std::string(64, 'a');
    options.headers = {
        {"authorization", "Bearer S3CR3T-xyz"},
        {"Cookie", "session=S3CR3T-xyz"},
        {"Proxy-Authorization", "Basic S3CR3T-xyz"},
        {"Set-Cookie", "a=S3CR3T-xyz"},
        {"x-api-key", "S3CR3T-xyz"},
        {"x-auth-token", "S3CR3T-xyz"},
        {"Referer", "https://ref.test/page"},
        {"X-Custom", "visible"},
    };

    const flowget::JobOptions masked = flowget::mask_job_options_for_display(options);
    EXPECT_EQ(masked.user_agent, "FlowGet-Test/1");
    EXPECT_EQ(masked.connections, 4);
    EXPECT_EQ(masked.expected_sha256, std::string(64, 'a'));
    ASSERT_TRUE(masked.proxy.has_value());
    EXPECT_EQ(*masked.proxy, "http://***@proxy.test:8080/path?token=***#frag");
    ASSERT_EQ(masked.headers.size(), options.headers.size());
    for (const auto& [name, value] : masked.headers) {
        if (flowget::is_sensitive_header(name)) {
            EXPECT_EQ(value, "***") << name;
        } else {
            EXPECT_EQ(value.find("S3CR3T-xyz"), std::string::npos) << name;
        }
    }
    EXPECT_EQ(masked.headers[0].second, "***");
    EXPECT_EQ(masked.headers[7].second, "visible");
    // The input is not mutated; a proxy without secrets stays readable.
    EXPECT_EQ(options.headers[0].second, "Bearer S3CR3T-xyz");
    EXPECT_EQ(*options.proxy, "http://user:S3CR3T-xyz@proxy.test:8080/path?token=S3CR3T-xyz#frag");

    flowget::JobOptions plain;
    const flowget::JobOptions plain_masked = flowget::mask_job_options_for_display(plain);
    EXPECT_FALSE(plain_masked.proxy.has_value());
    EXPECT_TRUE(plain_masked.headers.empty());
}

} // namespace
