#pragma once

#include "storage.hpp"

#include <chrono>
#include <cstdint>
#include <map>
#include <gtk/gtk.h>

namespace pme {

using StatDay = std::chrono::sys_days;
enum class StatPeriod { Month, Quarter, HalfYear, Year, FiveYears, All };

struct StatRange {
    StatDay first;
    StatDay last;
    int days() const;
};

struct StatSeries {
    size_t project;
    std::map<StatDay, std::int64_t> minutes;
};

struct Statistics {
    StatRange range;
    std::vector<StatSeries> series;
    std::int64_t minutes = 0;
    int active_days = 0;
    int longest_streak = 0;
    double weighted_quality = 0;
};

StatDay stat_day(std::string_view iso_date);
std::string stat_date(StatDay day, const char* format);
Statistics calculate_statistics(const Database& database, StatPeriod period, StatDay today);
std::vector<StatRange> make_stat_intervals(StatRange period, int max_points);
std::vector<double> average_hours(const StatSeries& series, const std::vector<StatRange>& intervals);
void show_statistics(GtkWindow* parent, const Database& database);

} // namespace pme
