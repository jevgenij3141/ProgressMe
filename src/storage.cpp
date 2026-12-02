#include "i18n.hpp"
#include "storage.hpp"

#include <algorithm>
#include <charconv>
#include <memory>
#include <set>
#include <stdexcept>

namespace pme {
namespace {

using KeyFile = std::unique_ptr<GKeyFile, decltype(&g_key_file_unref)>;
using GString = std::unique_ptr<gchar, decltype(&g_free)>;

KeyFile key_file() {
    return KeyFile(g_key_file_new(), g_key_file_unref);
}

void check(GError* error) {
    if (!error) return;
    std::string message = error->message;
    g_error_free(error);
    throw std::runtime_error(message);
}

KeyFile read(const std::string& path, bool optional) {
    auto file = key_file();
    GError* error = nullptr;
    g_key_file_load_from_file(file.get(), path.c_str(), G_KEY_FILE_NONE, &error);
    if (optional && g_error_matches(error, G_FILE_ERROR, G_FILE_ERROR_NOENT))
        g_clear_error(&error);
    check(error);
    return file;
}

void write(const std::string& path, GKeyFile* file) {
    gsize length = 0;
    GString data(g_key_file_to_data(file, &length, nullptr), g_free);
    write_text(path, std::string_view(data.get(), length));
}

std::string string_value(GKeyFile* file, const char* group, const char* name) {
    GError* error = nullptr;
    GString value(g_key_file_get_string(file, group, name, &error), g_free);
    check(error);
    return value.get();
}

int int_value(GKeyFile* file, const char* group, const char* name) {
    GError* error = nullptr;
    int value = g_key_file_get_integer(file, group, name, &error);
    check(error);
    return value;
}

std::int64_t int64_value(GKeyFile* file, const char* group, const char* name) {
    GError* error = nullptr;
    const auto value = g_key_file_get_int64(file, group, name, &error);
    check(error);
    return value;
}

int setting(GKeyFile* file, const char* group, const char* name, int fallback, int low, int high) {
    GError* error = nullptr;
    int value = g_key_file_get_integer(file, group, name, &error);
    if (!error) return std::clamp(value, low, high);
    g_error_free(error);
    return fallback;
}

std::string group_name(size_t project) {
    return "Project " + std::to_string(project + 1);
}

std::string entry_group(const std::string& project, size_t entry) {
    return project + " Entry " + std::to_string(entry + 1);
}

std::string purchase_group(size_t index) { return "Purchase " + std::to_string(index + 1); }
std::string quest_group(size_t index) { return "Quest " + std::to_string(index + 1); }
std::string goal_group(const std::string& quest, size_t index) {
    return quest + " Goal " + std::to_string(index + 1);
}

void read_rewards(GKeyFile* file, Database& database) {
    const auto purchase_count = int_value(file, "Rewards", "purchases");
    const auto quest_count = int_value(file, "Rewards", "quests");
    const auto invalid = [] { throw std::runtime_error(tr("Invalid wallet or quest data.")); };
    if (purchase_count < 0 || purchase_count > 1000000 || quest_count < 0 || quest_count > 10000) invalid();
    for (int i = 0; i < purchase_count; ++i) {
        const auto group = purchase_group(i);
        auto* key = group.c_str();
        Purchase purchase{string_value(file, key, "date"), int_value(file, key, "amount"),
                          string_value(file, key, "description")};
        if (!valid_date(purchase.date) || purchase.amount <= 0 || purchase.description.empty()) invalid();
        database.purchases.push_back(std::move(purchase));
    }
    for (int i = 0; i < quest_count; ++i) {
        const auto group = quest_group(i);
        auto* key = group.c_str();
        Quest quest{string_value(file, key, "title"), string_value(file, key, "reward"), {},
                    string_value(file, key, "claimed_on")};
        const auto count = int_value(file, key, "goals");
        if (count < 1 || count > 10000 || quest.title.empty() || quest.reward.empty() ||
            (!quest.claimed_on.empty() && !valid_date(quest.claimed_on))) invalid();
        for (int j = 0; j < count; ++j) {
            const auto group_goal = goal_group(group, j);
            auto* section = group_goal.c_str();
            const auto metric = int_value(file, section, "metric");
            QuestGoal goal{string_value(file, section, "project_id"), string_value(file, section, "project_title"),
                           static_cast<QuestMetric>(metric), int_value(file, section, "target"),
                           int64_value(file, section, "baseline")};
            if (!g_uuid_string_is_valid(goal.project_id.c_str()) || metric < 0 || metric > 1 ||
                goal.target <= 0 || goal.baseline < 0) invalid();
            quest.goals.push_back(std::move(goal));
        }
        database.quests.push_back(std::move(quest));
    }
}

void write_rewards(GKeyFile* file, const Database& database) {
    if (database.purchases.size() > 1000000 || database.quests.size() > 10000)
        throw std::runtime_error(tr("The wallet or quest limit has been reached."));
    g_key_file_set_integer(file, "Rewards", "purchases", static_cast<int>(database.purchases.size()));
    g_key_file_set_integer(file, "Rewards", "quests", static_cast<int>(database.quests.size()));
    for (size_t i = 0; i < database.purchases.size(); ++i) {
        const auto& purchase = database.purchases[i];
        const auto group = purchase_group(i);
        auto* key = group.c_str();
        g_key_file_set_string(file, key, "date", purchase.date.c_str());
        g_key_file_set_integer(file, key, "amount", purchase.amount);
        g_key_file_set_string(file, key, "description", purchase.description.c_str());
    }
    for (size_t i = 0; i < database.quests.size(); ++i) {
        const auto& quest = database.quests[i];
        const auto group = quest_group(i);
        auto* key = group.c_str();
        g_key_file_set_string(file, key, "title", quest.title.c_str());
        g_key_file_set_string(file, key, "reward", quest.reward.c_str());
        g_key_file_set_string(file, key, "claimed_on", quest.claimed_on.c_str());
        g_key_file_set_integer(file, key, "goals", static_cast<int>(quest.goals.size()));
        for (size_t j = 0; j < quest.goals.size(); ++j) {
            const auto& goal = quest.goals[j];
            const auto group_goal = goal_group(group, j);
            auto* section = group_goal.c_str();
            g_key_file_set_string(file, section, "project_id", goal.project_id.c_str());
            g_key_file_set_string(file, section, "project_title", goal.project_title.c_str());
            g_key_file_set_integer(file, section, "metric", static_cast<int>(goal.metric));
            g_key_file_set_integer(file, section, "target", goal.target);
            g_key_file_set_int64(file, section, "baseline", goal.baseline);
        }
    }
}

} // namespace

std::string new_project_id() {
    GString id(g_uuid_string_random(), g_free);
    return id.get();
}

bool valid_date(const std::string& date) {
    if (date.size() != 10 || date[4] != '-' || date[7] != '-') return false;
    for (size_t i = 0; i < date.size(); ++i)
        if (i != 4 && i != 7 && (date[i] < '0' || date[i] > '9')) return false;
    int year = 0, month = 0, day = 0;
    std::from_chars(date.data(), date.data() + 4, year);
    std::from_chars(date.data() + 5, date.data() + 7, month);
    std::from_chars(date.data() + 8, date.data() + 10, day);
    return g_date_valid_dmy(day, static_cast<GDateMonth>(month), year);
}

std::string today() {
    auto* date = g_date_time_new_now_local();
    GString formatted(g_date_time_format(date, "%Y-%m-%d"), g_free);
    g_date_time_unref(date);
    return formatted.get();
}

Progress calculate_progress(const std::vector<Entry>& entries) {
    std::set<std::string> dates;
    for (const auto& entry : entries) dates.insert(entry.date);
    const int days = static_cast<int>(dates.size());
    long long previous = 0, next = 10;
    int level = 1;
    while (days >= next) {
        previous = next;
        next *= level < 3 ? 3 : 2;
        ++level;
    }
    return {days, level, next, static_cast<double>(days - previous) / (next - previous)};
}

std::string app_path(const char* root, const char* filename) {
    GString path(g_build_filename(root, "Progress Me", filename, nullptr), g_free);
    return path.get();
}

std::string settings_path(const std::string& database) {
    return database + ".conf";
}

std::string last_database() {
    const auto path = app_path(g_get_user_config_dir(), "session.conf");
    try {
        auto file = read(path, true);
        auto last = string_value(file.get(), "Session", "last_database");
        if (g_file_test(last.c_str(), G_FILE_TEST_IS_REGULAR)) return last;
    } catch (const std::exception&) {
        // A missing session does not prevent opening the default database.
    }
    return app_path(g_get_user_data_dir(), "Progress Me.pme");
}

void remember_database(const std::string& path) {
    auto file = key_file();
    g_key_file_set_string(file.get(), "Session", "last_database", path.c_str());
    write(app_path(g_get_user_config_dir(), "session.conf"), file.get());
}

std::optional<std::string> read_text(const std::string& path) {
    char* bytes = nullptr;
    gsize length = 0;
    GError* error = nullptr;
    g_file_get_contents(path.c_str(), &bytes, &length, &error);
    GString data(bytes, g_free);
    if (g_error_matches(error, G_FILE_ERROR, G_FILE_ERROR_NOENT)) {
        g_error_free(error);
        return std::nullopt;
    }
    check(error);
    return std::string(data.get(), length);
}

void write_text(const std::string& path, std::string_view contents) {
    GString parent(g_path_get_dirname(path.c_str()), g_free);
    if (g_mkdir_with_parents(parent.get(), 0700) != 0)
        throw std::runtime_error(tr("Cannot create the data directory."));
    GError* error = nullptr;
    g_file_set_contents_full(path.c_str(), contents.empty() ? "" : contents.data(), contents.size(),
        static_cast<GFileSetContentsFlags>(G_FILE_SET_CONTENTS_CONSISTENT | G_FILE_SET_CONTENTS_DURABLE),
        0600, &error);
    check(error);
}

Database read_database(const std::string& path) {
    const auto text = read_text(path);
    if (!text) throw std::runtime_error(tr("The database file does not exist."));
    return parse_database(*text);
}

Database parse_database(std::string_view contents) {
    auto file = key_file();
    GError* error = nullptr;
    g_key_file_load_from_data(file.get(), contents.empty() ? "" : contents.data(), contents.size(), G_KEY_FILE_NONE, &error);
    check(error);
    const int format = int_value(file.get(), "Progress Me", "format");
    if (format != 1 && format != 2)
        throw std::runtime_error(tr("Unsupported .pme file format."));
    const int count = int_value(file.get(), "Progress Me", "projects");
    if (count < 0 || count > 10000) throw std::runtime_error(tr("Invalid project count."));
    Database result;
    std::set<std::string> ids;
    for (int i = 0; i < count; ++i) {
        auto group = group_name(i);
        auto* key = group.c_str();
        Project project{string_value(file.get(), key, "title"),
                        string_value(file.get(), key, "description"),
                        string_value(file.get(), key, "color"),
                        int_value(file.get(), key, "icon"), {},
                        format == 2 ? string_value(file.get(), key, "id") : new_project_id()};
        if (!g_uuid_string_is_valid(project.id.c_str()) || !ids.insert(project.id).second)
            throw std::runtime_error(tr("Invalid project identifier."));
        const int entries = int_value(file.get(), key, "entries");
        if (entries < 0 || entries > 1000000) throw std::runtime_error(tr("Invalid entry count."));
        for (int j = 0; j < entries; ++j) {
            auto section = entry_group(group, j);
            auto* entry = section.c_str();
            Entry record{string_value(file.get(), entry, "date"),
                         int_value(file.get(), entry, "minutes"),
                         int_value(file.get(), entry, "quality"),
                         string_value(file.get(), entry, "note")};
            if (!valid_date(record.date) || record.minutes < 1 || record.quality < 1 || record.quality > 100)
                throw std::runtime_error(tr("Invalid date, duration, or quality in a progress entry."));
            project.entries.push_back(std::move(record));
        }
        result.projects.push_back(std::move(project));
    }
    if (format == 2) read_rewards(file.get(), result);
    return result;
}

void save_database(const std::string& path, const Database& database) {
    if (database.projects.size() > 10000) throw std::runtime_error("The database holds at most 10,000 projects.");
    auto file = key_file();
    g_key_file_set_integer(file.get(), "Progress Me", "format", 2);
    g_key_file_set_integer(file.get(), "Progress Me", "projects", static_cast<int>(database.projects.size()));
    for (size_t i = 0; i < database.projects.size(); ++i) {
        const auto& project = database.projects[i];
        if (project.entries.size() > 1000000) throw std::runtime_error("The project entry limit has been reached.");
        auto group = group_name(i);
        auto* key = group.c_str();
        g_key_file_set_string(file.get(), key, "title", project.title.c_str());
        g_key_file_set_string(file.get(), key, "description", project.description.c_str());
        g_key_file_set_string(file.get(), key, "color", project.color.c_str());
        g_key_file_set_string(file.get(), key, "id", project.id.c_str());
        g_key_file_set_integer(file.get(), key, "icon", project.icon);
        g_key_file_set_integer(file.get(), key, "entries", static_cast<int>(project.entries.size()));
        for (size_t j = 0; j < project.entries.size(); ++j) {
            const auto& entry = project.entries[j];
            auto section = entry_group(group, j);
            auto* row = section.c_str();
            g_key_file_set_string(file.get(), row, "date", entry.date.c_str());
            g_key_file_set_integer(file.get(), row, "minutes", entry.minutes);
            g_key_file_set_integer(file.get(), row, "quality", entry.quality);
            g_key_file_set_string(file.get(), row, "note", entry.note.c_str());
        }
    }
    write_rewards(file.get(), database);
    write(path, file.get());
}

Settings read_settings(const std::string& path) {
    auto file = read(path, true);
    auto* f = file.get();
    constexpr Settings defaults;
    return {setting(f, "Layout", "width", defaults.width, 760, 16000),
            setting(f, "Layout", "height", defaults.height, 550, 16000),
            setting(f, "Layout", "sidebar", defaults.sidebar, 1, 16000),
            setting(f, "Layout", "form", defaults.form, 1, 16000),
            setting(f, "Layout", "history", defaults.history, 1, 16000),
            setting(f, tr("Appearance"), "theme", 0, 0, 5),
            setting(f, "Layout", "selected", 0, 0, 10000),
            setting(f, "Layout", "maximized", 0, 0, 1) != 0};
}

void save_settings(const std::string& path, const Settings& settings) {
    auto file = key_file();
    auto* f = file.get();
    g_key_file_set_integer(f, "Layout", "width", settings.width);
    g_key_file_set_integer(f, "Layout", "height", settings.height);
    g_key_file_set_integer(f, "Layout", "sidebar", settings.sidebar);
    g_key_file_set_integer(f, "Layout", "form", settings.form);
    g_key_file_set_integer(f, "Layout", "history", settings.history);
    g_key_file_set_integer(f, "Layout", "selected", settings.selected);
    g_key_file_set_integer(f, "Layout", "maximized", settings.maximized);
    g_key_file_set_integer(f, tr("Appearance"), "theme", settings.theme);
    write(path, f);
}

} // namespace pme
