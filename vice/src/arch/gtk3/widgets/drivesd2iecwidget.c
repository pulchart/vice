/*
 * drivesd2iecwidget.c - Settings of an sd2iec.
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

/*
 * $VICERES Drive8SD2IECCard        -vsid
 * $VICERES Drive9SD2IECCard        -vsid
 * $VICERES Drive10SD2IECCard       -vsid
 * $VICERES Drive11SD2IECCard       -vsid
 * $VICERES Drive8SD2IECBoard       -vsid
 * $VICERES Drive9SD2IECBoard       -vsid
 * $VICERES Drive10SD2IECBoard      -vsid
 * $VICERES Drive11SD2IECBoard      -vsid
 * $VICERES Drive8SD2IECLCD         -vsid
 * $VICERES Drive9SD2IECLCD         -vsid
 * $VICERES Drive10SD2IECLCD        -vsid
 * $VICERES Drive11SD2IECLCD        -vsid
 * $VICERES Drive8SD2IECClock       -vsid
 * $VICERES Drive9SD2IECClock       -vsid
 * $VICERES Drive10SD2IECClock      -vsid
 * $VICERES Drive11SD2IECClock      -vsid
 */

#include "vice.h"

#include <gtk/gtk.h>

#include "drivetypes.h"
#include "drive.h"
#include "lib.h"
#include "mainlock.h"
#include "resources.h"
#include "vice_gtk3.h"
#include "drivesd2iecwidget.h"

#define UPDATE_MS   500

static const vice_gtk3_combo_entry_int_t boards[] = {
    { "LarsP", 0 },
    { "LarsP LCD", 1 },
    { "LarsP OLED", 2 },
    { "evo2", 3 },
    { "evo2 LCD", 4 },
    { "evo2 OLED", 5 },
    { "sd2iec-plus", 6 },
    { "sw1", 7 },
    { "sw2", 8 },
    { "petSD+", 9 },
    { "cbmSD-mini", 10 },
    VICE_GTK3_COMBO_ENTRY_INT_LIST_END
};

static void add_row(GtkWidget *grid, const char *text, GtkWidget *widget, int row)
{
    GtkWidget *label = gtk_label_new(text);

    gtk_widget_set_halign(label, GTK_ALIGN_START);
    gtk_widget_set_hexpand(widget, TRUE);
    gtk_grid_attach(GTK_GRID(grid), label, 0, row, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), widget, 1, row, 1, 1);
}

/** \brief  Show the settings only for an sd2iec
 *
 * \param[in,out]   widget  settings of the sd2iec
 * \param[in]       model   drive type
 */
void drive_sd2iec_widget_update(GtkWidget *widget, int model)
{
    gtk_widget_set_visible(widget, model == DRIVE_TYPE_SD2IEC);
}

static const vice_gtk3_combo_entry_int_t controllers[] = {
    { "HD44780", 0 },
    { "ST7036", 1 },
    VICE_GTK3_COMBO_ENTRY_INT_LIST_END
};

static const vice_gtk3_combo_entry_int_t clocks[] = {
    { "DS1307", 0 },
    { "DS3231", 1 },
    { "PCF8583", 2 },
    { "None", 3 },
    VICE_GTK3_COMBO_ENTRY_INT_LIST_END
};

/* Add a setting that a board can have or not */
static GtkWidget *add_choice(GtkWidget *grid, const char *text, GtkWidget *choice, int row)
{
    GtkWidget *fixed = gtk_combo_box_text_new();

    add_row(grid, text, choice, row);
    gtk_widget_set_hexpand(fixed, TRUE);
    gtk_widget_set_sensitive(fixed, FALSE);
    gtk_grid_attach(GTK_GRID(grid), fixed, 1, row, 1, 1);
    g_object_set_data(G_OBJECT(choice), "fixed", fixed);
    return choice;
}

/* Show the setting, or the name of the only possible chip */
static void set_choice(GtkWidget *choice, const char *name)
{
    GtkWidget *fixed = g_object_get_data(G_OBJECT(choice), "fixed");

    gtk_widget_set_visible(choice, name == NULL);
    gtk_widget_set_visible(fixed, name != NULL);
    if (name != NULL) {
        gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(fixed));
        gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(fixed), name);
        gtk_combo_box_set_active(GTK_COMBO_BOX(fixed), 0);
    }
}

static void on_board_changed(GtkComboBox *board, gpointer grid)
{
    static const struct {               /* the list begins with board 0, NULL is a choice */
        const char *display;
        const char *clock;
    } chips[] = {
        { "None", NULL }, { NULL, "None" }, { "WS0010", "None" }, { "None", NULL }, { NULL, NULL }, { "WS0010", NULL },
        { "None", NULL }, { "None", "None" }, { "None", NULL }, { "HD44780", NULL }, { "HD44780", "None" }
    };
    int entry = gtk_combo_box_get_active(board);

    if (entry >= 0 && entry < (int)G_N_ELEMENTS(chips)) {
        set_choice(g_object_get_data(G_OBJECT(grid), "display"), chips[entry].display);
        set_choice(g_object_get_data(G_OBJECT(grid), "clock"), chips[entry].clock);
    }
}

static void update_problems(GtkWidget *problems)
{
    int dnr = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(problems), "dnr"));
    char *text;
    char *name;

    mainlock_obtain();
    text = drive_get_problems((unsigned int)dnr);
    mainlock_release();
    name = g_filename_display_name(text != NULL ? text : "");   /* a file name can have any bytes */
    gtk_label_set_text(GTK_LABEL(problems), name);
    gtk_widget_set_visible(problems, text != NULL);
    g_free(name);
    lib_free(text);
}

/* The emulation finds the problems, at once or when it continues. The lock takes time, so only for the unit that is shown. */
static gboolean on_update(gpointer problems)
{
    if (gtk_widget_get_mapped(gtk_widget_get_parent(GTK_WIDGET(problems)))) {
        update_problems(GTK_WIDGET(problems));
    }
    return G_SOURCE_CONTINUE;
}

static void on_problems_destroy(GtkWidget *problems, gpointer timer)
{
    g_source_remove(GPOINTER_TO_UINT(timer));
}

/* A text that is only visible if there is a problem */
static GtkWidget *create_problems(int unit)
{
    GtkWidget *problems = gtk_label_new(NULL);
    guint timer = g_timeout_add(UPDATE_MS, on_update, problems);

    g_object_set_data(G_OBJECT(problems), "dnr", GINT_TO_POINTER(unit - DRIVE_UNIT_MIN));
    g_signal_connect_unlocked(problems, "destroy", G_CALLBACK(on_problems_destroy), GUINT_TO_POINTER(timer));
    gtk_label_set_line_wrap(GTK_LABEL(problems), TRUE);
    gtk_label_set_line_wrap_mode(GTK_LABEL(problems), PANGO_WRAP_WORD_CHAR);
    gtk_label_set_max_width_chars(GTK_LABEL(problems), 60);
    gtk_label_set_xalign(GTK_LABEL(problems), 0.0);
    gtk_widget_set_no_show_all(problems, TRUE);
    update_problems(problems);
    return problems;
}

/** \brief  Create widget for the board and card of an sd2iec
 *
 * \param[in]   unit    drive unit number (8-11)
 *
 * \return  GtkGrid
 */
GtkWidget *drive_sd2iec_widget_create(int unit)
{
    GtkWidget *grid = vice_gtk3_grid_new_spaced(8, 8);
    GtkWidget *chooser = vice_gtk3_resource_filechooser_new_sprintf("Drive%dSD2IECCard", GTK_FILE_CHOOSER_ACTION_OPEN, unit);
    GtkWidget *board = vice_gtk3_resource_combo_int_new_sprintf("Drive%dSD2IECBoard", boards, unit);
    GtkWidget *lcd = vice_gtk3_resource_combo_int_new_sprintf("Drive%dSD2IECLCD", controllers, unit);
    GtkWidget *clock = vice_gtk3_resource_combo_int_new_sprintf("Drive%dSD2IECClock", clocks, unit);
    int model = 0;

    vice_gtk3_resource_filechooser_set_custom_title(chooser, "Select SD card image");
    add_row(grid, "SD card image", chooser, 4);
    add_row(grid, "sd2iec board", board, 0);
    g_object_set_data(G_OBJECT(grid), "display", add_choice(grid, "Display controller", lcd, 2));
    g_object_set_data(G_OBJECT(grid), "clock", add_choice(grid, "Clock", clock, 3));
    gtk_grid_attach(GTK_GRID(grid), create_problems(unit), 0, 1, 2, 1);
    g_signal_connect(board, "changed", G_CALLBACK(on_board_changed), grid);

    gtk_widget_set_margin_top(grid, 16);
    gtk_widget_show_all(grid);
    on_board_changed(GTK_COMBO_BOX(board), grid);
    gtk_widget_set_no_show_all(grid, TRUE);
    resources_get_int_sprintf("Drive%dType", &model, unit);
    drive_sd2iec_widget_update(grid, model);
    return grid;
}
