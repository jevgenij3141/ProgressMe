#include "cloud.hpp"
#include "i18n.hpp"
#include "statistics.hpp"
#include "rewards.hpp"
#include "storage.hpp"
#include "theme.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <memory>
#include <stdexcept>
#include <utility>

#ifdef G_OS_WIN32
#include <windows.h>
#include <gdk/win32/gdkwin32.h>
#include <objbase.h>
#include <shellapi.h>
#include <glib/gwin32.h>
#elif defined(PME_X11)
#include <gdk/x11/gdkx.h>
#include <X11/Xutil.h>
#endif

namespace {

using namespace pme;
constexpr const char* app_id = "io.github.progressme.ProgressMe";
constexpr const char* resource_root = "/io/github/progressme/ProgressMe";
constexpr int splash_width = 570;
constexpr int splash_height = 380;

struct Evolution {
    const char* picture;
    const char* title;
    const char* lore;
};

constexpr std::array evolutions{
    Evolution{"matter", "Dormant Matter", "An ember sleeps in a seam of ancient iron."},
    Evolution{"living", "Living Matter", "The ember takes root and opens its eyes."},
    Evolution{"wisp", "Ash Wraith", "Ash gathers under a tattered shroud and learns to drift."},
    Evolution{"stalker", "Crypt Stalker", "A creature of iron hide takes its first watch."},
    Evolution{"sentinel", "Grave Sentinel", "Old armor rises to guard the gate below."},
    Evolution{"wyrm", "Abyssal Wyrm", "A winged serpent carries the first ember into the deep."}
};

const Evolution& evolution_for(int level) {
    return evolutions[std::clamp(level - 1, 0, static_cast<int>(evolutions.size()) - 1)];
}

std::string evolution_resource(const Evolution& evolution) {
    return std::string(resource_root) + "/evolutions/" + evolution.picture + ".png";
}

GdkTexture* load_evolution(const Evolution& evolution) {
    const auto path = evolution_resource(evolution);
    auto* data = g_resources_lookup_data(path.c_str(), G_RESOURCE_LOOKUP_FLAGS_NONE, nullptr);
    if (!data) return nullptr;
    auto* texture = gdk_texture_new_from_bytes(data, nullptr);
    g_bytes_unref(data);
    return texture;
}

void place_splash(GtkWindow* window) {
#if defined(G_OS_WIN32)
    struct Placement {
        HMONITOR monitor;
        int attempts = 0;
    };
    POINT pointer{};
    const auto monitor = GetCursorPos(&pointer) ? MonitorFromPoint(pointer, MONITOR_DEFAULTTONEAREST) : nullptr;
    gtk_widget_add_tick_callback(GTK_WIDGET(window), +[](GtkWidget* widget, GdkFrameClock*, gpointer data) -> gboolean {
        auto* placement = static_cast<Placement*>(data);
        if (++placement->attempts > 8) return G_SOURCE_REMOVE;
        auto* surface = gtk_native_get_surface(GTK_NATIVE(widget));
        if (!surface) return G_SOURCE_CONTINUE;
        const auto hwnd = gdk_win32_surface_get_handle(surface);
        const auto monitor = placement->monitor ? placement->monitor : MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
        MONITORINFO info{};
        info.cbSize = sizeof(info);
        RECT rect{};
        if (!GetMonitorInfoW(monitor, &info) || !GetWindowRect(hwnd, &rect)) return G_SOURCE_CONTINUE;
        const auto& area = info.rcMonitor;
        const int x = area.left + (area.right - area.left - (rect.right - rect.left)) / 2;
        const int y = area.top + (area.bottom - area.top - (rect.bottom - rect.top)) / 2;
        if (rect.left == x && rect.top == y) return G_SOURCE_REMOVE;
        SetWindowPos(hwnd, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        return G_SOURCE_CONTINUE;
    }, new Placement{monitor}, +[](gpointer data) { delete static_cast<Placement*>(data); });
#elif defined(PME_X11)
    auto* widget = GTK_WIDGET(window);
    auto* display = gtk_widget_get_display(widget);
    if (!GDK_IS_X11_DISPLAY(display)) return;
    gtk_widget_realize(widget);
    auto* surface = gtk_native_get_surface(GTK_NATIVE(window));
    auto* xdisplay = gdk_x11_display_get_xdisplay(display);
    const auto xid = gdk_x11_surface_get_xid(surface);
    const int scale = gdk_surface_get_scale_factor(surface);
    ::Window root{}, child{};
    int x = 0, y = 0, child_x = 0, child_y = 0;
    unsigned mask = 0;
    XQueryPointer(xdisplay, DefaultRootWindow(xdisplay), &root, &child, &x, &y, &child_x, &child_y, &mask);
    auto* monitors = gdk_display_get_monitors(display);
    GdkRectangle area{};
    for (guint i = 0; i < g_list_model_get_n_items(monitors); ++i) {
        auto* monitor = GDK_MONITOR(g_list_model_get_item(monitors, i));
        GdkRectangle geometry{};
        gdk_monitor_get_geometry(monitor, &geometry);
        g_object_unref(monitor);
        const bool at_pointer = x >= geometry.x * scale && x < (geometry.x + geometry.width) * scale &&
                                y >= geometry.y * scale && y < (geometry.y + geometry.height) * scale;
        if (i == 0 || at_pointer) area = geometry;
        if (at_pointer) break;
    }
    if (area.width == 0) return;
    XSizeHints hints{};
    long supplied = 0;
    XGetWMNormalHints(xdisplay, xid, &hints, &supplied);
    hints.flags |= USPosition;
    hints.x = (area.x + (area.width - splash_width) / 2) * scale;
    hints.y = (area.y + (area.height - splash_height) / 2) * scale;
    XSetWMNormalHints(xdisplay, xid, &hints);
    XMoveWindow(xdisplay, xid, hints.x, hints.y);
#else
    (void)window;
#endif
}

GtkWidget* box(GtkOrientation orientation, int spacing = 0) {
    return gtk_box_new(orientation, spacing);
}

void add(GtkWidget* parent, GtkWidget* child) {
    gtk_box_append(GTK_BOX(parent), child);
}

GtkWidget* label(const char* text, const char* css = nullptr) {
    auto* widget = gtk_label_new(text);
    gtk_label_set_xalign(GTK_LABEL(widget), 0);
    if (css) gtk_widget_add_css_class(widget, css);
    return widget;
}

void set_label(GtkWidget* widget, const std::string& value) {
    gtk_label_set_text(GTK_LABEL(widget), value.c_str());
}

GtkWidget* entry(const char* hint) {
    auto* widget = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(widget), hint);
    return widget;
}

std::string value(GtkWidget* widget) {
    return gtk_editable_get_text(GTK_EDITABLE(widget));
}

void set_value(GtkWidget* widget, const std::string& text) {
    gtk_editable_set_text(GTK_EDITABLE(widget), text.c_str());
}

GtkWidget* scrolled(GtkWidget* child, bool framed = false) {
    auto* widget = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(widget), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_has_frame(GTK_SCROLLED_WINDOW(widget), framed);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(widget), child);
    gtk_widget_set_vexpand(widget, true);
    return widget;
}

GtkWidget* action_button(const char* text, const char* action) {
    auto* button = gtk_button_new_with_label(text);
    gtk_actionable_set_action_name(GTK_ACTIONABLE(button), action);
    return button;
}

GtkWidget* spacer() {
    auto* widget = box(GTK_ORIENTATION_HORIZONTAL);
    gtk_widget_set_hexpand(widget, true);
    return widget;
}

GtkWidget* tile(const Project& project) {
    const auto index = std::clamp(project.icon, 0, static_cast<int>(icons.size()) - 1);
    auto* widget = small_icon(icons[index].asset, icons[index].name);
    gtk_widget_add_css_class(widget, "icon-tile");
    GdkRGBA color{};
    if (!gdk_rgba_parse(&color, project.color.c_str())) gdk_rgba_parse(&color, "#82aaff");
    const auto luminance = 0.2126 * color.red + 0.7152 * color.green + 0.0722 * color.blue;
    auto* css = gtk_css_provider_new();
    auto* color_string = gdk_rgba_to_string(&color);
    const auto style = std::string(".icon-tile {background:") + color_string + ";color:"
        + (luminance < 0.54 ? "white" : "#101c2c") + ";}";
    g_free(color_string);
    gtk_css_provider_load_from_data(css, style.c_str(), static_cast<gssize>(style.size()));
    gtk_style_context_add_provider(gtk_widget_get_style_context(widget), GTK_STYLE_PROVIDER(css),
                                   GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
    g_object_unref(css);
    return widget;
}

void clear_list(GtkWidget* list) {
    while (auto* child = gtk_widget_get_first_child(list))
        gtk_list_box_remove(GTK_LIST_BOX(list), child);
}

void message(GtkWindow* parent, GtkMessageType type, const char* title, const std::string& detail) {
    auto* dialog = gtk_message_dialog_new(parent, GTK_DIALOG_MODAL, type, GTK_BUTTONS_NONE, "%s", title);
    gtk_dialog_add_button(GTK_DIALOG(dialog), tr("_Close"), GTK_RESPONSE_CLOSE);
    gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dialog), "%s", detail.c_str());
    g_signal_connect_swapped(dialog, "response", G_CALLBACK(gtk_window_destroy), dialog);
    gtk_window_present(GTK_WINDOW(dialog));
}

bool open_system_browser(const std::string& url) {
#ifdef G_OS_WIN32
    std::unique_ptr<gunichar2, decltype(&g_free)> wide(g_utf8_to_utf16(url.c_str(), -1, nullptr, nullptr, nullptr), g_free);
    if (!wide) return false;
    const auto apartment = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    SHELLEXECUTEINFOW request{};
    request.cbSize = sizeof request;
    request.fMask = SEE_MASK_FLAG_NO_UI;
    request.lpVerb = L"open";
    request.lpFile = reinterpret_cast<const wchar_t*>(wide.get());
    request.nShow = SW_SHOWNORMAL;
    const bool opened = ShellExecuteExW(&request) != 0;
    if (SUCCEEDED(apartment)) CoUninitialize();
    return opened;
#else
    return g_app_info_launch_default_for_uri(url.c_str(), nullptr, nullptr);
#endif
}

struct MenuItem {
    const char* text;
    const char* action;
    MenuIcon icon;
};

class App {
public:
    explicit App(GtkApplication* application) : application_(application) {}

    void start(GFile* file = nullptr);

private:
    struct Editor {
        App* app;
        int index;
        GtkWidget* title;
        GtkWidget* description;
        GtkWidget* color;
        GtkWidget* icon_preview;
        GtkWidget* error;
        int icon;
    };

    struct CloudJob {
        App* app;
        CloudAction action;
        CloudSettings settings;
        std::string path;
        std::vector<std::string> heads;
    };

    GtkApplication* application_;
    GtkWindow* window_ = nullptr;
    GtkWindow* splash_ = nullptr;
    GtkNativeDialog* file_dialog_ = nullptr;
    GtkCssProvider* css_ = nullptr;
    std::string path_;
    Database database_;
    Settings settings_;
    int selected_ = -1;
    int editing_ = -1;
    std::string form_default_date_;
    bool restoring_ = false;
    bool closing_ = false;
    guint save_timer_ = 0;
    guint restore_timer_ = 0;
    guint splash_timer_ = 0;
    CloudSettings cloud_;
    guint cloud_timer_ = 0;
    GCancellable* cloud_job_ = nullptr;
    bool cloud_resync_ = false;
    bool cloud_waiting_for_file_ = false;
    bool cloud_conflict_ = false;
    std::string cloud_message_ = tr("Connect a Google account to synchronize this journal.");
    std::string cloud_auth_url_;
    std::vector<std::string> cloud_heads_;
    std::vector<std::string> cloud_copies_;
    GtkWidget* cloud_status_ = nullptr;
    GtkWidget* cloud_details_ = nullptr;
    GtkWidget* cloud_auth_actions_ = nullptr;
    GtkWidget *horizontal_{}, *outer_vertical_{}, *inner_vertical_{};
    GtkWidget *project_list_{}, *project_count_{}, *content_{}, *identity_{}, *project_title_{}, *description_{};
    GtkWidget *date_{}, *calendar_{}, *calendar_button_{}, *minutes_{}, *quality_{}, *note_{};
    GtkWidget *entry_title_{}, *entry_error_{}, *entry_count_{}, *entry_empty_{}, *history_{};
    GtkWidget *entry_save_{}, *entry_cancel_{}, *days_{}, *level_{}, *bar_{}, *next_{}, *status_{};
    GtkWidget *evolution_button_{}, *evolution_image_{}, *evolution_title_{};
    GtkWidget* wallet_balance_ = nullptr;
    const Evolution* shown_evolution_ = nullptr;

    void build_window();
    void build_menu(GtkWidget* root);
    GtkWidget* build_sidebar();
    GtkWidget* build_content();
    GtkWidget* build_form();
    GtkWidget* build_history();
    GtkWidget* build_experience();
    void register_actions();
    void action(const std::string& name);
    void chooser(const std::string& action);
    void open_file(const std::string& path, bool create_default = false);
    void switch_to(std::string path, Database database, Settings settings);
    void save_as(std::string path, bool empty);
    void write_database(const Database& database);
    bool save_settings_now(bool show_error);
    void queue_settings();
    void apply_layout();
    void refresh_projects(int selected);
    void select_project(int index);
    void refresh_history();
    void refresh_wallet();
    void reset_form();
    void edit_entry(int index);
    void save_entry();
    void remove_entry();
    void show_editor(int index);
    void remove_project();
    void show_appearance();
    void show_evolution();
    void show_language();
    void change_language(Language selection);
    void show_cloud();
    void import_cloud_client();
    void start_cloud(CloudAction action);
    void finish_cloud(GTask* task);
    void queue_cloud(unsigned seconds);
    void cloud_status(const char* label, std::string detail);
    void open_google_sign_in();
    bool has_unsaved_entry() const;
    void show_splash();
    void status(const std::string& text) { set_label(status_, text); }
    bool has_modal_dialog() const;
    Project* project();
};

void App::start(GFile* file) {
    const bool first = !window_;
    if (first) {
        build_window();
        try {
            cloud_ = read_cloud_settings();
            if (cloud_.connected) cloud_status(tr("Cloud pending"), tr("Checking the linked Google Drive journal."));
            else if (!cloud_.client.id.empty()) cloud_status(tr("Cloud setup"), tr("Credentials imported. Choose Sign in with Google."));
        } catch (const std::exception& error) {
            cloud_status(tr("Cloud setup error"), error.what());
        }
    }
    if (file && has_modal_dialog()) {
        status(tr("Close the current dialog before opening another database."));
        return;
    }
    try {
        if (file) {
            std::unique_ptr<char, decltype(&g_free)> filename(g_file_get_path(file), g_free);
            if (!filename) throw std::runtime_error(tr("Choose a local .pme file."));
            open_file(filename.get());
        } else if (first && cloud_.connected) {
            if (g_file_test(cloud_.path.c_str(), G_FILE_TEST_EXISTS)) open_file(cloud_.path);
            else {
                cloud_waiting_for_file_ = true;
                switch_to(cloud_.path, {}, read_settings(settings_path(cloud_.path)));
                status(tr("Waiting for the Google Drive copy of this journal."));
            }
        } else if (first) {
            open_file(last_database(), true);
        }
    } catch (const std::exception& error) {
        if (path_.empty()) switch_to({}, {}, {});
        gtk_window_present(window_);
        message(window_, GTK_MESSAGE_ERROR, tr("Could not open database"), error.what());
        if (first && cloud_.connected) queue_cloud(1);
        return;
    }
    if (first) {
        if (cloud_.connected) queue_cloud(1);
        show_splash();
    }
    else if (!splash_) gtk_window_present(window_);
}

void App::show_splash() {
    splash_ = GTK_WINDOW(gtk_window_new());
    gtk_window_set_application(splash_, application_);
    gtk_window_set_decorated(splash_, false);
    gtk_window_set_resizable(splash_, false);
    g_signal_connect(splash_, "close-request", G_CALLBACK(+[](GtkWindow*, gpointer) -> gboolean { return TRUE; }), nullptr);
    gtk_window_set_default_size(splash_, splash_width, splash_height);
    auto* picture = gtk_picture_new_for_resource("/io/github/progressme/ProgressMe/splash.png");
    gtk_picture_set_content_fit(GTK_PICTURE(picture), GTK_CONTENT_FIT_CONTAIN);
    gtk_widget_set_tooltip_text(picture, "Progress Me");
    gtk_window_set_child(splash_, picture);
    place_splash(splash_);
    gtk_window_present(splash_);
    splash_timer_ = g_timeout_add(1400, +[](gpointer data) -> gboolean {
        auto* self = static_cast<App*>(data);
        self->splash_timer_ = 0;
        gtk_window_present(self->window_);
        gtk_window_destroy(self->splash_);
        self->splash_ = nullptr;
        return G_SOURCE_REMOVE;
    }, this);
}

bool App::has_modal_dialog() const {
    if (file_dialog_) return true;
    auto* windows = gtk_window_get_toplevels();
    for (guint i = 0; i < g_list_model_get_n_items(windows); ++i) {
        auto* candidate = GTK_WINDOW(g_list_model_get_item(windows, i));
        const bool modal = gtk_window_get_transient_for(candidate) == window_ &&
            gtk_window_get_modal(candidate) && gtk_widget_get_visible(GTK_WIDGET(candidate));
        g_object_unref(candidate);
        if (modal) return true;
    }
    return false;
}

void App::build_window() {
    auto* display = gdk_display_get_default();
    auto* theme = gtk_icon_theme_get_for_display(display);
    const auto icons_path = std::string(resource_root) + "/icons";
    gtk_icon_theme_add_resource_path(theme, icons_path.c_str());
    gtk_window_set_default_icon_name(app_id);
    css_ = gtk_css_provider_new();
    gtk_style_context_add_provider_for_display(display, GTK_STYLE_PROVIDER(css_),
                                               GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    apply_theme(css_, settings_.theme);
    g_object_unref(css_);

    window_ = GTK_WINDOW(gtk_application_window_new(application_));
    gtk_window_set_title(window_, "Progress Me");
    gtk_widget_set_size_request(GTK_WIDGET(window_), 760, 550);
    register_actions();
    auto* root = box(GTK_ORIENTATION_VERTICAL);
    gtk_widget_add_css_class(root, "workspace");
    build_menu(root);
    horizontal_ = gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_widget_set_vexpand(horizontal_, true);
    gtk_paned_set_wide_handle(GTK_PANED(horizontal_), true);
    gtk_paned_set_resize_start_child(GTK_PANED(horizontal_), false);
    gtk_paned_set_shrink_start_child(GTK_PANED(horizontal_), false);
    gtk_paned_set_shrink_end_child(GTK_PANED(horizontal_), false);
    gtk_paned_set_start_child(GTK_PANED(horizontal_), build_sidebar());
    gtk_paned_set_end_child(GTK_PANED(horizontal_), build_content());
    add(root, horizontal_);
    status_ = label("", "muted");
    gtk_widget_set_hexpand(status_, true);
    gtk_label_set_ellipsize(GTK_LABEL(status_), PANGO_ELLIPSIZE_MIDDLE);
    auto* status_line = box(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_margin_start(status_line, 10);
    gtk_widget_set_margin_end(status_line, 10);
    gtk_widget_set_margin_top(status_line, 4);
    gtk_widget_set_margin_bottom(status_line, 4);
    add(status_line, status_);
    cloud_status_ = action_button(tr("Cloud off"), "win.cloud");
    gtk_widget_add_css_class(cloud_status_, "cloud-indicator");
    add(status_line, cloud_status_);
    add(root, status_line);
    gtk_window_set_child(window_, root);

    for (auto* pane : {horizontal_, outer_vertical_, inner_vertical_}) {
        g_signal_connect(pane, "notify::position", G_CALLBACK(+[](GtkPaned* changed, GParamSpec*, gpointer data) {
            auto* self = static_cast<App*>(data);
            if (self->restoring_ || self->closing_ || !gtk_widget_get_mapped(GTK_WIDGET(changed))) return;
            const int position = gtk_paned_get_position(changed);
            if (GTK_WIDGET(changed) == self->horizontal_) self->settings_.sidebar = position;
            else if (GTK_WIDGET(changed) == self->outer_vertical_) self->settings_.form = position;
            else self->settings_.history = position;
            self->queue_settings();
        }), this);
    }
    g_signal_connect(window_, "close-request", G_CALLBACK(+[](GtkWindow*, gpointer data) -> gboolean {
        auto* self = static_cast<App*>(data);
        self->closing_ = true;
        if (self->save_timer_) g_source_remove(std::exchange(self->save_timer_, 0u));
        if (self->restore_timer_) g_source_remove(std::exchange(self->restore_timer_, 0u));
        if (self->splash_timer_) g_source_remove(std::exchange(self->splash_timer_, 0u));
        if (self->cloud_timer_) g_source_remove(std::exchange(self->cloud_timer_, 0u));
        if (self->cloud_job_) g_cancellable_cancel(self->cloud_job_);
        if (self->file_dialog_) {
            gtk_native_dialog_destroy(self->file_dialog_);
            g_clear_object(&self->file_dialog_);
        }
        self->save_settings_now(false);
        return FALSE;
    }), this);
    gtk_widget_add_tick_callback(GTK_WIDGET(window_), +[](GtkWidget* widget, GdkFrameClock*, gpointer data) -> gboolean {
        auto* self = static_cast<App*>(data);
        if (self->restoring_ || self->closing_) return G_SOURCE_CONTINUE;
        const auto maximized = gtk_window_is_maximized(self->window_) != 0;
        const int width = maximized ? self->settings_.width : gtk_widget_get_width(widget);
        const int height = maximized ? self->settings_.height : gtk_widget_get_height(widget);
        if (width > 0 && height > 0 &&
            (width != self->settings_.width || height != self->settings_.height || maximized != self->settings_.maximized)) {
            self->settings_.width = width;
            self->settings_.height = height;
            self->settings_.maximized = maximized;
            self->queue_settings();
        }
        return G_SOURCE_CONTINUE;
    }, this, nullptr);
}

void App::build_menu(GtkWidget* root) {
    auto* bar = box(GTK_ORIENTATION_HORIZONTAL, 4);
    gtk_widget_add_css_class(bar, "app-menu");
    const auto menu = [bar](const char* title, MenuIcon icon, std::initializer_list<MenuItem> items) {
        auto* anchor = gtk_menu_button_new();
        auto* heading = box(GTK_ORIENTATION_HORIZONTAL, 4);
        add(heading, menu_icon(icon));
        add(heading, label(title));
        gtk_menu_button_set_child(GTK_MENU_BUTTON(anchor), heading);
        auto* popover = gtk_popover_new();
        auto* actions = box(GTK_ORIENTATION_VERTICAL, 1);
        for (const auto& item : items) {
            auto* button = action_button("", item.action);
            gtk_widget_add_css_class(button, "menu-choice");
            auto* row = box(GTK_ORIENTATION_HORIZONTAL, 7);
            add(row, menu_icon(item.icon));
            add(row, label(item.text));
            gtk_button_set_child(GTK_BUTTON(button), row);
            g_signal_connect_swapped(button, "clicked", G_CALLBACK(gtk_popover_popdown), popover);
            add(actions, button);
        }
        gtk_popover_set_child(GTK_POPOVER(popover), actions);
        gtk_menu_button_set_popover(GTK_MENU_BUTTON(anchor), popover);
        add(bar, anchor);
    };
    menu(tr("File"), MenuIcon::File, {{tr("New database…"), "win.new-file", MenuIcon::New},
        {tr("Open…"), "win.open", MenuIcon::Open}, {tr("Save"), "win.save", MenuIcon::Save},
        {tr("Save As…"), "win.save-as", MenuIcon::Save}, {tr("Quit"), "win.quit", MenuIcon::Exit}});
    menu(tr("Progress"), MenuIcon::Progress, {{tr("New…"), "win.new-project", MenuIcon::New},
        {tr("Edit project…"), "win.edit-project", MenuIcon::Edit}, {tr("Delete project…"), "win.delete-project", MenuIcon::Remove},
        {tr("Edit entry"), "win.edit-entry", MenuIcon::Edit}, {tr("Delete entry…"), "win.delete-entry", MenuIcon::Remove},
        {tr("Statistics…"), "win.statistics", MenuIcon::Progress},
        {tr("Wallet"), "win.wallet", MenuIcon::File}, {tr("Quests"), "win.quests", MenuIcon::Progress}});
    menu(tr("Settings"), MenuIcon::Settings, {{tr("Appearance…"), "win.appearance", MenuIcon::Appearance},
        {tr("Language…"), "win.language", MenuIcon::Settings},
        {tr("Cloud Sync…"), "win.cloud", MenuIcon::Save}});
    menu(tr("Help"), MenuIcon::Help, {{tr("About Progress Me"), "win.about", MenuIcon::Help}});
    add(root, bar);
}

GtkWidget* App::build_sidebar() {
    auto* sidebar = box(GTK_ORIENTATION_VERTICAL, 9);
    gtk_widget_add_css_class(sidebar, "sidebar");
    gtk_widget_set_size_request(sidebar, 150, -1);
    auto* header = box(GTK_ORIENTATION_HORIZONTAL, 6);
    add(header, label(tr("Projects"), "section-title"));
    add(header, spacer());
    auto* create = action_button("+", "win.new-project");
    gtk_widget_set_tooltip_text(create, tr("New progress project (Ctrl+N)"));
    add(header, create);
    add(sidebar, header);
    project_list_ = gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(project_list_), GTK_SELECTION_SINGLE);
    g_signal_connect(project_list_, "row-selected", G_CALLBACK(+[](GtkListBox*, GtkListBoxRow* row, gpointer data) {
        auto* self = static_cast<App*>(data);
        if (!self->restoring_) self->select_project(row ? gtk_list_box_row_get_index(row) : -1);
    }), this);
    add(sidebar, scrolled(project_list_, true));
    project_count_ = label("", "muted");
    add(sidebar, project_count_);
    return sidebar;
}

GtkWidget* App::build_content() {
    content_ = gtk_stack_new();
    auto* empty = box(GTK_ORIENTATION_VERTICAL, 12);
    gtk_widget_set_halign(empty, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(empty, GTK_ALIGN_CENTER);
    add(empty, label(tr("Start a progress log"), "project-title"));
    add(empty, label(tr("Create a project for something you work on or learn."), "muted"));
    auto* create = action_button(tr("New progress project…"), "win.new-project");
    gtk_widget_set_halign(create, GTK_ALIGN_START);
    gtk_widget_add_css_class(create, "accent");
    add(empty, create);
    gtk_stack_add_named(GTK_STACK(content_), empty, "empty");

    outer_vertical_ = gtk_paned_new(GTK_ORIENTATION_VERTICAL);
    inner_vertical_ = gtk_paned_new(GTK_ORIENTATION_VERTICAL);
    gtk_paned_set_start_child(GTK_PANED(outer_vertical_), scrolled(build_form()));
    gtk_paned_set_end_child(GTK_PANED(outer_vertical_), inner_vertical_);
    gtk_paned_set_start_child(GTK_PANED(inner_vertical_), build_history());
    auto* experience = build_experience();
    auto* progress_scroll = scrolled(experience);
    gtk_widget_set_size_request(progress_scroll, -1, 132);
    gtk_paned_set_end_child(GTK_PANED(inner_vertical_), progress_scroll);
    gtk_paned_set_resize_start_child(GTK_PANED(outer_vertical_), false);
    gtk_paned_set_resize_start_child(GTK_PANED(inner_vertical_), true);
    gtk_paned_set_resize_end_child(GTK_PANED(inner_vertical_), false);
    for (auto* pane : {outer_vertical_, inner_vertical_}) {
        gtk_paned_set_wide_handle(GTK_PANED(pane), true);
        gtk_paned_set_shrink_end_child(GTK_PANED(pane), false);
    }
    gtk_stack_add_named(GTK_STACK(content_), outer_vertical_, "project");
    return content_;
}

GtkWidget* App::build_form() {
    auto* panel = box(GTK_ORIENTATION_VERTICAL, 7);
    gtk_widget_add_css_class(panel, "panel");
    auto* heading = box(GTK_ORIENTATION_HORIZONTAL, 8);
    identity_ = box(GTK_ORIENTATION_HORIZONTAL, 8);
    project_title_ = label("", "project-title");
    gtk_label_set_ellipsize(GTK_LABEL(project_title_), PANGO_ELLIPSIZE_END);
    gtk_widget_set_hexpand(project_title_, true);
    add(heading, identity_);
    add(heading, project_title_);
    add(heading, action_button(tr("Edit project…"), "win.edit-project"));
    add(panel, heading);
    description_ = label("", "muted");
    gtk_label_set_wrap(GTK_LABEL(description_), true);
    gtk_label_set_wrap_mode(GTK_LABEL(description_), PANGO_WRAP_WORD_CHAR);
    add(panel, description_);

    auto* first = box(GTK_ORIENTATION_HORIZONTAL, 8);
    entry_title_ = label(tr("New entry"), "section-title");
    add(first, entry_title_);
    add(first, spacer());
    auto* date_label = label(tr("Date"));
    add(first, date_label);
    date_ = entry("YYYY-MM-DD");
    gtk_editable_set_width_chars(GTK_EDITABLE(date_), 11);
    gtk_entry_set_max_length(GTK_ENTRY(date_), 10);
    gtk_label_set_mnemonic_widget(GTK_LABEL(date_label), date_);
    add(first, date_);
    calendar_button_ = gtk_menu_button_new();
    gtk_menu_button_set_label(GTK_MENU_BUTTON(calendar_button_), tr("Calendar"));
    auto* popover = gtk_popover_new();
    calendar_ = gtk_calendar_new();
    gtk_popover_set_child(GTK_POPOVER(popover), calendar_);
    gtk_menu_button_set_popover(GTK_MENU_BUTTON(calendar_button_), popover);
    g_signal_connect(popover, "notify::visible", G_CALLBACK(+[](GtkWidget* widget, GParamSpec*, gpointer data) {
        auto* self = static_cast<App*>(data);
        if (!gtk_widget_get_visible(widget)) return;
        const auto text = value(self->date_);
        if (!valid_date(text)) return;
        auto* day = g_date_time_new_local(std::stoi(text.substr(0, 4)), std::stoi(text.substr(5, 2)),
                                         std::stoi(text.substr(8, 2)), 12, 0, 0);
        if (!day) return;
        g_signal_handlers_block_matched(self->calendar_, G_SIGNAL_MATCH_DATA, 0, 0, nullptr, nullptr, self);
        gtk_calendar_select_day(GTK_CALENDAR(self->calendar_), day);
        g_signal_handlers_unblock_matched(self->calendar_, G_SIGNAL_MATCH_DATA, 0, 0, nullptr, nullptr, self);
        g_date_time_unref(day);
    }), this);
    g_signal_connect(calendar_, "day-selected", G_CALLBACK(+[](GtkCalendar* calendar, gpointer data) {
        auto* self = static_cast<App*>(data);
        auto* day = gtk_calendar_get_date(calendar);
        auto* date = g_date_time_format(day, "%Y-%m-%d");
        set_value(self->date_, date);
        g_free(date);
        g_date_time_unref(day);
        gtk_menu_button_popdown(GTK_MENU_BUTTON(self->calendar_button_));
    }), this);
    add(first, calendar_button_);
    add(panel, first);

    auto* grid = gtk_grid_new();
    gtk_grid_set_column_spacing(GTK_GRID(grid), 7);
    gtk_grid_set_row_spacing(GTK_GRID(grid), 5);
    const auto preset_row = [grid](int row, const char* title, const auto& presets, int max) {
        auto* title_widget = label(title);
        gtk_grid_attach(GTK_GRID(grid), title_widget, 0, row, 1, 1);
        auto* spin = gtk_spin_button_new_with_range(1, max, 1);
        gtk_spin_button_set_numeric(GTK_SPIN_BUTTON(spin), true);
        gtk_spin_button_set_update_policy(GTK_SPIN_BUTTON(spin), GTK_UPDATE_IF_VALID);
        gtk_editable_set_width_chars(GTK_EDITABLE(spin), 4);
        gtk_label_set_mnemonic_widget(GTK_LABEL(title_widget), spin);
        for (size_t i = 0; i < presets.size(); ++i) {
            auto* button = gtk_button_new_with_label(presets[i].first);
            g_object_set_data(G_OBJECT(button), "preset", GINT_TO_POINTER(presets[i].second));
            g_signal_connect(button, "clicked", G_CALLBACK(+[](GtkButton* clicked, gpointer target) {
                gtk_spin_button_set_value(GTK_SPIN_BUTTON(target),
                                          GPOINTER_TO_INT(g_object_get_data(G_OBJECT(clicked), "preset")));
            }), spin);
            gtk_grid_attach(GTK_GRID(grid), button, static_cast<int>(i + 1), row, 1, 1);
        }
        gtk_grid_attach(GTK_GRID(grid), spin, 7, row, 1, 1);
        return spin;
    };
    using Preset = std::pair<const char*, int>;
    minutes_ = preset_row(0, tr("Minutes"), std::array{Preset{tr("5 min"),5}, Preset{"10",10}, Preset{"30",30},
                                                  Preset{tr("1 h"),60}, Preset{tr("2 h"),120}, Preset{tr("3 h"),180}}, G_MAXINT);
    quality_ = preset_row(1, tr("Quality %"), std::array{Preset{"10%",10}, Preset{"30%",30}, Preset{"50%",50},
                                                   Preset{"70%",70}, Preset{"90%",90}, Preset{"100%",100}}, 100);
    add(panel, grid);

    auto* last = box(GTK_ORIENTATION_HORIZONTAL, 7);
    note_ = entry(tr("Notes (optional)"));
    gtk_widget_set_hexpand(note_, true);
    gtk_editable_set_width_chars(GTK_EDITABLE(note_), 10);
    add(last, note_);
    entry_cancel_ = action_button(tr("Cancel edit"), "win.cancel-entry");
    add(last, entry_cancel_);
    entry_save_ = action_button(tr("Add entry"), "win.add-entry");
    gtk_widget_add_css_class(entry_save_, "accent");
    add(last, entry_save_);
    g_signal_connect_swapped(note_, "activate", G_CALLBACK(gtk_widget_activate), entry_save_);
    add(panel, last);
    entry_error_ = label("", "error-text");
    gtk_label_set_wrap(GTK_LABEL(entry_error_), true);
    add(panel, entry_error_);
    return panel;
}

GtkWidget* App::build_history() {
    auto* panel = box(GTK_ORIENTATION_VERTICAL, 7);
    gtk_widget_add_css_class(panel, "panel");
    auto* heading = box(GTK_ORIENTATION_HORIZONTAL, 9);
    add(heading, label(tr("Progress log"), "log-heading"));
    entry_count_ = label("", "muted");
    add(heading, entry_count_);
    add(heading, spacer());
    add(heading, action_button(tr("Edit"), "win.edit-entry"));
    add(heading, action_button(tr("Delete"), "win.delete-entry"));
    add(panel, heading);
    auto* table = box(GTK_ORIENTATION_VERTICAL);
    auto* columns = box(GTK_ORIENTATION_HORIZONTAL, 12);
    gtk_widget_add_css_class(columns, "history-head");
    for (const auto& field : {std::pair{tr("Date"), 105}, {tr("Minutes"), 70}, {tr("Quality"), 66}, {tr("Notes"), 0}}) {
        auto* name = label(field.first, "section-title");
        gtk_widget_set_size_request(name, field.second, -1);
        add(columns, name);
    }
    add(table, columns);
    history_ = gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(history_), GTK_SELECTION_SINGLE);
    g_signal_connect(history_, "row-selected", G_CALLBACK((+[](GtkListBox*, GtkListBoxRow* row, gpointer data) {
        auto* self = static_cast<App*>(data);
        for (const char* action : {"edit-entry", "delete-entry"}) {
            auto* command = g_action_map_lookup_action(G_ACTION_MAP(self->window_), action);
            g_simple_action_set_enabled(G_SIMPLE_ACTION(command), row != nullptr);
        }
    })), this);
    g_signal_connect(history_, "row-activated", G_CALLBACK(+[](GtkListBox*, GtkListBoxRow* row, gpointer data) {
        static_cast<App*>(data)->edit_entry(GPOINTER_TO_INT(g_object_get_data(G_OBJECT(row), "index")));
    }), this);
    add(table, scrolled(history_, true));
    entry_empty_ = label(tr("No entries yet. Add your first session above."), "muted");
    gtk_widget_set_margin_top(entry_empty_, 6);
    gtk_widget_set_margin_bottom(entry_empty_, 6);
    gtk_widget_set_margin_start(entry_empty_, 9);
    add(table, entry_empty_);
    add(panel, table);
    gtk_widget_set_vexpand(table, true);
    return panel;
}

GtkWidget* App::build_experience() {
    auto* panel = box(GTK_ORIENTATION_VERTICAL, 5);
    gtk_widget_add_css_class(panel, "panel");
    auto* top = box(GTK_ORIENTATION_HORIZONTAL, 12);
    add(panel, top);
    auto* experience = box(GTK_ORIENTATION_VERTICAL, 5);
    gtk_widget_set_hexpand(experience, true);
    gtk_widget_set_valign(experience, GTK_ALIGN_CENTER);
    add(top, experience);
    auto* heading = box(GTK_ORIENTATION_HORIZONTAL, 7);
    level_ = label("", "section-title");
    days_ = label("", "muted");
    add(heading, level_);
    add(heading, spacer());
    add(heading, days_);
    add(experience, heading);
    bar_ = gtk_progress_bar_new();
    gtk_widget_add_css_class(bar_, "experience");
    gtk_accessible_update_property(GTK_ACCESSIBLE(bar_), GTK_ACCESSIBLE_PROPERTY_LABEL, tr("Skill experience"), -1);
    add(experience, bar_);
    next_ = label("", "muted");
    gtk_label_set_wrap(GTK_LABEL(next_), true);
    add(experience, next_);

    evolution_button_ = action_button("", "win.evolution");
    gtk_widget_add_css_class(evolution_button_, "evolution-card");
    gtk_widget_set_valign(evolution_button_, GTK_ALIGN_CENTER);
    auto* portrait = box(GTK_ORIENTATION_HORIZONTAL, 8);
    evolution_image_ = gtk_image_new();
    gtk_widget_set_size_request(evolution_image_, 62, 62);
    gtk_widget_add_css_class(evolution_image_, "evolution-backing");
    add(portrait, evolution_image_);
    evolution_title_ = label("", "evolution-title");
    gtk_label_set_wrap(GTK_LABEL(evolution_title_), true);
    gtk_label_set_max_width_chars(GTK_LABEL(evolution_title_), 12);
    add(portrait, evolution_title_);
    gtk_button_set_child(GTK_BUTTON(evolution_button_), portrait);
    add(top, evolution_button_);

    auto* wallet = action_button("", "win.wallet");
    gtk_widget_add_css_class(wallet, "wallet-button");
    gtk_widget_set_halign(wallet, GTK_ALIGN_END);
    gtk_widget_set_tooltip_text(wallet, tr("Open wallet"));
    auto* wallet_content = box(GTK_ORIENTATION_HORIZONTAL, 6);
    auto* chest = gtk_picture_new_for_resource("/io/github/progressme/ProgressMe/wallet.png");
    gtk_picture_set_content_fit(GTK_PICTURE(chest), GTK_CONTENT_FIT_CONTAIN);
    gtk_widget_set_size_request(chest, 23, 23);
    add(wallet_content, chest);
    wallet_balance_ = label(crowns(0).c_str(), "section-title");
    add(wallet_content, wallet_balance_);
    gtk_button_set_child(GTK_BUTTON(wallet), wallet_content);
    add(panel, wallet);
    return panel;
}

void App::register_actions() {
    for (const auto* name : {"new-file", "open", "save", "save-as", "quit", "new-project", "edit-project",
         "delete-project", "add-entry", "edit-entry", "delete-entry", "cancel-entry", "appearance", "cloud",
         "statistics", "evolution", "wallet", "quests", "language", "about"}) {
        auto* command = g_simple_action_new(name, nullptr);
        g_signal_connect(command, "activate", G_CALLBACK(+[](GSimpleAction* action, GVariant*, gpointer data) {
            static_cast<App*>(data)->action(g_action_get_name(G_ACTION(action)));
        }), this);
        g_action_map_add_action(G_ACTION_MAP(window_), G_ACTION(command));
        g_object_unref(command);
    }
    for (const auto& [name, shortcut] : {std::pair{"win.new-project", "<Primary>n"},
         {"win.open", "<Primary>o"}, {"win.save", "<Primary>s"},
         {"win.save-as", "<Primary><Shift>s"}, {"win.statistics", "<Primary><Shift>t"}, {"win.quit", "<Primary>q"}}) {
        const char* shortcuts[] = {shortcut, nullptr};
        gtk_application_set_accels_for_action(application_, name, shortcuts);
    }
}

void App::action(const std::string& name) {
    try {
        if (name == "quit") gtk_window_close(window_);
        else if (name == "open" || name == "new-file" || name == "save-as") chooser(name);
        else if (name == "save") {
            if (path_.empty()) chooser("save-as");
            else {
                write_database(database_);
                save_settings_now(true);
            }
        } else if (name == "new-project") {
            if (cloud_waiting_for_file_ && path_ == cloud_.path) {
                show_cloud();
                return;
            }
            if (path_.empty()) chooser("new-file");
            else show_editor(-1);
        } else if (name == "edit-project" && project()) show_editor(selected_);
        else if (name == "delete-project" && project()) remove_project();
        else if (name == "add-entry" && project()) save_entry();
        else if (name == "cancel-entry") reset_form();
        else if (name == "edit-entry") {
            if (auto* row = gtk_list_box_get_selected_row(GTK_LIST_BOX(history_)))
                edit_entry(GPOINTER_TO_INT(g_object_get_data(G_OBJECT(row), "index")));
        } else if (name == "delete-entry") remove_entry();
        else if (name == "appearance") show_appearance();
        else if (name == "cloud") show_cloud();
        else if (name == "statistics") show_statistics(window_, database_);
        else if (name == "wallet" || name == "quests") {
            if (path_.empty() || (cloud_waiting_for_file_ && path_ == cloud_.path))
                throw std::runtime_error(tr("Open a local journal before using rewards."));
            const auto save = [this] {
                write_database(database_);
                refresh_wallet();
            };
            if (name == "wallet") show_wallet(window_, database_, save);
            else show_quests(window_, database_, save);
        }
        else if (name == "evolution" && project()) show_evolution();
        else if (name == "language") show_language();
        else if (name == "about")
            gtk_show_about_dialog(window_, "program-name", "Progress Me", "version", "1.4.0",
                "logo-icon-name", app_id, "comments", tr("A desktop log for projects, practice, and learning."), nullptr);
    } catch (const std::exception& error) {
        message(window_, GTK_MESSAGE_ERROR, tr("Could not complete the action"), error.what());
    }
}

void App::chooser(const std::string& action) {
    const bool opening = action == "open";
    const bool empty = action == "new-file";
    auto* native = gtk_file_chooser_native_new(opening ? tr("Open progress database") : (empty ? tr("New progress database") : tr("Save database as")),
        window_, opening ? GTK_FILE_CHOOSER_ACTION_OPEN : GTK_FILE_CHOOSER_ACTION_SAVE,
        opening ? tr("Open") : (empty ? tr("Create") : tr("Save")), tr("Cancel"));
    file_dialog_ = GTK_NATIVE_DIALOG(native);
    auto* chooser = GTK_FILE_CHOOSER(native);
    auto* filter = gtk_file_filter_new();
    gtk_file_filter_set_name(filter, tr("Progress Me databases (*.pme)"));
    gtk_file_filter_add_pattern(filter, "*.[pP][mM][eE]");
    gtk_file_chooser_add_filter(chooser, filter);
    if (!opening) gtk_file_chooser_set_current_name(chooser, empty ? "New Progress.pme" : "Progress Me.pme");
    if (!path_.empty()) {
        auto* current = g_file_new_for_path(path_.c_str());
        auto* parent = g_file_get_parent(current);
        if (parent) {
            gtk_file_chooser_set_current_folder(chooser, parent, nullptr);
            g_object_unref(parent);
        }
        g_object_unref(current);
    }
    g_object_set_data_full(G_OBJECT(native), "operation", g_strdup(action.c_str()), g_free);
    gtk_native_dialog_set_modal(GTK_NATIVE_DIALOG(native), true);
    g_signal_connect(native, "response", G_CALLBACK((+[](GtkNativeDialog* dialog, int response, gpointer data) {
        auto* self = static_cast<App*>(data);
        self->file_dialog_ = nullptr;
        if (response == GTK_RESPONSE_ACCEPT) {
            const auto operation = std::string(static_cast<const char*>(g_object_get_data(G_OBJECT(dialog), "operation")));
            auto* file = gtk_file_chooser_get_file(GTK_FILE_CHOOSER(dialog));
            std::unique_ptr<char, decltype(&g_free)> path(file ? g_file_get_path(file) : nullptr, g_free);
            g_clear_object(&file);
            try {
                if (!path) throw std::runtime_error(tr("Choose a local .pme file."));
                if (operation == "open") self->open_file(path.get());
                else self->save_as(path.get(), operation == "new-file");
            } catch (const std::exception& error) {
                message(self->window_, GTK_MESSAGE_ERROR, tr("Database operation failed"), error.what());
            }
        }
        g_object_unref(dialog);
    })), this);
    gtk_native_dialog_show(GTK_NATIVE_DIALOG(native));
}

void App::open_file(const std::string& path, bool create_default) {
    if (path == path_ && !(cloud_waiting_for_file_ && path == cloud_.path)) return;
    if (create_default && !g_file_test(path.c_str(), G_FILE_TEST_EXISTS)) save_database(path, {});
    auto database = read_database(path);
    if (cloud_waiting_for_file_ && path == cloud_.path) cloud_waiting_for_file_ = false;
    Settings settings;
    std::string settings_error;
    try {
        settings = read_settings(settings_path(path));
    } catch (const std::exception& error) {
        settings_error = error.what();
    }
    switch_to(path, std::move(database), settings);
    if (!settings_error.empty()) status(tr("Could not read layout settings — ") + settings_error);
}

void App::switch_to(std::string path, Database database, Settings settings) {
    if (save_timer_) g_source_remove(std::exchange(save_timer_, 0u));
    if (!path_.empty()) save_settings_now(true);
    path_ = std::move(path);
    database_ = std::move(database);
    settings_ = settings;
    restoring_ = true;
    refresh_projects(settings_.selected);
    apply_theme(css_, settings_.theme);
    apply_layout();
    status(path_.empty() ? tr("Open or create a .pme database.") : path_);
    if (path_.empty()) return;
    try {
        remember_database(path_);
    } catch (const std::exception& error) {
        status(tr("Could not remember the last database — ") + std::string(error.what()));
    }
}

void App::save_as(std::string path, bool empty) {
    const bool has_extension = path.size() >= 4 &&
        g_ascii_strcasecmp(path.c_str() + path.size() - 4, ".pme") == 0;
    if (!has_extension) {
        path += ".pme";
        if (g_file_test(path.c_str(), G_FILE_TEST_EXISTS))
            throw std::runtime_error(tr("This .pme file already exists. Select it by its full name to confirm replacement."));
    }
    if (empty && g_file_test(path.c_str(), G_FILE_TEST_EXISTS))
        throw std::runtime_error(tr("Choose a new filename or use File → Open."));
    if (path == path_) {
        write_database(database_);
        save_settings_now(true);
        return;
    }
    if (cloud_.connected && cloud_waiting_for_file_ && path == cloud_.path)
        throw std::runtime_error(tr("Restore the linked cloud journal or disconnect it before saving to this path."));
    Database copy = empty ? Database{} : database_;
    Settings layout = settings_;
    if (empty) layout.selected = 0;
    save_database(path, copy);
    switch_to(std::move(path), std::move(copy), layout);
    save_settings_now(true);
}

void App::write_database(const Database& database) {
    if (cloud_waiting_for_file_ && path_ == cloud_.path)
        throw std::runtime_error(tr("The linked Google Drive journal is still awaiting a local copy."));
    save_database(path_, database);
    status(tr("Saved • ") + path_);
    if (cloud_.connected && cloud_.path == path_) queue_cloud(2);
}

bool App::save_settings_now(bool show_error) {
    if (path_.empty()) return true;
    try {
        save_settings(settings_path(path_), settings_);
        return true;
    } catch (const std::exception& error) {
        if (show_error) status(tr("Could not save layout settings — ") + std::string(error.what()));
        return false;
    }
}

void App::queue_settings() {
    if (restoring_ || closing_ || path_.empty()) return;
    if (save_timer_) g_source_remove(save_timer_);
    save_timer_ = g_timeout_add(275, +[](gpointer data) -> gboolean {
        auto* self = static_cast<App*>(data);
        self->save_timer_ = 0;
        self->save_settings_now(true);
        return G_SOURCE_REMOVE;
    }, this);
}

void App::apply_layout() {
    gtk_window_set_default_size(window_, settings_.width, settings_.height);
    if (settings_.maximized) gtk_window_maximize(window_);
    else gtk_window_unmaximize(window_);
    gtk_paned_set_position(GTK_PANED(horizontal_), settings_.sidebar);
    gtk_paned_set_position(GTK_PANED(outer_vertical_), settings_.form);
    gtk_paned_set_position(GTK_PANED(inner_vertical_), settings_.history);
    if (restore_timer_) g_source_remove(restore_timer_);
    restore_timer_ = g_timeout_add(180, +[](gpointer data) -> gboolean {
        auto* self = static_cast<App*>(data);
        if (!gtk_widget_get_mapped(GTK_WIDGET(self->window_))) return G_SOURCE_CONTINUE;
        self->restoring_ = false;
        self->restore_timer_ = 0;
        return G_SOURCE_REMOVE;
    }, this);
}

Project* App::project() {
    return selected_ >= 0 && static_cast<size_t>(selected_) < database_.projects.size() ? &database_.projects[selected_] : nullptr;
}

void App::refresh_projects(int selected) {
    const auto was_restoring = std::exchange(restoring_, true);
    clear_list(project_list_);
    for (const auto& project : database_.projects) {
        auto* row = box(GTK_ORIENTATION_HORIZONTAL, 8);
        gtk_widget_add_css_class(row, "project-row");
        add(row, tile(project));
        auto* name = label(project.title.c_str());
        gtk_label_set_ellipsize(GTK_LABEL(name), PANGO_ELLIPSIZE_END);
        gtk_widget_set_tooltip_text(name, project.title.c_str());
        add(row, name);
        gtk_list_box_append(GTK_LIST_BOX(project_list_), row);
    }
    const auto count = database_.projects.size();
    set_label(project_count_, count_label(count, "project", "projects", "проект", "проекта", "проектов"));
    selected = count == 0 ? -1 : std::clamp(selected, 0, static_cast<int>(count) - 1);
    if (selected >= 0) gtk_list_box_select_row(GTK_LIST_BOX(project_list_),
        gtk_list_box_get_row_at_index(GTK_LIST_BOX(project_list_), selected));
    restoring_ = was_restoring;
    select_project(selected);
}

void App::select_project(int index) {
    selected_ = index;
    settings_.selected = std::max(0, index);
    auto* item = project();
    for (const char* name : {"edit-project", "delete-project", "add-entry"})
        g_simple_action_set_enabled(G_SIMPLE_ACTION(g_action_map_lookup_action(G_ACTION_MAP(window_), name)), item != nullptr);
    gtk_stack_set_visible_child_name(GTK_STACK(content_), item ? "project" : "empty");
    if (auto* icon = gtk_widget_get_first_child(identity_)) gtk_box_remove(GTK_BOX(identity_), icon);
    if (item) {
        add(identity_, tile(*item));
        set_label(project_title_, item->title);
        set_label(description_, item->description);
        gtk_widget_set_visible(description_, !item->description.empty());
    }
    reset_form();
    refresh_history();
    queue_settings();
}

void App::refresh_wallet() {
    set_label(wallet_balance_, crowns(calculate_wallet(database_).balance()));
}

void App::refresh_history() {
    refresh_wallet();
    clear_list(history_);
    for (const char* name : {"edit-entry", "delete-entry"})
        g_simple_action_set_enabled(G_SIMPLE_ACTION(g_action_map_lookup_action(G_ACTION_MAP(window_), name)), false);
    auto* item = project();
    if (!item) return;
    std::vector<int> order;
    for (int i = static_cast<int>(item->entries.size()) - 1; i >= 0; --i) order.push_back(i);
    std::stable_sort(order.begin(), order.end(), [item](int lhs, int rhs) {
        return item->entries[lhs].date > item->entries[rhs].date;
    });
    for (int index : order) {
        const auto& entry = item->entries[index];
        auto* row = gtk_list_box_row_new();
        auto* line = box(GTK_ORIENTATION_HORIZONTAL, 12);
        gtk_widget_add_css_class(line, "history-row");
        const auto field = [line](const std::string& text, int width) {
            auto* cell = label(text.c_str());
            gtk_widget_set_size_request(cell, width, -1);
            add(line, cell);
        };
        field(entry.date, 105);
        field(std::to_string(entry.minutes), 70);
        field(std::to_string(entry.quality) + "%", 66);
        auto* notes = label(entry.note.c_str());
        gtk_widget_set_hexpand(notes, true);
        gtk_label_set_ellipsize(GTK_LABEL(notes), PANGO_ELLIPSIZE_END);
        if (!entry.note.empty()) gtk_widget_set_tooltip_text(notes, entry.note.c_str());
        add(line, notes);
        gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), line);
        g_object_set_data(G_OBJECT(row), "index", GINT_TO_POINTER(index));
        gtk_list_box_append(GTK_LIST_BOX(history_), row);
    }
    set_label(entry_count_, count_label(order.size(), "entry", "entries", "запись", "записи", "записей"));
    gtk_widget_set_visible(entry_empty_, order.empty());
    const auto progress = calculate_progress(item->entries);
    set_label(level_, tr("Skill level ") + std::to_string(progress.level));
    set_label(days_, count_label(progress.days, "active day", "active days", "активный день", "активных дня", "активных дней"));
    gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(bar_), progress.fraction);
    const auto pct = std::to_string(static_cast<int>(std::floor(progress.fraction * 100 + 1e-8)));
    const auto next_level = std::to_string(progress.level + 1);
    const auto remaining = count_label(progress.next - progress.days, "day", "days", "день", "дня", "дней");
    set_label(next_, language() == Language::Russian
        ? pct + "% до уровня " + next_level + "  •  Осталось " + remaining
        : pct + "% to level " + next_level + "  •  " + remaining + " remaining");
    const auto& evolution = evolution_for(progress.level);
    if (shown_evolution_ != &evolution) {
        shown_evolution_ = &evolution;
        if (auto* full = load_evolution(evolution)) {
            auto* pixels = gdk_pixbuf_get_from_texture(full);
            auto* portrait = gdk_pixbuf_scale_simple(pixels, 62, 62, GDK_INTERP_BILINEAR);
            auto* texture = gdk_texture_new_for_pixbuf(portrait);
            gtk_image_set_from_paintable(GTK_IMAGE(evolution_image_), GDK_PAINTABLE(texture));
            g_object_unref(texture);
            g_object_unref(portrait);
            g_object_unref(pixels);
            g_object_unref(full);
        } else {
            gtk_image_set_from_icon_name(GTK_IMAGE(evolution_image_), "image-missing-symbolic");
        }
        set_label(evolution_title_, tr(evolution.title));
        gtk_widget_set_tooltip_text(evolution_button_, tr(evolution.lore));
    }
}

void App::reset_form() {
    editing_ = -1;
    set_label(entry_title_, tr("New entry"));
    set_label(entry_error_, "");
    form_default_date_ = today();
    set_value(date_, form_default_date_);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(minutes_), 30);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(quality_), 100);
    set_value(note_, "");
    gtk_button_set_label(GTK_BUTTON(entry_save_), tr("Add entry"));
    gtk_widget_set_visible(entry_cancel_, false);
}

void App::edit_entry(int index) {
    auto* item = project();
    if (!item || index < 0 || static_cast<size_t>(index) >= item->entries.size()) return;
    const auto& record = item->entries[index];
    editing_ = index;
    set_label(entry_title_, tr("Edit entry"));
    set_label(entry_error_, "");
    set_value(date_, record.date);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(minutes_), record.minutes);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(quality_), record.quality);
    set_value(note_, record.note);
    gtk_button_set_label(GTK_BUTTON(entry_save_), tr("Save entry"));
    gtk_widget_set_visible(entry_cancel_, true);
    gtk_widget_grab_focus(date_);
}

void App::save_entry() {
    const auto date = value(date_);
    if (!valid_date(date)) {
        set_label(entry_error_, tr("Enter a valid date in YYYY-MM-DD format."));
        gtk_widget_grab_focus(date_);
        return;
    }
    const auto parse = [](GtkWidget* input) {
        auto text = value(input);
        int number = 0;
        const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), number);
        return error == std::errc{} && end == text.data() + text.size() ? number : 0;
    };
    const int minutes = parse(minutes_);
    const int quality = parse(quality_);
    if (minutes < 1 || quality < 1 || quality > 100) {
        set_label(entry_error_, tr("Use whole minutes above zero and a quality score between 1 and 100."));
        return;
    }
    auto& entries = project()->entries;
    Entry record{date, minutes, quality, value(note_)};
    if (editing_ < 0) {
        entries.push_back(std::move(record));
        try {
            write_database(database_);
        } catch (...) {
            entries.pop_back();
            throw;
        }
    } else {
        std::swap(entries[editing_], record);
        try {
            write_database(database_);
        } catch (...) {
            std::swap(entries[editing_], record);
            throw;
        }
    }
    reset_form();
    refresh_history();
}

void App::remove_entry() {
    auto* item = project();
    auto* row = gtk_list_box_get_selected_row(GTK_LIST_BOX(history_));
    if (!item || !row) return;
    const int index = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(row), "index"));
    auto* dialog = gtk_message_dialog_new(window_, GTK_DIALOG_MODAL, GTK_MESSAGE_QUESTION, GTK_BUTTONS_NONE,
        tr("Delete the entry dated %s?"), item->entries[index].date.c_str());
    gtk_dialog_add_buttons(GTK_DIALOG(dialog), tr("_Cancel"), GTK_RESPONSE_CANCEL, tr("_Delete"), GTK_RESPONSE_ACCEPT, nullptr);
    gtk_dialog_set_default_response(GTK_DIALOG(dialog), GTK_RESPONSE_CANCEL);
    g_object_set_data(G_OBJECT(dialog), "index", GINT_TO_POINTER(index));
    g_signal_connect(dialog, "response", G_CALLBACK(+[](GtkDialog* dialog, int response, gpointer data) {
        auto* self = static_cast<App*>(data);
        if (response == GTK_RESPONSE_ACCEPT) {
            auto& entries = self->project()->entries;
            auto position = entries.begin() + GPOINTER_TO_INT(g_object_get_data(G_OBJECT(dialog), "index"));
            const auto offset = position - entries.begin();
            auto removed = std::move(*position);
            entries.erase(position);
            try {
                self->write_database(self->database_);
                self->reset_form();
                self->refresh_history();
            } catch (const std::exception& error) {
                entries.insert(entries.begin() + offset, std::move(removed));
                message(self->window_, GTK_MESSAGE_ERROR, tr("Could not delete the entry"), error.what());
            }
        }
        gtk_window_destroy(GTK_WINDOW(dialog));
    }), this);
    gtk_window_present(GTK_WINDOW(dialog));
}

void App::show_editor(int index) {
    const char* heading = index < 0 ? tr("New progress project") : tr("Edit progress project");
    auto* dialog = gtk_dialog_new_with_buttons(heading, window_, GTK_DIALOG_MODAL,
        tr("_Cancel"), GTK_RESPONSE_CANCEL, index < 0 ? tr("_Create") : tr("_Save"), GTK_RESPONSE_ACCEPT, nullptr);
    gtk_window_set_default_size(GTK_WINDOW(dialog), 510, 365);
    gtk_dialog_set_default_response(GTK_DIALOG(dialog), GTK_RESPONSE_ACCEPT);
    auto* panel = box(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_add_css_class(panel, "panel");
    add(gtk_dialog_get_content_area(GTK_DIALOG(dialog)), panel);

    const Project initial = index < 0 ? Project{} : database_.projects[index];
    auto* title = entry(tr("Project name"));
    gtk_entry_set_max_length(GTK_ENTRY(title), 160);
    gtk_entry_set_activates_default(GTK_ENTRY(title), true);
    set_value(title, initial.title);
    auto* title_label = label(tr("Name"), "section-title");
    gtk_label_set_mnemonic_widget(GTK_LABEL(title_label), title);
    add(panel, title_label);
    add(panel, title);
    auto* description = gtk_text_view_new();
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(description), GTK_WRAP_WORD_CHAR);
    gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(description)), initial.description.c_str(), -1);
    auto* description_label = label(tr("Short description"), "section-title");
    gtk_label_set_mnemonic_widget(GTK_LABEL(description_label), description);
    add(panel, description_label);
    auto* description_scroll = scrolled(description, true);
    gtk_widget_set_size_request(description_scroll, -1, 68);
    add(panel, description_scroll);

    auto* options = box(GTK_ORIENTATION_HORIZONTAL, 8);
    GdkRGBA color{};
    if (!gdk_rgba_parse(&color, initial.color.c_str())) gdk_rgba_parse(&color, "#82aaff");
    auto* color_button = gtk_color_button_new_with_rgba(&color);
    gtk_color_chooser_set_use_alpha(GTK_COLOR_CHOOSER(color_button), false);
    gtk_color_button_set_title(GTK_COLOR_BUTTON(color_button), tr("Project color"));
    add(options, label(tr("Color"), "section-title"));
    add(options, color_button);
    add(options, spacer());
    add(options, label(tr("Icon"), "section-title"));
    auto* preview = box(GTK_ORIENTATION_HORIZONTAL);
    add(preview, small_icon(icons[std::clamp(initial.icon, 0, static_cast<int>(icons.size()) - 1)].asset));
    add(options, preview);
    add(panel, options);
    auto* error = label("", "error-text");
    gtk_label_set_wrap(GTK_LABEL(error), true);
    auto* editor = new Editor{this, index, title, description, color_button, preview, error,
                              std::clamp(initial.icon, 0, static_cast<int>(icons.size()) - 1)};
    g_object_set_data_full(G_OBJECT(dialog), "editor", editor, +[](gpointer data) { delete static_cast<Editor*>(data); });

    auto* picker = gtk_flow_box_new();
    gtk_flow_box_set_selection_mode(GTK_FLOW_BOX(picker), GTK_SELECTION_SINGLE);
    gtk_flow_box_set_activate_on_single_click(GTK_FLOW_BOX(picker), true);
    gtk_flow_box_set_min_children_per_line(GTK_FLOW_BOX(picker), 9);
    gtk_flow_box_set_max_children_per_line(GTK_FLOW_BOX(picker), 12);
    for (const auto& icon : icons) {
        auto* glyph = small_icon(icon.asset, icon.name);
        gtk_widget_add_css_class(glyph, "icon-tile");
        gtk_flow_box_append(GTK_FLOW_BOX(picker), glyph);
    }
    gtk_flow_box_select_child(GTK_FLOW_BOX(picker), gtk_flow_box_get_child_at_index(GTK_FLOW_BOX(picker), editor->icon));
    g_signal_connect(picker, "child-activated", G_CALLBACK(+[](GtkFlowBox*, GtkFlowBoxChild* child, gpointer data) {
        auto* editor = static_cast<Editor*>(data);
        editor->icon = gtk_flow_box_child_get_index(child);
        gtk_box_remove(GTK_BOX(editor->icon_preview), gtk_widget_get_first_child(editor->icon_preview));
        add(editor->icon_preview, small_icon(icons[editor->icon].asset));
    }), editor);
    add(panel, picker);
    add(panel, error);
    g_signal_connect(dialog, "response", G_CALLBACK((+[](GtkDialog* dialog, int response, gpointer data) {
        auto* editor = static_cast<Editor*>(data);
        if (response == GTK_RESPONSE_ACCEPT) {
            auto title = value(editor->title);
            g_strstrip(title.data());
            title.resize(std::char_traits<char>::length(title.c_str()));
            if (title.empty()) {
                set_label(editor->error, tr("Enter a name for this project."));
                gtk_widget_grab_focus(editor->title);
                return;
            }
            auto* buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(editor->description));
            GtkTextIter start, end;
            gtk_text_buffer_get_bounds(buffer, &start, &end);
            std::unique_ptr<char, decltype(&g_free)> description(gtk_text_buffer_get_text(buffer, &start, &end, false), g_free);
            GdkRGBA color{};
            gtk_color_chooser_get_rgba(GTK_COLOR_CHOOSER(editor->color), &color);
            char hex[8];
            g_snprintf(hex, sizeof(hex), "#%02x%02x%02x", static_cast<unsigned>(std::lround(color.red * 255)),
                       static_cast<unsigned>(std::lround(color.green * 255)), static_cast<unsigned>(std::lround(color.blue * 255)));
            auto* self = editor->app;
            auto& db = self->database_.projects;
            const bool creating = editor->index < 0;
            const int index = creating ? static_cast<int>(db.size()) : editor->index;
            Project metadata{std::move(title), description.get(), hex, editor->icon, {},
                             creating ? new_project_id() : db[index].id};
            if (creating) db.push_back(std::move(metadata));
            else {
                std::swap(metadata.entries, db[index].entries);
                std::swap(metadata, db[index]);
            }
            try {
                self->write_database(self->database_);
            } catch (const std::exception& error) {
                if (creating) db.pop_back();
                else {
                    std::swap(metadata, db[index]);
                    std::swap(metadata.entries, db[index].entries);
                }
                set_label(editor->error, error.what());
                return;
            }
            self->refresh_projects(index);
        }
        gtk_window_destroy(GTK_WINDOW(dialog));
    })), editor);
    gtk_widget_grab_focus(title);
    gtk_window_present(GTK_WINDOW(dialog));
}

void App::remove_project() {
    auto* dialog = gtk_message_dialog_new(window_, GTK_DIALOG_MODAL, GTK_MESSAGE_QUESTION, GTK_BUTTONS_NONE,
        tr("Delete “%s”?"), project()->title.c_str());
    gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dialog), "%s", tr("The project and all its entries will be removed from this database."));
    gtk_dialog_add_buttons(GTK_DIALOG(dialog), tr("_Cancel"), GTK_RESPONSE_CANCEL, tr("_Delete"), GTK_RESPONSE_ACCEPT, nullptr);
    gtk_dialog_set_default_response(GTK_DIALOG(dialog), GTK_RESPONSE_CANCEL);
    g_signal_connect(dialog, "response", G_CALLBACK(+[](GtkDialog* dialog, int response, gpointer data) {
        auto* self = static_cast<App*>(data);
        if (response == GTK_RESPONSE_ACCEPT) {
            const int index = self->selected_;
            auto& db = self->database_.projects;
            auto removed = std::move(db[index]);
            db.erase(db.begin() + index);
            try {
                self->write_database(self->database_);
                self->refresh_projects(index);
            } catch (const std::exception& error) {
                db.insert(db.begin() + index, std::move(removed));
                message(self->window_, GTK_MESSAGE_ERROR, tr("Could not delete the project"), error.what());
            }
        }
        gtk_window_destroy(GTK_WINDOW(dialog));
    }), this);
    gtk_window_present(GTK_WINDOW(dialog));
}

void App::show_evolution() {
    const auto& creature = evolution_for(calculate_progress(project()->entries).level);
    auto* dialog = gtk_dialog_new_with_buttons(tr(creature.title), window_,
        static_cast<GtkDialogFlags>(GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT),
        tr("_Close"), GTK_RESPONSE_CLOSE, nullptr);
    gtk_window_set_default_size(GTK_WINDOW(dialog), 390, -1);
    auto* panel = box(GTK_ORIENTATION_VERTICAL, 9);
    gtk_widget_add_css_class(panel, "evolution-gallery");
    if (auto* texture = load_evolution(creature)) {
        auto* image = gtk_picture_new_for_paintable(GDK_PAINTABLE(texture));
        g_object_unref(texture);
        gtk_picture_set_content_fit(GTK_PICTURE(image), GTK_CONTENT_FIT_CONTAIN);
        gtk_widget_set_size_request(image, 300, 300);
        gtk_widget_set_halign(image, GTK_ALIGN_CENTER);
        gtk_widget_add_css_class(image, "evolution-backing");
        gtk_accessible_update_property(GTK_ACCESSIBLE(image), GTK_ACCESSIBLE_PROPERTY_LABEL, tr(creature.title), -1);
        add(panel, image);
    } else {
        add(panel, label(tr("Portrait unavailable"), "evolution-title"));
    }
    auto* lore = label(tr(creature.lore), "evolution-title");
    gtk_label_set_wrap(GTK_LABEL(lore), true);
    gtk_widget_set_halign(lore, GTK_ALIGN_CENTER);
    add(panel, lore);
    add(gtk_dialog_get_content_area(GTK_DIALOG(dialog)), panel);
    g_signal_connect_swapped(dialog, "response", G_CALLBACK(gtk_window_destroy), dialog);
    gtk_window_present(GTK_WINDOW(dialog));
}

void App::show_appearance() {
    auto* dialog = gtk_dialog_new_with_buttons(tr("Appearance"), window_, GTK_DIALOG_MODAL,
        tr("_Close"), GTK_RESPONSE_CLOSE, nullptr);
    gtk_window_set_default_size(GTK_WINDOW(dialog), 340, -1);
    auto* panel = box(GTK_ORIENTATION_VERTICAL, 9);
    gtk_widget_add_css_class(panel, "panel");
    add(gtk_dialog_get_content_area(GTK_DIALOG(dialog)), panel);
    add(panel, label(tr("Theme"), "section-title"));
    auto* list = gtk_string_list_new(nullptr);
    for (const char* name : theme_names) gtk_string_list_append(list, name);
    auto* choices = gtk_drop_down_new(G_LIST_MODEL(list), nullptr);
    gtk_drop_down_set_selected(GTK_DROP_DOWN(choices), settings_.theme);
    g_signal_connect(choices, "notify::selected", G_CALLBACK(+[](GtkDropDown* choices, GParamSpec*, gpointer data) {
        auto* self = static_cast<App*>(data);
        const auto selected = gtk_drop_down_get_selected(choices);
        if (selected >= theme_names.size()) return;
        self->settings_.theme = static_cast<int>(selected);
        apply_theme(self->css_, self->settings_.theme);
        self->save_settings_now(true);
    }), this);
    add(panel, choices);
    g_signal_connect_swapped(dialog, "response", G_CALLBACK(gtk_window_destroy), dialog);
    gtk_window_present(GTK_WINDOW(dialog));
}

void App::show_language() {
    auto* dialog = gtk_dialog_new_with_buttons(tr("Language"), window_, GTK_DIALOG_MODAL,
        tr("_Cancel"), GTK_RESPONSE_CANCEL, tr("_OK"), GTK_RESPONSE_ACCEPT, nullptr);
    gtk_window_set_default_size(GTK_WINDOW(dialog), 300, -1);
    auto* panel = box(GTK_ORIENTATION_VERTICAL, 9);
    gtk_widget_add_css_class(panel, "panel");
    auto* choices = gtk_drop_down_new_from_strings(std::array<const char*, 3>{"English", "Русский", nullptr}.data());
    gtk_drop_down_set_selected(GTK_DROP_DOWN(choices), static_cast<guint>(language()));
    add(panel, choices);
    add(gtk_dialog_get_content_area(GTK_DIALOG(dialog)), panel);
    g_object_set_data(G_OBJECT(dialog), "language-choices", choices);
    g_signal_connect(dialog, "response", G_CALLBACK(+[](GtkDialog* dialog, int response, gpointer data) {
        auto* self = static_cast<App*>(data);
        auto* dropdown = GTK_DROP_DOWN(g_object_get_data(G_OBJECT(dialog), "language-choices"));
        const auto selection = gtk_drop_down_get_selected(dropdown);
        gtk_window_destroy(GTK_WINDOW(dialog));
        if (response == GTK_RESPONSE_ACCEPT && selection <= 1) {
            try {
                self->change_language(static_cast<Language>(selection));
            } catch (const std::exception& error) {
                message(self->window_, GTK_MESSAGE_ERROR, tr("Could not save the language preference"), error.what());
            }
        }
    }), this);
    gtk_window_present(GTK_WINDOW(dialog));
}

void App::change_language(Language selection) {
    if (selection == language()) return;
    save_language(selection);
    set_language(selection);
    const int selected = selected_;
    const int editing = editing_;
    const auto date = value(date_);
    const auto minutes = value(minutes_);
    const auto quality = value(quality_);
    const auto note = value(note_);
    const auto default_date = form_default_date_;
    restoring_ = true;
    if (restore_timer_) g_source_remove(std::exchange(restore_timer_, 0u));
    g_application_hold(G_APPLICATION(application_));
    gtk_style_context_remove_provider_for_display(gtk_widget_get_display(GTK_WIDGET(window_)), GTK_STYLE_PROVIDER(css_));
    gtk_window_destroy(window_);
    shown_evolution_ = nullptr;
    build_window();
    refresh_projects(selected);
    if (selected >= 0) {
        if (editing >= 0) edit_entry(editing);
        set_value(date_, date);
        set_value(minutes_, minutes);
        set_value(quality_, quality);
        set_value(note_, note);
        form_default_date_ = default_date;
    }
    apply_layout();
    status(path_.empty() ? tr("Open or create a .pme database.") : path_);
    if (!cloud_auth_url_.empty()) {
        cloud_status(tr("Google sign-in…"), tr("Finish signing in in your browser."));
    } else if (cloud_job_) {
        cloud_status(tr("Cloud syncing…"), tr("Contacting Google Drive…"));
    } else if (cloud_.connected) {
        cloud_status(tr("Cloud pending"), tr("Checking the linked Google Drive journal."));
        queue_cloud(1);
    } else if (!cloud_.client.id.empty()) {
        cloud_status(tr("Cloud setup"), tr("Credentials imported. Choose Sign in with Google."));
    } else {
        cloud_status(tr("Cloud off"), tr("Connect a Google account to synchronize this journal."));
    }
    gtk_window_present(window_);
    g_application_release(G_APPLICATION(application_));
}

void App::cloud_status(const char* label, std::string detail) {
    cloud_message_ = std::move(detail);
    gtk_button_set_label(GTK_BUTTON(cloud_status_), label);
    gtk_widget_set_tooltip_text(cloud_status_, cloud_message_.c_str());
    if (cloud_details_) set_label(cloud_details_, cloud_message_);
}

void App::open_google_sign_in() {
    if (cloud_auth_url_.empty()) return;
    if (open_system_browser(cloud_auth_url_)) {
        cloud_status(tr("Google sign-in…"), tr("Finish signing in in your browser."));
    } else {
        cloud_status(tr("Google sign-in…"), tr("The browser did not open. Copy the sign-in link and paste it into your browser on this computer."));
        if (!has_modal_dialog()) show_cloud();
    }
}

bool App::has_unsaved_entry() const {
    return selected_ >= 0 && (editing_ >= 0 || !value(note_).empty() ||
        value(minutes_) != "30" || value(quality_) != "100" || value(date_) != form_default_date_);
}

void App::queue_cloud(unsigned seconds) {
    if (!cloud_.connected || closing_) return;
    if (cloud_job_) {
        cloud_resync_ = true;
        return;
    }
    if (cloud_timer_) g_source_remove(cloud_timer_);
    cloud_timer_ = g_timeout_add_seconds(seconds, +[](gpointer data) -> gboolean {
        auto* self = static_cast<App*>(data);
        self->cloud_timer_ = 0;
        self->start_cloud(CloudAction::Sync);
        return G_SOURCE_REMOVE;
    }, this);
}

void App::start_cloud(CloudAction action) {
    if (closing_ || cloud_job_) return;
    const bool signing_in = action == CloudAction::SignIn;
    if (!signing_in && !cloud_.connected) return;
    const auto target = cloud_.connected ? cloud_.path : path_;
    if (signing_in && (target.empty() || cloud_.client.id.empty())) {
        cloud_status(tr("Cloud setup"), tr("Open a local journal and import Google Desktop OAuth credentials first."));
        return;
    }
    if (action == CloudAction::RestoreCloud && path_ == target && has_unsaved_entry()) {
        cloud_status(tr("Cloud conflict"), tr("Save or cancel the entry you are editing before restoring the cloud copy."));
        return;
    }
    if (cloud_timer_) g_source_remove(std::exchange(cloud_timer_, 0u));
    cloud_resync_ = false;
    cloud_job_ = g_cancellable_new();
    cloud_status(signing_in ? tr("Google sign-in…") : tr("Cloud syncing…"),
        signing_in ? tr("Finish signing in in your browser. You can cancel here.") : tr("Contacting Google Drive…"));
    g_application_hold(G_APPLICATION(application_));
    auto* task = g_task_new(nullptr, cloud_job_, +[](GObject*, GAsyncResult* result, gpointer data) {
        auto* self = static_cast<App*>(data);
        self->finish_cloud(G_TASK(result));
        g_application_release(G_APPLICATION(self->application_));
    }, this);
    g_task_set_task_data(task, new CloudJob{this, action, cloud_, target, cloud_heads_}, +[](gpointer data) {
        delete static_cast<CloudJob*>(data);
    });
    g_task_run_in_thread(task, +[](GTask* task, gpointer, gpointer data, GCancellable* cancel) {
        const auto* job = static_cast<CloudJob*>(data);
        try {
            const auto offer_sign_in_url = [task](const std::string& url) {
                struct BrowserRequest {
                    GTask* task;
                    std::string url;
                };
                auto* request = new BrowserRequest{G_TASK(g_object_ref(task)), url};
                g_idle_add_full(G_PRIORITY_DEFAULT, +[](gpointer data) -> gboolean {
                    auto* request = static_cast<BrowserRequest*>(data);
                    auto* job = static_cast<CloudJob*>(g_task_get_task_data(request->task));
                    auto* self = job->app;
                    auto* cancel = g_task_get_cancellable(request->task);
                    if (!self->closing_ && self->cloud_job_ == cancel && !g_cancellable_is_cancelled(cancel)) {
                        self->cloud_auth_url_ = std::move(request->url);
                        if (self->cloud_auth_actions_) gtk_widget_set_visible(self->cloud_auth_actions_, true);
                        self->open_google_sign_in();
                    }
                    return G_SOURCE_REMOVE;
                }, request, +[](gpointer data) {
                    auto* request = static_cast<BrowserRequest*>(data);
                    g_object_unref(request->task);
                    delete request;
                });
            };
            auto result = run_cloud(job->action, job->settings, job->path, job->heads, cancel, offer_sign_in_url);
            g_task_return_pointer(task, new CloudResult(std::move(result)), +[](gpointer data) {
                delete static_cast<CloudResult*>(data);
            });
        } catch (const std::exception& error) {
            g_task_return_new_error(task, G_IO_ERROR, G_IO_ERROR_FAILED, "%s", error.what());
        }
    });
    g_object_unref(task);
}

void App::finish_cloud(GTask* task) {
    const auto* job = static_cast<CloudJob*>(g_task_get_task_data(task));
    GError* error = nullptr;
    std::unique_ptr<CloudResult> result(static_cast<CloudResult*>(g_task_propagate_pointer(task, &error)));
    g_clear_object(&cloud_job_);
    cloud_auth_url_.clear();
    if (cloud_auth_actions_) gtk_widget_set_visible(cloud_auth_actions_, false);
    auto retry = std::exchange(cloud_resync_, false) ? 2u : 60u;
    if (closing_) {
        g_clear_error(&error);
        return;
    }
    if (error) {
        const bool cancelled = g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED);
        cloud_status(cancelled ? tr("Cloud paused") : tr("Cloud error"), cancelled ? tr("Cloud operation cancelled.") : error->message);
        g_clear_error(&error);
        queue_cloud(cancelled ? 60 : 90);
        return;
    }
    try {
        if (result->download) {
            const auto& target = result->settings.path;
            if (path_ == target && (has_unsaved_entry() || has_modal_dialog())) {
                cloud_status(tr("Cloud update ready"), tr("Finish the open editor or dialog to apply the cloud copy. Use Sync Now to retry."));
                queue_cloud(30);
                return;
            }
            if (local_cloud_hash(target) != result->observed_hash) {
                cloud_status(tr("Cloud pending"), tr("The local file changed during synchronization. Checking both copies again."));
                queue_cloud(2);
                return;
            }
            auto downloaded = parse_database(*result->download);
            write_text(target, *result->download);
            cloud_waiting_for_file_ = false;
            if (path_ == target) {
                database_ = std::move(downloaded);
                refresh_projects(selected_);
                status(tr("Opened cloud journal • ") + target);
            }
        } else if (job->action == CloudAction::Sync && !result->observed_hash.empty() &&
                   local_cloud_hash(result->settings.path) != result->observed_hash) {
            retry = 2;
        }
        if (cloud_waiting_for_file_ && !result->observed_hash.empty() && !result->conflict &&
            job->action == CloudAction::Sync && g_file_test(result->settings.path.c_str(), G_FILE_TEST_IS_REGULAR)) {
            if (path_ == result->settings.path) open_file(result->settings.path);
            else cloud_waiting_for_file_ = false;
        }
        if (job->action == CloudAction::SignIn || job->action == CloudAction::SignOut ||
            cloud_.base != result->settings.base || cloud_.base_hash != result->settings.base_hash)
            save_cloud_settings(result->settings);
        cloud_ = std::move(result->settings);
        cloud_conflict_ = result->conflict;
        cloud_heads_ = std::move(result->conflict_heads);
        cloud_copies_ = std::move(result->conflict_files);
        if (job->action == CloudAction::SignOut) {
            cloud_waiting_for_file_ = false;
            cloud_status(tr("Cloud off"), std::move(result->status));
        } else if (job->action == CloudAction::SignIn) {
            cloud_status(tr("Cloud connected"), std::move(result->status));
            retry = 1;
        } else {
            const char* text = cloud_conflict_ ? tr("Cloud conflict") :
                (cloud_waiting_for_file_ ? tr("Cloud waiting") : tr("Cloud synced"));
            cloud_status(text, std::move(result->status));
        }
    } catch (const std::exception& failure) {
        cloud_status(tr("Cloud error"), failure.what());
        retry = 90;
    }
    queue_cloud(retry);
}

void App::show_cloud() {
    enum { Import = 1, SignIn, SignOut, Sync, CancelWork, PublishLocal, RestoreCloud, OpenCopies, OpenSignIn, CopySignIn };
    auto* dialog = gtk_dialog_new_with_buttons(tr("Cloud Sync"), window_, GTK_DIALOG_MODAL,
        tr("_Close"), GTK_RESPONSE_CLOSE, nullptr);
    gtk_window_set_destroy_with_parent(GTK_WINDOW(dialog), true);
    gtk_window_set_default_size(GTK_WINDOW(dialog), 500, -1);
    auto* panel = box(GTK_ORIENTATION_VERTICAL, 9);
    gtk_widget_add_css_class(panel, "panel");
    add(gtk_dialog_get_content_area(GTK_DIALOG(dialog)), panel);
    add(panel, label(tr("Google Drive"), "log-heading"));
    const auto& target = cloud_.connected ? cloud_.path : path_;
    auto* journal = label(target.empty() ? tr("Open a journal to connect it.") : target.c_str(), "muted");
    gtk_label_set_selectable(GTK_LABEL(journal), true);
    gtk_label_set_wrap(GTK_LABEL(journal), true);
    gtk_label_set_wrap_mode(GTK_LABEL(journal), PANGO_WRAP_WORD_CHAR);
    add(panel, journal);
    auto* details = label(cloud_message_.c_str());
    gtk_label_set_wrap(GTK_LABEL(details), true);
    gtk_label_set_wrap_mode(GTK_LABEL(details), PANGO_WRAP_WORD_CHAR);
    add(panel, details);
    if (!cloud_details_) {
        cloud_details_ = details;
        g_object_add_weak_pointer(G_OBJECT(details), reinterpret_cast<gpointer*>(&cloud_details_));
    }
    const auto button = [dialog](GtkWidget* row, const char* title, int response) {
        auto* widget = gtk_button_new_with_label(title);
        g_object_set_data(G_OBJECT(widget), "response", GINT_TO_POINTER(response));
        g_signal_connect(widget, "clicked", G_CALLBACK(+[](GtkButton* clicked, gpointer target) {
            gtk_dialog_response(GTK_DIALOG(target), GPOINTER_TO_INT(g_object_get_data(G_OBJECT(clicked), "response")));
        }), dialog);
        add(row, widget);
    };
    auto* row = box(GTK_ORIENTATION_HORIZONTAL, 8);
    add(panel, row);
    if (cloud_job_) {
        if (!cloud_auth_actions_) {
            cloud_auth_actions_ = box(GTK_ORIENTATION_HORIZONTAL, 8);
            g_object_add_weak_pointer(G_OBJECT(cloud_auth_actions_), reinterpret_cast<gpointer*>(&cloud_auth_actions_));
            button(cloud_auth_actions_, tr("Open sign-in page"), OpenSignIn);
            button(cloud_auth_actions_, tr("Copy sign-in link"), CopySignIn);
            add(panel, cloud_auth_actions_);
            gtk_widget_set_visible(cloud_auth_actions_, !cloud_auth_url_.empty());
        }
        button(row, tr("Cancel cloud operation"), CancelWork);
    } else if (cloud_.connected) {
        button(row, tr("Sync Now"), Sync);
        button(row, tr("Sign in again…"), SignIn);
        button(row, tr("Disconnect"), SignOut);
    } else {
        button(row, tr("Import OAuth client JSON…"), Import);
        if (!cloud_.client.id.empty() && !target.empty()) button(row, tr("Sign in with Google"), SignIn);
        else add(panel, label(tr("Import a Google Cloud OAuth client of type Desktop app."), "muted"));
    }
    if (cloud_conflict_ && !cloud_job_) {
        auto* choices = box(GTK_ORIENTATION_HORIZONTAL, 8);
        add(panel, choices);
        if (!cloud_copies_.empty()) button(choices, tr("Open conflict copies"), OpenCopies);
        if (g_file_test(target.c_str(), G_FILE_TEST_IS_REGULAR)) button(choices, tr("Publish local copy…"), PublishLocal);
        if (!cloud_heads_.empty()) button(choices, tr("Restore newest cloud copy…"), RestoreCloud);
    }
    g_signal_connect(dialog, "response", G_CALLBACK(+[](GtkDialog* dialog, int response, gpointer data) {
        auto* self = static_cast<App*>(data);
        if (response == OpenSignIn) {
            self->open_google_sign_in();
            return;
        }
        if (response == CopySignIn) {
            if (!self->cloud_auth_url_.empty()) {
                auto* clipboard = gtk_widget_get_clipboard(GTK_WIDGET(dialog));
                gdk_clipboard_set_text(clipboard, self->cloud_auth_url_.c_str());
                self->cloud_status(tr("Google sign-in…"), tr("Link copied. Paste it into your browser on this computer, then return to Progress Me."));
            }
            return;
        }
        gtk_window_destroy(GTK_WINDOW(dialog));
        switch (response) {
        case Import: self->import_cloud_client(); break;
        case SignIn: self->start_cloud(CloudAction::SignIn); break;
        case SignOut: self->start_cloud(CloudAction::SignOut); break;
        case Sync: self->start_cloud(CloudAction::Sync); break;
        case CancelWork:
            if (self->cloud_job_) g_cancellable_cancel(self->cloud_job_);
            break;
        case OpenCopies: {
            const auto folder = app_path(g_get_user_data_dir(), "Cloud Conflicts");
            auto* file = g_file_new_for_path(folder.c_str());
            auto* uri = g_file_get_uri(file);
            if (!g_app_info_launch_default_for_uri(uri, nullptr, nullptr))
                message(self->window_, GTK_MESSAGE_INFO, tr("Cloud conflict copies"), folder);
            g_free(uri);
            g_object_unref(file);
            break;
        }
        case PublishLocal:
        case RestoreCloud: {
            const bool publish = response == PublishLocal;
            auto* confirm = gtk_message_dialog_new(self->window_, GTK_DIALOG_MODAL, GTK_MESSAGE_QUESTION,
                GTK_BUTTONS_NONE, "%s", publish ? tr("Publish the local journal?") : tr("Restore the newest cloud journal?"));
            gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(confirm), "%s", publish
                ? tr("Other devices will receive this version. The conflict copies remain available.")
                : tr("This version will become the current journal. The conflict copies remain available."));
            gtk_dialog_add_buttons(GTK_DIALOG(confirm), tr("_Cancel"), GTK_RESPONSE_CANCEL, tr("_Continue"), GTK_RESPONSE_ACCEPT, nullptr);
            gtk_dialog_set_default_response(GTK_DIALOG(confirm), GTK_RESPONSE_CANCEL);
            g_object_set_data(G_OBJECT(confirm), "publish", GINT_TO_POINTER(publish));
            g_signal_connect(confirm, "response", G_CALLBACK(+[](GtkDialog* confirmation, int accepted, gpointer app) {
                auto* self = static_cast<App*>(app);
                const bool publish = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(confirmation), "publish"));
                gtk_window_destroy(GTK_WINDOW(confirmation));
                if (accepted == GTK_RESPONSE_ACCEPT)
                    self->start_cloud(publish ? CloudAction::PublishLocal : CloudAction::RestoreCloud);
            }), self);
            gtk_window_present(GTK_WINDOW(confirm));
            break;
        }
        default: break;
        }
    }), this);
    gtk_window_present(GTK_WINDOW(dialog));
}

void App::import_cloud_client() {
    auto* chooser = gtk_file_chooser_native_new(tr("Import Google Desktop OAuth client"), window_,
        GTK_FILE_CHOOSER_ACTION_OPEN, tr("Import"), tr("Cancel"));
    file_dialog_ = GTK_NATIVE_DIALOG(chooser);
    auto* filter = gtk_file_filter_new();
    gtk_file_filter_set_name(filter, tr("OAuth client JSON (*.json)"));
    gtk_file_filter_add_pattern(filter, "*.json");
    gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(chooser), filter);
    gtk_native_dialog_set_modal(file_dialog_, true);
    g_signal_connect(chooser, "response", G_CALLBACK((+[](GtkNativeDialog* dialog, int response, gpointer data) {
        auto* self = static_cast<App*>(data);
        self->file_dialog_ = nullptr;
        if (response == GTK_RESPONSE_ACCEPT) {
            auto* file = gtk_file_chooser_get_file(GTK_FILE_CHOOSER(dialog));
            std::unique_ptr<char, decltype(&g_free)> path(file ? g_file_get_path(file) : nullptr, g_free);
            g_clear_object(&file);
            try {
                if (!path) throw std::runtime_error(tr("Choose a local JSON file."));
                auto settings = self->cloud_;
                auto client = read_google_client(path.get());
                if (settings.client.id != client.id) settings = {};
                settings.client = std::move(client);
                save_cloud_settings(settings);
                self->cloud_ = std::move(settings);
                self->cloud_status(tr("Cloud setup"), tr("Credentials imported. Choose Sign in with Google."));
                self->show_cloud();
            } catch (const std::exception& error) {
                message(self->window_, GTK_MESSAGE_ERROR, tr("Could not import OAuth credentials"), error.what());
            }
        }
        g_object_unref(dialog);
    })), this);
    gtk_native_dialog_show(file_dialog_);
}

int run(int argc, char** argv) {
    try { set_language(read_language()); }
    catch (const std::exception&) { /* A damaged preference falls back to English. */ }
    g_set_application_name("Progress Me");
    auto* application = gtk_application_new(app_id, G_APPLICATION_HANDLES_OPEN);
    App app(application);
    g_signal_connect(application, "activate", G_CALLBACK(+[](GApplication*, gpointer data) {
        static_cast<App*>(data)->start();
    }), &app);
    g_signal_connect(application, "open", G_CALLBACK(+[](GApplication*, GFile** files, int count, const char*, gpointer data) {
        if (count > 0) static_cast<App*>(data)->start(files[0]);
    }), &app);
    const int result = g_application_run(G_APPLICATION(application), argc, argv);
    g_object_unref(application);
    return result;
}

} // namespace

#ifdef G_OS_WIN32
int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    auto** argv = g_win32_get_command_line();
    const int result = run(static_cast<int>(g_strv_length(argv)), argv);
    g_strfreev(argv);
    return result;
}
#else
int main(int argc, char** argv) {
    return run(argc, argv);
}
#endif
