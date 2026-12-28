#include "soak/soak_sampler.h"

#include "support/thread_count.h"

#include <chrono>
#include <condition_variable>
#include <fstream>
#include <limits>
#include <mutex>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
// clang-format off
#include <windows.h>
#include <psapi.h>
// clang-format on
#else
#include <charconv>
#include <filesystem>
#endif

namespace flowget::soak {
namespace {

std::int64_t now_ms(std::chrono::system_clock::time_point time) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(time.time_since_epoch()).count();
}

std::int64_t now_mono_ms(std::chrono::steady_clock::time_point time) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(time.time_since_epoch()).count();
}

// A kernel kill can leave the last sample row half written. Append mode would glue the next row to
// that fragment and corrupt an otherwise analysable file, so drop an unterminated trailing line
// (or an unterminated header) before appending.
void drop_trailing_partial_line(const std::filesystem::path& path) {
    const std::int64_t size = file_size_bytes(path);
    if (size <= 0) {
        return;
    }
    std::fstream file(path, std::ios::in | std::ios::out | std::ios::binary);
    if (!file.is_open()) {
        return;
    }
    file.seekg(-1, std::ios::end);
    char last = '\0';
    if (!file.get(last) || last == '\n') {
        return;
    }
    const auto total = static_cast<std::size_t>(size);
    std::vector<char> content(total, '\0');
    file.clear();
    file.seekg(0, std::ios::beg);
    file.read(content.data(), static_cast<std::streamsize>(content.size()));
    const auto read_count = static_cast<std::size_t>(file.gcount());
    std::size_t keep = 0;
    const std::string_view view(content.data(), read_count);
    const std::size_t newline = view.rfind('\n');
    if (newline != std::string_view::npos) {
        keep = newline + 1;
    }
    file.close();
    std::error_code error;
    std::filesystem::resize_file(path, keep, error);
}

#ifndef _WIN32
// Parses the number after `Label:` in a /proc/self/status line (values are in KiB).
std::int64_t status_kib(std::string_view line) {
    const std::size_t colon = line.find(':');
    if (colon == std::string_view::npos) {
        return 0;
    }
    std::string_view rest = line.substr(colon + 1);
    while (!rest.empty() && (rest.front() == ' ' || rest.front() == '\t')) {
        rest.remove_prefix(1);
    }
    std::int64_t value = 0;
    const auto parsed = std::from_chars(rest.data(), rest.data() + rest.size(), value);
    if (parsed.ec != std::errc{}) {
        return 0;
    }
    return value * 1024;
}
#endif

} // namespace

SampleClock system_sample_clock() {
    return SampleClock{
        [] { return now_ms(std::chrono::system_clock::now()); },
        [] { return now_mono_ms(std::chrono::steady_clock::now()); },
    };
}

std::int64_t file_size_bytes(const std::filesystem::path& path) {
    std::error_code error;
    const std::uintmax_t size = std::filesystem::file_size(path, error);
    if (error) {
        return 0;
    }
    return static_cast<std::int64_t>(size);
}

ProcessMetrics read_process_metrics() {
    ProcessMetrics metrics;
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS_EX counters{};
    counters.cb = sizeof(counters);
    if (GetProcessMemoryInfo(GetCurrentProcess(),
                             reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters),
                             static_cast<DWORD>(sizeof(counters))) != 0) {
        metrics.mem_bytes = static_cast<std::int64_t>(counters.PrivateUsage);
        metrics.working_set_bytes = static_cast<std::int64_t>(counters.WorkingSetSize);
    }
    DWORD handles = 0;
    if (GetProcessHandleCount(GetCurrentProcess(), &handles) != 0) {
        metrics.handle_count = static_cast<std::int64_t>(handles);
    }
#else
    std::ifstream status("/proc/self/status");
    std::string line;
    while (std::getline(status, line)) {
        if (line.rfind("VmRSS:", 0) == 0) {
            metrics.mem_bytes = status_kib(line);
        } else if (line.rfind("RssAnon:", 0) == 0) {
            metrics.rss_anon_bytes = status_kib(line);
        }
    }
    std::error_code error;
    std::filesystem::directory_iterator it{"/proc/self/fd", error};
    const std::filesystem::directory_iterator end{};
    std::int64_t handles = 0;
    while (!error && it != end) {
        ++handles;
        it.increment(error);
    }
    if (!error) {
        metrics.handle_count = handles;
    }
#endif
    metrics.threads_raw = static_cast<std::int64_t>(test::current_process_thread_count_raw());
    metrics.threads_filtered = static_cast<std::int64_t>(test::current_process_thread_count());
    return metrics;
}

struct SoakSampler::Impl {
    Impl(std::filesystem::path samples_path_in,
         std::filesystem::path db_path_in,
         std::int64_t period_ms_in,
         SampleClock clock_in)
        : samples_path(std::move(samples_path_in)), db_path(std::move(db_path_in)),
          period_ms(period_ms_in), clock(std::move(clock_in)) {
        std::error_code error;
        if (samples_path.has_parent_path()) {
            std::filesystem::create_directories(samples_path.parent_path(), error);
        }
        drop_trailing_partial_line(samples_path);
        const bool is_new = file_size_bytes(samples_path) == 0;
        stream.open(samples_path, std::ios::out | std::ios::app | std::ios::binary);
        if (stream.is_open() && is_new) {
            stream << kSamplesHeader << '\n';
            stream.flush();
        }
    }

    std::filesystem::path samples_path;
    std::filesystem::path db_path;
    std::int64_t period_ms;
    SampleClock clock;

    mutable std::mutex mutex;
    std::ofstream stream;
    std::int64_t incarnation = 1;
    std::string phase = "steady";
    std::uint64_t sequence = 0;
    bool has_previous = false;
    std::int64_t previous_wall_ms = 0;
    std::int64_t previous_mono_ms = 0;
    std::int64_t rows = 0;

    std::mutex wake_mutex;
    std::condition_variable wake;
    std::thread worker;
    bool running = false;
    bool stop_requested = false;

    static std::string optional_int(std::int64_t value) {
        return value < 0 ? std::string{} : std::to_string(value);
    }
};

SoakSampler::SoakSampler(std::filesystem::path samples_path,
                         std::filesystem::path db_path,
                         std::int64_t period_ms,
                         SampleClock clock)
    : impl_(std::make_unique<Impl>(
          std::move(samples_path), std::move(db_path), period_ms, std::move(clock))) {}

SoakSampler::~SoakSampler() {
    stop();
}

void SoakSampler::set_incarnation(std::int64_t incarnation) {
    std::lock_guard<std::mutex> guard(impl_->mutex);
    impl_->incarnation = incarnation;
}

void SoakSampler::set_phase(std::string phase) {
    std::lock_guard<std::mutex> guard(impl_->mutex);
    impl_->phase = std::move(phase);
}

bool SoakSampler::sample_now(const std::string& kind, const SampleExtra& extra) {
    std::lock_guard<std::mutex> guard(impl_->mutex);
    if (!impl_->stream.is_open()) {
        return false;
    }
    const std::int64_t wall = impl_->clock.wall_ms ? impl_->clock.wall_ms() : 0;
    const std::int64_t mono = impl_->clock.mono_ms ? impl_->clock.mono_ms() : 0;

    std::int64_t gap = 0;
    std::int64_t suspend = 0;
    if (impl_->has_previous) {
        const std::int64_t delta_wall = wall - impl_->previous_wall_ms;
        const std::int64_t delta_mono = mono - impl_->previous_mono_ms;
        const std::int64_t limit = impl_->period_ms * 3;
        if (delta_wall > limit) {
            gap = 1;
        }
        const std::int64_t drift = delta_wall - delta_mono;
        if (drift > limit || drift < -limit) {
            suspend = 1;
        }
    }
    impl_->has_previous = true;
    impl_->previous_wall_ms = wall;
    impl_->previous_mono_ms = mono;

    const ProcessMetrics metrics = read_process_metrics();
    std::filesystem::path wal_path = impl_->db_path;
    wal_path += "-wal";
    const std::int64_t db_bytes = file_size_bytes(impl_->db_path);
    const std::int64_t wal_bytes = file_size_bytes(wal_path);

    std::ostringstream line;
    line << wall << ',' << mono << ',' << impl_->period_ms << ',' << impl_->phase << ',' << kind
         << ',' << impl_->incarnation << ',' << impl_->sequence << ',' << metrics.mem_bytes << ','
         << metrics.working_set_bytes << ',' << metrics.rss_anon_bytes << ','
         << metrics.handle_count << ',' << metrics.threads_raw << ',' << metrics.threads_filtered
         << ',' << db_bytes << ',' << wal_bytes << ',' << extra.queued << ',' << extra.running
         << ',' << extra.paused << ',' << extra.completed_total << ',' << extra.failed_total << ','
         << extra.cancelled_total << ',' << extra.tracked_jobs << ',' << extra.max_concurrent << ','
         << extra.integrity << ',' << gap << ',' << suspend << ','
         << Impl::optional_int(extra.lock_ms) << ',' << Impl::optional_int(extra.lock_free) << ','
         << Impl::optional_int(extra.orphans) << '\n';

    impl_->stream << line.str();
    impl_->stream.flush();
    if (impl_->sequence != std::numeric_limits<std::uint64_t>::max()) {
        ++impl_->sequence;
    }
    ++impl_->rows;
    return impl_->stream.good();
}

void SoakSampler::start(std::function<SampleExtra()> provider) {
    std::lock_guard<std::mutex> wake_guard(impl_->wake_mutex);
    if (impl_->running) {
        return;
    }
    impl_->running = true;
    impl_->stop_requested = false;
    Impl* impl = impl_.get();
    impl_->worker = std::thread([this, impl, provider = std::move(provider)] {
#ifdef _WIN32
        SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED);
#endif
        const auto period = std::chrono::milliseconds(impl->period_ms);
        auto next = std::chrono::steady_clock::now() + period;
        std::unique_lock<std::mutex> lock(impl->wake_mutex);
        while (!impl->stop_requested) {
            if (impl->wake.wait_until(lock, next, [impl] { return impl->stop_requested; })) {
                break;
            }
            lock.unlock();
            sample_now("periodic", provider());
            lock.lock();
            next += period;
            const auto now = std::chrono::steady_clock::now();
            if (next < now) {
                next = now + period;
            }
        }
    });
}

void SoakSampler::stop() {
    std::thread worker;
    {
        std::lock_guard<std::mutex> guard(impl_->wake_mutex);
        if (!impl_->running) {
            return;
        }
        impl_->stop_requested = true;
        worker = std::move(impl_->worker);
    }
    impl_->wake.notify_all();
    if (worker.joinable()) {
        worker.join();
    }
#ifdef _WIN32
    SetThreadExecutionState(ES_CONTINUOUS);
#endif
    std::lock_guard<std::mutex> guard(impl_->wake_mutex);
    impl_->running = false;
}

std::int64_t SoakSampler::period_ms() const {
    return impl_->period_ms;
}

std::int64_t SoakSampler::rows_written() const {
    std::lock_guard<std::mutex> guard(impl_->mutex);
    return impl_->rows;
}

} // namespace flowget::soak
