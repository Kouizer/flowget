#ifndef FLOWGET_SRC_DYNAMIC_SPLIT_POLICY_H
#define FLOWGET_SRC_DYNAMIC_SPLIT_POLICY_H

#include <flowget/dynamic_splitter.h>
#include <flowget/segment_planner.h>

#include "segmented_download.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

// Production adapter between the engine's SplitPolicy seam and the pure DynamicSplitter decision
// class (S7c D1). Internal to core: the C ABI and the CLI never see it.
namespace flowget::detail {

// Forwards every engine event to one DynamicSplitter instance and translates the returned decision.
// The engine already enforces the D2 preconditions (no limiter, no pending retry, no waiting task,
// a free budget slot and the 64-task cap), re-validates the decision and applies it; this adapter
// must not duplicate any of that logic. The settings are the S7 production tuning:
//   * min_segment_size = minimum_segment_size(total), so a large file keeps the same anti-thrash
//     floor the initial plan uses;
//   * max_new_tasks = kMaxConnections - initial_tasks (never negative), so splitting alone cannot
//     push the sidecar past the 64-segment limit;
//   * every other value comes from the SplitterSettings defaults.
//
// Lifetime/threading: constructed on the stack before run_segmented and destroyed after it; all
// calls arrive on the engine thread (the single-thread rule, ADR-0001).
class DynamicSplitPolicy final : public SplitPolicy {
public:
    DynamicSplitPolicy(std::int64_t total, std::size_t initial_tasks)
        : splitter_(settings_for(total, initial_tasks)) {}

    void on_started(std::size_t id, std::int64_t position) override {
        splitter_.on_started(id, position);
    }

    void on_progress(std::size_t id, std::int64_t position) override {
        splitter_.on_progress(id, position);
    }

    void on_finished(std::size_t id) override {
        splitter_.on_finished(id);
    }

    [[nodiscard]] std::optional<SplitDecision> consider(const std::vector<SplitCandidate>& active,
                                                        bool idle_slot) override {
        return splitter_.consider(active, idle_slot);
    }

    void on_split_applied() override {
        splitter_.on_split_applied();
    }

private:
    [[nodiscard]] static SplitterSettings settings_for(std::int64_t total,
                                                       std::size_t initial_tasks) {
        SplitterSettings settings;
        settings.min_segment_size = minimum_segment_size(total);
        const auto available =
            static_cast<std::int64_t>(kMaxConnections) - static_cast<std::int64_t>(initial_tasks);
        settings.max_new_tasks = static_cast<int>(std::max<std::int64_t>(available, 0));
        return settings;
    }

    DynamicSplitter splitter_;
};

} // namespace flowget::detail

#endif /* FLOWGET_SRC_DYNAMIC_SPLIT_POLICY_H */
