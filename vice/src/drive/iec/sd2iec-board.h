/*
 * sd2iec-board.h - The hardware of an sd2iec: AVR, SD card, display, buttons.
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

#ifndef VICE_SD2IEC_BOARD_H
#define VICE_SD2IEC_BOARD_H

#include "drive.h"
#include "types.h"

/* The file of a firmware can be shorter, the bootloader is not needed */
#define SD2IEC_FLASH_SIZE   0x20000
#define SD2IEC_EEPROM_SIZE  0x1000
#define SD2IEC_SECTOR_SIZE  512

/* Lines of the bus, a set bit is a line that is pulled low */
#define SD2IEC_ATN    1
#define SD2IEC_DATA   2
#define SD2IEC_CLK    4
#define SD2IEC_SRQ    8

/* The lines of IEEE-488 in the same value */
#define SD2IEC_IEEE_DATA_SHIFT  8
#define SD2IEC_IEEE_DATA    0xff00
#define SD2IEC_IEEE_ATN     0x10000
#define SD2IEC_IEEE_EOI     0x20000
#define SD2IEC_IEEE_DAV     0x40000
#define SD2IEC_IEEE_NRFD    0x80000
#define SD2IEC_IEEE_NDAC    0x100000
#define SD2IEC_IEEE         0x1fff00

#define SD2IEC_BUTTON_NEXT  1
#define SD2IEC_BUTTON_PREV  2
#define SD2IEC_BUTTON_SELECT 4

#define SD2IEC_LED_BUSY     1
#define SD2IEC_LED_DIRTY    2

#define SD2IEC_LCD_COLUMNS  DRIVE_DISPLAY_COLUMNS
#define SD2IEC_LCD_LINES    DRIVE_DISPLAY_LINES

/* Values of the resource Drive[8-11]SD2IECBoard, each board has its own firmware */
enum {
    SD2IEC_BOARD_LARSP,
    SD2IEC_BOARD_LARSP_LCD,
    SD2IEC_BOARD_LARSP_OLED,
    SD2IEC_BOARD_EVO2,
    SD2IEC_BOARD_EVO2_LCD,
    SD2IEC_BOARD_EVO2_OLED,
    SD2IEC_BOARD_PLUS,
    SD2IEC_BOARD_SW1,
    SD2IEC_BOARD_SW2,
    SD2IEC_BOARD_PETSD_PLUS,
    SD2IEC_BOARD_CBMSD_MINI,
    SD2IEC_BOARD_NUM
};

/* Values of the resource Drive[8-11]SD2IECLCD, the controller of the LCD of the LarsP and the evo2 */
enum {
    SD2IEC_LCD_HD44780,
    SD2IEC_LCD_ST7036,
    SD2IEC_LCD_NUM
};

/* Values of the resource Drive[8-11]SD2IECClock, only for the boards with an I2C bus for it */
enum {
    SD2IEC_CLOCK_DS1307,
    SD2IEC_CLOCK_DS3231,
    SD2IEC_CLOCK_PCF8583,
    SD2IEC_CLOCK_NONE,
    SD2IEC_CLOCK_NUM
};

/** \brief  State of an emulated board
 */
typedef struct sd2iec_board_s sd2iec_board_t;

/** \brief  What the board needs from its environment, the functions return 0 if they worked
 */
typedef struct sd2iec_host_s {
    /** \brief  First argument of the functions */
    void *context;

    /** \brief  Read a sector of the card */
    int (*card_read)(void *context, uint32_t sector, uint8_t *data);

    /** \brief  Write a sector of the card */
    int (*card_write)(void *context, uint32_t sector, const uint8_t *data);

    /** \brief  The firmware has written to the EEPROM */
    void (*eeprom_changed)(void *context);

    /** \brief  The board has sent a byte on the fast serial bus */
    void (*fast_byte)(void *context, uint8_t value);
} sd2iec_host_t;

/** \brief  Create a board without power
 *
 * \param[in] host  functions of the environment, they are copied
 *
 * \return  new board, free with sd2iec_board_destroy()
 */
sd2iec_board_t *sd2iec_board_new(const sd2iec_host_t *host);

/** \brief  Free a board
 *
 * \param[in,out] b  board
 */
void sd2iec_board_destroy(sd2iec_board_t *b);

/** \brief  Get the name of a board type
 *
 * \param[in] type  one of SD2IEC_BOARD_*
 *
 * \return  name for the user
 */
const char *sd2iec_board_name(int type);

/** \brief  Get the type of a board
 *
 * \param[in] b  board
 *
 * \return  one of SD2IEC_BOARD_*
 */
int sd2iec_board_type(sd2iec_board_t *b);

/** \brief  Get the display controller of a board
 *
 * \param[in] b  board
 *
 * \return  one of SD2IEC_LCD_*
 */
int sd2iec_board_lcd(sd2iec_board_t *b);

/** \brief  Get the clock chip of a board
 *
 * \param[in] b  board
 *
 * \return  one of SD2IEC_CLOCK_*
 */
int sd2iec_board_clock(sd2iec_board_t *b);

/** \brief  Check if a firmware is made for a board type
 *
 * \param[in] type      one of SD2IEC_BOARD_*
 * \param[in] firmware  content of the file
 * \param[in] size      size of the file
 *
 * \return  1 if it has the ID of the board at its end, 0 if not
 */
int sd2iec_board_matches(int type, const uint8_t *firmware, size_t size);

/** \brief  Get the flash memory, it keeps its content when the power is off
 *
 * \param[in] b  board
 *
 * \return  SD2IEC_FLASH_SIZE bytes
 */
uint8_t *sd2iec_board_flash(sd2iec_board_t *b);

/** \brief  Get the EEPROM, it keeps its content when the power is off
 *
 * \param[in] b  board
 *
 * \return  SD2IEC_EEPROM_SIZE bytes
 */
uint8_t *sd2iec_board_eeprom(sd2iec_board_t *b);

/** \brief  Check if a board type has the button Select
 *
 * \param[in] type  one of SD2IEC_BOARD_*
 *
 * \return  1 if it has the button, 0 if not
 */
int sd2iec_board_has_select(int type);

/** \brief  Check if a board type has the IEEE-488 bus
 *
 * \param[in] type  one of SD2IEC_BOARD_*
 *
 * \return  1 if it has the bus, 0 if not
 */
int sd2iec_board_has_ieee(int type);

/** \brief  Check if the display controller of a board type can be selected
 *
 * \param[in] type  one of SD2IEC_BOARD_*
 *
 * \return  1 if it can be selected, 0 if not
 */
int sd2iec_board_has_lcd_choice(int type);

/** \brief  Check if a board type can have a clock chip
 *
 * \param[in] type  one of SD2IEC_BOARD_*
 *
 * \return  1 if it can have one, 0 if not
 */
int sd2iec_board_has_clock(int type);

/** \brief  Switch the power on, the firmware starts
 *
 * \param[in,out] b       board
 * \param[in]     type    one of SD2IEC_BOARD_*
 * \param[in]     lcd     one of SD2IEC_LCD_*
 * \param[in]     clock   one of SD2IEC_CLOCK_*
 * \param[in]     device  what the jumpers add to the device number 8
 */
void sd2iec_board_power_on(sd2iec_board_t *b, int type, int lcd, int clock, unsigned int device);

/** \brief  Get the clock frequency of the AVR
 *
 * \param[in] b  board
 *
 * \return  frequency in MHz
 */
unsigned int sd2iec_board_mhz(sd2iec_board_t *b);

/** \brief  Let the time pass
 *
 * \param[in,out] b       board
 * \param[in]     cycles  cycles of the AVR
 *
 * \return  NULL, or why the firmware crashed
 */
const char *sd2iec_board_run(sd2iec_board_t *b, uint64_t cycles);

/** \brief  Set the lines of the bus that the others pull low
 *
 * \param[in,out] b    board
 * \param[in]     low  SD2IEC_ATN and the other lines
 */
void sd2iec_board_set_bus(sd2iec_board_t *b, unsigned int low);

/** \brief  Get the lines of the bus that the board pulls low
 *
 * \param[in] b  board
 *
 * \return  SD2IEC_ATN and the other lines
 */
unsigned int sd2iec_board_pulls(sd2iec_board_t *b);

/** \brief  Receive a byte of the fast serial bus
 *
 * \param[in,out] b      board
 * \param[in]     value  the byte
 */
void sd2iec_board_fast_byte(sd2iec_board_t *b, uint8_t value);

/** \brief  Insert a card, each call is a new one
 *
 * \param[in,out] b          board
 * \param[in]     sectors    size of the card, 0 for no card
 * \param[in]     read_only  the card is write protected
 */
void sd2iec_board_insert_card(sd2iec_board_t *b, uint32_t sectors, int read_only);

/** \brief  Set the buttons that are pressed
 *
 * \param[in,out] b        board
 * \param[in]     pressed  SD2IEC_BUTTON_*
 */
void sd2iec_board_set_buttons(sd2iec_board_t *b, unsigned int pressed);

/** \brief  Get the LEDs that are on
 *
 * \param[in] b  board
 *
 * \return  SD2IEC_LED_*
 */
unsigned int sd2iec_board_leds(sd2iec_board_t *b);

struct snapshot_module_s;

/** \brief  Save or load the whole state without the content of the card
 *
 * A board that was not loaded completely needs a power on.
 *
 * \param[in,out] b     board
 * \param[in,out] m     module of the snapshot
 * \param[in]     save  1 to save, 0 to load
 *
 * \return  0 on success, -1 on failure
 */
int sd2iec_board_snapshot(sd2iec_board_t *b, struct snapshot_module_s *m, int save);

/** \brief  Get the size of the card
 *
 * \param[in] b  board
 *
 * \return  number of sectors, 0 without a card
 */
uint32_t sd2iec_board_card_sectors(sd2iec_board_t *b);

/** \brief  Set the write protection of the same card
 *
 * \param[in,out] b          board
 * \param[in]     read_only  the card is write protected
 */
void sd2iec_board_protect_card(sd2iec_board_t *b, int read_only);

/** \brief  Get the text of the display
 *
 * \param[in]  b     board
 * \param[out] text  lines of the display, empty if it is off
 *
 * \return  number of lines, 0 without a display
 */
int sd2iec_board_display(sd2iec_board_t *b, char text[SD2IEC_LCD_LINES][SD2IEC_LCD_COLUMNS + 1]);

/** \brief  Get the dots, the brightness and the contrast of the display
 *
 * \param[in]  b        board
 * \param[out] display  the display
 */
void sd2iec_board_display_dots(sd2iec_board_t *b, drive_display_t *display);

#endif
