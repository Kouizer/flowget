#ifndef FLOWGET_SCHEDULE_H
#define FLOWGET_SCHEDULE_H

#include <cstdint>

namespace flowget {

// Local wall-clock reading used by Schedule. Time-zone/DST conversion is deliberately outside this
// type: the manager obtains a reading from its injectable local_time provider (system local time by
// default) and tests supply fixed readings.
//
// Daylight-saving transitions therefore compare just like any other readings: local minute-of-day
// is the only input. A spring-forward jump from 02:59 to 04:00 across a 03:00 start is an ordinary
// outside -> inside transition, and a fall-back repeated hour is a repeated reading. Because the
// manager polls at schedule_poll_ms, it observes the first new reading after the jump and reacts on
// that poll.
struct LocalTime {
    // 0 = Monday, 1 = Tuesday, ..., 6 = Sunday.
    int weekday = 0;
    // Minutes since local midnight, 0..1439.
    int minute_of_day = 0;
};

// Weekly download window in local time.
//
// The active range is [start_min, end_min): inclusive at start, exclusive at end. When end_min is
// less than start_min the window wraps midnight and belongs to the day it STARTED on: the days_mask
// bit of the start day keeps the after-midnight tail active even after the weekday rolls over.
// start_min == end_min is a valid empty window (never active).
struct Schedule {
    bool enabled = false;
    int start_min = 0; // 0..1439
    int end_min = 0;   // 0..1439
    // bit0 = Monday ... bit6 = Sunday; bits 7 and above must be zero. The bit is checked for the
    // day the window started on.
    std::uint8_t days_mask = 0x7F;

    [[nodiscard]] bool valid() const noexcept {
        return start_min >= 0 && start_min < 1440 && end_min >= 0 && end_min < 1440 &&
               (static_cast<unsigned>(days_mask) & ~0x7FU) == 0;
    }

    [[nodiscard]] bool is_active(const LocalTime& local_time) const noexcept {
        if (!enabled || !valid() || local_time.weekday < 0 || local_time.weekday > 6 ||
            local_time.minute_of_day < 0 || local_time.minute_of_day >= 1440) {
            return false;
        }
        if (start_min == end_min) {
            return false;
        }
        const auto day_enabled = [this](int weekday) {
            return (static_cast<unsigned>(days_mask) & (1U << weekday)) != 0;
        };
        const int minute = local_time.minute_of_day;
        if (start_min < end_min) {
            return minute >= start_min && minute < end_min && day_enabled(local_time.weekday);
        }
        // Wraps midnight: either the start day's evening portion or the tail after midnight, whose
        // window started on the previous day.
        if (minute >= start_min) {
            return day_enabled(local_time.weekday);
        }
        if (minute < end_min) {
            return day_enabled((local_time.weekday + 6) % 7);
        }
        return false;
    }
};

} // namespace flowget

#endif /* FLOWGET_SCHEDULE_H */
