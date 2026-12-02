#pragma once

#include <glib.h>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace pme {

struct Entry {
    std::string date;
    int minutes = 0;
    int quality = 0;
    std::string note;
};

struct Project {
    std::string title;
    std::string description;
    std::string color = "#82aaff";
    int icon = 0;
    std::vector<Entry> entries;
    std::string id;
};

struct Purchase {
    std::string date;
    int amount;
    std::string description;
};

enum class QuestMetric { Sessions, Minutes };

struct QuestGoal {
    std::string project_id;
    std::string project_title;
    QuestMetric metric;
    int target;
    std::int64_t baseline;
};

struct Quest {
    std::string title;
    std::string reward;
    std::vector<QuestGoal> goals;
    std::string claimed_on;
};

struct Database {
    std::vector<Project> projects;
    std::vector<Purchase> purchases;
    std::vector<Quest> quests;

    bool empty() const { return projects.empty() && purchases.empty() && quests.empty(); }
};

struct Settings {
    int width = 1120;
    int height = 780;
    int sidebar = 252;
    int form = 246;
    int history = 372;
    int theme = 0;
    int selected = 0;
    bool maximized = false;
};

struct Progress {
    int days;
    int level;
    long long next;
    double fraction;
};

bool valid_date(const std::string& date);
std::string new_project_id();
std::string today();
Progress calculate_progress(const std::vector<Entry>& entries);
std::string app_path(const char* root, const char* filename);
std::string settings_path(const std::string& database);
std::string last_database();
void remember_database(const std::string& path);
Database read_database(const std::string& path);
Database parse_database(std::string_view contents);
std::optional<std::string> read_text(const std::string& path);
void write_text(const std::string& path, std::string_view contents);
void save_database(const std::string& path, const Database& database);
Settings read_settings(const std::string& path);
void save_settings(const std::string& path, const Settings& settings);

} // namespace pme
