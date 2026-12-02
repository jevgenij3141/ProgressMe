#include "rewards.hpp"
#include "i18n.hpp"

#include <algorithm>
#include <charconv>
#include <map>
#include <stdexcept>

namespace pme {
namespace {

void add(GtkWidget* box, GtkWidget* widget) { gtk_box_append(GTK_BOX(box), widget); }
GtkWidget* row(int spacing = 8) { return gtk_box_new(GTK_ORIENTATION_HORIZONTAL, spacing); }
GtkWidget* column(int spacing = 8) { return gtk_box_new(GTK_ORIENTATION_VERTICAL, spacing); }

GtkWidget* label(const char* text, const char* style = nullptr) {
    auto* widget = gtk_label_new(text);
    gtk_label_set_xalign(GTK_LABEL(widget), 0);
    gtk_label_set_wrap(GTK_LABEL(widget), true);
    gtk_label_set_wrap_mode(GTK_LABEL(widget), PANGO_WRAP_WORD_CHAR);
    if (style) gtk_widget_add_css_class(widget, style);
    return widget;
}

void set(GtkWidget* label, const std::string& text) { gtk_label_set_text(GTK_LABEL(label), text.c_str()); }

GtkWidget* entry(const char* placeholder, int limit) {
    auto* widget = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(widget), placeholder);
    gtk_entry_set_max_length(GTK_ENTRY(widget), limit);
    gtk_entry_set_activates_default(GTK_ENTRY(widget), true);
    return widget;
}

std::string trimmed(GtkWidget* widget) {
    auto* text = g_strdup(gtk_editable_get_text(GTK_EDITABLE(widget)));
    std::string result(g_strstrip(text));
    g_free(text);
    return result;
}

int positive(GtkWidget* widget) {
    const auto text = trimmed(widget);
    int number = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), number);
    return error == std::errc{} && end == text.data() + text.size() && number > 0 ? number : 0;
}

GtkWidget* scroll(GtkWidget* child, int minimum_height) {
    auto* widget = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(widget), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_has_frame(GTK_SCROLLED_WINDOW(widget), true);
    gtk_widget_set_vexpand(widget, true);
    gtk_widget_set_size_request(widget, -1, minimum_height);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(widget), child);
    return widget;
}

GtkDialog* dialog(GtkWindow* parent, const char* title, int width, int height) {
    auto* widget = gtk_dialog_new();
    gtk_window_set_title(GTK_WINDOW(widget), title);
    gtk_window_set_transient_for(GTK_WINDOW(widget), parent);
    gtk_window_set_modal(GTK_WINDOW(widget), true);
    gtk_window_set_destroy_with_parent(GTK_WINDOW(widget), true);
    gtk_window_set_default_size(GTK_WINDOW(widget), width, height);
    return GTK_DIALOG(widget);
}

GtkWidget* panel(GtkDialog* dialog) {
    auto* widget = column();
    gtk_widget_add_css_class(widget, "panel");
    gtk_widget_set_vexpand(widget, true);
    add(gtk_dialog_get_content_area(dialog), widget);
    return widget;
}

template<typename State>
void keep(GtkDialog* dialog, State* state) {
    g_object_set_data_full(G_OBJECT(dialog), "reward-view", state, +[](gpointer data) {
        delete static_cast<State*>(data);
    });
}

struct WalletView {
    Database& database;
    std::function<void()> save;
    GtkWidget* summary;
    GtkWidget* history;
    GtkWidget* amount;
    GtkWidget* description;
    GtkWidget* error;

    void refresh() {
        const auto totals = calculate_wallet(database);
        set(summary, std::string(tr("Balance: ")) + crowns(totals.balance()) + "\n" +
            tr("Earned: ") + crowns(totals.earned) + "   ·   " + tr("Spent: ") + crowns(totals.spent));
        while (auto* child = gtk_widget_get_first_child(history)) gtk_box_remove(GTK_BOX(history), child);
        if (database.purchases.empty()) add(history, label(tr("No purchases yet."), "muted"));
        for (auto it = database.purchases.rbegin(); it != database.purchases.rend(); ++it) {
            auto* item = row();
            gtk_widget_add_css_class(item, "history-row");
            auto* description = label(it->description.c_str());
            gtk_widget_set_hexpand(description, true);
            add(item, label(it->date.c_str(), "muted"));
            add(item, description);
            add(item, label(crowns(-it->amount).c_str(), "section-title"));
            add(history, item);
        }
    }

    void spend() {
        const auto cost = positive(amount);
        const auto name = trimmed(description);
        if (!cost || name.empty()) {
            set(error, tr("Enter a positive number of crowns and what you want to buy."));
            return;
        }
        if (cost > calculate_wallet(database).balance()) {
            set(error, tr("You do not have enough crowns for this purchase."));
            return;
        }
        database.purchases.push_back({today(), cost, name});
        try {
            save();
        } catch (const std::exception& failure) {
            database.purchases.pop_back();
            set(error, failure.what());
            return;
        }
        gtk_editable_set_text(GTK_EDITABLE(amount), "");
        gtk_editable_set_text(GTK_EDITABLE(description), "");
        set(error, "");
        refresh();
    }
};

struct QuestList;

struct GoalInput {
    GtkWidget* row;
    GtkWidget* project;
    GtkWidget* metric;
    GtkWidget* target;
};

struct QuestEditor {
    QuestList* owner;
    GtkWidget* title;
    GtkWidget* reward;
    GtkWidget* rows;
    GtkWidget* error;
    std::vector<GoalInput> goals;

    void add_goal();
    bool accept();
};

struct QuestList {
    GtkDialog* window;
    Database& database;
    std::function<void()> save;
    GtkWidget* cards;
    GtkWidget* error;

    void refresh();
    void create();
    void claim(size_t index);
};

std::string goal_label(const Database& database, const QuestGoal& goal) {
    const auto progress = quest_progress(database, goal);
    if (!progress.project) return goal.project_title + " — " + tr("Project removed");
    const auto amount = std::to_string(std::min<std::int64_t>(progress.amount, goal.target));
    const char* unit = goal.metric == QuestMetric::Sessions ? tr(" sessions") : tr(" min");
    return progress.project->title + " — " + amount + " / " + std::to_string(goal.target) + unit;
}

void QuestList::refresh() {
    while (auto* child = gtk_widget_get_first_child(cards)) gtk_box_remove(GTK_BOX(cards), child);
    if (database.quests.empty()) add(cards, label(tr("No quests yet. Create one to set your first reward."), "muted"));
    for (size_t i = 0; i < database.quests.size(); ++i) {
        const auto& quest = database.quests[i];
        auto* card = column(5);
        gtk_widget_add_css_class(card, "quest-card");
        auto* header = row();
        auto* title = label(quest.title.c_str(), "section-title");
        gtk_widget_set_hexpand(title, true);
        add(header, title);
        const bool available = quest_available(database, quest);
        if (available) {
            auto* claim = gtk_button_new_with_label(tr("Mark received"));
            gtk_widget_add_css_class(claim, "accent");
            g_object_set_data(G_OBJECT(claim), "quest-row", GSIZE_TO_POINTER(i));
            g_signal_connect(claim, "clicked", G_CALLBACK(+[](GtkButton* button, gpointer data) {
                static_cast<QuestList*>(data)->claim(GPOINTER_TO_SIZE(g_object_get_data(G_OBJECT(button), "quest-row")));
            }), this);
            add(header, claim);
        } else {
            const auto status = quest.claimed_on.empty() ? std::string(tr("In progress")) :
                std::string(tr("Received: ")) + quest.claimed_on;
            add(header, label(status.c_str(), "muted"));
        }
        add(card, header);
        add(card, label((std::string(tr("Reward: ")) + quest.reward).c_str()));
        for (const auto& goal : quest.goals) add(card, label(goal_label(database, goal).c_str(), "muted"));
        add(cards, card);
    }
}

void QuestList::claim(size_t index) {
    auto& quest = database.quests[index];
    if (!quest_available(database, quest)) return;
    quest.claimed_on = today();
    try {
        save();
    } catch (const std::exception& failure) {
        quest.claimed_on.clear();
        set(error, failure.what());
        return;
    }
    set(error, "");
    refresh();
}

void QuestEditor::add_goal() {
    if (goals.size() >= 10000) return;
    auto* projects = gtk_string_list_new(nullptr);
    std::map<std::string, int> names;
    for (const auto& project : owner->database.projects) ++names[project.title];
    size_t index = 0;
    for (const auto& project : owner->database.projects) {
        ++index;
        const auto name = names[project.title] > 1 ? project.title + " (#" + std::to_string(index) + ")" : project.title;
        gtk_string_list_append(projects, name.c_str());
    }
    auto* project = gtk_drop_down_new(G_LIST_MODEL(projects), nullptr);
    gtk_widget_set_hexpand(project, true);
    gtk_accessible_update_property(GTK_ACCESSIBLE(project), GTK_ACCESSIBLE_PROPERTY_LABEL, tr("Project"), -1);
    const char* metrics[]{tr("Sessions"), tr("Minutes"), nullptr};
    auto* metric = gtk_drop_down_new_from_strings(metrics);
    gtk_accessible_update_property(GTK_ACCESSIBLE(metric), GTK_ACCESSIBLE_PROPERTY_LABEL, tr("Requirement type"), -1);
    auto* input = entry(tr("Target"), 10);
    gtk_editable_set_width_chars(GTK_EDITABLE(input), 7);
    auto* item = row();
    add(item, project);
    add(item, metric);
    add(item, input);
    auto* remove = gtk_button_new_with_label(tr("Remove"));
    g_object_set_data(G_OBJECT(remove), "goal-row", item);
    g_signal_connect(remove, "clicked", G_CALLBACK(+[](GtkButton* button, gpointer data) {
        auto* editor = static_cast<QuestEditor*>(data);
        auto* widget = GTK_WIDGET(g_object_get_data(G_OBJECT(button), "goal-row"));
        std::erase_if(editor->goals, [widget](const auto& input) { return input.row == widget; });
        gtk_box_remove(GTK_BOX(editor->rows), widget);
    }), this);
    add(item, remove);
    add(rows, item);
    goals.push_back({item, project, metric, input});
}

bool QuestEditor::accept() {
    Quest quest{trimmed(title), trimmed(reward), {}, {}};
    if (quest.title.empty() || quest.reward.empty() || goals.empty()) {
        set(error, tr("Enter a quest name, a reward, and at least one requirement."));
        return false;
    }
    for (const auto& input : goals) {
        const auto index = gtk_drop_down_get_selected(GTK_DROP_DOWN(input.project));
        const auto selected_metric = gtk_drop_down_get_selected(GTK_DROP_DOWN(input.metric));
        const auto amount = positive(input.target);
        if (index >= owner->database.projects.size() || selected_metric > 1 || !amount) {
            set(error, tr("Select a project and enter a positive target for each requirement."));
            return false;
        }
        const auto& project = owner->database.projects[index];
        const auto metric = static_cast<QuestMetric>(selected_metric);
        quest.goals.push_back({project.id, project.title, metric, amount, quest_total(project, metric)});
    }
    owner->database.quests.push_back(std::move(quest));
    try {
        owner->save();
    } catch (const std::exception& failure) {
        owner->database.quests.pop_back();
        set(error, failure.what());
        return false;
    }
    owner->refresh();
    return true;
}

void QuestList::create() {
    if (database.projects.empty()) return;
    auto* editor = dialog(GTK_WINDOW(window), tr("New quest"), 610, 380);
    gtk_dialog_add_buttons(editor, tr("_Cancel"), GTK_RESPONSE_CANCEL, tr("_Create"), GTK_RESPONSE_ACCEPT, nullptr);
    gtk_dialog_set_default_response(editor, GTK_RESPONSE_ACCEPT);
    auto* body = panel(editor);
    auto* title = entry(tr("Quest name"), 160);
    auto* reward = entry(tr("What reward will you unlock?"), 240);
    add(body, title);
    add(body, reward);
    add(body, label(tr("All requirements must be met. Only progress added after creating the quest counts."), "muted"));
    auto* rows = column(6);
    auto* scroller = scroll(rows, 110);
    add(body, scroller);
    auto* add_goal = gtk_button_new_with_label(tr("Add requirement"));
    gtk_widget_set_halign(add_goal, GTK_ALIGN_START);
    add(body, add_goal);
    auto* error = label("", "error-text");
    add(body, error);
    auto* state = new QuestEditor{this, title, reward, rows, error, {}};
    keep(editor, state);
    state->add_goal();
    g_signal_connect(add_goal, "clicked", G_CALLBACK(+[](GtkButton*, gpointer data) {
        static_cast<QuestEditor*>(data)->add_goal();
    }), state);
    g_signal_connect(editor, "response", G_CALLBACK(+[](GtkDialog* dialog, int response, gpointer data) {
        if (response != GTK_RESPONSE_ACCEPT || static_cast<QuestEditor*>(data)->accept())
            gtk_window_destroy(GTK_WINDOW(dialog));
    }), state);
    gtk_window_present(GTK_WINDOW(editor));
}

} // namespace

void show_wallet(GtkWindow* parent, Database& database, std::function<void()> save) {
    auto* window = dialog(parent, tr("Wallet"), 550, 420);
    gtk_dialog_add_buttons(window, tr("_Close"), GTK_RESPONSE_CLOSE, tr("Spend crowns"), GTK_RESPONSE_ACCEPT, nullptr);
    gtk_dialog_set_default_response(window, GTK_RESPONSE_ACCEPT);
    auto* body = panel(window);
    auto* summary = label("", "section-title");
    add(body, summary);
    add(body, label(tr("Earn one crown per five minutes of work at 100% quality. Partial crowns add up."), "muted"));
    auto* fields = row();
    auto* amount = entry(tr("Crowns to spend"), 10);
    gtk_editable_set_width_chars(GTK_EDITABLE(amount), 13);
    auto* name = entry(tr("What are you buying?"), 240);
    gtk_widget_set_hexpand(name, true);
    add(fields, amount);
    add(fields, name);
    add(body, fields);
    auto* error = label("", "error-text");
    add(body, error);
    add(body, label(tr("Purchases"), "section-title"));
    auto* history = column();
    add(body, scroll(history, 185));
    auto* state = new WalletView{database, std::move(save), summary, history, amount, name, error};
    keep(window, state);
    state->refresh();
    g_signal_connect(window, "response", G_CALLBACK(+[](GtkDialog* dialog, int response, gpointer data) {
        if (response == GTK_RESPONSE_ACCEPT) static_cast<WalletView*>(data)->spend();
        else gtk_window_destroy(GTK_WINDOW(dialog));
    }), state);
    gtk_window_present(GTK_WINDOW(window));
}

void show_quests(GtkWindow* parent, Database& database, std::function<void()> save) {
    auto* window = dialog(parent, tr("Quests"), 630, 460);
    gtk_dialog_add_button(window, tr("_Close"), GTK_RESPONSE_CLOSE);
    auto* body = panel(window);
    auto* create = gtk_button_new_with_label(tr("New quest"));
    gtk_widget_add_css_class(create, "accent");
    gtk_widget_set_halign(create, GTK_ALIGN_START);
    gtk_widget_set_sensitive(create, !database.projects.empty());
    add(body, create);
    if (database.projects.empty()) add(body, label(tr("Create a project before adding a quest."), "muted"));
    auto* error = label("", "error-text");
    add(body, error);
    auto* cards = column();
    add(body, scroll(cards, 240));
    auto* state = new QuestList{window, database, std::move(save), cards, error};
    keep(window, state);
    state->refresh();
    g_signal_connect(create, "clicked", G_CALLBACK(+[](GtkButton*, gpointer data) {
        static_cast<QuestList*>(data)->create();
    }), state);
    g_signal_connect_swapped(window, "response", G_CALLBACK(gtk_window_destroy), window);
    gtk_window_present(GTK_WINDOW(window));
}

} // namespace pme
