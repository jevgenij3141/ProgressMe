#include "statistics.hpp"
#include "i18n.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <memory>

namespace pme {
namespace {

using namespace std::chrono;

StatDay subtract_months(StatDay time, int count) {
    const year_month_day date{time};
    auto month = date.year() / date.month() - months{count};
    auto result = month / date.day();
    return result.ok() ? StatDay{result} : StatDay{month / last};
}

} // namespace

int StatRange::days() const {
    return static_cast<int>((last - first).count()) + 1;
}

StatDay stat_day(std::string_view iso_date) {
    int year_value = 0, month_value = 0, day_value = 0;
    std::from_chars(iso_date.data(), iso_date.data() + 4, year_value);
    std::from_chars(iso_date.data() + 5, iso_date.data() + 7, month_value);
    std::from_chars(iso_date.data() + 8, iso_date.data() + 10, day_value);
    return StatDay{year{year_value}/month{static_cast<unsigned>(month_value)}/day{static_cast<unsigned>(day_value)}};
}

std::string stat_date(StatDay time, const char* format) {
    const year_month_day date{time};
    std::unique_ptr<GDateTime, decltype(&g_date_time_unref)> glib_date(
        g_date_time_new_utc(int(date.year()), unsigned(date.month()), unsigned(date.day()), 0, 0, 0), g_date_time_unref);
    if (!glib_date) return {};
    std::string localized_format(format);
    if (language() == Language::Russian) {
        constexpr std::array months{"янв.", "февр.", "мар.", "апр.", "мая", "июн.",
                                    "июл.", "авг.", "сент.", "окт.", "нояб.", "дек."};
        const auto token = localized_format.find("%b");
        if (token != std::string::npos) localized_format.replace(token, 2, months[unsigned(date.month()) - 1]);
    }
    std::unique_ptr<char, decltype(&g_free)> text(g_date_time_format(glib_date.get(), localized_format.c_str()), g_free);
    return text ? text.get() : "";
}

Statistics calculate_statistics(const Database& database, StatPeriod period, StatDay today) {
    constexpr std::array months_per_period{1, 3, 6, 12, 60, 1};
    Statistics stats;
    stats.range = {subtract_months(today, months_per_period[static_cast<size_t>(period)]) + days{1}, today};
    if (period == StatPeriod::All) {
        std::optional<StatDay> first_entry;
        for (const auto& project : database.projects) {
            for (const auto& entry : project.entries) {
                const auto date = stat_day(entry.date);
                first_entry = first_entry ? std::min(*first_entry, date) : date;
                stats.range.last = std::max(stats.range.last, date);
            }
        }
        if (first_entry) stats.range.first = *first_entry;
    }

    std::map<StatDay, std::int64_t> totals_by_day;
    long double quality_sum = 0;
    for (size_t index = 0; index < database.projects.size(); ++index) {
        StatSeries series{index, {}};
        for (const auto& entry : database.projects[index].entries) {
            const auto date = stat_day(entry.date);
            if (date < stats.range.first || date > stats.range.last) continue;
            series.minutes[date] += entry.minutes;
            totals_by_day[date] += entry.minutes;
            stats.minutes += entry.minutes;
            quality_sum += static_cast<long double>(entry.quality) * entry.minutes;
        }
        if (!series.minutes.empty()) stats.series.push_back(std::move(series));
    }
    stats.active_days = static_cast<int>(totals_by_day.size());
    if (stats.minutes > 0) stats.weighted_quality = static_cast<double>(quality_sum / stats.minutes);
    auto previous = stats.range.first - days{2};
    int streak = 0;
    for (const auto& [date, unused] : totals_by_day) {
        streak = date == previous + days{1} ? streak + 1 : 1;
        previous = date;
        stats.longest_streak = std::max(stats.longest_streak, streak);
    }
    return stats;
}

std::vector<StatRange> make_stat_intervals(StatRange period, int max_points) {
    const int duration = period.days();
    if (duration <= 0) return {};
    const int count = std::clamp(max_points, 1, duration);
    std::vector<StatRange> intervals;
    intervals.reserve(count);
    for (int i = 0; i < count; ++i) {
        const auto start = days{static_cast<long long>(i) * duration / count};
        const auto end = days{static_cast<long long>(i + 1) * duration / count - 1};
        intervals.push_back({period.first + start, period.first + end});
    }
    return intervals;
}

std::vector<double> average_hours(const StatSeries& series, const std::vector<StatRange>& intervals) {
    std::vector<double> result;
    result.reserve(intervals.size());
    auto entry = series.minutes.begin();
    for (const auto& interval : intervals) {
        while (entry != series.minutes.end() && entry->first < interval.first) ++entry;
        std::int64_t minutes = 0;
        while (entry != series.minutes.end() && entry->first <= interval.last) {
            minutes += entry->second;
            ++entry;
        }
        result.push_back(static_cast<double>(minutes) / (60.0 * interval.days()));
    }
    return result;
}

} // namespace pme
