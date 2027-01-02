/*
 * sd2iec.c - The sd2iec as a drive.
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

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "archdep.h"
#include "cmdline.h"
#include "drive.h"
#include "drivesync.h"
#include "drivetypes.h"
#include "iecbus.h"
#include "iecdrive.h"
#include "lib.h"
#include "log.h"
#include "machine.h"
#include "monitor.h"
#include "parallel.h"
#include "resources.h"
#include "sd2iec-board.h"
#include "sd2iec.h"
#include "snapshot.h"
#include "sysfile.h"
#include "types.h"
#include "util.h"

#define BUTTON_US 100000                /* the shortest press, the firmware debounces */

/* The firmware of each board, like the ROM of a drive type */
static const struct {
    char *resource;
    char *option;
    char *file;
} firmwares[SD2IEC_BOARD_NUM] = {
    { "DosNameSD2IECLarsP",     "-dossd2ieclarsp",     "sd2iec-larsp.bin" },
    { "DosNameSD2IECLarsPLCD",  "-dossd2ieclarsplcd",  "sd2iec-larsp-lcd.bin" },
    { "DosNameSD2IECLarsPOLED", "-dossd2ieclarspoled", "sd2iec-larsp-oled.bin" },
    { "DosNameSD2IECEvo2",      "-dossd2iecevo2",      "sd2iec-evo2.bin" },
    { "DosNameSD2IECEvo2LCD",   "-dossd2iecevo2lcd",   "sd2iec-evo2-lcd.bin" },
    { "DosNameSD2IECEvo2OLED",  "-dossd2iecevo2oled",  "sd2iec-evo2-oled.bin" },
    { "DosNameSD2IECPlus",      "-dossd2iecplus",      "sd2iec-plus.bin" },
    { "DosNameSD2IECSW1",       "-dossd2iecsw1",       "sd2iec-sw1.bin" },
    { "DosNameSD2IECSW2",       "-dossd2iecsw2",       "sd2iec-sw2.bin" },
    { "DosNameSD2IECPetSDPlus", "-dossd2iecpetsdplus", "sd2iec-petsd-plus.bin" },
    { "DosNameSD2IECCbmSDMini", "-dossd2ieccbmsdmini", "sd2iec-cbmsd-mini.bin" }
};
static char *firmware_names[SD2IEC_BOARD_NUM];
static char *eeprom_names[SD2IEC_BOARD_NUM];
static char eeprom_files[SD2IEC_BOARD_NUM][40]; /* the default names */
static char *firmware_paths[SD2IEC_BOARD_NUM];  /* where a file set at runtime was, or NULL */

/* The files of which the user has to know a problem */
enum { PROBLEM_FIRMWARE, PROBLEM_EEPROM, PROBLEM_CARD, PROBLEMS };

typedef struct sd2iec_context_s {
    diskunit_context_t *unit;
    sd2iec_board_t *board;              /* NULL until it is used */

    char *card_name;
    int board_type;
    int lcd_type;
    int clock_type;

    int power_on;                       /* to do at the next execute, all options are known then */
    int new_card;
    int eeprom_writable;                /* the file is an EEPROM or a new one */
    char *problems[PROBLEMS];           /* NULL if there is none */
    int running;
    CLOCK started;                      /* time of the last power on */
    FILE *card;

    unsigned int buttons;               /* held by the user */
    unsigned int new_buttons;           /* pressed since the last execute */
    unsigned int board_buttons;         /* what the board sees */
    CLOCK buttons_until;                /* the board sees them at least until this time */
    unsigned int ieee;                  /* the lines of IEEE-488 that it pulls */
} sd2iec_context_t;

/* ------------------------------------------------------------------------- */
/*  Files                                                                    */
/* ------------------------------------------------------------------------- */

static void clear_problem(sd2iec_context_t *sd2iec, int file)
{
    lib_free(sd2iec->problems[file]);
    sd2iec->problems[file] = NULL;
}

static void clear_problems(sd2iec_context_t *sd2iec)
{
    int i;

    for (i = 0; i < PROBLEMS; i++) {
        clear_problem(sd2iec, i);
    }
}

/* Keep the text for the user interface, and log it if it is new */
static void set_problem(sd2iec_context_t *sd2iec, int file, const char *format, ...)
{
    va_list args;
    char *text;

    va_start(args, format);
    text = lib_mvsprintf(format, args);
    va_end(args);
    if (sd2iec->problems[file] == NULL || strcmp(sd2iec->problems[file], text) != 0) {
        log_error(sd2iec->unit->log, "%s", text);
    }
    lib_free(sd2iec->problems[file]);
    sd2iec->problems[file] = text;
}

static int card_seek(sd2iec_context_t *sd2iec, uint32_t sector)
{
    return archdep_fseeko(sd2iec->card, (off_t)sector * SD2IEC_SECTOR_SIZE, SEEK_SET);
}

static int card_read(void *context, uint32_t sector, uint8_t *data)
{
    sd2iec_context_t *sd2iec = context;

    if (card_seek(sd2iec, sector) < 0 || fread(data, SD2IEC_SECTOR_SIZE, 1, sd2iec->card) != 1) {
        log_error(sd2iec->unit->log, "Cannot read sector %u of the SD card image.", (unsigned int)sector);
        return -1;
    }
    return 0;
}

static int card_write(void *context, uint32_t sector, const uint8_t *data)
{
    sd2iec_context_t *sd2iec = context;

    if (card_seek(sd2iec, sector) < 0 || fwrite(data, SD2IEC_SECTOR_SIZE, 1, sd2iec->card) != 1
        || fflush(sd2iec->card) != 0) {
        log_error(sd2iec->unit->log, "Cannot write sector %u of the SD card image.", (unsigned int)sector);
        return -1;
    }
    return 0;
}

/* A name without a directory is in the directory for the state of VICE */
static char *eeprom_path(int type)
{
    const char *name = eeprom_names[type];

    if (strchr(name, '/') != NULL || strchr(name, ARCHDEP_DIR_SEP_CHR) != NULL) {
        return lib_strdup(name);
    }
    return util_join_paths(archdep_user_state_path(), name, (char *)NULL);
}

/* The bytes 2 and 3 have the size of the settings, from 1 to 255, or they are empty */
static int is_eeprom(const uint8_t *data)
{
    return data[3] == 0xff || (data[3] == 0 && data[2] != 0);
}

/* Read the file of the board. One that was named by mistake is never written, a missing or empty one is new. */
static void read_eeprom_file(sd2iec_context_t *sd2iec, int type, uint8_t *data)
{
    char *path = eeprom_path(type);
    FILE *f = fopen(path, "rb");
    off_t size = 0;

    sd2iec->eeprom_writable = f != NULL || errno == ENOENT;
    clear_problem(sd2iec, PROBLEM_EEPROM);
    memset(data, 0xff, SD2IEC_EEPROM_SIZE);
    if (!sd2iec->eeprom_writable) {
        set_problem(sd2iec, PROBLEM_EEPROM, "Cannot read the EEPROM file %s, the settings are not saved.", path);
    }
    if (f != NULL) {
        size = archdep_file_size(f);
        if (size != 0 && (size != SD2IEC_EEPROM_SIZE || fread(data, SD2IEC_EEPROM_SIZE, 1, f) != 1 || !is_eeprom(data))) {
            set_problem(sd2iec, PROBLEM_EEPROM, "%s is not the EEPROM of an sd2iec, the settings are not saved.", path);
            sd2iec->eeprom_writable = 0;
            memset(data, 0xff, SD2IEC_EEPROM_SIZE);
        }
        fclose(f);
    }
    lib_free(path);
}

/* The file gets the whole content, after a snapshot it can be another one */
static void eeprom_changed(void *context)
{
    sd2iec_context_t *sd2iec = context;
    int type = sd2iec_board_type(sd2iec->board);
    int written = 0;
    char *path;
    FILE *f;

    if (util_check_null_string(eeprom_names[type]) || !sd2iec->eeprom_writable) {
        return;
    }
    archdep_mkdir_recursive(archdep_user_state_path(), 0755);
    path = eeprom_path(type);
    f = fopen(path, "rb+");             /* keeps the old content until it is replaced */
    if (f == NULL && errno == ENOENT) {
        f = fopen(path, "wb");
    }
    if (f != NULL) {
        written = fwrite(sd2iec_board_eeprom(sd2iec->board), SD2IEC_EEPROM_SIZE, 1, f) == 1;
        written = fclose(f) == 0 && written;
    }
    if (written) {
        clear_problem(sd2iec, PROBLEM_EEPROM);
    } else {
        set_problem(sd2iec, PROBLEM_EEPROM, "Cannot write the EEPROM file %s.", path);
    }
    lib_free(path);
}

static void load_eeprom(sd2iec_context_t *sd2iec)
{
    uint8_t *eeprom = sd2iec_board_eeprom(sd2iec->board);

    clear_problem(sd2iec, PROBLEM_EEPROM);
    if (!util_check_null_string(eeprom_names[sd2iec->board_type])) {
        read_eeprom_file(sd2iec, sd2iec->board_type, eeprom);
    } else if (sd2iec->board_type != sd2iec_board_type(sd2iec->board)) {
        memset(eeprom, 0xff, SD2IEC_EEPROM_SIZE);
    }                                   /* the one of the same board stays in memory */
}

static int load_firmware(sd2iec_context_t *sd2iec)
{
    uint8_t *flash = sd2iec_board_flash(sd2iec->board);
    const char *name = firmware_names[sd2iec->board_type];
    int size;

    clear_problem(sd2iec, PROBLEM_FIRMWARE);
    memset(flash, 0xff, SD2IEC_FLASH_SIZE);
    size = sysfile_load(firmware_paths[sd2iec->board_type] != NULL ? firmware_paths[sd2iec->board_type] : name, "DRIVES", flash, -1, SD2IEC_FLASH_SIZE);
    if (size < 0) {
        set_problem(sd2iec, PROBLEM_FIRMWARE,
                    "Cannot load the firmware %s of the sd2iec board %s, set it in the ROM settings or with %s.",
                    name, sd2iec_board_name(sd2iec->board_type), firmwares[sd2iec->board_type].option);
        return -1;
    }
    if (!sd2iec_board_matches(sd2iec->board_type, flash, (size_t)size)) {
        set_problem(sd2iec, PROBLEM_FIRMWARE, "%s is not a firmware for the sd2iec board %s.",
                    name, sd2iec_board_name(sd2iec->board_type));
    }
    return 0;
}

static void close_card(sd2iec_context_t *sd2iec)
{
    if (sd2iec->card != NULL) {
        fclose(sd2iec->card);
        sd2iec->card = NULL;
    }
}

/* Open the image of the card, returns the number of its sectors */
static uint32_t open_card(sd2iec_context_t *sd2iec, int *is_read_only)
{
    int read_only = 0;
    off_t sectors = 0;

    sd2iec->new_card = 0;
    close_card(sd2iec);
    clear_problem(sd2iec, PROBLEM_CARD);
    if (!util_check_null_string(sd2iec->card_name)) {
        sd2iec->card = fopen(sd2iec->card_name, "rb+");
        if (sd2iec->card == NULL) {
            sd2iec->card = fopen(sd2iec->card_name, "rb");
            read_only = 1;
        }
        if (sd2iec->card == NULL) {
            set_problem(sd2iec, PROBLEM_CARD, "Cannot open the SD card image %s.", sd2iec->card_name);
        } else {
            sectors = archdep_file_size(sd2iec->card) / SD2IEC_SECTOR_SIZE;
            if (sectors <= 0 || (uint64_t)sectors > UINT32_MAX) {
                set_problem(sd2iec, PROBLEM_CARD, "%s is not an SD card image.", sd2iec->card_name);
                sectors = 0;
            } else {
                log_message(sd2iec->unit->log, "SD card %s%s.", sd2iec->card_name,
                            read_only ? ", read only" : "");
            }
        }
    }
    *is_read_only = read_only;
    return (uint32_t)sectors;
}

static void insert_card(sd2iec_context_t *sd2iec)
{
    int read_only;
    uint32_t sectors = open_card(sd2iec, &read_only);

    sd2iec_board_insert_card(sd2iec->board, sectors, read_only);
}

/* ------------------------------------------------------------------------- */
/*  Bus                                                                      */
/* ------------------------------------------------------------------------- */

static void fast_byte(void *context, uint8_t value)
{
    sd2iec_context_t *sd2iec = context;

    iec_fast_drive_write(value, sd2iec->unit->mynumber);
}

/* The lines that the others pull. The IEC lines and the data of this drive must be released. */
static unsigned int bus_low(unsigned int dnr)
{
    unsigned int others = ~(PARALLEL_DRV0 << dnr);
    iecbus_t *bus = iecbus_drive_port();
    unsigned int ieee = (unsigned int)(uint8_t)~parallel_bus << SD2IEC_IEEE_DATA_SHIFT
                        | (parallel_atn & others ? SD2IEC_IEEE_ATN : 0) | (parallel_eoi & others ? SD2IEC_IEEE_EOI : 0)
                        | (parallel_dav & others ? SD2IEC_IEEE_DAV : 0) | (parallel_nrfd & others ? SD2IEC_IEEE_NRFD : 0)
                        | (parallel_ndac & others ? SD2IEC_IEEE_NDAC : 0);
    uint8_t port;

    if (!(iec_available_busses() & IEC_BUS_IEC)) {
        return ieee;
    }
    port = bus != NULL ? bus->drv_port : iec_drive_read(dnr);
    return ieee | (port & IECBUS_DEVICE_READ_ATN ? 0 : SD2IEC_ATN)
           | (port & IECBUS_DEVICE_READ_DATA ? 0 : SD2IEC_DATA)
           | (port & IECBUS_DEVICE_READ_CLK ? 0 : SD2IEC_CLK);
}

static void set_ieee(sd2iec_context_t *sd2iec, unsigned int pulls)
{
    const drivefunc_context_t *func = sd2iec->unit->func;

    pulls &= SD2IEC_IEEE;
    if (pulls == sd2iec->ieee) {
        return;                         /* other drives use the same functions for this unit */
    }
    sd2iec->ieee = pulls;
    func->parallel_set_bus((uint8_t)~(pulls >> SD2IEC_IEEE_DATA_SHIFT));
    func->parallel_set_eoi((pulls & SD2IEC_IEEE_EOI) != 0);
    func->parallel_set_dav((pulls & SD2IEC_IEEE_DAV) != 0);
    func->parallel_set_nrfd((pulls & SD2IEC_IEEE_NRFD) != 0);
    func->parallel_set_ndac((pulls & SD2IEC_IEEE_NDAC) != 0);
}

void sd2iec_release_ieee(sd2iec_context_t *sd2iec)
{
    set_ieee(sd2iec, 0);
}

/* The output of a 1581 that does not answer ATN with its hardware */
static void set_iec(sd2iec_context_t *sd2iec, unsigned int pulls)
{
    unsigned int dnr = sd2iec->unit->mynumber;
    iecbus_t *bus = iecbus_drive_port();
    uint8_t data = 0xff;

    if (pulls & SD2IEC_DATA) {
        data &= ~0x02;
    }
    if (pulls & SD2IEC_CLK) {
        data &= ~0x08;
    }
    if (bus == NULL) {
        iec_drive_write(data, dnr);
    } else if (bus->drv_data[dnr + 8] != data) {
        bus->drv_data[dnr + 8] = data;
        bus->drv_bus[dnr + 8] = ((data << 3) & 0x40) | ((data << 6) & 0x80);
        iec_update_ports();
    }
}

/* ------------------------------------------------------------------------- */
/*  Drive                                                                    */
/* ------------------------------------------------------------------------- */

static void create_board(sd2iec_context_t *sd2iec)
{
    const sd2iec_host_t host = { sd2iec, card_read, card_write, eeprom_changed, fast_byte };

    if (sd2iec->board == NULL) {
        sd2iec->board = sd2iec_board_new(&host);
    }
}

static void power_on(sd2iec_context_t *sd2iec)
{
    diskunit_context_t *unit = sd2iec->unit;

    sd2iec->power_on = 0;
    sd2iec->running = 0;
    clear_problems(sd2iec);             /* without a firmware the other files are not used */
    create_board(sd2iec);
    if (load_firmware(sd2iec) < 0) {
        return;
    }
    load_eeprom(sd2iec);
    sd2iec_board_power_on(sd2iec->board, sd2iec->board_type, sd2iec->lcd_type, sd2iec->clock_type,
                          unit->mynumber);
    insert_card(sd2iec);
    sd2iec->board_buttons = ~0U;
    sd2iec->buttons_until = 0;          /* the clock can start again */
    sd2iec->running = 1;
    sd2iec->started = *(unit->clk_ptr);
    drive_clear_jam((int)unit->mynumber);
    iec_fast_drive_direction(1, unit->mynumber);        /* a 1571 can leave it as an input */
    log_message(unit->log, "sd2iec, board %s, firmware %s.", sd2iec_board_name(sd2iec->board_type),
                firmware_names[sd2iec->board_type]);
    if (!(iec_available_busses() & IEC_BUS_IEC) && !sd2iec_board_has_ieee(sd2iec->board_type)) {
        log_warning(unit->log, "This board has no IEEE-488 bus.");
    }
}

void sd2iec_reset(sd2iec_context_t *sd2iec)
{
    sd2iec->power_on = 1;
}

void sd2iec_power_off(sd2iec_context_t *sd2iec)
{
    close_card(sd2iec);
    set_ieee(sd2iec, 0);
    sd2iec->running = 0;
    sd2iec->buttons = sd2iec->new_buttons = 0;
}

static void crashed(sd2iec_context_t *sd2iec, const char *reason)
{
    unsigned int dnr = sd2iec->unit->mynumber;
    CLOCK time = *(sd2iec->unit->clk_ptr) - sd2iec->started;
    unsigned int action = drive_jam((int)dnr, "sd2iec #%u: %s", dnr + 8, reason);

    sd2iec->running = 0;
    if (time < sd2iec_board_mhz(sd2iec->board) * 1000000 && action != JAM_MONITOR) {
        return;                         /* a restart would crash again at once */
    }
    switch (action) {
        case JAM_RESET_CPU:
            drive_cpu_trigger_reset(dnr);
            break;
        case JAM_POWER_CYCLE:
            machine_trigger_reset(MACHINE_RESET_MODE_POWER_CYCLE);
            break;
        case JAM_MONITOR:
            monitor_startup(e_comp_space);
            break;
        default:
            break;
    }
}

static void update_leds(diskunit_context_t *unit, unsigned int leds, CLOCK cycles)
{
    drive_t *drive = unit->drives[0];

    if (drive->led_status & 1) {
        drive->led_active_ticks += cycles;
    }
    drive->led_last_change_clk = *(unit->clk_ptr);
    drive->led_status = (leds & SD2IEC_LED_BUSY ? 1 : 0) | (leds & SD2IEC_LED_DIRTY ? 2 : 0);
}

static void update_buttons(sd2iec_context_t *sd2iec)
{
    CLOCK clk = *(sd2iec->unit->clk_ptr);
    unsigned int buttons = sd2iec->buttons;

    if (sd2iec->new_buttons) {
        buttons |= sd2iec->new_buttons;
        sd2iec->new_buttons = 0;
        sd2iec->buttons_until = clk + BUTTON_US * sd2iec_board_mhz(sd2iec->board);
    } else if (buttons == sd2iec->board_buttons || clk < sd2iec->buttons_until) {
        return;
    }
    sd2iec->board_buttons = buttons;
    sd2iec_board_set_buttons(sd2iec->board, (buttons & DRIVE_BUTTON_NEXT ? SD2IEC_BUTTON_NEXT : 0)
                                            | (buttons & DRIVE_BUTTON_PREV ? SD2IEC_BUTTON_PREV : 0)
                                            | (buttons & DRIVE_BUTTON_SELECT ? SD2IEC_BUTTON_SELECT : 0));
}

/* Emulate until the time clk_value of the computer. It changes its lines after
   that, so the AVR sees each change at the start of the next call. */
void sd2iec_execute(diskunit_context_t *unit, CLOCK clk_value)
{
    sd2iec_context_t *sd2iec = unit->sd2iec;
    drivecpu_context_t *cpu = unit->cpu;
    const char *reason;
    unsigned int pulls;
    CLOCK cycles = 0;

    if (sd2iec->power_on) {
        power_on(sd2iec);
    }
    if (!sd2iec->running) {
        cpu->last_clk = clk_value;
        set_iec(sd2iec, 0);
        set_ieee(sd2iec, 0);
        update_leds(unit, 0, 0);
        return;
    }
    if (sd2iec->new_card) {
        insert_card(sd2iec);
    }
    if (unit->clock_frequency != (int)sd2iec_board_mhz(sd2iec->board)) {
        unit->clock_frequency = (int)sd2iec_board_mhz(sd2iec->board);
        drivesync_factor(unit);
    }
    update_buttons(sd2iec);

    if (clk_value > cpu->last_clk) {
        cpu->cycle_accum += (clk_value - cpu->last_clk) * unit->cpud->sync_factor;
        cycles = cpu->cycle_accum >> 16;
        cpu->cycle_accum &= 0xffff;
        cpu->last_clk = clk_value;
    }
    *(unit->clk_ptr) += cycles;

    /* The board adds its own lines, they can change while it runs. The handshake lines of IEEE-488 stay,
       an emulated device would see each edge. */
    set_iec(sd2iec, 0);
    set_ieee(sd2iec, sd2iec->ieee & ~SD2IEC_IEEE_DATA);
    sd2iec_board_set_bus(sd2iec->board, bus_low(unit->mynumber));
    reason = sd2iec_board_run(sd2iec->board, cycles);
    pulls = reason == NULL ? sd2iec_board_pulls(sd2iec->board) : 0;
    set_iec(sd2iec, pulls);
    set_ieee(sd2iec, pulls);
    update_leds(unit, sd2iec_board_leds(sd2iec->board), cycles);
    if (reason != NULL) {
        crashed(sd2iec, reason);
    }
}

void sd2iec_set_buttons(sd2iec_context_t *sd2iec, unsigned int buttons)
{
    sd2iec->new_buttons |= buttons & ~sd2iec->buttons;
    sd2iec->buttons = buttons;
}

int sd2iec_has_select(sd2iec_context_t *sd2iec)
{
    return sd2iec_board_has_select(sd2iec->board_type);
}

char *sd2iec_get_display(sd2iec_context_t *sd2iec)
{
    char text[SD2IEC_LCD_LINES][SD2IEC_LCD_COLUMNS + 1];
    int lines = sd2iec->running ? sd2iec_board_display(sd2iec->board, text) : 0;

    return lines == 0 ? NULL : lines == 2 ? lib_msprintf("%s\n%s", text[0], text[1])
           : lib_msprintf("%s\n%s\n%s\n%s", text[0], text[1], text[2], text[3]);
}

char *sd2iec_get_problems(sd2iec_context_t *sd2iec)
{
    char *all = NULL;
    char *longer;
    int i;

    for (i = 0; i < PROBLEMS; i++) {
        if (sd2iec->problems[i] != NULL) {
            longer = all != NULL ? lib_msprintf("%s\n%s", all, sd2iec->problems[i]) : lib_strdup(sd2iec->problems[i]);
            lib_free(all);
            all = longer;
        }
    }
    return all;
}

void sd2iec_get_display_dots(sd2iec_context_t *sd2iec, drive_display_t *display)
{
    if (sd2iec->running) {
        sd2iec_board_display_dots(sd2iec->board, display);
    }
}

void sd2iec_fast_byte(sd2iec_context_t *sd2iec, uint8_t data)
{
    if (sd2iec->running) {
        sd2iec_board_fast_byte(sd2iec->board, data);
    }
}

/* ------------------------------------------------------------------------- */
/*  Snapshot                                                                 */
/* ------------------------------------------------------------------------- */

#define SNAP_MAJOR 4
#define SNAP_MINOR 0

int sd2iec_snapshot_write_module(sd2iec_context_t *sd2iec, snapshot_t *s)
{
    char name[16];
    snapshot_module_t *m;
    int result;

    if (sd2iec->power_on) {             /* the state is the one at the next execute */
        power_on(sd2iec);
    }
    snprintf(name, sizeof(name), "SD2IEC%u", sd2iec->unit->mynumber + 8);
    m = snapshot_module_create(s, name, SNAP_MAJOR, SNAP_MINOR);
    if (m == NULL) {
        return -1;
    }
    result = SMW_B(m, (uint8_t)sd2iec->running);
    if (result == 0 && sd2iec->running) {
        result = sd2iec_board_snapshot(sd2iec->board, m, 1);
    }
    return snapshot_module_close(m) < 0 ? -1 : result;
}

int sd2iec_snapshot_read_module(sd2iec_context_t *sd2iec, snapshot_t *s)
{
    char name[16];
    uint8_t major;
    uint8_t minor;
    snapshot_module_t *m;
    uint32_t sectors;
    uint8_t file[SD2IEC_EEPROM_SIZE];
    int result;
    int running;
    int read_only;

    snprintf(name, sizeof(name), "SD2IEC%u", sd2iec->unit->mynumber + 8);
    m = snapshot_module_open(s, name, &major, &minor);
    if (m == NULL) {
        return -1;
    }
    if (snapshot_version_is_bigger(major, minor, SNAP_MAJOR, SNAP_MINOR)) {
        snapshot_set_error(SNAPSHOT_MODULE_HIGHER_VERSION);
        snapshot_module_close(m);
        return -1;
    }
    if (major < SNAP_MAJOR) {           /* its boards have other numbers or less state */
        snapshot_set_error(SNAPSHOT_MODULE_INCOMPATIBLE);
        snapshot_module_close(m);
        return -1;
    }
    create_board(sd2iec);
    set_ieee(sd2iec, 0);                /* the next execute sets the lines of the snapshot */
    result = SMR_B_INT(m, &running);
    if (result == 0 && running) {
        result = sd2iec_board_snapshot(sd2iec->board, m, 0);
    }
    snapshot_module_close(m);
    if (result < 0) {
        return -1;
    }

    clear_problems(sd2iec);
    sd2iec->power_on = !running;        /* it can have its firmware now */
    sd2iec->running = running;
    if (running) {
        sd2iec->board_type = sd2iec_board_type(sd2iec->board);
        if (sd2iec_board_has_lcd_choice(sd2iec->board_type)) {
            sd2iec->lcd_type = sd2iec_board_lcd(sd2iec->board);
        }
        if (sd2iec_board_has_clock(sd2iec->board_type)) {
            sd2iec->clock_type = sd2iec_board_clock(sd2iec->board);
        }
        if (!util_check_null_string(eeprom_names[sd2iec->board_type])) {
            read_eeprom_file(sd2iec, sd2iec->board_type, file);     /* only the check */
        }
    }
    sd2iec->buttons = sd2iec->new_buttons = 0;
    sd2iec->board_buttons = ~0U;        /* tell the board that they are released */
    sd2iec->buttons_until = 0;
    if (running) {
        sd2iec->unit->clock_frequency = (int)sd2iec_board_mhz(sd2iec->board);
        drivesync_factor(sd2iec->unit);
        sectors = open_card(sd2iec, &read_only);
        if (sectors != sd2iec_board_card_sectors(sd2iec->board)) {
            log_warning(sd2iec->unit->log, "The SD card is not the one of the snapshot.");
            sd2iec_board_insert_card(sd2iec->board, sectors, read_only);
        }
        sd2iec_board_protect_card(sd2iec->board, read_only);
    }
    return 0;
}

void sd2iec_setup_context(diskunit_context_t *unit)
{
    unit->sd2iec = lib_calloc(1, sizeof(sd2iec_context_t));
    unit->sd2iec->unit = unit;
}

void sd2iec_shutdown(diskunit_context_t *unit)
{
    sd2iec_context_t *sd2iec = unit->sd2iec;

    clear_problems(sd2iec);
    close_card(sd2iec);
    if (sd2iec->board != NULL) {
        sd2iec_board_destroy(sd2iec->board);
    }
    lib_free(sd2iec->card_name);
    lib_free(sd2iec);
    unit->sd2iec = NULL;
}

/* ------------------------------------------------------------------------- */
/*  Resources and options                                                    */
/* ------------------------------------------------------------------------- */

static sd2iec_context_t *param_context(void *param)
{
    return diskunit_context[vice_ptr_to_uint(param)]->sd2iec;
}

/* Start the drives with this board again */
static void reset_board(int type)
{
    unsigned int dnr;

    for (dnr = 0; dnr < NUM_DISK_UNITS; dnr++) {
        if (diskunit_context[dnr]->sd2iec->board_type == type) {
            sd2iec_reset(diskunit_context[dnr]->sd2iec);
        }
    }
}

static int set_firmware(const char *val, void *param)
{
    int type = vice_ptr_to_int(param);

    lib_free(firmware_paths[type]);
    firmware_paths[type] = NULL;
    if (drive_rom_loaded) {             /* a ROM set changes the search path only until it is loaded */
        sysfile_locate(val, "DRIVES", &firmware_paths[type]);
    }
    if (!util_string_set(&firmware_names[type], val)) {
        reset_board(type);
    }
    return 0;
}

static int set_eeprom(const char *val, void *param)
{
    int type = vice_ptr_to_int(param);

    if (!util_string_set(&eeprom_names[type], val)) {
        reset_board(type);
    }
    return 0;
}

static int set_card(const char *val, void *param)
{
    sd2iec_context_t *sd2iec = param_context(param);

    if (!util_string_set(&sd2iec->card_name, val)) {
        clear_problem(sd2iec, PROBLEM_CARD);
        sd2iec->new_card = 1;
    }
    return 0;
}

static int set_board(int val, void *param)
{
    sd2iec_context_t *sd2iec = param_context(param);

    if (val < 0 || val >= SD2IEC_BOARD_NUM) {
        return -1;
    }
    if (val != sd2iec->board_type) {
        sd2iec->board_type = val;
        sd2iec_reset(sd2iec);
    }
    return 0;
}

static int set_lcd(int val, void *param)
{
    sd2iec_context_t *sd2iec = param_context(param);

    if (val < 0 || val >= SD2IEC_LCD_NUM) {
        return -1;
    }
    if (val != sd2iec->lcd_type) {
        sd2iec->lcd_type = val;
        if (sd2iec_board_has_lcd_choice(sd2iec->board_type)) {
            sd2iec_reset(sd2iec);
        }
    }
    return 0;
}

static int set_clock(int val, void *param)
{
    sd2iec_context_t *sd2iec = param_context(param);

    if (val < 0 || val >= SD2IEC_CLOCK_NUM) {
        return -1;
    }
    if (val != sd2iec->clock_type) {
        sd2iec->clock_type = val;
        if (sd2iec_board_has_clock(sd2iec->board_type)) {
            sd2iec_reset(sd2iec);
        }
    }
    return 0;
}

int sd2iec_resources_init(void)
{
    static resource_string_t strings[] = {
        { NULL, "", RES_EVENT_NO, NULL, NULL, set_card, NULL },
        RESOURCE_STRING_LIST_END
    };
    static resource_int_t ints[] = {    /* the factory value is set below */
        { NULL, SD2IEC_BOARD_LARSP, RES_EVENT_NO, NULL, NULL, set_board, NULL },
        { NULL, SD2IEC_LCD_HD44780, RES_EVENT_NO, NULL, NULL, set_lcd, NULL },
        { NULL, SD2IEC_CLOCK_DS1307, RES_EVENT_NO, NULL, NULL, set_clock, NULL },
        RESOURCE_INT_LIST_END
    };
    static resource_string_t eeprom[] = {
        { NULL, NULL, RES_EVENT_NO, NULL, NULL, set_eeprom, NULL },
        RESOURCE_STRING_LIST_END
    };
    static resource_string_t firmware[] = {
        { NULL, NULL, RES_EVENT_NO, NULL, NULL, set_firmware, NULL },
        RESOURCE_STRING_LIST_END
    };
    unsigned int dnr;
    unsigned int i;
    int result;

    if (!(iec_available_busses() & IEC_BUS_IEC)) {
        ints[0].factory_value = SD2IEC_BOARD_PETSD_PLUS;
    }
    for (i = 0; i < SD2IEC_BOARD_NUM; i++) {
        firmware[0].name = firmwares[i].resource;
        firmware[0].factory_value = firmwares[i].file;
        firmware[0].value_ptr = &firmware_names[i];
        firmware[0].param = vice_uint_to_ptr(i);
        /* the petSD+ needs another bus on the computers without IEC */
        snprintf(eeprom_files[i], sizeof(eeprom_files[i]), "%.*s%s.eeprom", (int)strlen(firmwares[i].file) - 4,
                 firmwares[i].file, iec_available_busses() & IEC_BUS_IEC ? "" : "-ieee");
        eeprom[0].name = lib_msprintf("EEPROMName%s", firmwares[i].resource + strlen("DosName"));
        eeprom[0].factory_value = eeprom_files[i];
        eeprom[0].value_ptr = &eeprom_names[i];
        eeprom[0].param = vice_uint_to_ptr(i);
        result = resources_register_string(firmware) < 0 || resources_register_string(eeprom) < 0;
        lib_free(eeprom[0].name);
        if (result) {
            return -1;
        }
    }
    for (dnr = 0; dnr < NUM_DISK_UNITS; dnr++) {
        sd2iec_context_t *sd2iec = diskunit_context[dnr]->sd2iec;

        strings[0].name = lib_msprintf("Drive%uSD2IECCard", dnr + 8);
        strings[0].value_ptr = &sd2iec->card_name;
        ints[0].name = lib_msprintf("Drive%uSD2IECBoard", dnr + 8);
        ints[0].value_ptr = &sd2iec->board_type;
        ints[0].param = vice_uint_to_ptr(dnr);
        ints[1].name = lib_msprintf("Drive%uSD2IECLCD", dnr + 8);
        ints[1].value_ptr = &sd2iec->lcd_type;
        ints[1].param = vice_uint_to_ptr(dnr);
        ints[2].name = lib_msprintf("Drive%uSD2IECClock", dnr + 8);
        ints[2].value_ptr = &sd2iec->clock_type;
        ints[2].param = vice_uint_to_ptr(dnr);
        strings[0].param = vice_uint_to_ptr(dnr);
        result = resources_register_string(strings) < 0 || resources_register_int(ints) < 0;
        lib_free(strings[0].name);
        lib_free(ints[0].name);
        lib_free(ints[1].name);
        lib_free(ints[2].name);
        if (result) {
            return -1;
        }
    }
    return 0;
}

void sd2iec_resources_shutdown(void)
{
    unsigned int i;

    for (i = 0; i < SD2IEC_BOARD_NUM; i++) {
        lib_free(firmware_names[i]);
        firmware_names[i] = NULL;
        lib_free(firmware_paths[i]);
        firmware_paths[i] = NULL;
        lib_free(eeprom_names[i]);
        eeprom_names[i] = NULL;
    }
}

int sd2iec_cmdline_options_init(void)
{
    static const struct {
        const char *option;
        const char *resource;
        const char *param;
        const char *description;
    } options[] = {
        { "card", "Card", "<Name>", "Specify name of the SD card image of the sd2iec" },
        { "board", "Board", "<Board>",
          "Set board of the sd2iec (0: LarsP, 1: LarsP LCD, 2: LarsP OLED, 3: evo2, 4: evo2 LCD, 5: evo2 OLED, 6: sd2iec-plus,"
          " 7: sw1, 8: sw2, 9: petSD+, 10: cbmSD-mini)" },
        { "lcd", "LCD", "<Controller>", "Set LCD controller of the boards LarsP LCD and evo2 LCD (0: HD44780, 1: ST7036)" },
        { "clock", "Clock", "<Chip>", "Set clock chip of the sd2iec (0: DS1307, 1: DS3231, 2: PCF8583, 3: none)" }
    };
    cmdline_option_t cmdline[] = {
        { NULL, SET_RESOURCE, CMDLINE_ATTRIB_NEED_ARGS, NULL, NULL, NULL, NULL, NULL, NULL },
        CMDLINE_LIST_END
    };
    unsigned int dnr;
    unsigned int i;
    int result;

    for (i = 0; i < SD2IEC_BOARD_NUM; i++) {
        cmdline[0].name = firmwares[i].option;
        cmdline[0].resource_name = firmwares[i].resource;
        cmdline[0].param_name = "<Name>";
        cmdline[0].description = "Specify name of the sd2iec firmware for this board";
        if (cmdline_register_options(cmdline) < 0) {
            return -1;
        }
        cmdline[0].name = lib_msprintf("-eeprom%s", firmwares[i].option + strlen("-dos"));
        cmdline[0].resource_name = lib_msprintf("EEPROMName%s", firmwares[i].resource + strlen("DosName"));
        cmdline[0].description = "Specify name of the EEPROM file of this sd2iec board";
        result = cmdline_register_options(cmdline);
        lib_free(cmdline[0].name);
        lib_free(cmdline[0].resource_name);
        if (result < 0) {
            return -1;
        }
    }
    for (dnr = 0; dnr < NUM_DISK_UNITS; dnr++) {
        for (i = 0; i < util_arraysize(options); i++) {
            cmdline[0].name = lib_msprintf("-drive%usd2iec%s", dnr + 8, options[i].option);
            cmdline[0].resource_name = lib_msprintf("Drive%uSD2IEC%s", dnr + 8, options[i].resource);
            cmdline[0].param_name = options[i].param;
            cmdline[0].description = options[i].description;
            result = cmdline_register_options(cmdline);
            lib_free(cmdline[0].name);
            lib_free(cmdline[0].resource_name);
            if (result < 0) {
                return -1;
            }
        }
    }
    return 0;
}
