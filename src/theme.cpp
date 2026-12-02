#include "theme.hpp"
#include "i18n.hpp"

#include <algorithm>
#include <string>

namespace pme {
namespace {

struct Palette {
    const char* outer;
    const char* panel;
    const char* input;
    const char* text;
    const char* muted;
    const char* border;
    const char* light;
    const char* menu_top;
    const char* menu_bottom;
    const char* button_top;
    const char* button_bottom;
    const char* blue;
    const char* selection;
    const char* menu_ink;
    int radius;
};

constexpr Palette palettes[]{
    {"#e6edf7","#f5f8fc","#ffffff","#152539","#485c72","#a8b8ce","#ffffff","#fbfdff","#d5e0ef","#ffffff","#dce6f4","#235dca","#d8e6fc","#204d8e",5},
    {"#e8e4d7","#f7f4e9","#ffffff","#141b29","#4b5360","#8299b9","#ffffff","#fdfdf5","#e4e6d5","#ffffff","#e5e3d5","#225ecc","#c7ddff","#1c55b3",6},
    {"#c0c0c0","#dedede","#ffffff","#161616","#454545","#777777","#ffffff","#e4e4e4","#c5c5c5","#eeeeee","#bdbdbd","#000080","#c1cff0","#000080",0},
    {"#bdbdbd","#d3d3d3","#ffffff","#151515","#444444","#6b6b6b","#ffffff","#d4d4d4","#bdbdbd","#e2e2e2","#bdbdbd","#174c9c","#b7cfda","#005352",0},
    {"#c7c7c7","#deded9","#fbfbf6","#202320","#474b47","#787c7b","#ffffff","#e5e5e0","#bcbcba","#f1f1ec","#c7c9c3","#245396","#c4d5e8","#34376f",0},
    {"#d4d7db","#e9ebef","#ffffff","#172233","#495567","#7e899b","#ffffff","#f7f9fc","#bcc7d6","#fcfcff","#cdd4e0","#2156b4","#c1d6f1","#3b4e88",3},
};

constexpr const char* layout_css = R"CSS(
.app-menu { padding: 3px 8px; }
.app-menu menubutton > button { padding: 3px 8px; min-height: 23px; }
.panel { padding: 10px 12px; }
.sidebar { padding: 10px 8px; }
.section-title { font-weight: bold; }
.project-title { font-size: 19px; font-weight: bold; }
.muted { color: @pme_muted; }
.error-text { color: #a12020; }
.accent { font-weight: bold; color: white; background: @pme_blue; }
.accent:hover { background: shade(@pme_blue, 1.17); color: white; }
.icon-tile { min-width: 24px; min-height: 24px; border-radius: 4px; font-size: 15px; }
.project-row { padding: 5px 7px; }
.history-head { padding: 6px 9px; }
.history-row { padding: 5px 9px; }
.log-heading { font-size: 16px; font-weight: bold; }
.experience trough { min-height: 15px; }
.experience progress { min-width: 0; min-height: 15px; margin: 0; }
.experience { margin-bottom: 3px; }
.menu-choice { padding: 5px 8px; }
.menu-choice:hover { background: @pme_selection; color: @pme_text; }
.cloud-indicator { min-height: 16px; padding: 1px 9px; font-size: 11px; }
.stat-metric, .stat-legend, .stat-graph { border: 1px solid @pme_border; border-radius: 4px; background: @pme_input; }
.stat-metric, .stat-legend { padding: 8px 10px; }
.stat-value { font-weight: bold; font-size: 18px; }
.stat-legend checkbutton { padding: 4px 1px; }
button.evolution-card { padding: 2px 9px 2px 4px; border: 1px solid #6f5741; border-radius: 3px;
  background: linear-gradient(120deg, #201c19, #4a382c 66%, #33271f); color: #f0dfc0; }
button.evolution-card:hover { background: linear-gradient(120deg, #362922, #5c4231); color: #fff0d3; }
.evolution-gallery { padding: 12px 16px; background: linear-gradient(135deg, #201c19, #4a382c); color: #f0dfc0; }
.evolution-backing { padding: 3px; background-image: url("resource:///io/github/progressme/ProgressMe/evolutions/backdrop.png");
  background-size: 100% 100%; background-repeat: no-repeat; }
.evolution-title { font-family: serif; font-weight: bold; }
.wallet-button { min-height: 24px; padding: 1px 9px; }
.wallet-button picture { min-width: 24px; min-height: 24px; }
.quest-card { padding: 8px 10px; border-bottom: 1px solid @pme_border; background: @pme_input; }
)CSS";

} // namespace

void apply_theme(GtkCssProvider* provider, int theme) {
    const auto& p = palettes[theme];
    std::string css = "@define-color pme_muted " + std::string(p.muted) + ";";
    css += "@define-color pme_blue " + std::string(p.blue) + ";";
    css += "@define-color pme_selection " + std::string(p.selection) + ";";
    css += "@define-color pme_text " + std::string(p.text) + ";";
    css += "@define-color pme_border " + std::string(p.border) + ";";
    css += "@define-color pme_input " + std::string(p.input) + ";";
    const std::string radius = std::to_string(p.radius) + "px";
    const std::string border = "1px solid " + std::string(p.border);
    const std::string bevel = "border: " + border + ";border-top-color:" + p.light
        + ";border-left-color:" + p.light + ";border-radius:" + radius + ";";
    css += "window, .workspace {background:" + std::string(p.outer) + ";color:@pme_text;}";
    css += ".panel, .sidebar, popover > contents {background:" + std::string(p.panel) + ";color:@pme_text;}";
    css += ".app-menu, .history-head {background:linear-gradient(to bottom," + std::string(p.menu_top)
        + "," + p.menu_bottom + ");border-bottom:" + border + ";}";
    css += "button, dropdown > button {background:linear-gradient(to bottom," + std::string(p.button_top)
        + "," + p.button_bottom + ");color:@pme_text;" + bevel + "}";
    css += "button:hover {background:@pme_selection;}";
    css += "button:disabled {opacity:0.55;}";
    css += ".menu-choice {background:none;border-color:transparent;}";
    css += ".menu-ink {color:" + std::string(p.menu_ink) + ";}";
    css += "entry, spinbutton, list, scrolledwindow.frame, calendar {background:" + std::string(p.input)
        + ";color:@pme_text;border-radius:" + radius + ";}";
    css += "list row:selected {background:@pme_selection;color:@pme_text;}";
    css += ".history-row {border-bottom:" + border + ";}";
    css += "paned > separator {background:" + std::string(p.outer) + ";border:" + border + ";}";
    css += ".experience trough {background:" + std::string(p.input) + ";border:" + border + ";border-radius:" + radius + ";}";
    css += ".experience progress {background:linear-gradient(to bottom,#82b9ff,#1e59c6);border:0;border-radius:" + radius + ";}";
    css += layout_css;
    gtk_css_provider_load_from_data(provider, css.c_str(), static_cast<gssize>(css.size()));
}

GtkWidget* small_icon(const char* asset, const char* description) {
    auto* area = gtk_drawing_area_new();
    gtk_widget_set_size_request(area, 16, 16);
    if (description) {
        gtk_widget_set_tooltip_text(area, tr(description));
        gtk_accessible_update_property(GTK_ACCESSIBLE(area), GTK_ACCESSIBLE_PROPERTY_LABEL, tr(description), -1);
    }
    const auto path = std::string("/io/github/progressme/ProgressMe/ui/") + asset + ".png";
    auto* bytes = g_resources_lookup_data(path.c_str(), G_RESOURCE_LOOKUP_FLAGS_NONE, nullptr);
    if (!bytes) return area;
    struct Stream { const unsigned char* next; gsize remaining; };
    Stream stream{};
    stream.next = static_cast<const unsigned char*>(g_bytes_get_data(bytes, &stream.remaining));
    auto* mask = cairo_image_surface_create_from_png_stream(+[](void* source, unsigned char* out, unsigned count) {
        auto* stream = static_cast<Stream*>(source);
        if (count > stream->remaining) return CAIRO_STATUS_READ_ERROR;
        std::copy_n(stream->next, count, out);
        stream->next += count;
        stream->remaining -= count;
        return CAIRO_STATUS_SUCCESS;
    }, &stream);
    g_bytes_unref(bytes);
    if (cairo_surface_status(mask) != CAIRO_STATUS_SUCCESS) {
        cairo_surface_destroy(mask);
        return area;
    }
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(area), +[](GtkDrawingArea* area, cairo_t* cr, int width, int height, gpointer data) {
        auto* mask = static_cast<cairo_surface_t*>(data);
        GdkRGBA color{};
        gtk_style_context_get_color(gtk_widget_get_style_context(GTK_WIDGET(area)), &color);
        gdk_cairo_set_source_rgba(cr, &color);
        cairo_translate(cr, (width - 16) / 2.0, (height - 16) / 2.0);
        cairo_scale(cr, 16.0 / cairo_image_surface_get_width(mask), 16.0 / cairo_image_surface_get_height(mask));
        cairo_mask_surface(cr, mask, 0, 0);
    }, mask, +[](gpointer data) { cairo_surface_destroy(static_cast<cairo_surface_t*>(data)); });
    return area;
}

GtkWidget* menu_icon(MenuIcon icon) {
    constexpr const char* assets[]{"text-x-generic", "list-add", "folder-open", "media-floppy",
        "application-exit", "network-cellular-signal-excellent", "document-edit", "edit-delete",
        "emblem-system", "preferences-desktop-appearance", "help-contents"};
    auto* image = small_icon(assets[static_cast<int>(icon)]);
    gtk_widget_add_css_class(image, "menu-ink");
    return image;
}

} // namespace pme
