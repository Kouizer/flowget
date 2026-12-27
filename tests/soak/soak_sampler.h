#ifndef FLOWGET_SOAK_SAMPLER_H
#define FLOWGET_SOAK_SAMPLER_H

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>

namespace flowget::soak {

// One row of samples.csv (see tasks/measurements/S9g-soak-criteria.md and scripts/soak/analyze.py).
// The header is the contract between the C++ sampler and the Python analyzer.
inline constexpr const char* kSamplesHeader =
    "wall_ms,mono_ms,period_ms,phase,kind,incarnation,seq,mem_bytes,working_set_bytes,"
    "rss_anon_bytes,handle_count,threads_raw,threads_filtered,db_bytes,wal_bytes,queued,running,"
    "paused,completed_total,failed_total,cancelled_total,tracked_jobs,max_concurrent,integrity,"
    "gap,suspend,lock_ms,lock_free,orphans";

struct ProcessMetrics {
    // Primary leak signal: Windows PrivateUsage, Linux VmRSS.
    std::int64_t mem_bytes = 0;
    // Diagnostics only: Windows WorkingSetSize, Linux 0.
    std::int64_t working_set_bytes = 0;
    // Diagnostics only: Linux RssAnon, Windows 0.
    std::int64_t rss_anon_bytes = 0;
    std::int64_t handle_count = 0;
    std::int64_t threads_raw = 0;
    std::int64_t threads_filtered = 0;
};

ProcessMetrics read_process_metrics();

// File size in bytes, or 0 when the file does not exist / cannot be stat'ed.
std::int64_t file_size_bytes(const std::filesystem::path& path);

struct SampleExtra {
    std::int64_t queued = 0;
    std::int64_t running = 0;
    std::int64_t paused = 0;
    std::int64_t completed_total = 0;
    std::int64_t failed_total = 0;
    std::int64_t cancelled_total = 0;
    std::int64_t tracked_jobs = 0;
    std::int64_t max_concurrent = 0;
    // Empty on start/periodic rows; "ok"/"fail" on quiescent/final rows.
    std::string integrity;
    // Negative means "empty column": lock_ms is written on rows where a lock was taken,
    // lock_free/orphans only on the final row.
    std::int64_t lock_ms = -1;
    std::int64_t lock_free = -1;
    std::int64_t orphans = -1;
};

struct SampleClock {
    std::function<std::int64_t()> wall_ms;
    std::function<std::int64_t()> mono_ms;
};

SampleClock system_sample_clock();

class SoakSampler {
public:
    // Appends to samples_path (creating it with the header when empty), so a restart keeps the
    // rows written by earlier incarnations. db_path is the harness DB; its `-wal` sibling is
    // measured too.
    SoakSampler(std::filesystem::path samples_path,
                std::filesystem::path db_path,
                std::int64_t period_ms,
                SampleClock clock = system_sample_clock());
    ~SoakSampler();

    SoakSampler(const SoakSampler&) = delete;
    SoakSampler& operator=(const SoakSampler&) = delete;
    SoakSampler(SoakSampler&&) = delete;
    SoakSampler& operator=(SoakSampler&&) = delete;

    void set_incarnation(std::int64_t incarnation);
    void set_phase(std::string phase);

    // Writes one row now. Thread-safe; the gap/suspend flags compare against the previous row of
    // this process. gap: wall-clock step > 3x period; suspend: |wall step - monotonic step| > 3x
    // period (system sleep/freeze). Returns false when the file cannot be written.
    bool sample_now(const std::string& kind, const SampleExtra& extra);

    // Starts writing kind="periodic" rows every period_ms. Also asks Windows to keep the system
    // awake (SetThreadExecutionState) until stop().
    void start(std::function<SampleExtra()> provider);
    void stop();

    [[nodiscard]] std::int64_t period_ms() const;
    [[nodiscard]] std::int64_t rows_written() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace flowget::soak

#endif /* FLOWGET_SOAK_SAMPLER_H */
