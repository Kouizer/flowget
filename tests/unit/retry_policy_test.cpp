#include <flowget/retry_policy.h>

#include <chrono>
#include <cstdint>
#include <string>
#include <string_view>

#include <gtest/gtest.h>

namespace {

using flowget::HttpError;
using flowget::RetryClass;
using flowget::RetryInput;

// libcurl CURLE_* codes named in the classification table (curl/curl.h). The unit target does not
// include curl.h, so the stable ABI values are spelled out once here.
constexpr int kCurlCouldntResolveProxy = 5;
constexpr int kCurlCouldntResolveHost = 6;
constexpr int kCurlCouldntConnect = 7;
constexpr int kCurlPartialFile = 18;
constexpr int kCurlWriteError = 23;
constexpr int kCurlOperationTimedout = 28;
constexpr int kCurlSslConnectError = 35;
constexpr int kCurlAbortedByCallback = 42;
constexpr int kCurlTooManyRedirects = 47;
constexpr int kCurlGotNothing = 52;
constexpr int kCurlSendError = 55;
constexpr int kCurlRecvError = 56;
constexpr int kCurlSslPeerVerification = 60;

// Fixed instants: the policy never reads a real clock in tests.
constexpr std::chrono::steady_clock::time_point kSteadyStart{std::chrono::seconds{1'000}};
constexpr std::chrono::system_clock::time_point kWallStart{std::chrono::seconds{1'445'412'480}};
constexpr std::string_view kRfcExampleDate = "Wed, 21 Oct 2015 07:28:00 GMT";

struct Harness {
    std::chrono::steady_clock::time_point steady = kSteadyStart;
    std::chrono::system_clock::time_point wall = kWallStart;
    double random_value = 0.0;

    flowget::RetryPolicy policy{
        [this] { return steady; }, [this] { return wall; }, [this] { return random_value; }};
};

RetryInput make_input(HttpError error,
                      long status = 0,
                      int curl_code = 0,
                      bool prior_success = false,
                      bool cancel = false) {
    RetryInput input;
    input.error = error;
    input.status = status;
    input.curl_code = curl_code;
    input.prior_success = prior_success;
    input.cancel = cancel;
    return input;
}

std::int64_t delay_ms(const flowget::RetryDecision& decision) {
    return decision.delay.count();
}

TEST(RetryClassification, DnsFailuresAreTransient) {
    for (const int code : {kCurlCouldntResolveProxy, kCurlCouldntResolveHost}) {
        EXPECT_EQ(flowget::classify(make_input(HttpError::connect, 0, code)),
                  RetryClass::transient);
        EXPECT_EQ(flowget::classify(make_input(HttpError::none, 0, code)), RetryClass::transient);
    }
}

TEST(RetryClassification, ConnectionFailuresAreTransient) {
    for (const int code :
         {kCurlCouldntConnect, kCurlRecvError, kCurlSendError, kCurlGotNothing, kCurlPartialFile}) {
        EXPECT_EQ(flowget::classify(make_input(HttpError::connect, 0, code)), RetryClass::transient)
            << code;
    }
}

TEST(RetryClassification, TimeoutsAreTransient) {
    EXPECT_EQ(flowget::classify(make_input(HttpError::timeout)), RetryClass::transient);
    EXPECT_EQ(flowget::classify(make_input(HttpError::none, 0, kCurlOperationTimedout)),
              RetryClass::transient);
}

TEST(RetryClassification, RequestTimeoutStatusIsTransient) {
    EXPECT_EQ(flowget::classify(make_input(HttpError::http_status, 408)), RetryClass::transient);
}

TEST(RetryClassification, TooManyRequestsAndUnavailableAreThrottle) {
    EXPECT_EQ(flowget::classify(make_input(HttpError::http_status, 429)), RetryClass::throttle);
    EXPECT_EQ(flowget::classify(make_input(HttpError::http_status, 503)), RetryClass::throttle);
}

TEST(RetryClassification, FirstRequest403IsPermanent) {
    EXPECT_EQ(flowget::classify(make_input(HttpError::http_status, 403, 0, false)),
              RetryClass::permanent);
}

TEST(RetryClassification, 403AfterPriorSuccessIsThrottle) {
    EXPECT_EQ(flowget::classify(make_input(HttpError::http_status, 403, 0, true)),
              RetryClass::throttle);
}

TEST(RetryClassification, ServerErrorsAreTransient) {
    for (const long status : {500L, 502L, 504L}) {
        EXPECT_EQ(flowget::classify(make_input(HttpError::http_status, status)),
                  RetryClass::transient)
            << status;
    }
}

TEST(RetryClassification, NotImplAndVersionNotSupportedArePermanent) {
    for (const long status : {501L, 505L}) {
        EXPECT_EQ(flowget::classify(make_input(HttpError::http_status, status)),
                  RetryClass::permanent)
            << status;
    }
}

TEST(RetryClassification, Other4xxArePermanent) {
    for (const long status : {400L,
                              401L,
                              404L,
                              405L,
                              406L,
                              409L,
                              410L,
                              411L,
                              412L,
                              413L,
                              414L,
                              415L,
                              416L,
                              422L,
                              426L,
                              428L,
                              431L,
                              451L}) {
        EXPECT_EQ(flowget::classify(make_input(HttpError::http_status, status)),
                  RetryClass::permanent)
            << status;
    }
}

TEST(RetryClassification, RedirectsTlsAndInvalidUrlArePermanent) {
    EXPECT_EQ(flowget::classify(make_input(HttpError::none, 0, kCurlTooManyRedirects)),
              RetryClass::permanent);
    EXPECT_EQ(flowget::classify(make_input(HttpError::none, 0, kCurlSslConnectError)),
              RetryClass::permanent);
    EXPECT_EQ(flowget::classify(make_input(HttpError::none, 0, kCurlSslPeerVerification)),
              RetryClass::permanent);
    EXPECT_EQ(flowget::classify(make_input(HttpError::tls)), RetryClass::permanent);
    EXPECT_EQ(flowget::classify(make_input(HttpError::invalid_url)), RetryClass::permanent);
}

TEST(RetryClassification, StorageAndInternalErrorsArePermanent) {
    EXPECT_EQ(flowget::classify(make_input(HttpError::io)), RetryClass::permanent);
    EXPECT_EQ(flowget::classify(make_input(HttpError::internal)), RetryClass::permanent);
}

TEST(RetryClassification, AbortAndCancelAreNeverRetried) {
    EXPECT_EQ(flowget::classify(make_input(HttpError::aborted)), RetryClass::permanent);
    EXPECT_EQ(flowget::classify(make_input(HttpError::none, 0, kCurlAbortedByCallback)),
              RetryClass::permanent);
    EXPECT_EQ(flowget::classify(make_input(HttpError::aborted, 0, 0, false, true)),
              RetryClass::cancelled);
}

TEST(RetryClassification, WriteErrorUsesTheSinkReason) {
    EXPECT_EQ(flowget::classify(make_input(HttpError::io, 0, kCurlWriteError)),
              RetryClass::permanent);
    EXPECT_EQ(flowget::classify(make_input(HttpError::aborted, 0, kCurlWriteError)),
              RetryClass::permanent);
    EXPECT_EQ(flowget::classify(make_input(HttpError::none, 0, kCurlWriteError)),
              RetryClass::permanent);
}

TEST(RetryClassification, ThreeXxIsPermanent) {
    EXPECT_EQ(flowget::classify(make_input(HttpError::http_status, 302)), RetryClass::permanent);
}

TEST(RetryBackoff, ExponentialSequence) {
    EXPECT_EQ(flowget::backoff_delay(0).count(), 500);
    EXPECT_EQ(flowget::backoff_delay(1).count(), 500);
    EXPECT_EQ(flowget::backoff_delay(2).count(), 1000);
    EXPECT_EQ(flowget::backoff_delay(3).count(), 2000);
    EXPECT_EQ(flowget::backoff_delay(4).count(), 4000);
}

TEST(RetryBackoff, CapsAtThirtySeconds) {
    EXPECT_EQ(flowget::backoff_delay(7).count(), 30'000);
    EXPECT_EQ(flowget::backoff_delay(100).count(), 30'000);
}

TEST(RetryBackoff, EqualJitterLowerBoundIsHalf) {
    Harness h;
    h.random_value = 0.0;
    for (const std::int64_t expected : {250, 500, 1000, 2000}) {
        const auto decision = h.policy.on_failure(make_input(HttpError::timeout));
        ASSERT_TRUE(decision.retry);
        EXPECT_EQ(delay_ms(decision), expected);
    }
}

TEST(RetryBackoff, EqualJitterUpperBoundStaysBelowTheWindow) {
    Harness h;
    h.random_value = 0.999'999;
    for (const std::int64_t lower : {250, 500, 1000, 2000}) {
        const auto decision = h.policy.on_failure(make_input(HttpError::timeout));
        ASSERT_TRUE(decision.retry);
        EXPECT_GE(delay_ms(decision), lower);
        EXPECT_LT(delay_ms(decision), lower * 2);
    }
}

TEST(RetryBackoff, JitterAlwaysStaysInsideTheWindow) {
    for (const double random_value : {0.0, 0.25, 0.5, 0.75, 0.999}) {
        Harness h;
        h.random_value = random_value;
        const auto decision = h.policy.on_failure(make_input(HttpError::timeout));
        ASSERT_TRUE(decision.retry);
        EXPECT_GE(delay_ms(decision), 250);
        EXPECT_LT(delay_ms(decision), 500);
    }
}

TEST(RetryAfterParsing, DeltaSeconds) {
    const auto value = flowget::parse_retry_after("30", kWallStart);
    EXPECT_TRUE(value.present);
    EXPECT_FALSE(value.capped);
    EXPECT_EQ(value.delay.count(), 30'000);
    EXPECT_TRUE(value.note.empty());
}

TEST(RetryAfterParsing, ZeroFloorsAtHundredMilliseconds) {
    const auto value = flowget::parse_retry_after("0", kWallStart);
    EXPECT_TRUE(value.present);
    EXPECT_EQ(value.delay.count(), 100);
}

TEST(RetryAfterParsing, HttpDateInTheFuture) {
    const auto value =
        flowget::parse_retry_after(kRfcExampleDate, kWallStart - std::chrono::seconds{10});
    EXPECT_TRUE(value.present);
    EXPECT_FALSE(value.capped);
    EXPECT_EQ(value.delay.count(), 10'000);
}

TEST(RetryAfterParsing, PastHttpDateFloorsAtHundredMilliseconds) {
    const auto value =
        flowget::parse_retry_after(kRfcExampleDate, kWallStart + std::chrono::seconds{60});
    EXPECT_TRUE(value.present);
    EXPECT_EQ(value.delay.count(), 100);
}

TEST(RetryAfterParsing, InvalidValueIsIgnored) {
    for (const std::string_view text : {"", "   ", "not-a-date"}) {
        const auto value = flowget::parse_retry_after(text, kWallStart);
        EXPECT_FALSE(value.present);
    }
}

TEST(RetryAfterParsing, OverCapIsCappedWithNote) {
    const auto value = flowget::parse_retry_after("120", kWallStart);
    EXPECT_TRUE(value.present);
    EXPECT_TRUE(value.capped);
    EXPECT_EQ(value.delay.count(), 60'000);
    EXPECT_NE(value.note.find("120"), std::string::npos);
    EXPECT_NE(value.note.find("60"), std::string::npos);
}

TEST(RetryAfterParsing, ExactlyTheCapIsNotCapped) {
    const auto value = flowget::parse_retry_after("60", kWallStart);
    EXPECT_TRUE(value.present);
    EXPECT_FALSE(value.capped);
    EXPECT_EQ(value.delay.count(), 60'000);
    EXPECT_TRUE(value.note.empty());
}

TEST(RetryAfterParsing, FarFutureDateIsCapped) {
    const auto value = flowget::parse_retry_after("Wed, 01 Jan 2200 00:00:00 GMT", kWallStart);
    EXPECT_TRUE(value.present);
    EXPECT_TRUE(value.capped);
    EXPECT_EQ(value.delay.count(), 60'000);
}

TEST(RetryAfterParsing, OverflowingSecondsAreCappedInsteadOfWrapping) {
    const auto value = flowget::parse_retry_after("999999999999999999999999", kWallStart);
    EXPECT_TRUE(value.present);
    EXPECT_TRUE(value.capped);
    EXPECT_EQ(value.delay.count(), 60'000);
}

TEST(RetryAfterParsing, SurroundingWhitespaceIsIgnored) {
    const auto value = flowget::parse_retry_after(" \t 30 \t ", kWallStart);
    EXPECT_TRUE(value.present);
    EXPECT_EQ(value.delay.count(), 30'000);
}

TEST(RetryPolicyRetryAfter, ThrottleUsesHeaderWithoutJitter) {
    Harness h;
    const auto decision = h.policy.on_failure(make_input(HttpError::http_status, 429), "2");
    ASSERT_TRUE(decision.retry);
    EXPECT_EQ(decision.retry_class, RetryClass::throttle);
    EXPECT_EQ(delay_ms(decision), 2'000);
    EXPECT_FALSE(decision.retry_after_capped);
}

TEST(RetryPolicyRetryAfter, ThrottleWithoutHeaderFallsBackToJitteredBackoff) {
    Harness h;
    const auto decision = h.policy.on_failure(make_input(HttpError::http_status, 429), "");
    ASSERT_TRUE(decision.retry);
    EXPECT_GE(delay_ms(decision), 250);
    EXPECT_LT(delay_ms(decision), 500);
}

TEST(RetryPolicyRetryAfter, ZeroAndPastDateUseTheHundredMillisecondFloor) {
    Harness h;
    const auto zero = h.policy.on_failure(make_input(HttpError::http_status, 503), "0");
    ASSERT_TRUE(zero.retry);
    EXPECT_EQ(delay_ms(zero), 100);

    h.wall = kWallStart + std::chrono::seconds{60};
    const auto past = h.policy.on_failure(make_input(HttpError::http_status, 503), kRfcExampleDate);
    ASSERT_TRUE(past.retry);
    EXPECT_EQ(delay_ms(past), 100);
}

TEST(RetryPolicyRetryAfter, OverCapSetsNoteAndCappedFlag) {
    Harness h;
    const auto decision = h.policy.on_failure(make_input(HttpError::http_status, 503), "120");
    ASSERT_TRUE(decision.retry);
    EXPECT_EQ(delay_ms(decision), 60'000);
    EXPECT_TRUE(decision.retry_after_capped);
    EXPECT_NE(decision.note.find("capped"), std::string::npos);
}

TEST(RetryPolicyRetryAfter, NonThrottleClassIgnoresTheHeader) {
    Harness h;
    const auto decision = h.policy.on_failure(make_input(HttpError::http_status, 500), "120");
    ASSERT_TRUE(decision.retry);
    EXPECT_FALSE(decision.retry_after_capped);
    EXPECT_GE(delay_ms(decision), 250);
    EXPECT_LT(delay_ms(decision), 500);
}

TEST(RetryPolicyBudget, BelowResetThresholdStillCountsTheAttempt) {
    Harness h;
    ASSERT_TRUE(h.policy.on_failure(make_input(HttpError::timeout)).retry);
    EXPECT_EQ(h.policy.consecutive_failures(), 1);

    h.policy.note_progress(flowget::kProgressResetBytes - 1);
    EXPECT_EQ(h.policy.consecutive_failures(), 1);

    ASSERT_TRUE(h.policy.on_failure(make_input(HttpError::timeout)).retry);
    EXPECT_EQ(h.policy.consecutive_failures(), 2);
}

TEST(RetryPolicyBudget, ExactlyResetThresholdClearsTheBudget) {
    Harness h;
    ASSERT_TRUE(h.policy.on_failure(make_input(HttpError::timeout)).retry);
    EXPECT_EQ(h.policy.consecutive_failures(), 1);

    h.policy.note_progress(flowget::kProgressResetBytes);
    EXPECT_EQ(h.policy.consecutive_failures(), 0);
    EXPECT_EQ(h.policy.wait_spent().count(), 0);

    // The attempt that crossed the threshold is not a failed attempt even though it ended in an
    // error; the next attempt starts a fresh budget.
    ASSERT_TRUE(h.policy.on_failure(make_input(HttpError::timeout)).retry);
    EXPECT_EQ(h.policy.consecutive_failures(), 0);

    ASSERT_TRUE(h.policy.on_failure(make_input(HttpError::timeout)).retry);
    EXPECT_EQ(h.policy.consecutive_failures(), 1);
}

TEST(RetryPolicyBudget, ThresholdCanBeCrossedInChunks) {
    Harness h;
    ASSERT_TRUE(h.policy.on_failure(make_input(HttpError::timeout)).retry);
    h.policy.note_progress(flowget::kProgressResetBytes / 2);
    EXPECT_EQ(h.policy.consecutive_failures(), 1);
    h.policy.note_progress(flowget::kProgressResetBytes / 2);
    EXPECT_EQ(h.policy.consecutive_failures(), 0);
}

TEST(RetryPolicyBudget, ProgressAttemptIsNotCountedAsFailed) {
    Harness h;
    ASSERT_TRUE(h.policy.on_failure(make_input(HttpError::timeout)).retry);
    h.policy.note_progress(flowget::kProgressResetBytes);
    ASSERT_TRUE(h.policy.on_failure(make_input(HttpError::timeout)).retry);
    EXPECT_EQ(h.policy.consecutive_failures(), 0);

    ASSERT_TRUE(h.policy.on_failure(make_input(HttpError::timeout)).retry);
    EXPECT_EQ(h.policy.consecutive_failures(), 1);
}

TEST(RetryPolicyBudget, TwentyDisconnectsWithProgressNeverExhaust) {
    Harness h;
    for (int attempt = 0; attempt < 20; ++attempt) {
        h.policy.note_progress(128 * 1024);
        const auto decision = h.policy.on_failure(make_input(HttpError::timeout));
        ASSERT_TRUE(decision.retry) << "disconnect " << attempt;
    }
    EXPECT_EQ(h.policy.consecutive_failures(), 0);
}

TEST(RetryPolicyBudget, FifthConsecutiveNoProgressFailureIsTerminal) {
    Harness h;
    for (int attempt = 0; attempt < 4; ++attempt) {
        ASSERT_TRUE(h.policy.on_failure(make_input(HttpError::timeout)).retry) << attempt;
    }
    const auto terminal = h.policy.on_failure(make_input(HttpError::timeout));
    EXPECT_FALSE(terminal.retry);
    EXPECT_EQ(terminal.retry_class, RetryClass::transient);
    EXPECT_FALSE(terminal.note.empty());
}

TEST(RetryPolicyBudget, ProgressResetsFourPlusOnePlusFour) {
    Harness h;
    for (int attempt = 0; attempt < 4; ++attempt) {
        ASSERT_TRUE(h.policy.on_failure(make_input(HttpError::timeout)).retry) << attempt;
    }
    h.policy.note_progress(flowget::kProgressResetBytes);
    // One progressed attempt that still failed (not counted) plus four no-progress failures all
    // retry; the next no-progress failure is the fifth and is terminal.
    for (int attempt = 0; attempt < 5; ++attempt) {
        ASSERT_TRUE(h.policy.on_failure(make_input(HttpError::timeout)).retry) << attempt;
    }
    EXPECT_FALSE(h.policy.on_failure(make_input(HttpError::timeout)).retry);
}

TEST(RetryPolicyBudget, WaitBudgetCapsRetries) {
    Harness h;
    for (int attempt = 0; attempt < 2; ++attempt) {
        const auto decision = h.policy.on_failure(make_input(HttpError::http_status, 429), "60");
        ASSERT_TRUE(decision.retry) << attempt;
        EXPECT_EQ(delay_ms(decision), 60'000);
    }
    EXPECT_EQ(h.policy.wait_spent().count(), 120'000);

    const auto terminal = h.policy.on_failure(make_input(HttpError::http_status, 429), "60");
    EXPECT_FALSE(terminal.retry);
    EXPECT_NE(terminal.note.find("wait"), std::string::npos);
}

TEST(RetryPolicyBudget, ProgressResetsTheWaitBudget) {
    Harness h;
    for (int attempt = 0; attempt < 2; ++attempt) {
        ASSERT_TRUE(h.policy.on_failure(make_input(HttpError::http_status, 429), "60").retry);
    }
    h.policy.note_progress(flowget::kProgressResetBytes);
    EXPECT_EQ(h.policy.wait_spent().count(), 0);

    const auto decision = h.policy.on_failure(make_input(HttpError::http_status, 429), "60");
    ASSERT_TRUE(decision.retry);
    EXPECT_EQ(h.policy.wait_spent().count(), 60'000);
}

TEST(RetryPolicyBudget, NoProgressWallCapsRetries) {
    Harness h;
    h.steady = kSteadyStart + std::chrono::seconds{121};
    const auto terminal = h.policy.on_failure(make_input(HttpError::timeout));
    EXPECT_FALSE(terminal.retry);
    EXPECT_NE(terminal.note.find("wall"), std::string::npos);
}

TEST(RetryPolicyBudget, RetryExactlyAtTheWallBoundaryIsAllowed) {
    Harness h;
    h.steady = kSteadyStart + std::chrono::seconds{120} - std::chrono::milliseconds{250};
    const auto decision = h.policy.on_failure(make_input(HttpError::timeout));
    ASSERT_TRUE(decision.retry);
    EXPECT_EQ(delay_ms(decision), 250);
}

TEST(RetryPolicyBudget, PermanentFailureDoesNotConsumeTheBudget) {
    Harness h;
    EXPECT_FALSE(h.policy.on_failure(make_input(HttpError::http_status, 404)).retry);
    EXPECT_EQ(h.policy.consecutive_failures(), 0);
    EXPECT_TRUE(h.policy.on_failure(make_input(HttpError::timeout)).retry);
}

TEST(RetryPolicyCancel, CancelStopsRetries) {
    Harness h;
    h.policy.cancel();
    EXPECT_TRUE(h.policy.cancelled());
    const auto decision = h.policy.on_failure(make_input(HttpError::timeout));
    EXPECT_FALSE(decision.retry);
    EXPECT_EQ(decision.retry_class, RetryClass::cancelled);
    EXPECT_EQ(delay_ms(decision), 0);
}

TEST(RetryPolicyCancel, InputCancelStopsRetries) {
    Harness h;
    const auto decision = h.policy.on_failure(make_input(HttpError::timeout, 0, 0, false, true));
    EXPECT_FALSE(decision.retry);
    EXPECT_EQ(decision.retry_class, RetryClass::cancelled);
}

} // namespace
