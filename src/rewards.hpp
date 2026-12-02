#pragma once

#include "storage.hpp"

#include <functional>
#include <gtk/gtk.h>

namespace pme {

struct Wallet {
    std::int64_t earned = 0;
    std::int64_t spent = 0;
    std::int64_t balance() const { return earned - spent; }
};

struct GoalProgress {
    const Project* project;
    std::int64_t amount;
};

Wallet calculate_wallet(const Database& database);
std::string crowns(std::int64_t amount);
std::int64_t quest_total(const Project& project, QuestMetric metric);
GoalProgress quest_progress(const Database& database, const QuestGoal& goal);
bool quest_available(const Database& database, const Quest& quest);

void show_wallet(GtkWindow* parent, Database& database, std::function<void()> save);
void show_quests(GtkWindow* parent, Database& database, std::function<void()> save);

} // namespace pme
