#ifndef FLOWGET_SRC_EXCEPTION_BOUNDARY_H
#define FLOWGET_SRC_EXCEPTION_BOUNDARY_H

#include <flowget/download.h>
#include <flowget/error.h>
#include <flowget/http_client.h>
#include <flowget/probe.h>

#include <exception>
#include <new>
#include <string>
#include <utility>

namespace flowget::detail {

// One place for the blanket wording, so the entry-point wrappers and the libcurl callback guards
// stay in sync.
inline std::string internal_failure_message(bool out_of_memory, const std::string& detail) {
    if (out_of_memory) {
        return std::string{kOutOfMemoryMessage};
    }
    return detail.empty() ? std::string{"internal error"} : "internal error: " + detail;
}

// A user callback threw while running inside a libcurl C callback frame. The exception is swallowed
// there (crossing a C frame is undefined behaviour); the owning attempt turns this into an internal
// failure instead of losing the information.
struct CallbackFailure {
    bool failed = false;
    bool out_of_memory = false;
    std::string detail;

    void apply(DownloadSummary& summary) const {
        summary.http.error = HttpError::internal;
        summary.message = internal_failure_message(out_of_memory, detail);
    }
};

// Invokes a user callback and reports whether it returned normally. `noexcept`: an exception that
// escapes a libcurl C callback frame is UB, so it can never leave this function.
template <typename Callable>
bool invoke_user_callback(Callable&& callable, CallbackFailure& failure) noexcept {
    try {
        std::forward<Callable>(callable)();
        return true;
    } catch (const std::bad_alloc&) {
        failure.failed = true;
        failure.out_of_memory = true;
        return false;
    } catch (const std::exception& error) {
        failure.failed = true;
        // The description is best-effort: assigning it may throw under memory pressure, and this
        // function must not let anything escape.
        try {
            failure.detail = error.what();
        } catch (...) {
            failure.detail.clear();
        }
        return false;
    } catch (...) {
        failure.failed = true;
        return false;
    }
}

// Entry-point boundary (ADR-0002): no exception leaves Downloader::download, probe() or a C ABI
// function. `on_failure(out_of_memory, detail)` produces the type-specific error value.
template <typename Callable, typename FailureHandler>
auto guard_entry(Callable&& callable, FailureHandler&& on_failure) noexcept
    -> decltype(callable()) {
    try {
        return std::forward<Callable>(callable)();
    } catch (const std::bad_alloc&) {
        return on_failure(true, std::string{});
    } catch (const std::exception& error) {
        std::string detail;
        try {
            detail = error.what();
        } catch (...) {
            detail.clear();
        }
        return on_failure(false, detail);
    } catch (...) {
        return on_failure(false, std::string{});
    }
}

inline DownloadSummary download_failure(bool out_of_memory, const std::string& detail) {
    DownloadSummary summary;
    summary.http.error = HttpError::internal;
    summary.message = internal_failure_message(out_of_memory, detail);
    return summary;
}

inline ProbeResult probe_failure(bool out_of_memory, const std::string& detail) {
    ProbeResult result;
    result.error = HttpError::internal;
    result.message = internal_failure_message(out_of_memory, detail);
    return result;
}

} // namespace flowget::detail

#endif /* FLOWGET_SRC_EXCEPTION_BOUNDARY_H */
