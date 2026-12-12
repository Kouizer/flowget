#include "resume_sidecar.h"

#include <flowget/secret_mask.h>

#include "download_util.h"
#include "file_replace.h"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <system_error>
#include <thread>
#include <utility>

#include <spdlog/spdlog.h>

#ifdef _WIN32
#include <windows.h>
#endif

namespace flowget::detail {

bool resume_url_matches(std::string_view stored_url, std::string_view requested_url) {
    return mask_url_userinfo(stored_url) == mask_url_userinfo(requested_url);
}

LoadedSidecar load_sidecar(const std::string& sidecar_path) {
    LoadedSidecar loaded;
    if (!file_exists(sidecar_path)) {
        return loaded;
    }
    loaded.exists = true;

    std::string contents;
    std::string read_error;
    if (!read_file_utf8(sidecar_path, kMaxResumeStateBytes, contents, read_error)) {
        loaded.discard_reason = std::move(read_error);
        return loaded;
    }
    ResumeParseResult parsed = parse_resume_state(contents);
    if (!parsed.ok()) {
        loaded.discard_reason = std::move(parsed.error);
        return loaded;
    }
    loaded.state = std::move(parsed.state);
    return loaded;
}

bool file_exists(const std::string& utf8_path) {
    std::error_code error;
    const bool present = std::filesystem::exists(path_from_utf8(utf8_path), error);
    return !error && present;
}

std::int64_t file_size_or_unknown(const std::string& utf8_path) {
    std::error_code error;
    const auto size = std::filesystem::file_size(path_from_utf8(utf8_path), error);
    if (error) {
        return -1;
    }
    return static_cast<std::int64_t>(size);
}

void forget_sidecar(const std::string& sidecar_path) {
    std::string ignored;
    static_cast<void>(remove_file(sidecar_path, ignored));
}

bool forget_sidecar_after_success(const std::string& sidecar_path,
                                  const std::atomic<bool>* cancel) {
#ifdef _WIN32
    // A delete races with readers that did not pass FILE_SHARE_DELETE (a scanner, the search
    // indexer, or an older helper). Windows answers ERROR_SHARING_VIOLATION/ACCESS_DENIED and the
    // condition is usually gone a few milliseconds later.
    //
    // The engine is single-threaded on purpose; this short bounded wait is a deliberate exception.
    // It runs only after every byte is durable and the transfer already counts as successful, so a
    // few milliseconds cannot change the result, while a surviving sidecar would force the next
    // run to re-verify (or distrust) a perfectly good file. 10 attempts, 10 ms apart: <= 90 ms of
    // sleeping, well under the 200 ms budget.
    constexpr int kMaxAttempts = 10;
    constexpr auto kRetryDelay = std::chrono::milliseconds{10};

    const std::filesystem::path path = path_from_utf8(sidecar_path);
    if (path.empty()) {
        return false;
    }

    std::error_code error;
    for (int attempt = 0; attempt < kMaxAttempts; ++attempt) {
        if (cancel != nullptr && cancel->load(std::memory_order_relaxed)) {
            return false;
        }
        error.clear();
        static_cast<void>(std::filesystem::remove(path, error));
        if (!error) {
            return true;
        }
        const int value = error.value();
        const bool transient = value == ERROR_SHARING_VIOLATION || value == ERROR_ACCESS_DENIED ||
                               value == ERROR_LOCK_VIOLATION;
        if (!transient) {
            break;
        }
        if (attempt + 1 < kMaxAttempts) {
            std::this_thread::sleep_for(kRetryDelay);
        }
    }
    spdlog::warn("cannot remove the resume sidecar \"{}\": {}; the download is complete and the "
                 "next run will re-verify it",
                 sidecar_path,
                 error.message());
    return false;
#else
    // POSIX unlinks an open file without a sharing conflict, so the retry has nothing to wait for.
    static_cast<void>(cancel);
    std::string ignored;
    return remove_file(sidecar_path, ignored);
#endif
}

bool validators_match(const ResumeState& state,
                      std::string_view etag,
                      std::string_view last_modified) {
    if (is_strong_etag(state.etag)) {
        return is_strong_etag(etag) && state.etag == etag;
    }
    return !last_modified.empty() && state.last_modified == last_modified;
}

std::string select_if_range(std::string_view etag, std::string_view last_modified) {
    if (is_strong_etag(etag)) {
        return std::string{etag};
    }
    return std::string{last_modified};
}

} // namespace flowget::detail
