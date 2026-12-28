#ifndef FLOWGET_SOAK_HARNESS_CONFIG_H
#define FLOWGET_SOAK_HARNESS_CONFIG_H

#include "soak/soak_server.h"

#include <cstdint>
#include <filesystem>
#include <random>
#include <string>
#include <vector>

namespace flowget::soak {

enum class SoakPhase { steady, chaos };

const char* soak_phase_name(SoakPhase phase);

struct HarnessOptions {
    std::string db_path;
    std::filesystem::path out_dir;
    std::string server_url;
    std::uint64_t seed = 1;
    SoakPhase phase = SoakPhase::steady;
    bool has_duration = false;
    double duration_min = 0.0;
    bool has_jobs = false;
    std::uint64_t jobs = 0;
    double sample_sec = 30.0;
    double drain_every_min = 20.0;
    int max_concurrent = 4;
    // Enqueue pacing; 0 means unlimited (event-based --jobs tests use the default).
    double jobs_per_min = 0.0;
    std::int64_t inject_leak_kib_per_job = 0;
    std::uint64_t inject_corrupt_every = 0;
    std::uint64_t size_min_bytes = 4096;
    std::uint64_t size_max_bytes = 32ULL * 1024ULL * 1024ULL;
};

// Parses argv (without the program name). Exactly one of --duration-min and --jobs must be given.
bool parse_harness_options(const std::vector<std::string>& arguments,
                           HarnessOptions& out,
                           std::string& error);

// Log-uniform size in [size_min_bytes, size_max_bytes].
std::uint64_t choose_soak_size(const HarnessOptions& options, std::mt19937_64& rng);

// ~90% ok, ~7% flaky, ~3% notfound.
SoakBehavior choose_soak_behavior(std::mt19937_64& rng);

} // namespace flowget::soak

#endif /* FLOWGET_SOAK_HARNESS_CONFIG_H */
