#include <flowget/downloader.h>
#include <flowget/hash_verifier.h>
#include <flowget/probe.h>
#include <flowget/resume_state.h>
#include <flowget/segment_planner.h>
#include <flowget/single_stream_download.h>
#include <flowget/storage.h>

#include "download_util.h"
#include "dynamic_split_policy.h"
#include "exception_boundary.h"
#include "file_replace.h"
#include "resume_sidecar.h"
#include "segmented_download.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace flowget {
namespace {

using detail::file_size_or_unknown;
using detail::forget_sidecar;
using detail::forget_sidecar_after_success;
using detail::resume_url_matches;
using detail::SegmentTask;
using detail::validators_match;

DownloadSummary failure(HttpError error, std::string message, int connections) {
    DownloadSummary summary;
    summary.http.error = error;
    summary.message = std::move(message);
    summary.connections = connections;
    return summary;
}

DownloadSummary aborted() {
    return failure(HttpError::aborted, "download cancelled", 0);
}

void apply_probe_metadata(const ProbeResult& probe, DownloadSummary& summary) {
    summary.http.response.status = probe.status;
    summary.http.response.effective_url = probe.effective_url;
    summary.http.response.etag = probe.etag;
    summary.http.response.last_modified = probe.last_modified;
    summary.http.response.accept_ranges = probe.accept_ranges;
    summary.http.response.content_type = probe.content_type;
    summary.http.response.content_disposition = probe.content_disposition;
}

// An empty representation has no bytes to fetch: create/truncate the file, do not issue a request
// that would only return another 416/200 with an empty body.
DownloadSummary create_empty_file(const DownloadOptions& options, const ProbeResult& probe) {
    std::string filesystem_error;
    if (!detail::ensure_parent_directory(options.output_path, filesystem_error)) {
        return failure(HttpError::io, std::move(filesystem_error), 0);
    }
    const auto storage = make_platform_storage();
    const StorageResult opened = storage->open(options.output_path, OpenMode::read_write_truncate);
    if (!opened.ok()) {
        return failure(
            HttpError::io,
            "cannot create " + options.output_path + ": " +
                (opened.message.empty() ? storage_error_name(opened.error) : opened.message),
            0);
    }
    DownloadSummary summary;
    apply_probe_metadata(probe, summary);
    summary.http.response.content_length = 0;
    summary.connections = 0;
    return summary;
}

struct ResumePlan {
    ResumeState state;
    bool candidate = false;
    // Explains a sidecar that was read but rejected; empty when there was nothing to read.
    std::string note;
};

ResumePlan load_resume_plan(const DownloadOptions& options, const std::string& sidecar_path) {
    ResumePlan plan;
    if (!options.resume) {
        return plan;
    }
    detail::LoadedSidecar loaded = detail::load_sidecar(sidecar_path);
    if (!loaded.discard_reason.empty()) {
        plan.note = "ignored the resume sidecar: " + loaded.discard_reason;
        detail::forget_sidecar(sidecar_path);
        return plan;
    }
    if (loaded.exists) {
        plan.state = std::move(loaded.state);
        plan.candidate = true;
    }
    return plan;
}

bool all_segments_done(const ResumeState& state) {
    return std::all_of(state.segments.begin(), state.segments.end(), [](const ResumeSegment& part) {
        return part.done == part.length();
    });
}

// Empty when the sidecar may be resumed from; otherwise the user-facing reason to start fresh.
std::string resume_mismatch(const ResumeState& state,
                            const ProbeResult& probe,
                            const DownloadOptions& options) {
    // The sidecar records the user's original URL (userinfo masked), not the effective one: signed
    // CDN targets change between runs while the representation stays identical (tasks/todo.md S5
    // decision 6). Masking both sides keeps pre-S8d raw-URL sidecars resumable (S8d 2b).
    if (!resume_url_matches(state.url, options.url)) {
        return "the URL changed";
    }
    if (state.total_bytes != probe.content_length) {
        return "the size changed";
    }
    if (!validators_match(state, probe.etag, probe.last_modified)) {
        return "the server's validator changed";
    }
    if (state.segments.size() > static_cast<std::size_t>(kMaxConnections)) {
        return "the sidecar has more segments than connections are allowed";
    }
    if (file_size_or_unknown(options.output_path) != state.total_bytes) {
        return "the partial file is missing or has the wrong size";
    }
    if (state.bytes_done() <= 0) {
        return "the sidecar has no progress to resume from";
    }
    return {};
}

std::vector<SegmentTask> resume_tasks(const ResumeState& state) {
    std::vector<SegmentTask> tasks;
    tasks.reserve(state.segments.size());
    for (const ResumeSegment& part : state.segments) {
        tasks.push_back(SegmentTask{Segment{part.start, part.length()}, part.done});
    }
    return tasks;
}

std::vector<SegmentTask> fresh_tasks(std::int64_t total, int connections) {
    const std::vector<Segment> segments = plan_segments(total, connections);
    std::vector<SegmentTask> tasks;
    tasks.reserve(segments.size());
    for (const Segment& segment : segments) {
        tasks.push_back(SegmentTask{segment, 0});
    }
    return tasks;
}

// No network request is made for an already-complete output, so the probe metadata is taken from
// the sidecar and the effective URL is the requested one.
DownloadSummary completed_summary(const DownloadOptions& options, const ResumeState& state) {
    DownloadSummary summary;
    summary.http.response.status = 206;
    summary.http.response.content_length = state.total_bytes;
    summary.http.response.effective_url = options.url;
    summary.http.response.etag = state.etag;
    summary.http.response.last_modified = state.last_modified;
    summary.bytes_written = state.total_bytes;
    summary.connections = 0;
    return summary;
}

// Empty when the probe still allows the segmented engine; otherwise why a single stream is needed.
std::string probe_fallback_reason(const ProbeResult& probe) {
    if (probe.content_length < 0) {
        return "Content-Length is unknown";
    }
    if (probe.range_support == RangeSupport::ignored) {
        return "server ignored Range";
    }
    if (probe.range_support != RangeSupport::supported) {
        return std::string{"server cannot serve ranges: "} +
               range_support_name(probe.range_support);
    }
    // Below one segment the range machinery buys nothing and risks a server that only mishandles
    // small ranges. The proven single-stream path is both simpler and faster here.
    if (probe.content_length < kMinSegmentSize) {
        return "file is smaller than the minimum segment size";
    }
    return {};
}

struct AttemptOutcome {
    DownloadSummary summary;
    // The server changed the representation while a resume was in flight; the caller may delete
    // the stale file and try once more.
    bool invalidated = false;
};

// One probe + plan + run. `state` is non-null only when the caller has a validated sidecar; a
// mismatch against this probe deletes the sidecar and continues with a fresh plan.
AttemptOutcome attempt_download(const DownloadOptions& options,
                                HttpClient& client,
                                int connections,
                                const ResumeState* state,
                                const std::string& sidecar_path,
                                const ProgressCallback& on_progress,
                                const std::atomic<bool>* cancel,
                                const std::function<void(std::int64_t)>& notify_resume,
                                std::string& resume_note) {
    AttemptOutcome result;

    ProbeOptions probe_options;
    probe_options.url = options.url;
    probe_options.user_agent = options.user_agent;
    probe_options.headers = options.headers;
    probe_options.proxy = options.proxy;
    probe_options.retry = options.retry;
    const ProbeResult probe_result = probe(client, probe_options, cancel);

    if (cancel != nullptr && cancel->load(std::memory_order_relaxed)) {
        result.summary = aborted();
        return result;
    }
    if (!probe_result.ok()) {
        result.summary = failure(probe_result.error,
                                 probe_result.message.empty() ? http_error_name(probe_result.error)
                                                              : probe_result.message,
                                 connections);
        return result;
    }
    if (probe_result.content_length == 0) {
        forget_sidecar_after_success(sidecar_path, cancel);
        notify_resume(0);
        result.summary = create_empty_file(options, probe_result);
        return result;
    }

    bool resuming = false;
    std::int64_t resumed_from = 0;
    if (state != nullptr) {
        const std::string mismatch = resume_mismatch(*state, probe_result, options);
        if (mismatch.empty()) {
            resuming = true;
            resumed_from = state->bytes_done();
        } else {
            resume_note = "restarted from zero: " + mismatch;
            forget_sidecar(sidecar_path);
        }
    }

    const auto fallback = [&](const std::string& reason) {
        std::string removal_error;
        if (!detail::remove_file(options.output_path, removal_error)) {
            return failure(HttpError::io,
                           "cannot remove the partial file before falling back: " + removal_error,
                           connections);
        }
        forget_sidecar(sidecar_path);
        notify_resume(0);
        DownloadSummary summary =
            SingleStreamDownloader(client).download(options, on_progress, cancel);
        summary.fallback = true;
        summary.fallback_reason = reason;
        summary.connections = 1;
        summary.resume_note = resuming ? "the resume was abandoned: " + reason : resume_note;
        return summary;
    };

    const std::string fallback_reason = probe_fallback_reason(probe_result);
    if (!fallback_reason.empty()) {
        result.summary = fallback(fallback_reason);
        return result;
    }

    const std::vector<SegmentTask> tasks =
        resuming ? resume_tasks(*state) : fresh_tasks(probe_result.content_length, connections);

    notify_resume(resuming ? resumed_from : 0);
    // S7c D2: the adapter lives on this stack frame, so its lifetime spans exactly the run. The
    // option defaults to true; false keeps the S7b engine without a policy (the A/B / rollback
    // path).
    detail::SegmentedOutcome outcome;
    if (options.dynamic_split) {
        detail::DynamicSplitPolicy split_policy(probe_result.content_length, tasks.size());
        detail::SegmentedSettings settings;
        settings.split_policy = &split_policy;
        outcome =
            detail::run_segmented(options, probe_result, tasks, on_progress, cancel, settings);
    } else {
        outcome = detail::run_segmented(options, probe_result, tasks, on_progress, cancel);
    }

    if (outcome.resume_invalidated) {
        result.invalidated = true;
        return result;
    }
    if (!outcome.fallback_reason.empty()) {
        result.summary = fallback(outcome.fallback_reason);
        return result;
    }

    result.summary = outcome.summary;
    result.summary.resumed = resuming;
    result.summary.resumed_from_bytes = resuming ? resumed_from : 0;
    result.summary.resume_note = resume_note;
    return result;
}

} // namespace

Downloader::Downloader(HttpClient& client) : client_(client) {}

namespace {

DownloadSummary download_impl(HttpClient& client,
                              const DownloadOptions& options,
                              const ProgressCallback& on_progress,
                              const std::atomic<bool>* cancel) {
    const int connections = std::clamp(options.connections, 1, kMaxConnections);
    const std::string sidecar_path = resume_sidecar_path(options.output_path);

    // An interrupted checkpoint leaves `<output>.flowget.tmp` behind. No reader trusts that file,
    // so it is always stale.
    std::string ignored;
    static_cast<void>(detail::remove_stale_sidecar_temp(options.output_path, ignored));

    if (!options.resume) {
        // Not best effort: a stale sidecar could claim bytes the truncated file does not have.
        std::string removal_error;
        if (!detail::remove_file(sidecar_path, removal_error)) {
            return failure(
                HttpError::io, "cannot remove the resume sidecar: " + removal_error, connections);
        }
    }

    if (connections == 1) {
        // No probe: the single-stream path reads its own sidecar and turns a validated `done` into
        // `Range: bytes=done-` plus If-Range (S5b). The strict `--no-resume` cleanup above already
        // removed a stale sidecar.
        return SingleStreamDownloader(client).download(options, on_progress, cancel);
    }

    // One notification per download, before the first data request. The already-complete path
    // reports the full size; every other path reports 0 unless it really resumes.
    bool notified = false;
    const std::function<void(std::int64_t)> notify_resume = [&options,
                                                             &notified](std::int64_t bytes) {
        if (notified) {
            return;
        }
        notified = true;
        if (options.on_resume) {
            options.on_resume(bytes);
        }
    };

    ResumePlan plan = load_resume_plan(options, sidecar_path);
    std::string resume_note = std::move(plan.note);

    // A complete sidecar is verified against the file before any request: an output of the right
    // size needs no network at all.
    if (plan.candidate && all_segments_done(plan.state)) {
        if (file_size_or_unknown(options.output_path) == plan.state.total_bytes) {
            forget_sidecar_after_success(sidecar_path, cancel);
            notify_resume(plan.state.total_bytes);
            DownloadSummary summary = completed_summary(options, plan.state);
            summary.resumed = true;
            summary.resumed_from_bytes = plan.state.total_bytes;
            summary.resume_note = resume_note.empty() ? "already complete" : resume_note;
            return summary;
        }
        resume_note = "the sidecar was complete but the file was not; restarting";
        forget_sidecar(sidecar_path);
        plan.candidate = false;
    }

    // At most two attempts: a resume invalidated by the server (200 to If-Range) earns one fresh
    // probe and plan, never a loop.
    for (int attempt = 0; attempt < 2; ++attempt) {
        const ResumeState* attempt_state = attempt == 0 && plan.candidate ? &plan.state : nullptr;
        const AttemptOutcome outcome = attempt_download(options,
                                                        client,
                                                        connections,
                                                        attempt_state,
                                                        sidecar_path,
                                                        on_progress,
                                                        cancel,
                                                        notify_resume,
                                                        resume_note);
        if (!outcome.invalidated) {
            return outcome.summary;
        }

        // The representation changed: the partial file and its sidecar describe the old one.
        // Delete both, then probe and plan once more.
        std::string removal_error;
        if (!detail::remove_file(options.output_path, removal_error)) {
            return failure(HttpError::io,
                           "cannot remove the stale partial file: " + removal_error,
                           connections);
        }
        forget_sidecar(sidecar_path);
        resume_note = "the server changed while resuming; restarting from zero";
    }

    return failure(HttpError::internal, "the resume attempt did not settle", connections);
}

// Post-download SHA-256 gate (S8c). It lives outside download_impl but inside the entry-point
// exception boundary, so a failure while hashing (including std::bad_alloc) still becomes a normal
// DownloadSummary. When no digest was requested this is a straight pass-through, which keeps the
// pre-S8c behaviour byte-for-byte.
DownloadSummary download_verified(HttpClient& client,
                                  const DownloadOptions& options,
                                  const ProgressCallback& on_progress,
                                  const std::atomic<bool>* cancel) {
    if (options.expected_sha256.empty()) {
        return download_impl(client, options, on_progress, cancel);
    }

    const std::optional<std::string> expected = normalize_sha256_hex(options.expected_sha256);
    if (!expected.has_value()) {
        // A caller bug, caught before any request. HttpError::invalid_url is the existing channel
        // that classify() maps onto ErrorCode::invalid_argument; the message wins in
        // describe_error.
        return failure(HttpError::invalid_url,
                       "the expected SHA-256 must be exactly 64 hexadecimal characters",
                       0);
    }

    const int connections = std::clamp(options.connections, 1, kMaxConnections);
    DownloadSummary summary = download_impl(client, options, on_progress, cancel);
    if (!summary.ok()) {
        // The download failed (or was cancelled) before there was a file to verify.
        return summary;
    }

    if (options.on_verifying) {
        options.on_verifying();
    }

    // Returns true when the file matches. A cancellation or read error is turned into a finished
    // summary so the caller cannot mistake it for "verified"; `summary` is updated in both cases.
    enum class Gate { match, mismatch, failed };
    const auto verify = [&](DownloadSummary& target) -> Gate {
        std::int64_t bytes_read = 0;
        const VerifyResult result =
            verify_file_sha256(options.output_path, *expected, cancel, &bytes_read);
        target.actual_sha256 = result.actual_hex;
        switch (result.status) {
        case VerifyStatus::match:
            target.checksum_verified = true;
            return Gate::match;
        case VerifyStatus::mismatch:
            return Gate::mismatch;
        case VerifyStatus::cancelled:
            target = aborted();
            return Gate::failed;
        case VerifyStatus::io:
            target = failure(HttpError::io, result.message, connections);
            return Gate::failed;
        }
        target = failure(HttpError::internal, "the hash verifier returned no status", connections);
        return Gate::failed;
    };

    const Gate first = verify(summary);
    if (first == Gate::match || first == Gate::failed) {
        return summary;
    }

    if (summary.resumed) {
        // A resumed output trusted bytes from disk; a mismatch may therefore be a stale or corrupt
        // prefix rather than the server. Give it exactly one clean attempt.
        std::string removal_error;
        if (!detail::remove_file(options.output_path, removal_error)) {
            return failure(HttpError::io,
                           "cannot remove the corrupted output before restarting: " + removal_error,
                           connections);
        }
        forget_sidecar(resume_sidecar_path(options.output_path));

        DownloadOptions retry_options = options;
        retry_options.resume = false;
        DownloadSummary retry = download_impl(client, retry_options, on_progress, cancel);
        if (!retry.ok()) {
            return retry;
        }
        const Gate second = verify(retry);
        if (second == Gate::match) {
            retry.resume_note = "checksum mismatch after resume; restarted from zero";
            return retry;
        }
        if (second == Gate::failed) {
            return retry;
        }
        summary = std::move(retry);
    }

    // Final mismatch: keep the file for inspection, remove the now-misleading sidecar.
    forget_sidecar(resume_sidecar_path(options.output_path));
    summary.checksum_mismatch = true;
    summary.checksum_verified = false;
    summary.message = "SHA-256 mismatch: expected " + *expected + ", got " + summary.actual_sha256 +
                      " (the file was kept for inspection: " + options.output_path + ")";
    return summary;
}

} // namespace

// The only exception boundary of the download entry point (ADR-0002). A throwing user callback on
// the segmented path (or any internal failure) becomes an internal summary, never an escaping
// exception; std::bad_alloc keeps its own classification.
DownloadSummary Downloader::download(const DownloadOptions& options,
                                     const ProgressCallback& on_progress,
                                     const std::atomic<bool>* cancel) {
    return detail::guard_entry(
        [&] { return download_verified(client_, options, on_progress, cancel); },
        [](bool out_of_memory, const std::string& detail) {
            return detail::download_failure(out_of_memory, detail);
        });
}

} // namespace flowget
