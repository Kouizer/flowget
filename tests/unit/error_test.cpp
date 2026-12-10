#include <flowget/download.h>
#include <flowget/error.h>
#include <flowget/probe.h>

#include "exit_code.h"

#include <array>
#include <string>

#include <gtest/gtest.h>

namespace {

using flowget::DownloadSummary;
using flowget::ErrorCode;
using flowget::HttpError;
using flowget::ProbeResult;
using flowget::cli::exit_code_for;

// The last enumerator is `internal` by convention: new values go before it. This keeps a numeric
// range check possible (see error_test.cpp). The test also pins the count, so an inserted value
// fails to compile even if a production switch was silenced with `default:`.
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

// `internal` must stay the last enumerator (see error.h). Adding a value before it changes this
// number and breaks the build here, even when a production switch was given a `default:`.
static_assert(static_cast<int>(ErrorCode::internal) == 10,
              "new ErrorCode value: add it before `internal`, extend kAllCodes and the tests");

// Compile-time enumeration guard (S8b mutation e). This switch deliberately has no `default:`:
// adding an ErrorCode value makes this translation unit fail to compile with -Wswitch/-Werror even
// when a production switch was silenced with `default:`. That is what keeps the "no default" rule
// honest — the compiler protects the mapping, this test protects the enum.
constexpr bool is_known_code(ErrorCode code) {
    switch (code) {
    case ErrorCode::ok:
    case ErrorCode::invalid_argument:
    case ErrorCode::out_of_memory:
    case ErrorCode::not_found:
    case ErrorCode::unsupported:
    case ErrorCode::cancelled:
    case ErrorCode::io:
    case ErrorCode::network:
    case ErrorCode::range_not_supported:
    case ErrorCode::checksum_mismatch:
    case ErrorCode::internal:
        return true;
    }
    return false;
}

DownloadSummary failed(HttpError error, long status = 0) {
    DownloadSummary summary;
    summary.http.error = error;
    summary.http.response.status = status;
    return summary;
}

// One failure taxonomy, one spelling: the C ABI and the C++ enum must never drift apart.
TEST(ErrorModel, ErrorCodeNamesMatchTheCStatusNames) {
    for (const ErrorCode code : kAllCodes) {
        EXPECT_TRUE(is_known_code(code)) << "code index " << static_cast<int>(code);
        EXPECT_STREQ(flowget::error_code_name(code),
                     flowget_status_name(flowget::to_flowget_status(code)))
            << "code index " << static_cast<int>(code);
    }
}

// D2 table, one row per HttpError value. The static_assert keeps this table honest: adding an
// HttpError enumerator without a row fails to compile (the array size no longer covers all values).
constexpr std::size_t kHttpErrorCount = 9;
static_assert(static_cast<std::size_t>(HttpError::internal) + 1 == kHttpErrorCount,
              "new HttpError value: extend EveryHttpErrorIsClassified");

TEST(ErrorModel, EveryHttpErrorIsClassified) {
    EXPECT_EQ(flowget::classify(failed(HttpError::none)), ErrorCode::ok);
    EXPECT_EQ(flowget::classify(failed(HttpError::invalid_url)), ErrorCode::invalid_argument);
    EXPECT_EQ(flowget::classify(failed(HttpError::connect)), ErrorCode::network);
    EXPECT_EQ(flowget::classify(failed(HttpError::tls)), ErrorCode::network);
    EXPECT_EQ(flowget::classify(failed(HttpError::timeout)), ErrorCode::network);
    EXPECT_EQ(flowget::classify(failed(HttpError::aborted)), ErrorCode::cancelled);
    EXPECT_EQ(flowget::classify(failed(HttpError::io)), ErrorCode::io);
    EXPECT_EQ(flowget::classify(failed(HttpError::internal)), ErrorCode::internal);

    EXPECT_EQ(flowget::classify(failed(HttpError::http_status, 404)), ErrorCode::not_found);
    EXPECT_EQ(flowget::classify(failed(HttpError::http_status, 410)), ErrorCode::not_found);
    EXPECT_EQ(flowget::classify(failed(HttpError::http_status, 403)), ErrorCode::network);
    EXPECT_EQ(flowget::classify(failed(HttpError::http_status, 500)), ErrorCode::network);
}

// A failure outside the HTTP layer carries only `message` (D2). The same shape with an empty
// message is a successful summary and must stay `ok`.
TEST(ErrorModel, IoMessageWithoutHttpErrorIsIo) {
    DownloadSummary summary;
    summary.message = "cannot create out.bin: access denied";
    EXPECT_EQ(flowget::classify(summary), ErrorCode::io);

    DownloadSummary clean;
    EXPECT_EQ(flowget::classify(clean), ErrorCode::ok);
}

TEST(ErrorModel, CancelledIsNotAFailureOfTheNetwork) {
    EXPECT_EQ(flowget::classify(failed(HttpError::aborted)), ErrorCode::cancelled);
}

// The user-visible wording must be byte-for-byte what the CLI printed before S8b.
TEST(ErrorModel, DescribeErrorMatchesTheOldCliWording) {
    DownloadSummary own_message;
    own_message.http.error = HttpError::io;
    own_message.message = "disk full";
    own_message.http.message = "detail";
    EXPECT_EQ(flowget::describe_error(own_message), "disk full");

    DownloadSummary http_message;
    http_message.http.error = HttpError::http_status;
    http_message.http.response.status = 404;
    http_message.http.message = "HTTP status 404";
    EXPECT_EQ(flowget::describe_error(http_message), "HTTP status 404");

    DownloadSummary none;
    none.http.error = HttpError::connect;
    EXPECT_EQ(flowget::describe_error(none), flowget::http_error_name(HttpError::connect));

    ProbeResult probe_message;
    probe_message.message = "HTTP status 410";
    EXPECT_EQ(flowget::describe_error(probe_message), "HTTP status 410");

    ProbeResult probe_plain;
    probe_plain.error = HttpError::connect;
    EXPECT_EQ(flowget::describe_error(probe_plain), flowget::http_error_name(HttpError::connect));
}

// The CLI exit-code table (S8 plan §2.3). 2 comes from the argument parser and 3 from S8c, so
// neither is produced by this function yet.
TEST(ErrorModel, ExitCodeTable) {
    EXPECT_EQ(exit_code_for(ErrorCode::ok), 0);
    EXPECT_EQ(exit_code_for(ErrorCode::cancelled), 130);
    EXPECT_EQ(exit_code_for(ErrorCode::checksum_mismatch), 3);
    EXPECT_EQ(exit_code_for(ErrorCode::invalid_argument), 1);
    EXPECT_EQ(exit_code_for(ErrorCode::out_of_memory), 1);
    EXPECT_EQ(exit_code_for(ErrorCode::not_found), 1);
    EXPECT_EQ(exit_code_for(ErrorCode::unsupported), 1);
    EXPECT_EQ(exit_code_for(ErrorCode::io), 1);
    EXPECT_EQ(exit_code_for(ErrorCode::network), 1);
    EXPECT_EQ(exit_code_for(ErrorCode::range_not_supported), 1);
    EXPECT_EQ(exit_code_for(ErrorCode::internal), 1);
}

} // namespace
