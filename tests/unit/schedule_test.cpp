#include <flowget/schedule.h>

#include <cstdint>

#include <gtest/gtest.h>

namespace {

using flowget::LocalTime;
using flowget::Schedule;

constexpr std::uint8_t kMonday = 0x01;
constexpr std::uint8_t kTuesday = 0x02;
constexpr std::uint8_t kAllDays = 0x7F;

Schedule make_schedule(int start_min, int end_min, std::uint8_t mask = kAllDays) {
    Schedule schedule;
    schedule.enabled = true;
    schedule.start_min = start_min;
    schedule.end_min = end_min;
    schedule.days_mask = mask;
    return schedule;
}

TEST(ScheduleTest, DisabledScheduleIsNeverActive) {
    Schedule schedule = make_schedule(9 * 60, 17 * 60);
    schedule.enabled = false;
    EXPECT_FALSE(schedule.is_active(LocalTime{0, 10 * 60}));
    EXPECT_FALSE(schedule.is_active(LocalTime{0, 8 * 60}));
}

TEST(ScheduleTest, SameDayWindowIsStartInclusiveEndExclusive) {
    const Schedule schedule = make_schedule(9 * 60, 17 * 60);
    EXPECT_FALSE(schedule.is_active(LocalTime{0, 8 * 60 + 59}));
    EXPECT_TRUE(schedule.is_active(LocalTime{0, 9 * 60}));
    EXPECT_TRUE(schedule.is_active(LocalTime{0, 16 * 60 + 59}));
    EXPECT_FALSE(schedule.is_active(LocalTime{0, 17 * 60}));
    EXPECT_FALSE(schedule.is_active(LocalTime{0, 23 * 60}));
}

TEST(ScheduleTest, DaysMaskUsesBitZeroForMonday) {
    const Schedule monday_only = make_schedule(9 * 60, 17 * 60, kMonday);
    EXPECT_TRUE(monday_only.is_active(LocalTime{0, 10 * 60}));
    for (int day = 1; day < 7; ++day) {
        EXPECT_FALSE(monday_only.is_active(LocalTime{day, 10 * 60})) << "weekday " << day;
    }
    const Schedule weekend = make_schedule(0, 24 * 60 - 1, static_cast<std::uint8_t>(0x40));
    EXPECT_TRUE(weekend.is_active(LocalTime{6, 12 * 60}));
    EXPECT_FALSE(weekend.is_active(LocalTime{0, 12 * 60}));
}

TEST(ScheduleTest, MidnightWrappingWindowBelongsToItsStartDay) {
    // Monday 23:00 -> Tuesday 02:00, enabled only on Monday.
    const Schedule schedule = make_schedule(23 * 60, 2 * 60, kMonday);
    EXPECT_TRUE(schedule.is_active(LocalTime{0, 23 * 60}));
    EXPECT_TRUE(schedule.is_active(LocalTime{0, 23 * 60 + 59}));
    // Tuesday 01:30 is the tail of the window that started on Monday, so Monday's bit decides.
    EXPECT_TRUE(schedule.is_active(LocalTime{1, 1 * 60 + 30}));
    EXPECT_FALSE(schedule.is_active(LocalTime{1, 2 * 60}));
    // Tuesday 23:30 starts a new window on Tuesday, whose bit is off.
    EXPECT_FALSE(schedule.is_active(LocalTime{1, 23 * 60 + 30}));
    // Monday 01:30 would be the tail of Sunday's window, which is not enabled.
    EXPECT_FALSE(schedule.is_active(LocalTime{0, 1 * 60 + 30}));

    // Enabling the tail day alone does not turn on a window that starts on an earlier disabled day.
    const Schedule tuesday_only = make_schedule(23 * 60, 2 * 60, kTuesday);
    EXPECT_FALSE(tuesday_only.is_active(LocalTime{1, 1 * 60 + 30}));
    EXPECT_TRUE(tuesday_only.is_active(LocalTime{1, 23 * 60 + 30}));
    EXPECT_TRUE(tuesday_only.is_active(LocalTime{2, 1 * 60 + 30}));
}

TEST(ScheduleTest, EqualStartAndEndIsAnEmptyWindow) {
    const Schedule empty = make_schedule(12 * 60, 12 * 60);
    EXPECT_TRUE(empty.valid());
    EXPECT_FALSE(empty.is_active(LocalTime{0, 12 * 60}));
    EXPECT_FALSE(empty.is_active(LocalTime{0, 0}));
    EXPECT_FALSE(empty.is_active(LocalTime{0, 23 * 60 + 59}));
}

TEST(ScheduleTest, ValidationRejectsOutOfRangeMinutesAndMaskBits) {
    EXPECT_TRUE(make_schedule(0, 1439).valid());
    EXPECT_FALSE(make_schedule(1440, 1439).valid());
    EXPECT_FALSE(make_schedule(0, 1440).valid());
    EXPECT_FALSE(make_schedule(-1, 60).valid());
    EXPECT_FALSE(make_schedule(0, -1).valid());
    EXPECT_FALSE(make_schedule(0, 60, static_cast<std::uint8_t>(0x80)).valid());
    EXPECT_FALSE(make_schedule(0, 60, static_cast<std::uint8_t>(kMonday | 0x80)).valid());
    EXPECT_TRUE(make_schedule(0, 60, static_cast<std::uint8_t>(0)).valid());
}

TEST(ScheduleTest, InvalidLocalTimeIsNotActive) {
    const Schedule schedule = make_schedule(0, 1439);
    EXPECT_FALSE(schedule.is_active(LocalTime{-1, 60}));
    EXPECT_FALSE(schedule.is_active(LocalTime{7, 60}));
    EXPECT_FALSE(schedule.is_active(LocalTime{0, -1}));
    EXPECT_FALSE(schedule.is_active(LocalTime{0, 1440}));
}

TEST(ScheduleTest, DstJumpsAreOrdinaryMinuteComparisons) {
    // Spring forward: local 02:59 jumps to 04:00; the 03:00 start was skipped but 04:00 is inside
    // the 03:00-05:00 window, so an outside -> inside transition happens exactly like any other.
    const Schedule spring = make_schedule(3 * 60, 5 * 60, kMonday);
    EXPECT_FALSE(spring.is_active(LocalTime{0, 2 * 60 + 59}));
    EXPECT_TRUE(spring.is_active(LocalTime{0, 4 * 60}));

    // Fall back: the repeated hour is just a repeated reading; 01:45 is inside 01:30-02:00, the
    // repeated 01:15 is outside, and the second 01:30 enters again.
    const Schedule autumn = make_schedule(1 * 60 + 30, 2 * 60, kMonday);
    EXPECT_TRUE(autumn.is_active(LocalTime{0, 1 * 60 + 45}));
    EXPECT_FALSE(autumn.is_active(LocalTime{0, 1 * 60 + 15}));
    EXPECT_TRUE(autumn.is_active(LocalTime{0, 1 * 60 + 30}));
}

} // namespace
