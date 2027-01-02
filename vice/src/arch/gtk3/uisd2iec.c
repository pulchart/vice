/*
 * uisd2iec.c - Window with the display and the buttons of an sd2iec.
 *
 * Written by
 *  Jaroslav Pulchart <jaroslav.pulchart@gmail.com>
 *
 * This file is part of VICE, the Versatile Commodore Emulator.
 * See README for copyright notice.
 *
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2 of the License, or
 *  (at your option) any later version.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program; if not, write to the Free Software
 *  Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA
 *  02111-1307  USA.
 *
 */

#include "vice.h"

#include <gtk/gtk.h>
#include <string.h>

#include "drive.h"
#include "mainlock.h"
#include "types.h"
#include "ui.h"
#include "vice_gtk3.h"
#include "uisd2iec.h"

#define UPDATE_MS   50

/* In dots, a character has 5 x 8 and a dot of space */
#define BORDER      3
#define DOT         4                   /* pixels */
#define DOT_LIT     3.4

static struct {
    GtkWidget *window;
    GtkWidget *display;
    GtkWidget *select;
    guint timer;
    drive_display_t content;
} windows[NUM_DISK_UNITS];

static void draw_dots(cairo_t *cr, const drive_display_t *content, int lit)
{
    int line;
    int column;
    int row;
    int x;

    for (line = 0; line < content->lines; line++) {
        for (column = 0; column < content->columns; column++) {
            for (row = 0; row < 8; row++) {
                for (x = 0; x < 5; x++) {
                    if (((content->dots[line][column][row] >> (4 - x)) & 1) == lit) {
                        cairo_rectangle(cr, DOT * (BORDER + 6 * column + x), DOT * (BORDER + 9 * line + row),
                                        DOT_LIT, DOT_LIT);
                    }
                }
            }
        }
    }
    cairo_fill(cr);
}

static gboolean on_draw(GtkWidget *widget, cairo_t *cr, gpointer data)
{
    static const double colors[2][3][3] = {     /* background, dark dot, lit dot */
        { { 0.08, 0.20, 0.70 }, { 0.10, 0.24, 0.76 }, { 0.92, 0.96, 1.00 } },   /* LCD */
        { { 0.00, 0.00, 0.00 }, { 0.07, 0.06, 0.02 }, { 1.00, 0.85, 0.20 } }    /* OLED */
    };
    const drive_display_t *content = &windows[GPOINTER_TO_INT(data)].content;
    const double (*color)[3] = colors[content->type == DRIVE_DISPLAY_OLED];
    double light = 0.15 + 0.85 * content->brightness / 255;     /* some light comes from outside */
    /* The dots of the text get weak below the normal contrast, above it the other dots get visible too */
    double strength[2] = { 0, 1 };
    int normal = content->contrast_normal;
    int lit;
    int i;

    if (content->contrast > normal) {
        strength[0] = 0.5 * (content->contrast - normal) / (content->contrast_max - normal);
    } else if (content->contrast < normal) {
        strength[1] = 0.3 + 0.7 * content->contrast / normal;
    }
    cairo_set_source_rgb(cr, light * color[0][0], light * color[0][1], light * color[0][2]);
    cairo_paint(cr);
    for (lit = 0; lit < 2; lit++) {
        double dot[3];

        for (i = 0; i < 3; i++) {
            dot[i] = light * (color[1][i] + strength[lit] * (color[2][i] - color[1][i]));
        }
        cairo_set_source_rgb(cr, dot[0], dot[1], dot[2]);
        draw_dots(cr, content, lit);
    }
    return FALSE;
}

static gboolean on_update(gpointer data)
{
    int dnr = GPOINTER_TO_INT(data);
    drive_display_t content;
    int buttons;

    mainlock_obtain();
    buttons = drive_has_buttons((unsigned int)dnr);
    drive_get_display_dots((unsigned int)dnr, &content);
    mainlock_release();

    if (!(buttons & DRIVE_BUTTON_NEXT)) {                   /* another drive type now */
        gtk_widget_destroy(windows[dnr].window);
        return G_SOURCE_REMOVE;
    }

    gtk_widget_set_visible(windows[dnr].select, buttons & DRIVE_BUTTON_SELECT);
    gtk_widget_set_visible(windows[dnr].display, content.type != DRIVE_DISPLAY_NONE);
    gtk_widget_set_size_request(windows[dnr].display, DOT * (2 * BORDER + 6 * content.columns - 1),
                                DOT * (2 * BORDER + 9 * content.lines - 1));
    if (memcmp(&content, &windows[dnr].content, sizeof(content)) != 0) {
        windows[dnr].content = content;
        gtk_widget_queue_draw(windows[dnr].display);
    }
    return G_SOURCE_CONTINUE;
}

static void on_destroy(GtkWidget *widget, gpointer data)
{
    int dnr = GPOINTER_TO_INT(data);

    g_source_remove(windows[dnr].timer);
    windows[dnr].window = NULL;
    drive_set_buttons((unsigned int)dnr, 0);
}

static gboolean on_button(GtkWidget *widget, GdkEventButton *event, gpointer data)
{
    unsigned int dnr = GPOINTER_TO_UINT(data) >> 8;

    if (event->button == GDK_BUTTON_PRIMARY) {
        drive_set_buttons(dnr, event->type == GDK_BUTTON_RELEASE ? 0 : GPOINTER_TO_UINT(data) & 0xff);
    }
    return FALSE;
}

/* A key, the drive holds a short press long enough */
static void on_key(GtkButton *widget, gpointer data)
{
    drive_set_buttons(GPOINTER_TO_UINT(data) >> 8, GPOINTER_TO_UINT(data) & 0xff);
    drive_set_buttons(GPOINTER_TO_UINT(data) >> 8, 0);
}

static void on_reset(GtkButton *widget, gpointer data)
{
    drive_cpu_trigger_reset(GPOINTER_TO_UINT(data));
}

/** \brief  Show the display and the buttons of an sd2iec
 *
 * \param[in]   unit    unit number (8-11)
 */
void ui_sd2iec_window_show(int unit)
{
    static const struct {
        const char *label;
        unsigned int mask;
    } buttons[] = {
        { "Prev", DRIVE_BUTTON_PREV },
        { "Next", DRIVE_BUTTON_NEXT },
        { "Both", DRIVE_BUTTON_PREV | DRIVE_BUTTON_NEXT },
        { "Select", DRIVE_BUTTON_SELECT }
    };
    int dnr = unit - DRIVE_UNIT_MIN;
    GtkWidget *window;
    GtkWidget *grid;
    GtkWidget *button;
    char title[32];
    int i;

    if (windows[dnr].window != NULL) {
        gtk_window_present(GTK_WINDOW(windows[dnr].window));
        return;
    }

    window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    g_snprintf(title, sizeof(title), "sd2iec #%d", unit);
    gtk_window_set_title(GTK_WINDOW(window), title);
    gtk_window_set_transient_for(GTK_WINDOW(window), ui_get_active_window());
    gtk_window_set_resizable(GTK_WINDOW(window), FALSE);

    grid = vice_gtk3_grid_new_spaced(8, 8);
    gtk_container_set_border_width(GTK_CONTAINER(grid), 8);
    gtk_grid_set_column_homogeneous(GTK_GRID(grid), TRUE);
    gtk_container_add(GTK_CONTAINER(window), grid);

    windows[dnr].display = gtk_drawing_area_new();
    gtk_widget_set_halign(windows[dnr].display, GTK_ALIGN_CENTER);
    g_signal_connect_unlocked(windows[dnr].display, "draw", G_CALLBACK(on_draw), GINT_TO_POINTER(dnr));
    gtk_grid_attach(GTK_GRID(grid), windows[dnr].display, 0, 0, 5, 1);

    for (i = 0; i < 4; i++) {
        gpointer data = GUINT_TO_POINTER(((unsigned int)dnr << 8) | buttons[i].mask);

        button = gtk_button_new_with_label(buttons[i].label);
        g_signal_connect(button, "button-press-event", G_CALLBACK(on_button), data);
        g_signal_connect(button, "button-release-event", G_CALLBACK(on_button), data);
        g_signal_connect(button, "activate", G_CALLBACK(on_key), data);
        gtk_grid_attach(GTK_GRID(grid), button, i, 1, 1, 1);
    }
    windows[dnr].select = button;
    button = gtk_button_new_with_label("Reset");
    g_signal_connect(button, "clicked", G_CALLBACK(on_reset), GINT_TO_POINTER(dnr));
    gtk_grid_attach(GTK_GRID(grid), button, 4, 1, 1, 1);

    windows[dnr].window = window;
    windows[dnr].timer = g_timeout_add(UPDATE_MS, on_update, GINT_TO_POINTER(dnr));
    g_signal_connect(window, "destroy", G_CALLBACK(on_destroy), GINT_TO_POINTER(dnr));
    gtk_widget_show_all(window);
    on_update(GINT_TO_POINTER(dnr));    /* not the content of the last window */
}
