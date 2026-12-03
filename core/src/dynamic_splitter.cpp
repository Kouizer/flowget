#include <flowget/dynamic_splitter.h>

#include <algorithm>
#include <limits>
#include <utility>

namespace flowget {
namespace {

// Speeds below this are indistinguishable from a stalled transfer: their ETA is treated as
// infinite instead of dividing by (almost) zero.
constexpr double kZeroSpeed = 1e-9;

// The settings are internal (engine tuning), so a bad value is corrected here instead of being
// propagated into the decision logic. A NaN alpha would otherwise poison every estimate.
SplitterSettings sanitize(SplitterSettings settings) {
    if (!(settings.ewma_alpha > 0.0) || settings.ewma_alpha > 1.0) {
        settings.ewma_alpha = 0.3;
    }
    settings.sample_interval =
        std::max(settings.sample_interval, std::chrono::milliseconds::zero());
    settings.min_eta = std::max(settings.min_eta, std::chrono::milliseconds::zero());
    settings.cooldown = std::max(settings.cooldown, std::chrono::milliseconds::zero());
    settings.warmup_samples = std::max(settings.warmup_samples, 1);
    settings.max_new_tasks = std::max(settings.max_new_tasks, 0);
    return settings;
}

} // namespace

std::optional<std::int64_t>
split_point(std::int64_t position, std::int64_t end, std::int64_t min_segment_size) noexcept {
    if (min_segment_size <= 0 || end <= position) {
        return std::nullopt;
    }
    // The uint64 difference is exact for any two int64 values (up to 2^64 - 1), so the extremes do
    // not overflow. `remaining / 2 < min` is the overflow-free form of `remaining < 2 * min`.
    const auto remaining = static_cast<std::uint64_t>(end) - static_cast<std::uint64_t>(position);
    if (remaining / 2U < static_cast<std::uint64_t>(min_segment_size)) {
        return std::nullopt;
    }
    // Both halves are at least the minimum by the check above, and the sum stays below `end`, so
    // the conversion and addition cannot overflow.
    return position + static_cast<std::int64_t>(remaining / 2U);
}

DynamicSplitter::DynamicSplitter(SplitterSettings settings, Clock clock)
    : clock_(std::move(clock)), settings_(sanitize(settings)), cooldown_until_(clock_()),
      remaining_new_tasks_(settings_.max_new_tasks) {}

void DynamicSplitter::restart_sample(std::size_t id, std::int64_t position) {
    const auto now = clock_();
    samples_[id] = Sample{position, position, now, 0.0, 0};
}

void DynamicSplitter::on_started(std::size_t id, std::int64_t position) {
    restart_sample(id, position);
}

void DynamicSplitter::on_progress(std::size_t id, std::int64_t position) {
    const auto found = samples_.find(id);
    if (found == samples_.end()) {
        restart_sample(id, position);
        return;
    }
    Sample& sample = found->second;
    if (position < sample.last_seen_position) {
        // A retry rewinds to the durable offset; the old connection's rate says nothing about the
        // new one, so the estimate starts over.
        restart_sample(id, position);
        return;
    }
    sample.last_seen_position = position;

    const auto now = clock_();
    const auto elapsed = now - sample.sampled_at;
    if (elapsed < settings_.sample_interval) {
        return;
    }
    const double seconds = std::chrono::duration<double>(elapsed).count();
    if (!(seconds > 0.0)) {
        // A fake clock that did not move cannot produce a rate; try again next turn.
        return;
    }
    const auto advanced =
        static_cast<std::uint64_t>(position) - static_cast<std::uint64_t>(sample.sampled_position);
    const double instant = static_cast<double>(advanced) / seconds;
    if (sample.count == 0) {
        // The first sample defines the estimate directly; an EWMA needs a previous value.
        sample.speed = instant;
    } else {
        sample.speed =
            (settings_.ewma_alpha * instant) + ((1.0 - settings_.ewma_alpha) * sample.speed);
    }
    ++sample.count;
    sample.sampled_position = position;
    sample.sampled_at = now;
}

void DynamicSplitter::on_finished(std::size_t id) {
    samples_.erase(id);
}

std::optional<SplitDecision> DynamicSplitter::consider(const std::vector<SplitCandidate>& active,
                                                       bool idle_slot) {
    if (!idle_slot || remaining_new_tasks_ <= 0) {
        return std::nullopt;
    }
    if (clock_() < cooldown_until_) {
        return std::nullopt;
    }

    const SplitCandidate* donor = nullptr;
    std::int64_t donor_split_at = 0;
    double donor_eta = -1.0;
    for (const SplitCandidate& candidate : active) {
        const auto estimate = speed(candidate.id);
        if (!estimate) {
            continue; // still warming up; no speed to compare
        }
        const auto point =
            split_point(candidate.position, candidate.end, settings_.min_segment_size);
        if (!point) {
            continue; // too little remaining space for two useful pieces
        }
        const auto remaining = static_cast<std::uint64_t>(candidate.end) -
                               static_cast<std::uint64_t>(candidate.position);
        double eta = std::numeric_limits<double>::infinity();
        if (*estimate > kZeroSpeed) {
            eta = static_cast<double>(remaining) / *estimate;
        }
        const bool longer = donor == nullptr || eta > donor_eta;
        const bool tie_breaks_on_id =
            donor != nullptr && eta == donor_eta && candidate.id < donor->id;
        if (longer || tie_breaks_on_id) {
            donor = &candidate;
            donor_split_at = *point;
            donor_eta = eta;
        }
    }

    if (donor == nullptr) {
        return std::nullopt;
    }
    if (donor_eta < std::chrono::duration<double>(settings_.min_eta).count()) {
        return std::nullopt;
    }
    return SplitDecision{donor->id, donor_split_at};
}

void DynamicSplitter::on_split_applied() {
    cooldown_until_ = clock_() + settings_.cooldown;
    if (remaining_new_tasks_ > 0) {
        --remaining_new_tasks_;
    }
}

std::optional<double> DynamicSplitter::speed(std::size_t id) const {
    const auto found = samples_.find(id);
    if (found == samples_.end() || found->second.count < settings_.warmup_samples) {
        return std::nullopt;
    }
    return found->second.speed;
}

} // namespace flowget
