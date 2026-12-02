#pragma once

#include <gtk/gtk.h>
#include <array>

namespace pme {

inline constexpr std::array theme_names{"Progress Me", "Windows XP", "Windows 98", "Windows 95", "KDE 1.0", "KDE 2.0"};

struct Icon {
    const char* asset;
    const char* name;
};

inline constexpr std::array icons{
    Icon{"folder", "Folder"}, Icon{"computer", "Programming"}, Icon{"utilities-terminal", "Terminal"},
    Icon{"emblem-system", "Settings"}, Icon{"x-office-address-book", "Book"}, Icon{"text-editor", "Writing"},
    Icon{"x-office-drawing", "Design"}, Icon{"preferences-color", "Art"}, Icon{"emblem-music", "Music"},
    Icon{"audio-headphones", "Audio"}, Icon{"camera-photo", "Photography"}, Icon{"video-x-generic", "Video"},
    Icon{"emoji-flags", "Milestone"}, Icon{"starred", "Star"}, Icon{"application-certificate", "Certificate"},
    Icon{"emblem-ok", "Task"}, Icon{"battery-full-charging", "Energy"}, Icon{"media-playlist-repeat", "Streak"},
    Icon{"weather-clear", "Daily"}, Icon{"weather-clear-night", "Evening"}, Icon{"power-profile-power-saver", "Growth"},
    Icon{"preferences-desktop-locale", "Language"}, Icon{"applications-science", "Science"},
    Icon{"edit-find", "Research"}, Icon{"alarm", "Timer"}, Icon{"network-cellular-signal-excellent", "Analytics"},
    Icon{"x-office-presentation", "Presentation"}, Icon{"applications-games", "Gaming"},
    Icon{"emoji-activities", "Activity"}, Icon{"emoji-travel", "Travel"}, Icon{"applications-engineering", "Workshop"},
    Icon{"application-x-addon", "Puzzle"}, Icon{"media-playback-start", "Launch"}, Icon{"mail-unread", "Communication"},
    Icon{"x-office-calendar", "Practice"}, Icon{"focus-windows", "Focus"}
};

void apply_theme(GtkCssProvider* provider, int theme);
GtkWidget* small_icon(const char* asset, const char* description = nullptr);
enum class MenuIcon { File, New, Open, Save, Exit, Progress, Edit, Remove, Settings, Appearance, Help };
GtkWidget* menu_icon(MenuIcon icon);

} // namespace pme
