// SPDX-License-Identifier: GPL-3.0-only

#include "WindowChrome.h"

#include <wx/frame.h>

#if defined(EDLITE_GTK3_TITLEBAR) && defined(__WXGTK3__)
#include <gtk/gtk.h>
#endif

namespace edlite {

void ApplyWindowAction(wxFrame& frame, WindowAction action)
{
    switch (action) {
    case WindowAction::Minimize:
        frame.Iconize();
        break;
    case WindowAction::Maximize:
        frame.Maximize(!frame.IsMaximized());
        break;
    case WindowAction::FullScreen:
        frame.ShowFullScreen(!frame.IsFullScreen(), wxFULLSCREEN_NOBORDER | wxFULLSCREEN_NOCAPTION);
        break;
    }
}

void ConfigureWindowChrome(wxFrame& frame)
{
#if defined(EDLITE_GTK3_TITLEBAR) && defined(__WXGTK3__)
    auto* window = static_cast<GtkWidget*>(frame.GetHandle());
    if (!GTK_IS_WINDOW(window) || gtk_widget_get_realized(window))
        return;

    // Add explicit controls. Some Wayland hosts omit customarily generated
    // minimize/maximize decorations even when the layout requests them.
    GtkWidget* bar = gtk_header_bar_new();
    gtk_header_bar_set_title(GTK_HEADER_BAR(bar), gtk_window_get_title(GTK_WINDOW(window)));
    gtk_header_bar_set_has_subtitle(GTK_HEADER_BAR(bar), false);
    gtk_header_bar_set_show_close_button(GTK_HEADER_BAR(bar), true);
    gtk_header_bar_set_decoration_layout(GTK_HEADER_BAR(bar), ":close");
    struct Button {
        const char* icon;
        const char* label;
        void (*click)(GtkButton*, gpointer);
    };
    const Button buttons[] = {
        {"view-fullscreen-symbolic", "Full Screen (F11)", [](GtkButton*, gpointer owner) {
            ApplyWindowAction(*static_cast<wxFrame*>(owner), WindowAction::FullScreen);
        }},
        {"window-maximize-symbolic", "Maximize or Restore", [](GtkButton*, gpointer owner) {
            ApplyWindowAction(*static_cast<wxFrame*>(owner), WindowAction::Maximize);
        }},
        {"window-minimize-symbolic", "Minimize", [](GtkButton*, gpointer owner) {
            ApplyWindowAction(*static_cast<wxFrame*>(owner), WindowAction::Minimize);
        }},
    };
    for (const auto& control : buttons) {
        auto* button = gtk_button_new_from_icon_name(control.icon, GTK_ICON_SIZE_MENU);
        gtk_style_context_add_class(gtk_widget_get_style_context(button), "titlebutton");
        gtk_widget_set_tooltip_text(button, control.label);
        atk_object_set_name(gtk_widget_get_accessible(button), control.label);
        gtk_widget_set_can_focus(button, false);
        g_signal_connect(button, "clicked", G_CALLBACK(control.click), &frame);
        gtk_header_bar_pack_end(GTK_HEADER_BAR(bar), button);
        gtk_widget_show(button);
    }
    gtk_window_set_titlebar(GTK_WINDOW(window), bar);
    gtk_widget_show(bar);
#else
    (void)frame;
#endif
}

}  // namespace edlite
