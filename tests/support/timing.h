#ifndef FLOWGET_TEST_TIMING_H
#define FLOWGET_TEST_TIMING_H

#include <algorithm>
#include <cstdint>

namespace flowget::test {

#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
constexpr bool kSanitizerBuild = true;
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
constexpr bool kSanitizerBuild = true;
#else
constexpr bool kSanitizerBuild = false;
#endif
#else
constexpr bool kSanitizerBuild = false;
#endif

// Upper bound for a timed rate test: the transfer may never be much slower than the rate allows,
// but the bound needs a fixed margin on top of the proportional one. On a short expected duration
// (a couple of seconds) 10% is only a few hundred milliseconds, and a full suite run (antivirus,
// disk, process/connection setup) can spend that before the download even starts. Sanitizer builds
// keep the wider 30% proportional part.
inline std::int64_t expected_upper_bound(std::int64_t expected_ms) {
    const std::int64_t proportional = expected_ms * (kSanitizerBuild ? 130 : 110) / 100;
    return std::max(proportional, expected_ms + 500);
}

} // namespace flowget::test

#endif /* FLOWGET_TEST_TIMING_H */
