#ifndef FLOWGET_SOAK_SERVER_H
#define FLOWGET_SOAK_SERVER_H

#include "support/http_test_server.h"

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

namespace flowget::soak {

enum class SoakBehavior { ok, flaky, notfound };

struct SoakTarget {
    std::uint64_t job_id = 0;
    std::uint64_t file_id = 0;
    std::uint64_t size = 0;
    SoakBehavior behavior = SoakBehavior::ok;
};

// URL shape: /soak?job=<id>&file=<id>&size=<bytes>&behavior=ok|flaky|notfound
// The query carries everything the server needs, so a restarted harness can resume jobs whose
// metadata lives only in the DB URL.
std::optional<SoakTarget> parse_soak_target(std::string_view target, std::string& error);
std::string make_soak_url(std::string_view base_url, const SoakTarget& target);
const char* soak_behavior_name(SoakBehavior behavior);

// Stateless content served through HttpTestServer, with a small per-job counter for `flaky`
// jobs: data requests (not HEAD and not the `Range: bytes=0-0` probe) fail the first N attempts
// with a 503 / mid-body connection drop, then succeed. Probe requests never consume attempts, so
// retries reach the real transfer and exercise Range/resume.
class SoakHandler {
public:
    SoakHandler() = default;

    test::Response handle(const test::Request& request);

    // 1 or 2 failures per flaky job, deterministic from the job id.
    static int flaky_failure_count(std::uint64_t job_id);
    [[nodiscard]] std::size_t failed_requests() const;

private:
    mutable std::mutex mutex_;
    std::unordered_map<std::uint64_t, int> flaky_attempts_;
    std::size_t failed_requests_ = 0;
};

} // namespace flowget::soak

#endif /* FLOWGET_SOAK_SERVER_H */
