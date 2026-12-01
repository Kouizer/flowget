#ifndef FLOWGET_CONNECTION_BUDGET_H
#define FLOWGET_CONNECTION_BUDGET_H

#include <algorithm>
#include <chrono>
#include <functional>
#include <utility>

namespace flowget {

// Production values from the S6 plan (§7). They are named here because the engine and the unit
// tests must agree on the exact semantics.
inline constexpr std::chrono::milliseconds kConnectionBudgetCooldownFloor{30'000};
inline constexpr std::chrono::milliseconds kConnectionBudgetIncreaseInterval{10'000};

// Test seam: production always uses the values above; the unit tests shorten both windows so the
// state machine can be exercised without sleeping. This mirrors RetrySettings (S6b1 deviation D).
struct ConnectionBudgetSettings {
    std::chrono::milliseconds cooldown_floor = kConnectionBudgetCooldownFloor;
    std::chrono::milliseconds increase_interval = kConnectionBudgetIncreaseInterval;
};

// Soft cap on the number of concurrent segment workers (S6 plan §7).
//
// The budget is owned and used only by the engine thread that drives the curl multi handle
// (ADR-0001 documents that single-thread rule). `can_start()` is the real gate; CURLMOPT_MAX_*
// connections is only a safety belt. S7's DynamicSplitter may read `limit()`/`can_start()` to
// decide whether a new worker fits, but it must never call `on_throttle()`: two reducers would
// halve the target twice for one server signal.
//
// Reduction is soft: active transfers are never killed. Only the next start is deferred.
class ConnectionBudget {
public:
    using Clock = std::function<std::chrono::steady_clock::time_point()>;

    // The production clock. It is a named function instead of a lambda on purpose: a lambda in a
    // default argument is materialised into every caller's body, and clang-tidy's mutation
    // analysis then gives up on that function, reporting every local as "can be const".
    [[nodiscard]] static std::chrono::steady_clock::time_point now() noexcept {
        return std::chrono::steady_clock::now();
    }

    // `requested_connections` is clamped to at least one. `clock` is injectable so the tests can
    // advance time deterministically.
    explicit ConnectionBudget(int requested_connections,
                              Clock clock = &ConnectionBudget::now,
                              ConnectionBudgetSettings settings = {})
        : clock_(std::move(clock)), settings_(settings),
          maximum_(std::max(requested_connections, 1)), target_(maximum_),
          cooldown_until_(clock_()), last_increase_(cooldown_until_) {}

    [[nodiscard]] int limit() const noexcept {
        return target_;
    }

    // The engine may start another worker only while fewer than `limit()` are active.
    [[nodiscard]] bool can_start(int active) const noexcept {
        return active < target_;
    }

    // A 429/503/403-throttle response halves the target, but at most once per cooldown window. The
    // window is max(retry_after, cooldown_floor); a second signal inside it is the same server
    // condition, not a new one (eight segments answering 429 must not collapse the target to one).
    void on_throttle(std::chrono::milliseconds retry_after) {
        const auto now = clock_();
        if (now < cooldown_until_) {
            return;
        }
        target_ = std::max(1, target_ / 2);
        const auto window = std::max(retry_after, settings_.cooldown_floor);
        cooldown_until_ = now + window;
        last_increase_ = cooldown_until_;
    }

    // Continuous progress: once the cooldown has expired and at least `increase_interval` has
    // passed since the last increase, the target grows by one (up to the requested maximum). The
    // caller reports progress at the same rate as the UI update, so this is not a hot-path call.
    void on_progress() {
        const auto now = clock_();
        if (now < cooldown_until_) {
            return;
        }
        if (now - last_increase_ < settings_.increase_interval) {
            return;
        }
        if (target_ < maximum_) {
            ++target_;
        }
        last_increase_ = now;
    }

private:
    Clock clock_;
    ConnectionBudgetSettings settings_;
    int maximum_ = 1;
    int target_ = 1;
    std::chrono::steady_clock::time_point cooldown_until_;
    std::chrono::steady_clock::time_point last_increase_;
};

} // namespace flowget

#endif /* FLOWGET_CONNECTION_BUDGET_H */
