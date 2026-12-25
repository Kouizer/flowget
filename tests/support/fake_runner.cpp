#include "support/fake_runner.h"

#include <flowget/resume_state.h>
#include <flowget/sha256.h>

#include <algorithm>
#include <charconv>
#include <fstream>
#include <system_error>

namespace flowget::test {
namespace {

constexpr std::uint64_t kMixStep = 0x9E3779B97F4A7C15ULL;

std::uint64_t mix64(std::uint64_t value) {
    value += kMixStep;
    value = (value ^ (value >> 30U)) * 0xBF58476D1CE4E5B9ULL;
    value = (value ^ (value >> 27U)) * 0x94D049BB133111EBULL;
    return value ^ (value >> 31U);
}

class Rng {
public:
    explicit Rng(std::uint64_t state) : state_(state) {}

    std::uint64_t next() {
        state_ += kMixStep;
        std::uint64_t value = state_;
        value = (value ^ (value >> 30U)) * 0xBF58476D1CE4E5B9ULL;
        value = (value ^ (value >> 27U)) * 0x94D049BB133111EBULL;
        return value ^ (value >> 31U);
    }

private:
    std::uint64_t state_;
};

std::optional<std::uint64_t> parse_u64(std::string_view text) {
    if (text.empty()) {
        return std::nullopt;
    }
    std::uint64_t value = 0;
    const char* begin = text.data();
    const char* end = begin + text.size();
    const auto result = std::from_chars(begin, end, value);
    if (result.ec != std::errc{} || result.ptr != end) {
        return std::nullopt;
    }
    return value;
}

std::uint64_t job_key_from_options(const DownloadOptions& options) {
    if (const auto parsed = fake_job_key_from_url(options.url)) {
        return *parsed;
    }
    // Fallback for hand-built jobs: a stable FNV-1a hash of the URL keeps the run deterministic.
    std::uint64_t hash = 1469598103934665603ULL;
    for (const char character : options.url) {
        hash ^= static_cast<unsigned char>(character);
        hash *= 1099511628211ULL;
    }
    return hash;
}

std::string read_file(const std::filesystem::path& path) {
    std::ifstream stream(path, std::ios::binary);
    if (!stream.is_open()) {
        return {};
    }
    return std::string{std::istreambuf_iterator<char>{stream}, std::istreambuf_iterator<char>{}};
}

std::string seed_detail(const FakeRunnerOptions& options) {
    return "seed=" + std::to_string(options.seed);
}

void write_sidecar(const DownloadOptions& options,
                   const std::string& digest,
                   std::int64_t total_bytes,
                   std::int64_t done_bytes) {
    ResumeState state;
    state.url = options.url;
    state.total_bytes = total_bytes;
    state.etag = "\"" + digest + "\"";
    state.last_modified = "Thu, 01 Jan 1970 00:00:00 GMT";
    state.segments.push_back(ResumeSegment{0, total_bytes, done_bytes});

    const std::filesystem::path sidecar = path_from_utf8(resume_sidecar_path(options.output_path));
    const std::filesystem::path temp = path_from_utf8(resume_sidecar_temp_path(options.output_path));
    {
        std::ofstream stream(temp, std::ios::binary | std::ios::trunc);
        if (!stream.is_open()) {
            return;
        }
        const std::string serialized = serialize_resume_state(state);
        stream.write(serialized.data(), static_cast<std::streamsize>(serialized.size()));
    }
    std::error_code error;
    std::filesystem::remove(sidecar, error);
    error.clear();
    std::filesystem::rename(temp, sidecar, error);
    if (error) {
        std::filesystem::remove(temp, error);
    }
}

void remove_sidecars(const DownloadOptions& options) {
    std::error_code error;
    std::filesystem::remove(path_from_utf8(resume_sidecar_path(options.output_path)), error);
    error.clear();
    std::filesystem::remove(path_from_utf8(resume_sidecar_temp_path(options.output_path)), error);
}

DownloadSummary aborted_summary(std::int64_t bytes_written, std::int64_t total_bytes) {
    DownloadSummary summary;
    summary.http.error = HttpError::aborted;
    summary.http.message = "transfer cancelled";
    summary.bytes_written = bytes_written;
    summary.http.response.content_length = total_bytes;
    return summary;
}

} // namespace

std::optional<std::uint64_t> fake_job_key_from_url(std::string_view url) {
    constexpr std::string_view kMarker = "/fake/job/";
    const auto position = url.rfind(kMarker);
    if (position == std::string_view::npos) {
        return std::nullopt;
    }
    return parse_u64(url.substr(position + kMarker.size()));
}

const char* injection_point_name(InjectionPoint point) noexcept {
    switch (point) {
    case InjectionPoint::before_start:
        return "before_start";
    case InjectionPoint::mid_download:
        return "mid_download";
    case InjectionPoint::after_complete_before_db_update:
        return "after_complete_before_db_update";
    case InjectionPoint::during_db_update:
        return "during_db_update";
    }
    return "unknown";
}

void FakeRunnerLog::record(FakeRunnerEvent event) {
    {
        std::lock_guard lock(mutex_);
        events_.push_back(std::move(event));
    }
    cv_.notify_all();
}

std::vector<FakeRunnerEvent> FakeRunnerLog::events() const {
    std::lock_guard lock(mutex_);
    return events_;
}

std::size_t FakeRunnerLog::count(FakeRunnerEventKind kind) const {
    std::lock_guard lock(mutex_);
    return static_cast<std::size_t>(
        std::count_if(events_.begin(), events_.end(), [kind](const FakeRunnerEvent& event) {
            return event.kind == kind;
        }));
}

bool FakeRunnerLog::wait_for(
    const std::function<bool(const std::vector<FakeRunnerEvent>&)>& predicate,
    std::chrono::milliseconds timeout) const {
    std::unique_lock lock(mutex_);
    return cv_.wait_for(lock, timeout, [&] { return predicate(events_); });
}

std::string fake_content(std::uint64_t job_key) {
    Rng rng(mix64(job_key ^ 0xD1B54A32D192ED03ULL));
    const std::size_t size = static_cast<std::size_t>(512U + (rng.next() % 2048U));
    std::string content(size, '\0');
    for (std::size_t index = 0; index < size; ++index) {
        content[index] = static_cast<char>(rng.next() & 0xFFU);
    }
    return content;
}

std::string fake_content_digest(std::uint64_t job_key) {
    const std::string content = fake_content(job_key);
    return Sha256::hex_digest(content.data(), content.size());
}

FakeRunnerPlan fake_job_plan(std::uint64_t seed,
                             std::uint64_t job_key,
                             const FakeRunnerOptions& options) {
    FakeRunnerPlan plan;
    Rng rng(mix64(seed ^ mix64(job_key + 0x5851F42D4C957F2DULL)));

    if (options.force_outcome.has_value()) {
        plan.outcome = *options.force_outcome;
    } else {
        const std::uint64_t bucket = rng.next() % 10U;
        if (bucket < 7U) {
            plan.outcome = FakeOutcome::success;
        } else if (bucket < 9U) {
            plan.outcome = FakeOutcome::transient_error;
        } else {
            plan.outcome = FakeOutcome::permanent_error;
        }
    }

    const int min_chunks = std::max(1, options.min_chunks);
    const int max_chunks = std::max(min_chunks, options.max_chunks);
    const int span = max_chunks - min_chunks + 1;
    plan.chunk_count = min_chunks + static_cast<int>(rng.next() % static_cast<std::uint64_t>(span));
    plan.total_bytes = static_cast<std::int64_t>(fake_content(job_key).size());
    return plan;
}

NewJob make_fake_job(std::uint64_t job_key,
                     const std::filesystem::path& directory,
                     int priority,
                     std::uint64_t rate_limit_bps) {
    NewJob job;
    job.url = "https://flowget.test/fake/job/" + std::to_string(job_key);
    job.output_path = utf8_path(directory / ("job-" + std::to_string(job_key) + ".bin"));
    job.priority = priority;
    job.rate_limit_bps = rate_limit_bps;
    return job;
}

void fire_fake_injection(const FakeRunnerOptions& options, FakeInjectionContext context) {
    if (options.on_injection) {
        context.seed = options.seed;
        options.on_injection(context);
    }
}

FakeRunner::FakeRunner(FakeRunnerOptions options, std::shared_ptr<FakeRunnerLog> log)
    : options_(std::move(options)), log_(std::move(log)) {}

DownloadSummary FakeRunner::operator()(const DownloadOptions& options,
                                       const ProgressCallback& progress,
                                       const std::atomic<bool>* cancel) const {
    const std::uint64_t job_key = job_key_from_options(options);
    const FakeRunnerPlan plan = fake_job_plan(options_.seed, job_key, options_);
    const std::string content = fake_content(job_key);
    const std::string digest = Sha256::hex_digest(content.data(), content.size());
    const std::int64_t total_bytes = static_cast<std::int64_t>(content.size());
    const std::string detail = seed_detail(options_);

    std::atomic<bool> local_abort{false};
    const auto aborted = [&] {
        return local_abort.load(std::memory_order_relaxed) ||
               (cancel != nullptr && cancel->load(std::memory_order_relaxed));
    };
    const auto fire = [&](InjectionPoint point,
                          int chunk_index,
                          std::int64_t bytes_written) {
        if (options_.on_injection) {
            FakeInjectionContext context;
            context.point = point;
            context.seed = options_.seed;
            context.job_key = job_key;
            context.chunk_index = chunk_index;
            context.chunk_count = plan.chunk_count;
            context.bytes_written = bytes_written;
            context.total_bytes = total_bytes;
            context.abort = &local_abort;
            options_.on_injection(context);
        }
    };
    const auto log_event = [&](FakeRunnerEventKind kind,
                               int chunk_index,
                               std::int64_t bytes_written,
                               std::string event_detail) {
        if (!log_) {
            return;
        }
        FakeRunnerEvent event;
        event.kind = kind;
        event.seed = options_.seed;
        event.job_key = job_key;
        event.chunk_index = chunk_index;
        event.chunk_count = plan.chunk_count;
        event.bytes_written = bytes_written;
        event.total_bytes = total_bytes;
        event.detail = std::move(event_detail);
        log_->record(std::move(event));
    };
    const auto finish_cancelled = [&](int chunk_index, std::int64_t bytes_written) {
        log_event(FakeRunnerEventKind::cancelled,
                  chunk_index,
                  bytes_written,
                  detail + " cancelled");
        return aborted_summary(bytes_written, total_bytes);
    };
    const auto finish_failed = [&](HttpError error,
                                   std::string message,
                                   long status) {
        DownloadSummary summary;
        summary.http.error = error;
        summary.http.message = message;
        summary.http.response.status = status;
        summary.http.response.content_length = total_bytes;
        summary.message = message;
        log_event(FakeRunnerEventKind::failed, -1, 0, detail + " " + message);
        return summary;
    };

    log_event(FakeRunnerEventKind::started, -1, 0, detail);
    fire(InjectionPoint::before_start, -1, 0);
    if (aborted()) {
        return finish_cancelled(-1, 0);
    }

    if (plan.outcome == FakeOutcome::permanent_error) {
        remove_sidecars(options);
        return finish_failed(HttpError::http_status, detail + " permanent error", 404);
    }
    if (plan.outcome == FakeOutcome::transient_error) {
        return finish_failed(HttpError::connect, detail + " transient error", 0);
    }

    const std::filesystem::path output = path_from_utf8(options.output_path);
    const std::filesystem::path sidecar = path_from_utf8(resume_sidecar_path(options.output_path));

    // Crash after the output was fully written but before the queue row was updated: the file is
    // already complete, so the run reports success without rewriting it.
    if (options.resume && std::filesystem::exists(output)) {
        if (read_file(output) == content) {
            remove_sidecars(options);
            DownloadSummary summary;
            summary.bytes_written = total_bytes;
            summary.http.response.content_length = total_bytes;
            summary.resumed = true;
            summary.resumed_from_bytes = total_bytes;
            summary.actual_sha256 = digest;
            log_event(FakeRunnerEventKind::completed,
                      plan.chunk_count - 1,
                      total_bytes,
                      detail + " already-complete");
            fire(InjectionPoint::after_complete_before_db_update,
                 plan.chunk_count - 1,
                 total_bytes);
            return summary;
        }
    }

    std::int64_t offset = 0;
    bool resumed = false;
    if (options.resume && std::filesystem::exists(sidecar)) {
        const std::string text = read_file(sidecar);
        const ResumeParseResult parsed = parse_resume_state(text);
        if (parsed.ok() && parsed.state.url == options.url &&
            has_resume_validator(parsed.state) && parsed.state.total_bytes == total_bytes) {
            const std::int64_t done = parsed.state.bytes_done();
            if (done > 0 && done < total_bytes) {
                const std::string existing = read_file(output);
                if (static_cast<std::int64_t>(existing.size()) >= done &&
                    existing.compare(0, static_cast<std::size_t>(done), content, 0,
                                     static_cast<std::size_t>(done)) == 0) {
                    offset = done;
                    resumed = true;
                }
            }
        }
    }
    if (!options.resume || (!resumed && std::filesystem::exists(sidecar))) {
        remove_sidecars(options);
    }

    std::fstream file;
    if (resumed) {
        file.open(output, std::ios::binary | std::ios::in | std::ios::out);
        if (file.is_open()) {
            file.seekp(offset, std::ios::beg);
        }
    } else {
        file.open(output, std::ios::binary | std::ios::out | std::ios::trunc);
        offset = 0;
    }
    if (!file.is_open()) {
        return finish_failed(HttpError::io, detail + " cannot open output", 0);
    }

    std::int64_t bytes_written = offset;
    for (int index = 0; index < plan.chunk_count; ++index) {
        if (aborted()) {
            file.flush();
            write_sidecar(options, digest, total_bytes, bytes_written);
            return finish_cancelled(index - 1, bytes_written);
        }
        const std::int64_t chunk_start =
            total_bytes * static_cast<std::int64_t>(index) / plan.chunk_count;
        const std::int64_t chunk_end =
            total_bytes * static_cast<std::int64_t>(index + 1) / plan.chunk_count;
        if (chunk_end <= offset) {
            continue;
        }
        if (options_.before_chunk && !options_.before_chunk(job_key, index, cancel)) {
            file.flush();
            write_sidecar(options, digest, total_bytes, bytes_written);
            return finish_cancelled(index - 1, bytes_written);
        }
        if (plan.chunk_count == 1) {
            write_sidecar(options, digest, total_bytes, bytes_written);
            fire(InjectionPoint::mid_download, index, bytes_written);
            if (aborted()) {
                file.flush();
                write_sidecar(options, digest, total_bytes, bytes_written);
                return finish_cancelled(index - 1, bytes_written);
            }
        }
        const std::int64_t write_start = std::max(chunk_start, offset);
        const auto count = static_cast<std::size_t>(chunk_end - write_start);
        file.write(content.data() + static_cast<std::size_t>(write_start),
                   static_cast<std::streamsize>(count));
        if (!file.good()) {
            return finish_failed(HttpError::io, detail + " write failed", 0);
        }
        bytes_written = chunk_end;
        if (progress) {
            progress(DownloadProgress{bytes_written, total_bytes});
        }
        log_event(FakeRunnerEventKind::chunk,
                  index,
                  bytes_written,
                  detail + " chunk=" + std::to_string(index));
        if (plan.chunk_count > 1 && index == (plan.chunk_count / 2) - 1) {
            write_sidecar(options, digest, total_bytes, bytes_written);
            fire(InjectionPoint::mid_download, index, bytes_written);
            if (aborted()) {
                file.flush();
                write_sidecar(options, digest, total_bytes, bytes_written);
                return finish_cancelled(index, bytes_written);
            }
        }
    }
    file.flush();
    file.close();

    if (aborted()) {
        write_sidecar(options, digest, total_bytes, bytes_written);
        return finish_cancelled(plan.chunk_count - 1, bytes_written);
    }

    remove_sidecars(options);
    DownloadSummary summary;
    summary.bytes_written = total_bytes;
    summary.http.response.content_length = total_bytes;
    summary.resumed = resumed;
    summary.resumed_from_bytes = resumed ? offset : 0;
    summary.actual_sha256 = digest;
    if (!options.expected_sha256.empty()) {
        if (options.expected_sha256 == digest) {
            summary.checksum_verified = true;
        } else {
            summary.checksum_mismatch = true;
            summary.message = "checksum mismatch (" + detail + ")";
        }
    }
    log_event(FakeRunnerEventKind::completed,
              plan.chunk_count - 1,
              total_bytes,
              detail + " completed");
    fire(InjectionPoint::after_complete_before_db_update,
         plan.chunk_count - 1,
         total_bytes);
    return summary;
}

} // namespace flowget::test
