#include "soak/soak_server.h"

#include "soak/soak_content.h"

#include <limits>
#include <map>
#include <string>
#include <string_view>
#include <utility>

namespace flowget::soak {
namespace {

constexpr std::uint64_t kMaxSoakFileSize = 64ULL * 1024ULL * 1024ULL;
constexpr std::uint64_t kDropPrefixBytes = 4096;

bool parse_u64(std::string_view text, std::uint64_t& out) {
    if (text.empty()) {
        return false;
    }
    std::uint64_t value = 0;
    for (const char character : text) {
        if (character < '0' || character > '9') {
            return false;
        }
        const auto digit = static_cast<std::uint64_t>(character - '0');
        if (value > (std::numeric_limits<std::uint64_t>::max() - digit) / 10U) {
            return false;
        }
        value = value * 10U + digit;
    }
    out = value;
    return true;
}

struct ByteRange {
    std::uint64_t first = 0;
    std::uint64_t last = 0;
};

// Single `bytes=a-b` / `bytes=a-` range. Anything else is ignored (full-body response), mirroring
// the minimal server the rest of the test suite uses.
std::optional<ByteRange> parse_range_header(std::string_view value) {
    constexpr std::string_view kPrefix = "bytes=";
    if (value.rfind(kPrefix, 0) != 0) {
        return std::nullopt;
    }
    const std::string_view specification = value.substr(kPrefix.size());
    if (specification.find(',') != std::string_view::npos) {
        return std::nullopt;
    }
    const std::size_t dash = specification.find('-');
    if (dash == std::string_view::npos) {
        return std::nullopt;
    }
    std::uint64_t first = 0;
    if (!parse_u64(specification.substr(0, dash), first)) {
        return std::nullopt;
    }
    std::uint64_t last = 0;
    const std::string_view last_text = specification.substr(dash + 1);
    if (!last_text.empty()) {
        if (!parse_u64(last_text, last) || last < first) {
            return std::nullopt;
        }
    } else {
        last = std::numeric_limits<std::uint64_t>::max();
    }
    return ByteRange{first, last};
}

test::Response not_found_response(std::string body) {
    test::Response response;
    response.status = 404;
    response.body = std::move(body);
    return response;
}

test::Response
make_range_response(const SoakTarget& target, std::uint64_t first, std::uint64_t last) {
    const std::uint64_t length = last - first + 1;
    test::Response response;
    response.status = 206;
    response.headers["Accept-Ranges"] = "bytes";
    response.headers["Content-Type"] = "application/octet-stream";
    response.headers["ETag"] =
        "\"soak-" + std::to_string(target.file_id) + "-" + std::to_string(target.size) + "\"";
    response.headers["Content-Range"] = "bytes " + std::to_string(first) + "-" +
                                        std::to_string(last) + "/" + std::to_string(target.size);
    response.body = content_bytes(target.file_id, first, length);
    return response;
}

test::Response make_full_response(const SoakTarget& target) {
    test::Response response;
    response.status = 200;
    response.headers["Accept-Ranges"] = "bytes";
    response.headers["Content-Type"] = "application/octet-stream";
    response.headers["ETag"] =
        "\"soak-" + std::to_string(target.file_id) + "-" + std::to_string(target.size) + "\"";
    response.body = content_bytes(target.file_id, 0, target.size);
    return response;
}

test::Response truncated_response(const SoakTarget& target,
                                  std::uint64_t first,
                                  std::uint64_t last,
                                  bool has_range) {
    // Announce the full length but send only a prefix; closing the connection makes libcurl report
    // a partial transfer, which the engine retries from its durable offset with Range.
    test::Response response;
    const std::uint64_t length = last - first + 1;
    if (has_range) {
        response.status = 206;
        response.headers["Content-Range"] = "bytes " + std::to_string(first) + "-" +
                                            std::to_string(last) + "/" +
                                            std::to_string(target.size);
    } else {
        response.status = 200;
    }
    response.headers["Accept-Ranges"] = "bytes";
    response.headers["Content-Type"] = "application/octet-stream";
    response.headers["ETag"] =
        "\"soak-" + std::to_string(target.file_id) + "-" + std::to_string(target.size) + "\"";
    // Always send strictly fewer bytes than announced; callers only pass length >= 3.
    const std::uint64_t half = length / 2;
    const std::uint64_t prefix = length > kDropPrefixBytes ? kDropPrefixBytes : half;
    response.body = content_bytes(target.file_id, first, prefix);
    response.content_length_override = std::to_string(length);
    return response;
}

} // namespace

const char* soak_behavior_name(SoakBehavior behavior) {
    switch (behavior) {
    case SoakBehavior::ok:
        return "ok";
    case SoakBehavior::flaky:
        return "flaky";
    case SoakBehavior::notfound:
        return "notfound";
    }
    return "ok";
}

std::optional<SoakTarget> parse_soak_target(std::string_view target, std::string& error) {
    error.clear();
    constexpr std::string_view kPath = "/soak?";
    if (target.rfind(kPath, 0) != 0) {
        error = "path is not /soak?";
        return std::nullopt;
    }
    SoakTarget result;
    bool have_job = false;
    bool have_file = false;
    bool have_size = false;
    bool have_behavior = false;

    std::string_view query = target.substr(kPath.size());
    while (!query.empty()) {
        const std::size_t ampersand = query.find('&');
        const std::string_view pair =
            ampersand == std::string_view::npos ? query : query.substr(0, ampersand);
        query =
            ampersand == std::string_view::npos ? std::string_view{} : query.substr(ampersand + 1);
        if (pair.empty()) {
            continue;
        }
        const std::size_t equals = pair.find('=');
        if (equals == std::string_view::npos) {
            error = "query pair without '='";
            return std::nullopt;
        }
        const std::string_view key = pair.substr(0, equals);
        const std::string_view value = pair.substr(equals + 1);
        if (key == "job") {
            if (!parse_u64(value, result.job_id)) {
                error = "bad job id";
                return std::nullopt;
            }
            have_job = true;
        } else if (key == "file") {
            if (!parse_u64(value, result.file_id)) {
                error = "bad file id";
                return std::nullopt;
            }
            have_file = true;
        } else if (key == "size") {
            if (!parse_u64(value, result.size) || result.size == 0 ||
                result.size > kMaxSoakFileSize) {
                error = "bad size";
                return std::nullopt;
            }
            have_size = true;
        } else if (key == "behavior") {
            if (value == "ok") {
                result.behavior = SoakBehavior::ok;
            } else if (value == "flaky") {
                result.behavior = SoakBehavior::flaky;
            } else if (value == "notfound") {
                result.behavior = SoakBehavior::notfound;
            } else {
                error = "bad behavior";
                return std::nullopt;
            }
            have_behavior = true;
        } else {
            error = "unknown query parameter";
            return std::nullopt;
        }
    }
    if (!have_job || !have_file || !have_size || !have_behavior) {
        error = "missing query parameter";
        return std::nullopt;
    }
    return result;
}

std::string make_soak_url(std::string_view base_url, const SoakTarget& target) {
    std::string base{base_url};
    while (!base.empty() && base.back() == '/') {
        base.pop_back();
    }
    return base + "/soak?job=" + std::to_string(target.job_id) +
           "&file=" + std::to_string(target.file_id) + "&size=" + std::to_string(target.size) +
           "&behavior=" + soak_behavior_name(target.behavior);
}

int SoakHandler::flaky_failure_count(std::uint64_t job_id) {
    return 1 + static_cast<int>(job_id % 2U);
}

std::size_t SoakHandler::failed_requests() const {
    std::lock_guard<std::mutex> guard(mutex_);
    return failed_requests_;
}

test::Response SoakHandler::handle(const test::Request& request) {
    std::string error;
    const std::optional<SoakTarget> parsed = parse_soak_target(request.target, error);
    if (!parsed.has_value()) {
        return not_found_response("bad soak target: " + error);
    }
    const SoakTarget& target = *parsed;
    if (target.behavior == SoakBehavior::notfound) {
        return not_found_response("not found");
    }

    const bool is_head = request.method == "HEAD";
    std::optional<ByteRange> range;
    const auto range_header = request.headers.find("range");
    if (range_header != request.headers.end()) {
        range = parse_range_header(range_header->second);
    }
    const bool is_probe = is_head || (range.has_value() && range->first == 0 && range->last == 0);

    bool force_drop = false;
    if (target.behavior == SoakBehavior::flaky && !is_probe) {
        int attempt = 0;
        {
            std::lock_guard<std::mutex> guard(mutex_);
            attempt = ++flaky_attempts_[target.job_id];
        }
        if (attempt <= flaky_failure_count(target.job_id)) {
            {
                std::lock_guard<std::mutex> guard(mutex_);
                ++failed_requests_;
            }
            if (attempt % 2 == 1) {
                test::Response response;
                response.status = 503;
                response.body = "flaky";
                return response;
            }
            force_drop = true;
        }
    }

    if (is_head) {
        test::Response response;
        response.status = 200;
        response.headers["Accept-Ranges"] = "bytes";
        response.headers["Content-Type"] = "application/octet-stream";
        response.headers["ETag"] =
            "\"soak-" + std::to_string(target.file_id) + "-" + std::to_string(target.size) + "\"";
        response.content_length_override = std::to_string(target.size);
        return response;
    }

    const bool has_range = range.has_value();
    if (has_range && range->first >= target.size) {
        test::Response response;
        response.status = 416;
        response.headers["Content-Range"] = "bytes */" + std::to_string(target.size);
        return response;
    }
    const ByteRange clamped{
        has_range ? range->first : 0,
        has_range ? (range->last >= target.size ? target.size - 1 : range->last) : target.size - 1,
    };

    if (force_drop) {
        // A response that is only a couple of bytes cannot be meaningfully truncated; use 503.
        const std::uint64_t slice_length = clamped.last - clamped.first + 1;
        if (slice_length <= 2) {
            test::Response response;
            response.status = 503;
            response.body = "flaky";
            return response;
        }
        return truncated_response(target, clamped.first, clamped.last, has_range);
    }

    if (has_range) {
        return make_range_response(target, clamped.first, clamped.last);
    }
    return make_full_response(target);
}

} // namespace flowget::soak
