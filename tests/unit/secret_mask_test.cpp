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

TEST(SecretMask, MaskUrlsInText) {
    EXPECT_EQ(flowget::mask_urls_in_text("failed to reach http://u:p@host/x after 3 tries"),
              "failed to reach http://***@host/x after 3 tries");
    EXPECT_EQ(flowget::mask_urls_in_text("no url here"), "no url here");
}

TEST(SecretMask, DescribeErrorMasksUrlUserinfo) {
    flowget::DownloadSummary summary;
    summary.http.error = flowget::HttpError::connect;
    summary.message = "cannot reach http://kullanici:parola@gecersiz.invalid/x";
    EXPECT_EQ(flowget::describe_error(summary), "cannot reach http://***@gecersiz.invalid/x");
}

} // namespace
