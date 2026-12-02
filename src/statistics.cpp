#include "i18n.hpp"
#include "statistics.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>

namespace pme {
namespace {

constexpr std::array period_names{"1 month", "3 months", "6 months", "1 year", "5 years", "All time"};
constexpr std::array colors{"#245fb0", "#ab3e36", "#147962", "#93549b", "#9d610b", "#2d7c8f",
                            "#ca426e", "#526824", "#704d38", "#57699c", "#ad592a", "#6040a6"};

struct PlotArea {
    double left = 64;
    double top = 30;
    double width;
    double height;
    PlotArea(int w, int h) : width(std::max(1, w - 86)), height(std::max(1, h - 73)) {}
};

struct View {
    explicit View(const Database& journal)
        : database(journal), today(stat_day(pme::today())), enabled(journal.projects.size(), true) {}

    const Database& database;
    const StatDay today;
    std::vector<bool> enabled;
    Statistics stats;
    std::vector<StatRange> intervals;
    std::vector<std::vector<double>> plot;
    int highlighted = -1;
    GtkWidget* graph = nullptr;
    GtkWidget* legend = nullptr;
    GtkWidget* range = nullptr;
    GtkWidget* resolution = nullptr;
    std::array<GtkWidget*, 5> summaries{};

    void choose(StatPeriod period);
    void resize(int width);
    void draw(cairo_t* cr, int width, int height) const;
    int interval_at(double x, double y) const;
    std::string tooltip(int index) const;
};

GtkWidget* text(const char* label, const char* css) {
    auto* widget = gtk_label_new(label);
    gtk_label_set_xalign(GTK_LABEL(widget), 0);
    if (css) gtk_widget_add_css_class(widget, css);
    return widget;
}

void append(GtkWidget* box, GtkWidget* child) {
    gtk_box_append(GTK_BOX(box), child);
}

void update(GtkWidget* label, const std::string& value) {
    gtk_label_set_text(GTK_LABEL(label), value.c_str());
}

std::string decimal(double value, const char* format = "%.1f") {
    char text[G_ASCII_DTOSTR_BUF_SIZE];
    return g_ascii_formatd(text, sizeof(text), format, value);
}

std::string duration(std::int64_t minutes) {
    if (minutes < 60) return std::to_string(minutes) + tr(" min");
    auto label = std::to_string(minutes / 60) + tr(" h");
    if (const auto remainder = minutes % 60) {
        label += ' ';
        label += std::to_string(remainder) + tr(" min");
    }
    return label;
}

std::string date_range(StatRange range) {
    auto first = stat_date(range.first, "%d %b %Y");
    if (range.first == range.last) return first;
    return first + " – " + stat_date(range.last, "%d %b %Y");
}

void ink(cairo_t* cr, const char* rgb) {
    GdkRGBA color{};
    gdk_rgba_parse(&color, rgb);
    gdk_cairo_set_source_rgba(cr, &color);
}

void draw_text(cairo_t* cr, PangoLayout* layout, const std::string& label, double x, double y, double align = 0) {
    pango_layout_set_text(layout, label.c_str(), static_cast<int>(label.size()));
    int width = 0;
    pango_layout_get_pixel_size(layout, &width, nullptr);
    cairo_move_to(cr, x - align * width, y);
    pango_cairo_show_layout(cr, layout);
}

void line(cairo_t* cr, double x, double y, double end_x, double end_y) {
    cairo_move_to(cr, x, y);
    cairo_line_to(cr, end_x, end_y);
    cairo_stroke(cr);
}

double grid_step(double peak) {
    if (peak <= 0) return 0.25;
    const auto target = peak / 4;
    const auto scale = std::pow(10.0, std::floor(std::log10(target)));
    for (double multiplier : {1.0, 2.0, 2.5, 5.0, 10.0}) {
        if (scale * multiplier >= target) return scale * multiplier;
    }
    return scale * 10;
}

void View::choose(StatPeriod period) {
    stats = calculate_statistics(database, period, today);
    update(range, date_range(stats.range));
    update(summaries[0], duration(stats.minutes));
    update(summaries[1], std::to_string(stats.active_days));
    update(summaries[2], stats.active_days ? duration(std::llround(static_cast<double>(stats.minutes) / stats.active_days)) : "—");
    update(summaries[3], count_label(stats.longest_streak, "day", "days", "день", "дня", "дней"));
    update(summaries[4], stats.minutes ? decimal(stats.weighted_quality) + "%" : "—");

    while (auto* child = gtk_widget_get_first_child(legend)) gtk_box_remove(GTK_BOX(legend), child);
    for (const auto& series : stats.series) {
        const auto project = series.project;
        auto* check = gtk_check_button_new();
        auto* row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 7);
        auto* swatch = gtk_drawing_area_new();
        gtk_widget_set_size_request(swatch, 18, 12);
        gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(swatch), +[](GtkDrawingArea*, cairo_t* cr, int w, int h, gpointer data) {
            ink(cr, static_cast<const char*>(data));
            cairo_set_line_width(cr, 3);
            line(cr, 2, h / 2.0, w - 2, h / 2.0);
        }, const_cast<char*>(colors[project % colors.size()]), nullptr);
        append(row, swatch);
        auto* name = text(database.projects[project].title.c_str(), nullptr);
        gtk_label_set_ellipsize(GTK_LABEL(name), PANGO_ELLIPSIZE_END);
        gtk_widget_set_hexpand(name, true);
        gtk_widget_set_tooltip_text(name, database.projects[project].title.c_str());
        append(row, name);
        gtk_check_button_set_child(GTK_CHECK_BUTTON(check), row);
        gtk_check_button_set_active(GTK_CHECK_BUTTON(check), enabled[project]);
        g_object_set_data(G_OBJECT(check), "stat-project", GSIZE_TO_POINTER(project));
        g_signal_connect(check, "toggled", G_CALLBACK(+[](GtkCheckButton* button, gpointer data) {
            auto* view = static_cast<View*>(data);
            const auto project = GPOINTER_TO_SIZE(g_object_get_data(G_OBJECT(button), "stat-project"));
            view->enabled[project] = gtk_check_button_get_active(button);
            gtk_widget_queue_draw(view->graph);
        }), this);
        append(legend, check);
    }
    if (stats.series.empty()) append(legend, text(tr("No activity in this period"), "muted"));
    resize(gtk_widget_get_width(graph));
}

void View::resize(int width) {
    const int chart_width = width > 0 ? width : 720;
    intervals = make_stat_intervals(stats.range, std::clamp((chart_width - 86) / 10, 31, 96));
    plot.clear();
    for (const auto& series : stats.series) plot.push_back(average_hours(series, intervals));
    highlighted = -1;
    const int count = static_cast<int>(intervals.size());
    const int days = stats.range.days();
    if (count < days && count > 0) {
        const int small = days / count;
        std::string sizes = std::to_string(small);
        if (days % count) sizes += "–" + std::to_string(small + 1);
        update(resolution, language() == Language::Russian
            ? "Каждая точка показывает среднее число часов в день за интервал: " + sizes + " дн."
            : "Each point averages hours per calendar day over " + sizes + " days.");
    } else {
        update(resolution, tr("Daily totals · Move over the chart to see a date."));
    }
    gtk_widget_queue_draw(graph);
}

void View::draw(cairo_t* cr, int width, int height) const {
    const PlotArea area(width, height);
    const double bottom = area.top + area.height;
    const double right = area.left + area.width;
    ink(cr, "#ffffff");
    cairo_paint(cr);
    const int days = stats.range.days();
    const auto xpos = [&](double offset) { return area.left + area.width * (days > 1 ? offset / (days - 1) : 0.5); };
    const auto point_x = [&](StatRange interval) {
        return xpos((interval.first - stats.range.first).count() + (interval.days() - 1) / 2.0);
    };

    bool any_visible = false;
    double peak = 0;
    for (size_t i = 0; i < stats.series.size(); ++i) {
        if (!enabled[stats.series[i].project] || plot[i].empty()) continue;
        any_visible = true;
        peak = std::max(peak, *std::max_element(plot[i].begin(), plot[i].end()));
    }
    const double step = grid_step(peak);
    const double top_value = std::max(4.0, std::ceil(peak / step)) * step;
    const auto ypos = [&](double hours) { return bottom - area.height * hours / top_value; };
    std::unique_ptr<PangoLayout, decltype(&g_object_unref)> layout(pango_cairo_create_layout(cr), g_object_unref);
    auto* style = gtk_widget_get_pango_context(graph);
    pango_layout_set_font_description(layout.get(), pango_context_get_font_description(style));
    ink(cr, "#3d5267");
    draw_text(cr, layout.get(), tr("Hours / day"), 12, 8);

    const auto divisions = std::max(1, static_cast<int>(std::lround(top_value / step)));
    cairo_set_line_width(cr, 1);
    for (int i = 0; i <= divisions; ++i) {
        const double y = ypos(i * step);
        ink(cr, i == 0 ? "#a3b2c2" : "#e4e9f0");
        line(cr, area.left, y, right, y);
        ink(cr, "#3d5267");
        draw_text(cr, layout.get(), decimal(i * step, "%.4g"), area.left - 10, y - 9, 1);
    }

    const int ticks = std::min(days, std::clamp(static_cast<int>(area.width / 115) + 1, 2, 9));
    for (int i = 0; i < ticks; ++i) {
        const int offset = ticks > 1 ? static_cast<int>(std::lround(static_cast<double>(i) * (days - 1) / (ticks - 1))) : 0;
        const double x = xpos(offset);
        ink(cr, "#e4e9f0");
        line(cr, x, area.top, x, bottom + 4);
        ink(cr, "#3d5267");
        const auto axis_date = stat_date(stats.range.first + std::chrono::days{offset}, days > 370 ? "%b %Y" : "%d %b");
        draw_text(cr, layout.get(), axis_date, x, bottom + 9, ticks == 1 ? 0.5 : i == 0 ? 0 : i == ticks - 1 ? 1 : 0.5);
    }

    if (!any_visible) {
        ink(cr, "#526881");
        draw_text(cr, layout.get(), stats.series.empty() ? tr("No recorded time in this period") : tr("Select projects to display"),
                  area.left + area.width / 2, area.top + area.height / 2 - 10, 0.5);
        return;
    }
    if (highlighted >= 0 && static_cast<size_t>(highlighted) < intervals.size()) {
        const double x = point_x(intervals[highlighted]);
        ink(cr, "#8498af");
        line(cr, x, area.top, x, bottom);
    }
    cairo_set_line_width(cr, 2);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    for (size_t s = 0; s < stats.series.size(); ++s) {
        const auto project = stats.series[s].project;
        if (!enabled[project]) continue;
        const auto& values = plot[s];
        ink(cr, colors[project % colors.size()]);
        const double dash[]{5.0 + 2.0 * (project / colors.size() % 3), 4.0};
        cairo_set_dash(cr, project >= colors.size() ? dash : nullptr, project >= colors.size() ? 2 : 0, 0);
        for (size_t i = 0; i < values.size(); ++i) {
            const double x = point_x(intervals[i]);
            const double y = ypos(values[i]);
            if (i == 0) cairo_move_to(cr, x, y);
            else cairo_line_to(cr, x, y);
        }
        cairo_stroke(cr);
        cairo_set_dash(cr, nullptr, 0, 0);
        for (size_t i = 0; i < values.size(); ++i) {
            if ((values.size() <= 38 && values[i] > 0) || static_cast<int>(i) == highlighted) {
                cairo_arc(cr, point_x(intervals[i]), ypos(values[i]), i == static_cast<size_t>(highlighted) ? 4 : 2.5,
                          0, 2 * G_PI);
                cairo_fill(cr);
            }
        }
    }
}

int View::interval_at(double x, double y) const {
    const PlotArea area(gtk_widget_get_width(graph), gtk_widget_get_height(graph));
    if (intervals.empty() || x < area.left || x > area.left + area.width ||
        y < area.top || y > area.top + area.height) return -1;
    const auto day = stats.range.first + std::chrono::days{static_cast<int>(std::lround(
        (x - area.left) / area.width * (stats.range.days() - 1)))};
    const auto it = std::lower_bound(intervals.begin(), intervals.end(), day,
        [](const StatRange& interval, StatDay value) { return interval.last < value; });
    return it == intervals.end() ? -1 : static_cast<int>(it - intervals.begin());
}

std::string View::tooltip(int index) const {
    std::string description = date_range(intervals[index]);
    int included = 0;
    int others = 0;
    for (size_t s = 0; s < stats.series.size(); ++s) {
        const auto project = stats.series[s].project;
        if (!enabled[project] || plot[s][index] == 0) continue;
        if (included++ < 10) description += "\n" + database.projects[project].title + "  " + decimal(plot[s][index], "%.2f") + tr(" h/day");
        else ++others;
    }
    if (!included) description += "\n0 h/day";
    if (others) description += "\n+" + count_label(others, "more project", "more projects", "проект", "проекта", "проектов");
    return description;
}

} // namespace

void show_statistics(GtkWindow* parent, const Database& database) {
    auto* dialog = gtk_dialog_new_with_buttons(tr("Statistics"), parent,
                                               static_cast<GtkDialogFlags>(GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT),
                                               tr("_Close"), GTK_RESPONSE_CLOSE, nullptr);
    gtk_window_set_default_size(GTK_WINDOW(dialog), 1060, 640);
    auto view = std::make_unique<View>(database);
    auto* state = view.get();
    g_object_set_data_full(G_OBJECT(dialog), "statistics-view", view.release(), +[](gpointer data) {
        delete static_cast<View*>(data);
    });

    auto* panel = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    gtk_widget_add_css_class(panel, "panel");
    gtk_widget_set_vexpand(panel, true);
    append(gtk_dialog_get_content_area(GTK_DIALOG(dialog)), panel);
    auto* heading = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    append(panel, heading);
    auto* title = text(tr("Time by project"), "project-title");
    gtk_widget_set_hexpand(title, true);
    append(heading, title);
    state->range = text("", "muted");
    gtk_label_set_ellipsize(GTK_LABEL(state->range), PANGO_ELLIPSIZE_END);
    append(heading, state->range);
    auto* options = gtk_string_list_new(nullptr);
    for (const auto* period : period_names) gtk_string_list_append(options, tr(period));
    auto* period = gtk_drop_down_new(G_LIST_MODEL(options), nullptr);
    gtk_accessible_update_property(GTK_ACCESSIBLE(period), GTK_ACCESSIBLE_PROPERTY_LABEL, tr("Statistics period"), -1);
    append(heading, period);

    auto* summary = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_set_homogeneous(GTK_BOX(summary), true);
    constexpr std::array labels{"Time logged", "Active days", "Avg. per active day", "Longest streak", "Weighted quality"};
    for (size_t i = 0; i < labels.size(); ++i) {
        auto* metric = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
        gtk_widget_add_css_class(metric, "stat-metric");
        auto* caption = text(tr(labels[i]), "muted");
        gtk_label_set_ellipsize(GTK_LABEL(caption), PANGO_ELLIPSIZE_END);
        append(metric, caption);
        state->summaries[i] = text("", "stat-value");
        gtk_label_set_ellipsize(GTK_LABEL(state->summaries[i]), PANGO_ELLIPSIZE_END);
        if (i == 4) gtk_widget_set_tooltip_text(metric, tr("Quality weighted by the minutes in each session."));
        append(metric, state->summaries[i]);
        append(summary, metric);
    }
    append(panel, summary);

    auto* content = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    gtk_widget_set_vexpand(content, true);
    state->graph = gtk_drawing_area_new();
    gtk_widget_add_css_class(state->graph, "stat-graph");
    gtk_widget_set_size_request(state->graph, 390, 240);
    gtk_widget_set_hexpand(state->graph, true);
    gtk_widget_set_vexpand(state->graph, true);
    gtk_widget_set_has_tooltip(state->graph, true);
    gtk_accessible_update_property(GTK_ACCESSIBLE(state->graph), GTK_ACCESSIBLE_PROPERTY_LABEL, tr("Hours per day by project"), -1);
    append(content, state->graph);
    auto* legend_panel = gtk_box_new(GTK_ORIENTATION_VERTICAL, 7);
    gtk_widget_set_size_request(legend_panel, 178, -1);
    gtk_widget_add_css_class(legend_panel, "stat-legend");
    append(legend_panel, text(tr("Projects"), "section-title"));
    auto* legend_scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(legend_scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_widget_set_vexpand(legend_scroll, true);
    state->legend = gtk_box_new(GTK_ORIENTATION_VERTICAL, 3);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(legend_scroll), state->legend);
    append(legend_panel, legend_scroll);
    append(content, legend_panel);
    append(panel, content);
    state->resolution = text("", "muted");
    gtk_label_set_wrap(GTK_LABEL(state->resolution), true);
    append(panel, state->resolution);

    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(state->graph), +[](GtkDrawingArea*, cairo_t* cr, int w, int h, gpointer data) {
        static_cast<View*>(data)->draw(cr, w, h);
    }, state, nullptr);
    g_signal_connect(state->graph, "resize", G_CALLBACK(+[](GtkDrawingArea*, int width, int, gpointer data) {
        static_cast<View*>(data)->resize(width);
    }), state);
    g_signal_connect(state->graph, "query-tooltip", G_CALLBACK(+[](GtkWidget*, int x, int y, gboolean keyboard,
                                                                  GtkTooltip* tooltip, gpointer data) -> gboolean {
        const auto* view = static_cast<View*>(data);
        const int index = keyboard ? -1 : view->interval_at(x, y);
        if (index < 0 || view->stats.series.empty()) return FALSE;
        gtk_tooltip_set_text(tooltip, view->tooltip(index).c_str());
        return TRUE;
    }), state);
    auto* hover = gtk_event_controller_motion_new();
    g_signal_connect(hover, "motion", G_CALLBACK(+[](GtkEventControllerMotion*, double x, double y, gpointer data) {
        auto* view = static_cast<View*>(data);
        const int index = view->interval_at(x, y);
        if (view->highlighted != index) {
            view->highlighted = index;
            gtk_widget_queue_draw(view->graph);
        }
    }), state);
    g_signal_connect(hover, "leave", G_CALLBACK(+[](GtkEventControllerMotion*, gpointer data) {
        auto* view = static_cast<View*>(data);
        view->highlighted = -1;
        gtk_widget_queue_draw(view->graph);
    }), state);
    gtk_widget_add_controller(state->graph, hover);
    g_signal_connect(period, "notify::selected", G_CALLBACK(+[](GtkDropDown* selected, GParamSpec*, gpointer data) {
        const auto index = gtk_drop_down_get_selected(selected);
        if (index < period_names.size()) static_cast<View*>(data)->choose(static_cast<StatPeriod>(index));
    }), state);
    g_signal_connect_swapped(dialog, "response", G_CALLBACK(gtk_window_destroy), dialog);
    state->choose(StatPeriod::Month);
    gtk_window_present(GTK_WINDOW(dialog));
}

} // namespace pme
