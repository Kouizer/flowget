#include <flowget/retry_policy.h>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <ctime>
#include <limits>
#include <random>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

#include <curl/curl.h>
#include <spdlog/spdlog.h>

namespace flowget {
namespace {

using std::chrono::milliseconds;
using std::chrono::seconds;

// `Retry-After` delta-seconds and HTTP-date deltas are whole seconds on the wire; the policy
// carries milliseconds. The comparison stays in seconds and the single widening conversion happens
// only after the range check, so an attacker-sized value can never overflow the multiply.
seconds retry_after_cap_seconds(const RetrySettings& settings) noexcept {
    return std::chrono::duration_cast<seconds>(settings.retry_after_cap);
}

// Human-readable cap for the warn line: the production 60 s stays "60 s"; a test cap below one
// second is shown in milliseconds instead of a misleading "0 s".
std::string describe_retry_after_cap(milliseconds cap) {
    const auto as_seconds = std::chrono::duration_cast<seconds>(cap);
    if (std::chrono::duration_cast<milliseconds>(as_seconds) == cap) {
        return std::to_string(as_seconds.count()) + " s";
    }
    return std::to_string(cap.count()) + " ms";
}

// RFC 7230 optional whitespace around a header value.
std::string_view trim(std::string_view value) {
    constexpr std::string_view kWhitespace = " \t";
    const auto first = value.find_first_not_of(kWhitespace);
    if (first == std::string_view::npos) {
        return {};
    }
    const auto last = value.find_last_not_of(kWhitespace);
    return value.substr(first, last - first + 1);
}

// Equal jitter: half of the window plus a uniform draw from the other half, so the result stays in
// [delay/2, delay) and a thundering herd spreads out without ever waiting longer than the window.
milliseconds apply_equal_jitter(milliseconds delay, double random_unit) {
    const auto full = delay.count();
    if (full <= 1) {
        return delay;
    }
    const auto half = full / 2;

    // `std::clamp` propagates NaN, which would make the cast below undefined; reject it explicitly.
    double unit = random_unit;
    if (!(unit >= 0.0)) {
        unit = 0.0;
    }
    if (unit > 1.0) {
        unit = 1.0;
    }

    auto extra = static_cast<std::int64_t>(unit * static_cast<double>(half));
    if (extra >= half) {
        extra = half - 1;
    }
    return milliseconds{half + extra};
}

std::string combine_notes(std::string_view first, std::string_view second) {
    if (first.empty()) {
        return std::string{second};
    }
    if (second.empty()) {
        return std::string{first};
    }
    std::string note{first};
    note += "; ";
    note += second;
    return note;
}

bool is_tls_error(int curl_code) noexcept {
    switch (curl_code) {
    case CURLE_SSL_CONNECT_ERROR:
    case CURLE_SSL_ENGINE_NOTFOUND:
    case CURLE_SSL_ENGINE_SETFAILED:
    case CURLE_SSL_CERTPROBLEM:
    case CURLE_SSL_CIPHER:
    case CURLE_PEER_FAILED_VERIFICATION:
    case CURLE_SSL_ENGINE_INITFAILED:
    case CURLE_SSL_CACERT_BADFILE:
    case CURLE_SSL_SHUTDOWN_FAILED:
    case CURLE_SSL_CRL_BADFILE:
    case CURLE_SSL_ISSUER_ERROR:
    case CURLE_SSL_PINNEDPUBKEYNOTMATCH:
    case CURLE_SSL_INVALIDCERTSTATUS:
    case CURLE_SSL_CLIENTCERT:
        return true;
    default:
        return false;
    }
}

RetryClass classify_status(long status, bool prior_success) noexcept {
    if (status == 403) {
        // A signed URL or a permission problem is permanent on the first request. A 403 after the
        // server already served bytes is a rate-limit signal, so it is throttled like 429.
        return prior_success ? RetryClass::throttle : RetryClass::permanent;
    }
    switch (status) {
    case 408:
        return RetryClass::transient;
    case 429:
    case 503:
        return RetryClass::throttle;
    case 500:
    case 502:
    case 504:
        return RetryClass::transient;
    default:
        // 501/505 and every other 4xx/5xx are permanent in the S6 table. An unlisted 5xx is a
        // server contract problem, not a transient network fault.
        return RetryClass::permanent;
    }
}

} // namespace

RetryClass classify(const RetryInput& input) noexcept {
    if (input.cancel) {
        return RetryClass::cancelled;
    }
    switch (input.error) {
    case HttpError::aborted:
    case HttpError::io:
    case HttpError::tls:
    case HttpError::invalid_url:
    case HttpError::internal:
        // `aborted` without a cancel flag is an internal abort; retrying would loop. Storage,
        // TLS, URL and internal failures are permanent for the same reason: the next attempt would
        // hit the same condition.
        return RetryClass::permanent;
    case HttpError::http_status:
        return classify_status(input.status, input.prior_success);
    case HttpError::timeout:
    case HttpError::connect:
        return RetryClass::transient;
    case HttpError::none:
        break;
    }

    if (is_tls_error(input.curl_code)) {
        return RetryClass::permanent;
    }
    switch (input.curl_code) {
    case CURLE_COULDNT_RESOLVE_PROXY:
    case CURLE_COULDNT_RESOLVE_HOST:
    case CURLE_COULDNT_CONNECT:
    case CURLE_GOT_NOTHING:
    case CURLE_PARTIAL_FILE:
    case CURLE_SEND_ERROR:
    case CURLE_RECV_ERROR:
    case CURLE_OPERATION_TIMEDOUT:
        return RetryClass::transient;
    case CURLE_TOO_MANY_REDIRECTS:
    case CURLE_WRITE_ERROR:
    case CURLE_ABORTED_BY_CALLBACK:
        return RetryClass::permanent;
    default:
        break;
    }
    if (input.status >= 400) {
        return classify_status(input.status, input.prior_success);
    }
    return RetryClass::permanent;
}

milliseconds backoff_delay(int consecutive_failures) noexcept {
    return backoff_delay(consecutive_failures, RetrySettings{});
}

milliseconds backoff_delay(int consecutive_failures, const RetrySettings& settings) noexcept {
    milliseconds delay = settings.base_backoff;
    for (int failure = 1; failure < consecutive_failures && delay < settings.backoff_cap;
         ++failure) {
        delay = std::min(delay * 2, settings.backoff_cap);
    }
    return delay;
}

RetryAfterValue parse_retry_after(std::string_view value,
                                  std::chrono::system_clock::time_point now) {
    return parse_retry_after(value, now, RetrySettings{});
}

RetryAfterValue parse_retry_after(std::string_view value,
                                  std::chrono::system_clock::time_point now,
                                  const RetrySettings& settings) {
    RetryAfterValue result;
    value = trim(value);
    if (value.empty()) {
        return result;
    }

    const auto cap_seconds = retry_after_cap_seconds(settings);
    const std::string cap_text = describe_retry_after_cap(settings.retry_after_cap);

    std::int64_t wire_seconds = 0;
    const char* const begin = value.data();
    const char* const end = begin + value.size();
    const auto [parsed_end, parse_error] = std::from_chars(begin, end, wire_seconds);
    if (parse_error == std::errc{} && parsed_end == end) {
        const auto delta = seconds{wire_seconds};
        result.present = true;
        if (delta <= seconds{0}) {
            result.delay = settings.retry_after_floor;
            return result;
        }
        if (delta > cap_seconds) {
            result.capped = true;
            result.delay = settings.retry_after_cap;
            result.note =
                "Retry-After " + std::to_string(wire_seconds) + " s capped to " + cap_text;
            return result;
        }
        result.delay = milliseconds{delta};
        return result;
    }
    if (parse_error == std::errc::result_out_of_range) {
        // Larger than int64 seconds; certainly above the cap. Clipping without converting keeps
        // time_t and duration arithmetic out of the picture.
        result.present = true;
        result.capped = true;
        result.delay = settings.retry_after_cap;
        result.note = "Retry-After value above " + cap_text + " capped to " + cap_text;
        return result;
    }

    // Not delta-seconds: try an RFC 7231 HTTP-date. curl_getdate returns (time_t)-1 when it cannot
    // parse the value; the result is compared as int64 seconds so a 32-bit time_t cannot wrap.
    const std::string text{value};
    const std::time_t parsed = curl_getdate(text.c_str(), nullptr);
    if (parsed == static_cast<std::time_t>(-1)) {
        return result;
    }
    const auto parsed_seconds = static_cast<std::int64_t>(parsed);
    if (parsed_seconds < 0) {
        return result;
    }
    const auto now_seconds = static_cast<std::int64_t>(std::chrono::system_clock::to_time_t(now));
    result.present = true;
    if (parsed_seconds <= now_seconds) {
        result.delay = settings.retry_after_floor;
        return result;
    }
    const auto delta = seconds{parsed_seconds - now_seconds};
    if (delta > cap_seconds) {
        result.capped = true;
        result.delay = settings.retry_after_cap;
        result.note = "Retry-After date above " + cap_text + " capped to " + cap_text;
        return result;
    }
    result.delay = milliseconds{delta};
    return result;
}

RetryPolicy::RetryPolicy(SteadyClock steady_clock,
                         WallClock wall_clock,
                         Random random,
                         RetrySettings settings)
    : steady_clock_(std::move(steady_clock)), wall_clock_(std::move(wall_clock)),
      random_(std::move(random)), settings_(std::move(settings)), last_progress_(steady_clock_()) {}

void RetryPolicy::note_progress(std::int64_t bytes) {
    if (bytes <= 0 || attempt_progressed_) {
        return;
    }
    const auto max = std::numeric_limits<std::int64_t>::max();
    attempt_bytes_ = (attempt_bytes_ > max - bytes) ? max : attempt_bytes_ + bytes;
    if (attempt_bytes_ < settings_.progress_reset_bytes) {
        return;
    }
    attempt_progressed_ = true;
    consecutive_failures_ = 0;
    wait_spent_ = milliseconds{0};
    last_progress_ = steady_clock_();
}

RetryDecision RetryPolicy::on_failure(const RetryInput& input, std::string_view retry_after) {
    RetryDecision decision;
    const RetryClass retry_class = classify(input);
    decision.retry_class = retry_class;

    if (cancelled_ || retry_class == RetryClass::cancelled) {
        decision.retry_class = RetryClass::cancelled;
        decision.note = "cancelled";
        end_attempt();
        return decision;
    }
    if (retry_class == RetryClass::permanent) {
        decision.note = "permanent";
        end_attempt();
        return decision;
    }

    // Only an attempt that did not reach kProgressResetBytes consumes the budget; note_progress()
    // already cleared the counters when the threshold was crossed.
    if (!attempt_progressed_) {
        ++consecutive_failures_;
    }

    const auto now = steady_clock_();
    milliseconds delay =
        apply_equal_jitter(backoff_delay(consecutive_failures_, settings_), random_());

    std::string cap_note;
    bool capped = false;
    if (retry_class == RetryClass::throttle) {
        const RetryAfterValue retry_after_value =
            parse_retry_after(retry_after, wall_clock_(), settings_);
        if (retry_after_value.present) {
            delay = retry_after_value.delay;
            capped = retry_after_value.capped;
            cap_note = retry_after_value.note;
            if (capped) {
                // One line per response, not per poll: this runs once per failed attempt.
                spdlog::warn("{}", cap_note);
            }
        }
    }
    decision.retry_after_capped = capped;

    const bool attempts_left =
        consecutive_failures_ < settings_.max_consecutive_no_progress_attempts;
    const bool wait_left = wait_spent_ + delay <= settings_.max_retry_wait_without_progress;
    const bool wall_left = now + delay <= last_progress_ + settings_.max_no_progress_wall;

    if (!attempts_left) {
        decision.note = combine_notes(cap_note, "no-progress attempt budget exhausted");
    } else if (!wait_left) {
        decision.note = combine_notes(cap_note, "no-progress retry wait budget exhausted");
    } else if (!wall_left) {
        decision.note = combine_notes(cap_note, "no-progress wall budget exhausted");
    } else {
        decision.retry = true;
        decision.delay = delay;
        decision.note = cap_note;
        wait_spent_ += delay;
    }
    end_attempt();
    return decision;
}

void RetryPolicy::end_attempt() noexcept {
    attempt_bytes_ = 0;
    attempt_progressed_ = false;
}

RetryPolicy make_retry_policy(const RetrySettings& settings) {
    return RetryPolicy{[] { return std::chrono::steady_clock::now(); },
                       [] { return std::chrono::system_clock::now(); },
                       [] {
                           // One engine per download today; the thread-local engine keeps the
                           // policy cheap and safe if a later engine runs on another thread.
                           thread_local std::mt19937_64 engine{std::random_device{}()};
                           return std::uniform_real_distribution<double>{0.0, 1.0}(engine);
                       },
                       settings};
}

} // namespace flowget
