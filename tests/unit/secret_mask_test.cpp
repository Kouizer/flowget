// S8d: the masking helpers are the single gate between user-supplied secrets and any log line. The
// unit tests pin the sensitive-name list and the userinfo rewrite independently of the CLI.

#include <flowget/download.h>
#include <flowget/error.h>
#include <flowget/secret_mask.h>

#include <string>

#include <gtest/gtest.h>

namespace {

TEST(SecretMask, MaskHeader) {
    for (const char* name : {"authorization",
                             "Authorization",
                             "AUTHORIZATION",
                             "proxy-authorization",
                             "Cookie",
                             "set-cookie",
                             "x-api-key",
                             "X-Auth-Token"}) {
        EXPECT_TRUE(flowget::is_sensitive_header(name)) << name;
    }
    for (const char* name : {"content-type", "referer", "user-agent", "x-one", ""}) {
        EXPECT_FALSE(flowget::is_sensitive_header(name)) << name;
    }
}

TEST(SecretMask, MaskUrlUserinfo) {
    EXPECT_EQ(flowget::mask_url_userinfo("http://user:pass@host:8080/x"), "http://***@host:8080/x");
    EXPECT_EQ(flowget::mask_url_userinfo("https://user@host/x"), "https://***@host/x");
    EXPECT_EQ(flowget::mask_url_userinfo("socks5h://u:p@[::1]:1080"), "socks5h://***@[::1]:1080");
    // A '@' outside the authority belongs to the path and must stay untouched.
    EXPECT_EQ(flowget::mask_url_userinfo("http://host/path@name"), "http://host/path@name");
    // No userinfo, no scheme, or an IPv6 literal: unchanged.
    EXPECT_EQ(flowget::mask_url_userinfo("http://[::1]:8080/x"), "http://[::1]:8080/x");
    EXPECT_EQ(flowget::mask_url_userinfo("not a url"), "not a url");
    // A password that itself contains ':' stays hidden as a whole.
    EXPECT_EQ(flowget::mask_url_userinfo("http://u:pa:ss@host/x"), "http://***@host/x");
}

TEST(SecretMask, MaskUrlQuery) {
    struct Case {
        std::string_view input;
        std::string_view expected;
    };

    const Case cases[] = {
        // Every value becomes "***"; keys stay so a failure line is still debuggable.
        {"https://h/p?a=1&token=abc#frag", "https://h/p?a=***&token=***#frag"},
        // No query, empty query, or a fragment-only '?' marker: unchanged.
        {"https://h/p", "https://h/p"},
        {"https://h/p?", "https://h/p?"},
        {"https://h/p?#frag", "https://h/p?#frag"},
        {"https://h/p#frag?x=1", "https://h/p#frag?x=1"},
        // Valueless flags stay readable; a '=' pair always masks its value.
        {"https://h/p?flag", "https://h/p?flag"},
        {"https://h/p?flag&token=abc", "https://h/p?flag&token=***"},
        {"https://h/p?flag&other", "https://h/p?flag&other"},
        // A ';' is a separator in the old query format too.
        {"https://h/p?a=1;b=2", "https://h/p?a=***;b=***"},
        // Repeated keys are masked independently, and empty values are not a loophole.
        {"https://h/p?id=1&id=2&empty=", "https://h/p?id=***&id=***&empty=***"},
        // An encoded separator or '=' stays inside one pair and the whole value is masked.
        {"https://h/p?next=a%26b%3Dc&x=1", "https://h/p?next=***&x=***"},
        {"https://h/p?eq=a=b", "https://h/p?eq=***"},
        // A second '?' inside the query is data, not a new delimiter.
        {"https://h/p?a=1?b=2", "https://h/p?a=***"},
        // Path '@' is untouched by query masking; IPv6 authority stays intact.
        {"https://h/user@host/p?x=1", "https://h/user@host/p?x=***"},
        {"http://[::1]:8080/p?token=abc", "http://[::1]:8080/p?token=***"},
        // Userinfo is mask_url_userinfo's job, not this function's.
        {"http://u:p@h/p?x=1", "http://u:p@h/p?x=***"},
        // Broken/truncated pairs still must not leak a value.
        {"https://h/p?=1", "https://h/p?=***"},
        {"https://h/p?a=1&", "https://h/p?a=***&"},
        {"https://h/p?&&a=1", "https://h/p?&&a=***"},
        {"not a url", "not a url"},
    };
    for (const Case& test : cases) {
        EXPECT_EQ(flowget::mask_url_query(test.input), test.expected) << test.input;
    }

    // A long query with many pairs and a large value is masked in full.
    std::string long_url = "https://h/p?";
    for (int index = 0; index < 200; ++index) {
        long_url += "k" + std::to_string(index) + "=v" + std::to_string(index) + "&";
    }
    long_url += "big=" + std::string(8192, 'x') + "#tail";
    std::string long_expected = "https://h/p?";
    for (int index = 0; index < 200; ++index) {
        long_expected += "k" + std::to_string(index) + "=***&";
    }
    long_expected += "big=***#tail";
    EXPECT_EQ(flowget::mask_url_query(long_url), long_expected);
}

TEST(SecretMask, MaskUrlsInText) {
    EXPECT_EQ(flowget::mask_urls_in_text("failed to reach http://u:p@host/x after 3 tries"),
              "failed to reach http://***@host/x after 3 tries");
    EXPECT_EQ(flowget::mask_urls_in_text("no url here"), "no url here");
    // Free text gets both masks: userinfo and query values.
    EXPECT_EQ(
        flowget::mask_urls_in_text("failed to reach http://u:p@host/x?token=abc after 3 tries"),
        "failed to reach http://***@host/x?token=*** after 3 tries");
    // Every embedded URL is handled, and the text between them is untouched.
    EXPECT_EQ(flowget::mask_urls_in_text("first http://u:p@a/1?t=1 then https://b/2?k=2#f end"),
              "first http://***@a/1?t=*** then https://b/2?k=***#f end");
    // A question mark that is not part of a URL is prose, not a query.
    EXPECT_EQ(flowget::mask_urls_in_text("failed? a=b"), "failed? a=b");
    // URLs inside quotes stop at the quote so the closing delimiter is preserved.
    EXPECT_EQ(flowget::mask_urls_in_text("url \"https://h/p?x=1\" failed"),
              "url \"https://h/p?x=***\" failed");
}

TEST(SecretMask, MaskSensitiveHeadersInText) {
    EXPECT_EQ(flowget::mask_sensitive_headers_in_text("Authorization: Bearer S3CR3T-xyz"),
              "Authorization: ***");
    EXPECT_EQ(flowget::mask_sensitive_headers_in_text("failed (authorization: Basic S3CR3T-xyz)"),
              "failed (authorization: ***");
    // Non-sensitive headers and colon-less mentions stay readable.
    EXPECT_EQ(flowget::mask_sensitive_headers_in_text("X-Request-Id: keep-me"),
              "X-Request-Id: keep-me");
    EXPECT_EQ(flowget::mask_sensitive_headers_in_text("retry the Authorization header"),
              "retry the Authorization header");
    // A header name inside a path is not a header.
    EXPECT_EQ(flowget::mask_sensitive_headers_in_text("GET /x/Authorization: S3CR3T-xyz"),
              "GET /x/Authorization: S3CR3T-xyz");
    // Masking stops at the newline; separators inside the value do not expose the rest.
    EXPECT_EQ(flowget::mask_sensitive_headers_in_text(
                  "Cookie: sid=S3CR3T-xyz; other=S3CR3T-abc\r\nnext line"),
              "Cookie: ***\r\nnext line");
    EXPECT_EQ(
        flowget::mask_sensitive_headers_in_text("X-Auth-Token:abc\nProxy-Authorization:\tdef"),
        "X-Auth-Token:***\nProxy-Authorization:\t***");
}

TEST(SecretMask, DescribeErrorMasksUrlUserinfo) {
    flowget::DownloadSummary summary;
    summary.http.error = flowget::HttpError::connect;
    summary.message = "cannot reach http://kullanici:parola@gecersiz.invalid/x";
    EXPECT_EQ(flowget::describe_error(summary), "cannot reach http://***@gecersiz.invalid/x");
    summary.message = "cannot reach http://kullanici:parola@gecersiz.invalid/x?token=abc";
    EXPECT_EQ(flowget::describe_error(summary),
              "cannot reach http://***@gecersiz.invalid/x?token=***");
}

TEST(SecretMask, DescribeErrorMasksSensitiveHeaders) {
    flowget::DownloadSummary summary;
    summary.http.error = flowget::HttpError::connect;
    summary.message = "GET http://kullanici:S3CR3T-xyz@host.test/p?token=S3CR3T-xyz failed "
                      "(Authorization: Bearer S3CR3T-xyz)";
    const std::string described = flowget::describe_error(summary);
    EXPECT_EQ(described.find("S3CR3T-xyz"), std::string::npos) << described;
    EXPECT_EQ(described.find("Bearer"), std::string::npos) << described;
    EXPECT_NE(described.find("Authorization: ***"), std::string::npos) << described;
    EXPECT_NE(described.find("token=***"), std::string::npos) << described;
}

} // namespace
