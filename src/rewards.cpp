#include "rewards.hpp"
#include "i18n.hpp"

#include <algorithm>

namespace pme {

Wallet calculate_wallet(const Database& database) {
    Wallet wallet;
    std::int64_t remainder = 0;
    for (const auto& project : database.projects) {
        for (const auto& entry : project.entries) {
            const auto weighted_minutes = static_cast<std::int64_t>(entry.minutes) * entry.quality + remainder;
            wallet.earned += weighted_minutes / 500;
            remainder = weighted_minutes % 500;
        }
    }
    for (const auto& purchase : database.purchases) wallet.spent += purchase.amount;
    return wallet;
}

std::string crowns(std::int64_t amount) {
    return (amount < 0 ? "−" : "") + count_label(amount < 0 ? -amount : amount,
        "crown", "crowns", "крона", "кроны", "крон");
}

std::int64_t quest_total(const Project& project, QuestMetric metric) {
    if (metric == QuestMetric::Sessions) return project.entries.size();
    std::int64_t minutes = 0;
    for (const auto& entry : project.entries) minutes += entry.minutes;
    return minutes;
}

GoalProgress quest_progress(const Database& database, const QuestGoal& goal) {
    const auto project = std::find_if(database.projects.begin(), database.projects.end(),
        [&](const Project& item) { return item.id == goal.project_id; });
    if (project == database.projects.end()) return {nullptr, 0};
    return {&*project, std::max<std::int64_t>(0, quest_total(*project, goal.metric) - goal.baseline)};
}

bool quest_available(const Database& database, const Quest& quest) {
    return quest.claimed_on.empty() && !quest.goals.empty() &&
        std::all_of(quest.goals.begin(), quest.goals.end(), [&](const QuestGoal& goal) {
            return quest_progress(database, goal).amount >= goal.target;
        });
}

} // namespace pme
