#include "soak/soak_harness_config.h"

#include "support/temp_dir.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <string_view>

namespace flowget::soak {
namespace {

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

bool parse_positive_double(std::string_view text, double& out) {
    if (text.empty()) {
        return false;
    }
    const std::string copy{text};
    char* end = nullptr;
    const double value = std::strtod(copy.c_str(), &end);
    if (end == copy.c_str() || *end != '\0' || !std::isfinite(value) || value <= 0.0) {
        return false;
    }
    out = value;
    return true;
}

} // namespace

const char* soak_phase_name(SoakPhase phase) {
    return phase == SoakPhase::chaos ? "chaos" : "steady";
}

bool parse_harness_options(const std::vector<std::string>& arguments,
                           HarnessOptions& out,
                           std::string& error) {
    out = HarnessOptions{};
    std::uint64_t max_size_kib = 32768;
    std::uint64_t min_size_kib = 4;

    const auto value_after = [&arguments, &error](std::size_t& index,
                                                  const std::string& flag) -> const std::string* {
        if (index + 1 >= arguments.size()) {
            error = flag + " requires a value";
            return nullptr;
        }
        ++index;
        return &arguments[index];
    };

    for (std::size_t index = 0; index < arguments.size(); ++index) {
        const std::string& flag = arguments[index];
        if (flag == "--db") {
            const std::string* value = value_after(index, flag);
            if (value == nullptr) {
                return false;
            }
            out.db_path = *value;
        } else if (flag == "--out") {
            const std::string* value = value_after(index, flag);
            if (value == nullptr) {
                return false;
            }
            out.out_dir = test::path_from_utf8(*value);
        } else if (flag == "--server") {
            const std::string* value = value_after(index, flag);
            if (value == nullptr) {
                return false;
            }
            out.server_url = *value;
        } else if (flag == "--seed") {
            const std::string* value = value_after(index, flag);
            if (value == nullptr) {
                return false;
            }
            if (!parse_u64(*value, out.seed)) {
                error = "--seed must be an unsigned integer";
                return false;
            }
        } else if (flag == "--phase") {
            const std::string* value = value_after(index, flag);
            if (value == nullptr) {
                return false;
            }
            if (*value == "steady") {
                out.phase = SoakPhase::steady;
            } else if (*value == "chaos") {
                out.phase = SoakPhase::chaos;
            } else {
                error = "--phase must be steady or chaos";
                return false;
            }
        } else if (flag == "--duration-min") {
            const std::string* value = value_after(index, flag);
            if (value == nullptr) {
                return false;
            }
            if (!parse_positive_double(*value, out.duration_min)) {
                error = "--duration-min must be a positive number";
                return false;
            }
            out.has_duration = true;
        } else if (flag == "--jobs") {
            const std::string* value = value_after(index, flag);
            if (value == nullptr) {
                return false;
            }
            if (!parse_u64(*value, out.jobs) || out.jobs == 0) {
                error = "--jobs must be a positive integer";
                return false;
            }
            out.has_jobs = true;
        } else if (flag == "--sample-sec") {
            const std::string* value = value_after(index, flag);
            if (value == nullptr) {
                return false;
            }
            if (!parse_positive_double(*value, out.sample_sec)) {
                error = "--sample-sec must be a positive number";
                return false;
            }
        } else if (flag == "--drain-every-min") {
            const std::string* value = value_after(index, flag);
            if (value == nullptr) {
                return false;
            }
            if (!parse_positive_double(*value, out.drain_every_min)) {
                error = "--drain-every-min must be a positive number";
                return false;
            }
        } else if (flag == "--max-concurrent") {
            const std::string* value = value_after(index, flag);
            if (value == nullptr) {
                return false;
            }
            std::uint64_t parsed = 0;
            if (!parse_u64(*value, parsed) || parsed < 1 || parsed > 64) {
                error = "--max-concurrent must be 1..64";
                return false;
            }
            out.max_concurrent = static_cast<int>(parsed);
        } else if (flag == "--jobs-per-min") {
            const std::string* value = value_after(index, flag);
            if (value == nullptr) {
                return false;
            }
            if (!parse_positive_double(*value, out.jobs_per_min)) {
                error = "--jobs-per-min must be a positive number";
                return false;
            }
        } else if (flag == "--inject-leak-kib-per-job") {
            const std::string* value = value_after(index, flag);
            if (value == nullptr) {
                return false;
            }
            std::uint64_t parsed = 0;
            if (!parse_u64(*value, parsed) || parsed > 1024U * 1024U) {
                error = "--inject-leak-kib-per-job must be 0..1048576";
                return false;
            }
            out.inject_leak_kib_per_job = static_cast<std::int64_t>(parsed);
        } else if (flag == "--inject-corrupt-every") {
            const std::string* value = value_after(index, flag);
            if (value == nullptr) {
                return false;
            }
            if (!parse_u64(*value, out.inject_corrupt_every)) {
                error = "--inject-corrupt-every must be an unsigned integer";
                return false;
            }
        } else if (flag == "--size-min-kib") {
            const std::string* value = value_after(index, flag);
            if (value == nullptr) {
                return false;
            }
            // The soak server accepts at most 64 MiB per file.
            if (!parse_u64(*value, min_size_kib) || min_size_kib == 0 || min_size_kib > 65536U) {
                error = "--size-min-kib must be 1..65536";
                return false;
            }
        } else if (flag == "--size-max-kib") {
            const std::string* value = value_after(index, flag);
            if (value == nullptr) {
                return false;
            }
            if (!parse_u64(*value, max_size_kib) || max_size_kib == 0 || max_size_kib > 65536U) {
                error = "--size-max-kib must be 1..65536";
                return false;
            }
        } else {
            error = "unknown argument: " + flag;
            return false;
        }
    }

    if (out.db_path.empty()) {
        error = "--db is required";
        return false;
    }
    if (out.out_dir.empty()) {
        error = "--out is required";
        return false;
    }
    if (out.server_url.empty()) {
        error = "--server is required";
        return false;
    }
    if (out.server_url.rfind("http://", 0) != 0) {
        error = "--server must be an http:// base URL";
        return false;
    }
    if (out.has_duration == out.has_jobs) {
        error = "exactly one of --duration-min and --jobs is required";
        return false;
    }
    if (min_size_kib > max_size_kib) {
        error = "--size-min-kib must not exceed --size-max-kib";
        return false;
    }
    out.size_min_bytes = min_size_kib * 1024ULL;
    out.size_max_bytes = max_size_kib * 1024ULL;
    return true;
}

std::uint64_t choose_soak_size(const HarnessOptions& options, std::mt19937_64& rng) {
    const double low = static_cast<double>(options.size_min_bytes);
    const double high = static_cast<double>(options.size_max_bytes);
    if (high <= low) {
        return options.size_min_bytes;
    }
    const double unit = static_cast<double>(rng() >> 11U) / 9007199254740992.0;
    const double value = low * std::pow(high / low, unit);
    const auto rounded = static_cast<std::uint64_t>(std::llround(value));
    return std::clamp(rounded, options.size_min_bytes, options.size_max_bytes);
}

SoakBehavior choose_soak_behavior(std::mt19937_64& rng) {
    const std::uint64_t draw = rng() % 100U;
    if (draw < 90U) {
        return SoakBehavior::ok;
    }
    if (draw < 97U) {
        return SoakBehavior::flaky;
    }
    return SoakBehavior::notfound;
}

} // namespace flowget::soak
