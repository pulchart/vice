/*
 * sd2iec-board.c - The hardware of an sd2iec: AVR, SD card, display, buttons.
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

/* The ATmega1284P has only what the firmware uses. A new board with this chip
   is a new line in boards[]. */

#include "vice.h"

#include <limits.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "lib.h"
#include "sd2iec-board.h"
#include "sd2iec-font.h"
#include "snapshot.h"
#include "types.h"

#define RAMEND          0x40ff
#define BOOTLOADER      0x1f000         /* the firmware ends before it */
#define NEVER           UINT64_MAX

/* I/O registers in the data space, the ports follow each other: PINx, DDRx, PORTx */
enum {
    PINA = 0x20, PORTD = 0x2b,
    TIFR1 = 0x36, TIFR2 = 0x37, PCIFR = 0x3b, EIFR = 0x3c, EIMSK = 0x3d,
    EECR = 0x3f, EEDR = 0x40, EEARL = 0x41, EEARH = 0x42,
    SPCR = 0x4c, SPSR = 0x4d, SPDR = 0x4e,
    RAMPZ = 0x5b, SPL = 0x5d, SREG = 0x5f,
    CLKPR = 0x61, PCICR = 0x68, EICRA = 0x69, PCMSK0 = 0x6b, PCMSK3 = 0x73, TIMSK1 = 0x6f,
    ADCL = 0x78, ADCH = 0x79, ADCSRA = 0x7a, TCNT1H = 0x85, OCR1AL = 0x88, OCR1AH = 0x89,
    TCCR2B = 0xb1, TCNT2 = 0xb2, UCSR0A = 0xc0
};

enum { PORT_A, PORT_B, PORT_C, PORT_D, PORTS };

/* What the next byte on the I2C bus is */
enum { I2C_IDLE, I2C_ADDRESS, I2C_REGISTER, I2C_WRITE, I2C_READ };

/* What the card waits for */
enum { SD_COMMAND, SD_TOKEN, SD_DATA };

#define PIN(p)          (PINA + 3 * (p))
#define DDR(p)          (PINA + 3 * (p) + 1)
#define PORT(p)         (PINA + 3 * (p) + 2)

/* Flags in SREG */
#define FC 1
#define FZ 2
#define FN 4
#define FV 8
#define FS 16
#define FH 32
#define FT 64
#define FI 128

typedef struct pin_s {
    uint8_t port;
    uint8_t mask;                       /* 0: the board does not have it */
} pin_t;

typedef struct lcd_s {
    int type;                           /* of drive_display_t */
    int lines;
    int columns;
    pin_t rs;
    pin_t rw;
    pin_t e;
    uint8_t data_port;                  /* the first of the 4 data lines */
    uint8_t data_shift;
} lcd_t;

static const lcd_t no_lcd = { DRIVE_DISPLAY_NONE, 0, 0, { 0, 0 }, { 0, 0 }, { 0, 0 }, 0, 0 };
static const lcd_t lcd = { DRIVE_DISPLAY_LCD, 2, 16, { PORT_B, 0x01 }, { PORT_B, 0x02 }, { PORT_B, 0x04 }, PORT_C, 4 };
static const lcd_t oled = { DRIVE_DISPLAY_OLED, 2, 16, { PORT_B, 0x01 }, { PORT_B, 0x02 }, { PORT_B, 0x04 }, PORT_C, 4 };
static const lcd_t lcd_petsd = { DRIVE_DISPLAY_LCD, 4, 20, { PORT_D, 0x08 }, { 0, 0 }, { PORT_D, 0x10 }, PORT_B, 0 };

/* Flags of a board */
#define LED_HIGH        1               /* the LEDs are on with a high output */
#define OUT_INVERTED    2               /* a high output pulls DATA or CLK */
#define PETSD           4               /* buttons on ADC7, IEEE-488 at 16 MHz and IEC at 8 MHz */

/* Chips on the I2C bus: a clock and an ATtiny for the brightness and the contrast of the display */
#define CHIP_CLOCK      1
#define CHIP_PWM        2

#define DS_ADDRESS      0xd0
#define DS_TIME         7               /* registers: second, minute, hour, day of the week, day, month, year */
#define DS1307_SIZE     0x40            /* RAM behind the time */
#define DS3231_SIZE     0x13
#define DS3231_TEMP     0x11            /* 2 registers that cannot be written */
#define PCF_ADDRESS     0xa0
#define PCF_TIME        2               /* registers: second, minute, hour, year and day, day of the week and month */
#define PCF_YEAR        0x10            /* the chip counts to 3 years, the firmware has the year and its complement here */
#define PWM_ADDRESS     0x4c
#define PWM_VERSION     0x4e
#define PWM_CONTRAST    1
#define PWM_BRIGHTNESS  2               /* 0 is the brightest */

typedef struct board_s {
    const char *name;
    char id[5];                         /* device ID for the bootloader, at the end of the firmware */
    uint8_t mhz;
    uint8_t flags;
    pin_t atn;
    pin_t data;
    pin_t clk;
    pin_t srq;
    pin_t data_out;
    pin_t clk_out;
    pin_t card_select;
    pin_t no_card;
    pin_t read_only;
    pin_t next;
    pin_t prev;
    pin_t address1;                     /* jumper, adds 1 to the device number 8 */
    pin_t address2;                     /* jumper, adds 2 */
    pin_t busy_led;
    pin_t dirty_led;
    const lcd_t *lcd;
    pin_t scl;                          /* clock of the I2C bus */
    pin_t sda;                          /* data of the I2C bus */
    int chips;                          /* the ones on it */
} board_t;

#define LARSP(name, lcd, i2c_port, scl, sda, chips) \
    { name, "LRSP", 8, 0, \
      { PORT_C, 0x01 }, { PORT_C, 0x02 }, { PORT_C, 0x04 }, { 0, 0 }, { PORT_C, 0x02 }, { PORT_C, 0x04 }, \
      { PORT_B, 0x10 }, { PORT_D, 0x04 }, { PORT_D, 0x40 }, \
      { PORT_A, 0x10 }, { PORT_A, 0x20 }, { PORT_A, 0x04 }, { PORT_A, 0x08 }, \
      { PORT_A, 0x01 }, { PORT_A, 0x02 }, lcd, { i2c_port, scl }, { i2c_port, sda }, chips }

/* The device number of these boards is in the EEPROM */
#define PETSD_BOARD(name, id, no_card, read_only, chips) \
    { name, id, 16, LED_HIGH | PETSD, \
      { PORT_C, 0x04 }, { PORT_C, 0x10 }, { PORT_C, 0x20 }, { 0, 0 }, { PORT_C, 0x40 }, { PORT_C, 0x80 }, \
      { PORT_B, 0x10 }, { PORT_D, no_card }, { PORT_D, read_only }, \
      { 0, 0 }, { 0, 0 }, { 0, 0 }, { 0, 0 }, \
      { PORT_D, 0x02 }, { PORT_D, 0x01 }, &lcd_petsd, { PORT_C, 0x01 }, { PORT_C, 0x02 }, chips }

static const pin_t ieee_atn = { PORT_D, 0x04 }, ieee_d7 = { PORT_D, 0x80 }, ieee_te = { PORT_C, 0x08 };
static const pin_t ieee_eoi = { PORT_C, 0x10 }, ieee_dav = { PORT_C, 0x20 };
static const pin_t ieee_ndac = { PORT_C, 0x40 }, ieee_nrfd = { PORT_C, 0x80 };

static const board_t boards[SD2IEC_BOARD_NUM] = {
    LARSP("LarsP", &no_lcd, PORT_C, 0x40, 0x20, CHIP_CLOCK),
    LARSP("LarsP LCD", &lcd, 0, 0, 0, 0),       /* the display uses the pins of the clock */
    LARSP("LarsP OLED", &oled, 0, 0, 0, 0),
    LARSP("evo2", &no_lcd, PORT_A, 0x40, 0x80, CHIP_CLOCK),     /* the other pins are the ones of LarsP */
    LARSP("evo2 LCD", &lcd, PORT_A, 0x40, 0x80, CHIP_CLOCK),
    LARSP("evo2 OLED", &oled, PORT_A, 0x40, 0x80, CHIP_CLOCK),
    { "sd2iec-plus", "PLUS", 16, 0,
      { PORT_D, 0x04 }, { PORT_D, 0x10 }, { PORT_D, 0x08 }, { PORT_B, 0x04 }, { PORT_D, 0x10 }, { PORT_D, 0x08 },
      { PORT_C, 0x80 }, { PORT_C, 0x40 }, { 0, 0 },
      { PORT_C, 0x04 }, { PORT_C, 0x08 }, { PORT_B, 0x01 }, { PORT_B, 0x02 },
      { PORT_B, 0x10 }, { PORT_D, 0x20 }, &no_lcd, { PORT_C, 0x01 }, { PORT_C, 0x02 }, CHIP_CLOCK },
    { "sw1", "!CEI", 8, LED_HIGH,
      { PORT_A, 0x01 }, { PORT_A, 0x02 }, { PORT_A, 0x04 }, { 0, 0 }, { PORT_A, 0x02 }, { PORT_A, 0x04 },
      { PORT_B, 0x10 }, { PORT_D, 0x04 }, { PORT_D, 0x40 },
      { PORT_C, 0x10 }, { PORT_C, 0x08 }, { PORT_D, 0x80 }, { PORT_D, 0x20 },
      { PORT_C, 0x01 }, { PORT_C, 0x02 }, &no_lcd, { 0, 0 }, { 0, 0 }, 0 },
    { "sw2", "IEC1", 8, LED_HIGH | OUT_INVERTED,
      { PORT_A, 0x01 }, { PORT_A, 0x02 }, { PORT_A, 0x04 }, { 0, 0 }, { PORT_A, 0x20 }, { PORT_A, 0x40 },
      { PORT_B, 0x10 }, { PORT_D, 0x04 }, { PORT_D, 0x40 },
      { PORT_C, 0x08 }, { PORT_C, 0x04 }, { PORT_D, 0x80 }, { PORT_D, 0x20 },
      { PORT_C, 0x01 }, { PORT_C, 0x02 }, &no_lcd, { PORT_C, 0x10 }, { PORT_C, 0x20 }, CHIP_CLOCK },
    PETSD_BOARD("petSD+", "pSD+", 0x20, 0x40, CHIP_CLOCK | CHIP_PWM),
    PETSD_BOARD("cbmSD-mini", "CbSD", 0, 0x40, 0)
};

struct sd2iec_board_s {
    const board_t *board;
    sd2iec_host_t host;

    uint8_t flash[SD2IEC_FLASH_SIZE];
    uint8_t eeprom[SD2IEC_EEPROM_SIZE];
    uint8_t mem[0x10000];               /* registers, I/O and RAM */
    uint32_t pc;                        /* in words */
    uint64_t cycles;
    uint64_t target;
    int sleeping;
    int irq_delay;                      /* no interrupt before the next instruction */
    char crash[80];

    uint8_t input[PORTS];               /* what the board puts on the pins, 1 is high */
    uint8_t level[PORTS];               /* the pins at the last change */
    unsigned int bus_low;               /* lines the others pull */
    unsigned int buttons;
    unsigned int device;                /* the jumpers, 0 to 3 */

    uint64_t spi_done;
    uint64_t timer1_next;
    uint64_t timer2_overflow;
    uint64_t eeprom_done;
    int spi_active;
    uint8_t spi_in;

    /* fast serial bus of the C128, a byte in each direction */
    uint8_t fast_in;
    uint8_t fast_out;
    int fast_in_edges;
    int fast_out_bits;
    unsigned int fast_low;
    uint64_t fast_next;
    uint64_t fast_out_time;

    uint32_t card_sectors;
    int card_read_only;
    int card_new;                       /* not initialised since it was inserted */
    uint8_t sd_cmd[6];
    uint8_t sd_answer[600];
    uint8_t sd_block[SD2IEC_SECTOR_SIZE + 2];
    int sd_cmdlen;
    int sd_answerlen;
    int sd_answerpos;
    int sd_idle;
    int sd_acmd;
    int sd_blocklen;
    unsigned int sd_state;
    uint32_t sd_sector;

    uint8_t lcd_ddram[128];
    uint8_t lcd_cgram[64];
    uint8_t lcd_addr;
    uint8_t lcd_nibble;
    uint8_t lcd_out;
    int lcd_in_cgram;
    int lcd_4bit;
    int lcd_control;                    /* 4: display on, 2: cursor, 1: blinking block */
    int lcd_second;                     /* second nibble of a byte */
    int lcd_type;                       /* SD2IEC_LCD_ */
    int lcd_table;                      /* the ST7036 has a second instruction table */
    int lcd_in_icons;                   /* and a RAM for icons, it does not show any here */
    uint8_t lcd_icons[16];
    uint8_t lcd_contrast;
    uint64_t lcd_ready;                 /* busy until then */

    int i2c_scl;                        /* the line as the AVR sets it */
    int i2c_sda;                        /* the same for the data */
    int i2c_low;                        /* the chip pulls SDA */
    int i2c_state;
    int i2c_chip;
    int i2c_sending;                    /* the chip sends this byte */
    int i2c_bits;                       /* of this byte, the acknowledge is the ninth */
    uint8_t i2c_byte;
    uint8_t i2c_reg;
    uint8_t clock[0x100];               /* registers of the clock */
    uint8_t pwm[4];                     /* registers of the PWM chip */
    int clock_type;                     /* SD2IEC_CLOCK_ */
    int clock_written;                  /* in this transfer */
    int clock_set;                      /* it has its own time, not the one of the computer */
    int clock_day;                      /* from the calculated to the written day of the week */
    uint64_t clock_offset;              /* to the time of the computer in seconds */
};

/* The firmware did something that it must not do, it stops at the end of the instruction */
static void crash(sd2iec_board_t *b, const char *text, unsigned int value)
{
    if (!b->crash[0]) {
        snprintf(b->crash, sizeof(b->crash), "%s %04x, PC %05x", text, value, (unsigned int)b->pc * 2);
    }
}

/* ------------------------------------------------------------------------- */
/*  Pins                                                                     */
/* ------------------------------------------------------------------------- */

static int pulls(sd2iec_board_t *b, pin_t pin)
{
    return b->mem[DDR(pin.port)] & ~b->mem[PORT(pin.port)] & pin.mask;
}

/* The clock of the CPU now, petSD+ divides it for the IEC bus */
static unsigned int mhz(sd2iec_board_t *b)
{
    return b->board->mhz >> (b->mem[CLKPR] & 3);
}

/* The PWM chip of the petSD+ also selects the bus, but the cbmSD-mini has none. Both divide the clock for IEC. */
static int uses_ieee(sd2iec_board_t *b)
{
    return (b->board->flags & PETSD) && !b->mem[CLKPR];
}

static int out_pulls(sd2iec_board_t *b, pin_t pin)
{
    if (uses_ieee(b)) {
        return 0;
    }
    return b->board->flags & OUT_INVERTED ? b->mem[DDR(pin.port)] & b->mem[PORT(pin.port)] & pin.mask : pulls(b, pin);
}

static uint8_t port_level(sd2iec_board_t *b, int port)
{
    uint8_t ddr = b->mem[DDR(port)];
    uint8_t in = b->input[port];

    const lcd_t *l = b->board->lcd;

    if (l->rw.mask && port == l->data_port && (b->mem[PORT(l->rw.port)] & l->rw.mask)
        && (b->mem[PORT(l->e.port)] & l->e.mask)) {
        in = (in & ~(0x0f << l->data_shift)) | (b->lcd_second ? b->lcd_out & 0x0f : b->lcd_out >> 4) << l->data_shift;
    }
    if (b->i2c_low && port == b->board->sda.port) {
        in &= ~b->board->sda.mask;
    }
    return (ddr & b->mem[PORT(port)]) | (~ddr & in);
}

/* Set the interrupt flag of INTn if EICRA selects this edge */
static void edge(sd2iec_board_t *b, int n, int high)
{
    int sense = b->mem[EICRA] >> (2 * n) & 3;

    if (high ? sense & 1 : sense != 3) {
        b->mem[EIFR] |= 1 << n;
    }
}

/* Set the interrupt flags after a change of a port */
static void port_changed(sd2iec_board_t *b, int port)
{
    uint8_t now = port_level(b, port);
    uint8_t changed = now ^ b->level[port];

    b->level[port] = now;
    if (changed & b->mem[port == PORT_D ? PCMSK3 : PCMSK0 + port]) {
        b->mem[PCIFR] |= 1 << port;
    }
    if (port == PORT_D && (changed & 4)) {
        edge(b, 0, now & 4);
    }
    if (port == PORT_D && (changed & 8)) {
        edge(b, 1, now & 8);
    }
    if (port == PORT_B && (changed & 4)) {
        edge(b, 2, now & 4);
    }
}

static void input_low(sd2iec_board_t *b, pin_t pin, int low)
{
    if (low) {
        b->input[pin.port] &= ~pin.mask;
    }
}

/* Something outside of the AVR has changed */
static void inputs_changed(sd2iec_board_t *b)
{
    const board_t *board = b->board;
    unsigned int low = b->bus_low | b->fast_low;
    int port;

    memset(b->input, 0xff, sizeof(b->input));
    if (uses_ieee(b)) {
        b->input[PORT_A] = ~(low >> SD2IEC_IEEE_DATA_SHIFT) | 0x80;
        input_low(b, ieee_d7, low >> SD2IEC_IEEE_DATA_SHIFT & 0x80);
        input_low(b, ieee_atn, low & SD2IEC_IEEE_ATN);
        input_low(b, ieee_eoi, low & SD2IEC_IEEE_EOI);
        input_low(b, ieee_dav, low & SD2IEC_IEEE_DAV);
        input_low(b, ieee_nrfd, low & SD2IEC_IEEE_NRFD);
        input_low(b, ieee_ndac, low & SD2IEC_IEEE_NDAC);
    } else {
        input_low(b, board->atn, low & SD2IEC_ATN);
        input_low(b, board->data, low & SD2IEC_DATA);
        input_low(b, board->clk, low & SD2IEC_CLK);
        input_low(b, board->srq, low & SD2IEC_SRQ);
    }
    input_low(b, board->no_card, b->card_sectors != 0);
    input_low(b, board->read_only, !b->card_read_only);
    input_low(b, board->address1, b->device & 1);
    input_low(b, board->address2, b->device & 2);
    input_low(b, board->next, b->buttons & SD2IEC_BUTTON_NEXT);
    input_low(b, board->prev, b->buttons & SD2IEC_BUTTON_PREV);
    for (port = 0; port < PORTS; port++) {
        port_changed(b, port);
    }
}

unsigned int sd2iec_board_pulls(sd2iec_board_t *b)
{
    const board_t *board = b->board;
    uint8_t data;

    if (uses_ieee(b)) {                 /* TE selects the direction of the bus drivers */
        if (!(b->mem[DDR(ieee_te.port)] & b->mem[PORT(ieee_te.port)] & ieee_te.mask)) {
            return (pulls(b, ieee_nrfd) ? SD2IEC_IEEE_NRFD : 0) | (pulls(b, ieee_ndac) ? SD2IEC_IEEE_NDAC : 0);
        }
        data = (b->mem[DDR(PORT_A)] & ~b->mem[PORT(PORT_A)] & 0x7f) | (pulls(b, ieee_d7) ? 0x80 : 0);
        return (pulls(b, ieee_eoi) ? SD2IEC_IEEE_EOI : 0) | (pulls(b, ieee_dav) ? SD2IEC_IEEE_DAV : 0)
               | (unsigned int)data << SD2IEC_IEEE_DATA_SHIFT;
    }
    return (pulls(b, board->atn) ? SD2IEC_ATN : 0) | (out_pulls(b, board->data_out) ? SD2IEC_DATA : 0)
           | (out_pulls(b, board->clk_out) ? SD2IEC_CLK : 0) | (pulls(b, board->srq) ? SD2IEC_SRQ : 0);
}

/* ------------------------------------------------------------------------- */
/*  Fast serial bus: the CIA of the computer has whole bytes, the AVR edges  */
/* ------------------------------------------------------------------------- */

/* The computer has sent a byte, give it to the AVR with 4 us for each half of a bit */
void sd2iec_board_fast_byte(sd2iec_board_t *b, uint8_t value)
{
    if (b->board->srq.mask) {
        b->fast_in = value;
        b->fast_in_edges = 16;
        b->fast_next = b->cycles;
    }
}

static void fast_edge(sd2iec_board_t *b)
{
    b->fast_next = NEVER;
    b->fast_low = 0;
    if (b->fast_in_edges) {
        if (!(b->fast_in & 0x80)) {
            b->fast_low |= SD2IEC_DATA;
        }
        if (!(b->fast_in_edges & 1)) {
            b->fast_low |= SD2IEC_SRQ;
        } else {
            b->fast_in <<= 1;
        }
        b->fast_in_edges--;
        b->fast_next = b->cycles + 4 * mhz(b);
    }
    inputs_changed(b);
}

/* The AVR has released SRQ, the computer takes a bit */
static void fast_bit(sd2iec_board_t *b)
{
    if (b->cycles > b->fast_out_time + 100 * mhz(b)) {
        b->fast_out_bits = 0;
    }
    b->fast_out_time = b->cycles;
    b->fast_out = b->fast_out << 1 | !pulls(b, b->board->data);
    if (++b->fast_out_bits == 8) {
        b->fast_out_bits = 0;
        b->host.fast_byte(b->host.context, b->fast_out);
    }
}

/* ------------------------------------------------------------------------- */
/*  LCD, HD44780 or WS0010 with 4 data lines                                 */
/* ------------------------------------------------------------------------- */

static uint8_t *lcd_cell(sd2iec_board_t *b)
{
    if (b->lcd_in_icons) {
        return &b->lcd_icons[b->lcd_addr & 15];
    }
    return b->lcd_in_cgram ? &b->lcd_cgram[b->lcd_addr & 63] : &b->lcd_ddram[b->lcd_addr & 127];
}

static void lcd_write(sd2iec_board_t *b, int rs, uint8_t data)
{
    b->lcd_ready = b->cycles + (!rs && data < 4 ? 1520 : 37) * mhz(b);
    if (rs) {
        *lcd_cell(b) = data;
        b->lcd_addr = (b->lcd_addr + 1) & 127;
    } else if (data & 0x80) {           /* set DDRAM address */
        b->lcd_addr = data & 127;
        b->lcd_in_cgram = b->lcd_in_icons = 0;
    } else if (b->lcd_table && (data & 0x70) == 0x40) {         /* set icon address */
        b->lcd_addr = data & 15;
        b->lcd_in_cgram = b->lcd_in_icons = 1;
    } else if (b->lcd_table && (data & 0x70) == 0x50) {         /* booster and contrast */
        b->lcd_contrast = (uint8_t)((data & 3) << 4 | (b->lcd_contrast & 15));
    } else if (b->lcd_table && (data & 0x70) == 0x70) {
        b->lcd_contrast = (b->lcd_contrast & 0x30) | (data & 15);
    } else if (b->lcd_table && (data & 0x40)) {                 /* voltage follower */
    } else if (data & 0x40) {           /* set CGRAM address */
        b->lcd_addr = data & 63;
        b->lcd_in_cgram = 1;
        b->lcd_in_icons = 0;
    } else if (data & 0x20) {           /* function set */
        b->lcd_4bit = !(data & 0x10);
        b->lcd_table = b->lcd_type == SD2IEC_LCD_ST7036 && (data & 3) == 1;
    } else if (data & 0x10) {           /* shift, power of the WS0010 */
    } else if (data & 0x08) {
        b->lcd_control = data & 0x07;
    } else if (data == 1) {
        memset(b->lcd_ddram, ' ', sizeof(b->lcd_ddram));
        b->lcd_addr = 0;
        b->lcd_in_cgram = b->lcd_in_icons = 0;
    } else if (data == 2 || data == 3) {
        b->lcd_addr = 0;
    }
}

static void lcd_enable(sd2iec_board_t *b, int e)
{
    const lcd_t *l = b->board->lcd;
    int rs = b->mem[PORT(l->rs.port)] & l->rs.mask;
    int rw = b->mem[PORT(l->rw.port)] & l->rw.mask;
    uint8_t data = (b->mem[PORT(l->data_port)] >> l->data_shift & 0x0f) << 4;

    if (rw) {
        if (e) {
            if (!b->lcd_second) {
                b->lcd_out = rs ? *lcd_cell(b) : b->lcd_addr | (b->cycles < b->lcd_ready ? 0x80 : 0);
            }
        } else {
            if (b->lcd_second && rs) {
                b->lcd_addr = (b->lcd_addr + 1) & 127;
            }
            b->lcd_second = !b->lcd_second;
        }
    } else if (!e) {
        if (!b->lcd_4bit) {
            lcd_write(b, rs, data);
            b->lcd_second = 0;
        } else if (!b->lcd_second) {
            b->lcd_nibble = data;
            b->lcd_second = 1;
        } else {
            lcd_write(b, rs, b->lcd_nibble | data >> 4);
            b->lcd_second = 0;
        }
    }
}

/* Line 3 and 4 continue line 1 and 2 */
static int lcd_address(sd2iec_board_t *b, int line, int column)
{
    return 0x40 * (line & 1) + (line >> 1) * b->board->lcd->columns + column;
}

int sd2iec_board_display(sd2iec_board_t *b, char text[SD2IEC_LCD_LINES][SD2IEC_LCD_COLUMNS + 1])
{
    const lcd_t *l = b->board->lcd;
    int line;
    int column;

    memset(text, 0, SD2IEC_LCD_LINES * (SD2IEC_LCD_COLUMNS + 1));
    for (line = 0; (b->lcd_control & 4) && line < l->lines; line++) {
        for (column = 0; column < l->columns; column++) {
            int address = lcd_address(b, line, column);
            uint8_t c = b->lcd_ddram[address];

            text[line][column] = c >= 0x20 && c < 0x7f ? (char)c : (c < 8 ? '*' : '?');
            if ((b->lcd_control & 3) && address == b->lcd_addr && !b->lcd_in_cgram) {
                text[line][column] = '_';
            }
        }
    }
    return l->lines;
}

/* The characters from 0x80 differ between the displays, they are a block */
void sd2iec_board_display_dots(sd2iec_board_t *b, drive_display_t *display)
{
    const lcd_t *l = b->board->lcd;
    int blink = (b->lcd_control & 1) && (b->cycles / (400000 * mhz(b)) & 1);
    int line;
    int column;
    int row;

    display->type = l->type;
    display->lines = l->lines;
    display->columns = l->columns;
    display->brightness = b->board->chips & CHIP_PWM ? 255 - b->pwm[PWM_BRIGHTNESS] : 255;
    if (b->board->chips & CHIP_PWM) {
        display->contrast = b->pwm[PWM_CONTRAST] < 18 ? b->pwm[PWM_CONTRAST] : 18;
        display->contrast_normal = 2;
        display->contrast_max = 18;
    } else if (b->lcd_type == SD2IEC_LCD_ST7036) {
        display->contrast = b->lcd_contrast;
        display->contrast_normal = 35;
        display->contrast_max = 63;
    }
    for (line = 0; (b->lcd_control & 4) && line < l->lines; line++) {
        for (column = 0; column < l->columns; column++) {
            int address = lcd_address(b, line, column);
            int cursor = address == b->lcd_addr && !b->lcd_in_cgram;
            uint8_t c = b->lcd_ddram[address];

            for (row = 0; row < 8; row++) {
                display->dots[line][column][row] = c < 0x10 ? b->lcd_cgram[(c & 7) * 8 + row] & 0x1f
                                                   : c < 0x20 ? 0
                                                   : c < 0x80 ? sd2iec_font[c - 0x20][row] : 0x1f;
                if (cursor && (blink || (row == 7 && (b->lcd_control & 2)))) {
                    display->dots[line][column][row] = 0x1f;
                }
            }
        }
    }
}

/* ------------------------------------------------------------------------- */
/*  I2C bus                                                                  */
/* ------------------------------------------------------------------------- */

static uint8_t to_bcd(int value)
{
    return (uint8_t)(value / 10 << 4 | value % 10);
}

static int from_bcd(uint8_t value)
{
    return (value >> 4) * 10 + (value & 15);
}

#define DAY     (24 * 60 * 60)
#define CENTURY (36525ULL * DAY)

static int month_days(int year, int month)
{
    static const uint8_t days[] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };

    return days[month] + (month == 1 && year % 4 == 0);
}

/* A transfer sees the time of its start. After it was set the clock knows no time zone or summer time. */
static void clock_read(sd2iec_board_t *b)
{
    time_t now = time(NULL);
    uint64_t value = ((uint64_t)now + b->clock_offset) % CENTURY;       /* seconds since 2000 */
    const struct tm *host = localtime(&now);
    struct tm tm;

    memset(&tm, 0, sizeof(tm));
    if (b->clock_set) {
        tm.tm_sec = (int)(value % 60);
        tm.tm_min = (int)(value / 60 % 60);
        tm.tm_hour = (int)(value / 3600 % 24);
        tm.tm_mday = (int)(value / DAY);
        tm.tm_wday = (tm.tm_mday + 6 + b->clock_day) % 7;               /* it began with a Saturday */
        while (tm.tm_mday >= month_days(tm.tm_year, tm.tm_mon)) {
            tm.tm_mday -= month_days(tm.tm_year, tm.tm_mon);
            if (++tm.tm_mon == 12) {
                tm.tm_mon = 0;
                tm.tm_year++;
            }
        }
        tm.tm_mday++;
    } else if (host != NULL) {
        tm = *host;
    }
    if (b->clock_type != SD2IEC_CLOCK_PCF8583) {
        b->clock[0] = to_bcd(tm.tm_sec);
        b->clock[1] = to_bcd(tm.tm_min);
        b->clock[2] = to_bcd(tm.tm_hour);
        b->clock[3] = (uint8_t)(tm.tm_wday + 1);
        b->clock[4] = to_bcd(tm.tm_mday);
        b->clock[5] = to_bcd(tm.tm_mon + 1);
        b->clock[6] = to_bcd(tm.tm_year % 100);
        return;
    }
    b->clock[PCF_TIME] = to_bcd(tm.tm_sec);
    b->clock[PCF_TIME + 1] = to_bcd(tm.tm_min);
    b->clock[PCF_TIME + 2] = to_bcd(tm.tm_hour);
    b->clock[PCF_TIME + 3] = (uint8_t)((tm.tm_year & 3) << 6 | to_bcd(tm.tm_mday));
    b->clock[PCF_TIME + 4] = (uint8_t)(tm.tm_wday << 5 | to_bcd(tm.tm_mon + 1));
    if (!b->clock_set) {
        int year = tm.tm_year + 1900;

        b->clock[PCF_YEAR] = (uint8_t)year;
        b->clock[PCF_YEAR + 1] = (uint8_t)(year >> 8);
        b->clock[PCF_YEAR + 2] = (uint8_t)~year;
        b->clock[PCF_YEAR + 3] = (uint8_t)(~year >> 8);
    }
}

/* The clock of the computer stays as it is */
static void clock_write(sd2iec_board_t *b)
{
    int pcf = b->clock_type == SD2IEC_CLOCK_PCF8583;
    const uint8_t *time_regs = b->clock + (pcf ? PCF_TIME : 0);
    const uint8_t *date = time_regs + (pcf ? 3 : 4);
    int year = from_bcd(date[2]) % 100;
    int month = from_bcd(date[1] & 0x1f);
    int days;
    int i;

    if (pcf) {                          /* the next year that fits, as the firmware does it */
        year = (b->clock[PCF_YEAR] | b->clock[PCF_YEAR + 1] << 8) % 100;
        year = (year + (((date[0] >> 6) - year) & 3)) % 100;
    }
    days = year * 365 + (year + 3) / 4 + from_bcd(date[0] & 0x3f) - 1;

    for (i = 0; i < month - 1 && i < 12; i++) {
        days += month_days(year, i);
    }
    b->clock_day = ((pcf ? date[1] >> 5 : time_regs[3] + 6) + 7 - (days + 6) % 7) % 7;
    b->clock_offset = (uint64_t)days * DAY + (uint64_t)from_bcd(time_regs[2] & 0x3f) * 3600
                      + (uint64_t)from_bcd(time_regs[1] & 0x7f) * 60 + (uint64_t)from_bcd(time_regs[0] & 0x7f)
                      - (uint64_t)time(NULL);
    b->clock_set = 1;
}

/* Returns if a chip has this address */
static int i2c_select(sd2iec_board_t *b, uint8_t address)
{
    int clock = b->clock_type == SD2IEC_CLOCK_NONE ? -1 : b->clock_type == SD2IEC_CLOCK_PCF8583 ? PCF_ADDRESS : DS_ADDRESS;

    b->i2c_chip = address == clock ? CHIP_CLOCK : address == PWM_ADDRESS ? CHIP_PWM : 0;
    b->i2c_chip &= b->board->chips;
    return b->i2c_chip;
}

/* The number of registers, the next one is the first again */
static int clock_size(sd2iec_board_t *b)
{
    return b->clock_type == SD2IEC_CLOCK_DS1307 ? DS1307_SIZE : b->clock_type == SD2IEC_CLOCK_DS3231 ? DS3231_SIZE : 0x100;
}

static uint8_t i2c_read(sd2iec_board_t *b)
{
    uint8_t reg = b->i2c_reg++;

    if (b->i2c_chip == CHIP_CLOCK) {
        return b->clock[reg % clock_size(b)];
    }
    return PWM_VERSION;                 /* from each register */
}

static void i2c_write(sd2iec_board_t *b, uint8_t value)
{
    uint8_t reg = b->i2c_reg++;

    if (b->i2c_chip == CHIP_CLOCK) {
        reg %= clock_size(b);
        if (b->clock_type == SD2IEC_CLOCK_DS3231 && reg >= DS3231_TEMP) {
            return;
        }
        b->clock[reg] = value;
        b->clock_written |= b->clock_type != SD2IEC_CLOCK_PCF8583 ? reg < DS_TIME
                            : (reg >= PCF_TIME && reg < PCF_TIME + 5) || reg == PCF_YEAR + 1;
    } else if (reg < sizeof(b->pwm)) {
        b->pwm[reg] = value;
    }
}

/* All 8 bits are there. Returns the acknowledge. */
static int i2c_received(sd2iec_board_t *b)
{
    switch (b->i2c_state) {
        case I2C_ADDRESS:
            if (!i2c_select(b, b->i2c_byte & 0xfe)) {
                b->i2c_state = I2C_IDLE;
                return 0;
            }
            b->i2c_state = b->i2c_byte & 1 ? I2C_READ : I2C_REGISTER;
            return 1;
        case I2C_REGISTER:
            b->i2c_reg = b->i2c_byte;
            b->i2c_state = I2C_WRITE;
            return 1;
        case I2C_WRITE:
            i2c_write(b, b->i2c_byte);
            return 1;
    }
    return 0;
}

static void i2c_end(sd2iec_board_t *b)
{
    if (b->clock_written) {
        clock_write(b);
        b->clock_written = 0;
    }
    b->i2c_state = I2C_IDLE;
    b->i2c_bits = b->i2c_low = b->i2c_sending = 0;
}

/* The AVR has changed a line */
static void i2c_changed(sd2iec_board_t *b)
{
    int scl = !pulls(b, b->board->scl);
    int sda = !pulls(b, b->board->sda);
    int scl_changed = scl != b->i2c_scl;
    int sda_changed = sda != b->i2c_sda;

    b->i2c_scl = scl;
    b->i2c_sda = sda;
    if (!scl_changed) {
        if (scl && sda_changed) {       /* stop, or start if SDA is low now */
            i2c_end(b);
            if (!sda) {
                clock_read(b);
                b->i2c_state = I2C_ADDRESS;
            }
        }
        return;
    }
    if (b->i2c_state == I2C_IDLE) {
        if (!scl) {
            b->i2c_low = 0;
        }
        return;
    }
    if (scl) {
        b->i2c_bits++;
        if (!b->i2c_sending && b->i2c_bits <= 8) {
            b->i2c_byte = b->i2c_byte << 1 | sda;
        } else if (b->i2c_sending && b->i2c_bits == 9 && sda) {
            b->i2c_state = I2C_IDLE;    /* the AVR does not want more */
        }
        return;
    }
    if (b->i2c_bits == 8) {             /* the acknowledge comes from the receiver */
        b->i2c_low = !b->i2c_sending && i2c_received(b);
        return;
    }
    if (b->i2c_bits >= 9) {
        b->i2c_bits = 0;
        b->i2c_sending = b->i2c_state == I2C_READ;
        if (b->i2c_sending) {
            b->i2c_byte = i2c_read(b);
        }
    }
    b->i2c_low = b->i2c_sending && !(b->i2c_byte & 0x80 >> b->i2c_bits);
}

/* ------------------------------------------------------------------------- */
/*  SDHC card on SPI                                                         */
/* ------------------------------------------------------------------------- */

static uint16_t crc16(const uint8_t *p, int n)
{
    uint16_t crc = 0;
    int i;

    while (n--) {
        crc ^= *p++ << 8;
        for (i = 0; i < 8; i++) {
            crc = crc & 0x8000 ? crc << 1 ^ 0x1021 : crc << 1;
        }
    }
    return crc;
}

static void sd_put(sd2iec_board_t *b, uint8_t byte)
{
    b->sd_answer[b->sd_answerlen++] = byte;
}

static void sd_put_data(sd2iec_board_t *b, const uint8_t *data, int len)
{
    uint16_t crc = crc16(data, len);

    sd_put(b, 0xff);
    sd_put(b, 0xfe);
    memcpy(b->sd_answer + b->sd_answerlen, data, len);
    b->sd_answerlen += len;
    sd_put(b, crc >> 8);
    sd_put(b, crc & 0xff);
}

static void sd_command(sd2iec_board_t *b)
{
    uint8_t reg[16] = { 0 };
    uint32_t size;
    uint8_t data[SD2IEC_SECTOR_SIZE];
    uint32_t arg = (uint32_t)b->sd_cmd[1] << 24 | b->sd_cmd[2] << 16 | b->sd_cmd[3] << 8 | b->sd_cmd[4];
    int command = b->sd_cmd[0] & 63;
    int acmd = b->sd_acmd;

    b->sd_acmd = 0;
    b->sd_answerlen = b->sd_answerpos = 0;
    sd_put(b, 0xff);

    if (b->card_new && (command == 17 || command == 24)) {
        sd_put(b, 0x40);
        return;
    }

    switch (command) {
        case 0:                         /* GO_IDLE_STATE */
            b->sd_idle = 1;
            b->card_new = 0;
            sd_put(b, 1);
            break;
        case 1:                         /* SEND_OP_COND */
            b->sd_idle = 0;
            sd_put(b, 0);
            break;
        case 8:                         /* SEND_IF_COND */
            sd_put(b, 1);
            sd_put(b, 0);
            sd_put(b, 0);
            sd_put(b, b->sd_cmd[3] & 15);
            sd_put(b, b->sd_cmd[4]);
            break;
        case 9:                         /* SEND_CSD, the size in units of 1024 sectors, 0 is one of them */
            size = b->card_sectors / 1024;
            if (size > 0) {
                size--;
            }
            reg[0] = 0x40;              /* version 2, the one of an SDHC card */
            reg[7] = (uint8_t)(size >> 16);
            reg[8] = (uint8_t)(size >> 8);
            reg[9] = (uint8_t)size;
            sd_put(b, 0);
            sd_put_data(b, reg, sizeof(reg));
            break;
        case 10:                        /* SEND_CID */
            sd_put(b, 0);
            sd_put_data(b, reg, sizeof(reg));
            break;
        case 16:                        /* SET_BLOCKLEN */
        case 59:                        /* CRC_ON_OFF */
            sd_put(b, b->sd_idle);
            break;
        case 17:                        /* READ_SINGLE_BLOCK */
            if (arg >= b->card_sectors || b->host.card_read(b->host.context, arg, data) < 0) {
                sd_put(b, 0x40);
                break;
            }
            sd_put(b, 0);
            sd_put_data(b, data, sizeof(data));
            break;
        case 24:                        /* WRITE_BLOCK */
            if (arg >= b->card_sectors) {
                sd_put(b, 0x40);
                break;
            }
            sd_put(b, 0);
            b->sd_sector = arg;
            b->sd_blocklen = 0;
            b->sd_state = SD_TOKEN;
            break;
        case 41:                        /* SD_SEND_OP_COND */
            if (acmd) {
                b->sd_idle = 0;
            }
            sd_put(b, acmd ? 0 : 4);
            break;
        case 55:                        /* APP_CMD */
            b->sd_acmd = 1;
            sd_put(b, b->sd_idle);
            break;
        case 58:                        /* READ_OCR, bit 30: SDHC */
            sd_put(b, b->sd_idle);
            sd_put(b, 0xc0);
            sd_put(b, 0xff);
            sd_put(b, 0x80);
            sd_put(b, 0);
            break;
        default:
            sd_put(b, 4);
            break;
    }
}

static void sd_block_end(sd2iec_board_t *b)
{
    uint16_t crc = crc16(b->sd_block, SD2IEC_SECTOR_SIZE);
    int answer = 0x05;                  /* accepted */

    b->sd_answerlen = b->sd_answerpos = 0;
    b->sd_state = SD_COMMAND;
    if (b->sd_block[SD2IEC_SECTOR_SIZE] != crc >> 8 || b->sd_block[SD2IEC_SECTOR_SIZE + 1] != (crc & 0xff)) {
        answer = 0x0b;                  /* wrong CRC */
    } else if (b->card_read_only || b->host.card_write(b->host.context, b->sd_sector, b->sd_block) < 0) {
        answer = 0x0d;                  /* write error */
    }
    sd_put(b, answer);
    sd_put(b, 0);                       /* busy */
    sd_put(b, 0);
    sd_put(b, 0xff);
}

static void sd_deselect(sd2iec_board_t *b)
{
    b->sd_cmdlen = b->sd_answerlen = b->sd_answerpos = 0;
    b->sd_state = SD_COMMAND;
}

/* Exchange one byte */
static uint8_t sd_exchange(sd2iec_board_t *b, uint8_t out)
{
    uint8_t in = 0xff;

    if (!b->card_sectors || !pulls(b, b->board->card_select)) {
        return 0xff;
    }
    if (b->sd_answerpos < b->sd_answerlen) {
        in = b->sd_answer[b->sd_answerpos++];
    } else if (b->sd_state == SD_TOKEN) {
        if (out == 0xfe) {
            b->sd_state = SD_DATA;
        }
        return 0xff;
    } else if (b->sd_state == SD_DATA) {
        b->sd_block[b->sd_blocklen++] = out;
        if (b->sd_blocklen == sizeof(b->sd_block)) {
            sd_block_end(b);
        }
        return 0xff;
    }

    if (b->sd_state == SD_COMMAND && (b->sd_cmdlen || (out & 0xc0) == 0x40)) {
        b->sd_cmd[b->sd_cmdlen++] = out;
        if (b->sd_cmdlen == sizeof(b->sd_cmd)) {
            b->sd_cmdlen = 0;
            sd_command(b);
        }
    }
    return in;
}

/* ------------------------------------------------------------------------- */
/*  I/O registers                                                            */
/* ------------------------------------------------------------------------- */

static uint64_t timer1_period(sd2iec_board_t *b)
{
    return ((b->mem[OCR1AL] | b->mem[OCR1AH] << 8) + 1) * (uint64_t)64;
}

static uint8_t read_io(sd2iec_board_t *b, uint16_t addr)
{
    uint8_t val = b->mem[addr];

    if (addr >= PINA && addr <= PORTD) {
        return (addr - PINA) % 3 ? val : port_level(b, (addr - PINA) / 3);
    }
    switch (addr) {
        case SPSR:
            return (val & 1) | (b->spi_active && b->cycles >= b->spi_done ? 0x80 : 0);
        case SPDR:
            if (b->cycles >= b->spi_done) {
                b->spi_active = 0;
            }
            return b->spi_in;
        case TIFR2:
            if (b->timer2_overflow && b->cycles >= b->timer2_overflow) {
                val = b->mem[TIFR2] |= 1;
            }
            return val;
        case EECR:
            return val | (b->cycles < b->eeprom_done ? 2 : 0);
        case UCSR0A:                    /* always ready to send */
            return 0x60;
    }
    return val;
}

static uint8_t read_mem(sd2iec_board_t *b, uint16_t addr)
{
    if (addr > RAMEND) {
        crash(b, "read from", addr);
        return 0xff;
    }
    return addr >= 0x20 && addr <= 0xff ? read_io(b, addr) : b->mem[addr];
}

/* A write to PINx, DDRx or PORTx */
static void write_port(sd2iec_board_t *b, uint16_t addr, uint8_t val)
{
    const board_t *board = b->board;
    const lcd_t *l = board->lcd;
    int port = (addr - PINA) / 3;
    int selected = pulls(b, board->card_select);
    int srq = pulls(b, board->srq);
    uint8_t old = b->mem[PORT(port)];

    if ((addr - PINA) % 3) {
        b->mem[addr] = val;
    } else {
        b->mem[PORT(port)] ^= val;      /* writing a pin toggles the port */
    }
    if (selected && !pulls(b, board->card_select)) {
        sd_deselect(b);
    }
    if (srq && !pulls(b, board->srq)) {
        fast_bit(b);
    }
    if (port == l->e.port && ((old ^ b->mem[PORT(port)]) & l->e.mask)) {
        lcd_enable(b, b->mem[PORT(port)] & l->e.mask);
    }
    if (board->chips && port == board->scl.port) {
        i2c_changed(b);
    }
    port_changed(b, port);
}

/* The buttons of petSD+ make a voltage. The values are from the middle of the ranges in its firmware. */
static unsigned int adc_buttons(sd2iec_board_t *b)
{
    static const uint16_t values[8] = {
        570, 652, 616, 706, 774, 930, 846, 1010         /* +1: Next, +2: Prev, +4: Select */
    };

    return values[b->buttons & 7];
}

static void write_io(sd2iec_board_t *b, uint16_t addr, uint8_t val)
{
    static const uint16_t prescaler2[] = { 0, 1, 8, 32, 64, 128, 256, 1024 };
    uint8_t *mem = b->mem;
    unsigned int n;

    if (addr >= PINA && addr <= PORTD) {
        write_port(b, addr, val);
        return;
    }
    switch (addr) {
        case SREG:                      /* like sei, gcc needs it to change SP */
            if (val & ~mem[SREG] & FI) {
                b->irq_delay = 1;
            }
            mem[SREG] = val;
            break;
        case SPDR:
            if (!(mem[SPCR] & 0x40) || (b->spi_active && b->cycles < b->spi_done)) {
                break;                  /* SPI is off or busy, the AVR ignores the byte */
            }
            n = (mem[SPCR] & 3) == 3 ? 128 : 4 << 2 * (mem[SPCR] & 3);
            if (mem[SPSR] & 1) {
                n /= 2;
            }
            b->spi_in = sd_exchange(b, val);
            b->spi_active = 1;
            b->spi_done = b->cycles + 8 * n;
            break;
        case SPSR:
            mem[SPSR] = val & 1;
            break;
        case TIFR2:                     /* writing 1 clears a flag */
            if ((val & 1) && b->timer2_overflow && b->cycles >= b->timer2_overflow) {
                b->timer2_overflow = 0;
            }
            mem[addr] &= ~val;
            break;
        case TIFR1:
        case PCIFR:
        case EIFR:
            mem[addr] &= ~val;
            break;
        case TCCR2B:
            mem[addr] = val;
            if (!(val & 7)) {
                b->timer2_overflow = 0;
            }
            break;
        case TCNT2:
            n = prescaler2[mem[TCCR2B] & 7];
            b->timer2_overflow = n ? b->cycles + (256 - val) * (uint64_t)n : 0;
            break;
        case ADCSRA:
            if ((val & 0xc0) == 0xc0) { /* the result is there at once */
                n = adc_buttons(b);
                mem[ADCL] = n & 0xff;
                mem[ADCH] = n >> 8;
            }
            mem[ADCSRA] = val & ~0x40;
            break;
        case CLKPR:
            if (!(val & 0x80)) {
                mem[CLKPR] = val & 3;
                inputs_changed(b);
            }
            break;
        case OCR1AL:
            mem[addr] = val;
            b->timer1_next = b->cycles + timer1_period(b);
            break;
        case EECR:
            n = (mem[EEARL] | mem[EEARH] << 8) % SD2IEC_EEPROM_SIZE;
            if (val & 1) {
                mem[EEDR] = b->eeprom[n];
            }
            if ((val & 2) && (mem[EECR] & 4)) {
                b->eeprom[n] = mem[EEDR];
                b->host.eeprom_changed(b->host.context);
                b->eeprom_done = b->cycles + 3400 * mhz(b);
                val &= ~4;
            }
            mem[EECR] = val & ~3;
            break;
        default:
            mem[addr] = val;
            break;
    }
}

static void write_mem(sd2iec_board_t *b, uint16_t addr, uint8_t val)
{
    if (addr > RAMEND) {
        crash(b, "write to", addr);
    } else if (addr >= 0x20 && addr <= 0xff) {
        write_io(b, addr, val);
    } else {
        b->mem[addr] = val;
    }
}

/* sbi and cbi do not touch the other bits of a flag register */
static void change_bit(sd2iec_board_t *b, uint16_t addr, uint8_t bit, int set)
{
    uint8_t val = b->mem[addr];

    if ((addr <= PORTD && (addr - PINA) % 3 == 0) || (addr >= 0x35 && addr <= EIFR)) {
        val = 0;
    }
    write_mem(b, addr, set ? val | bit : val & ~bit);
}

/* ------------------------------------------------------------------------- */
/*  CPU                                                                      */
/* ------------------------------------------------------------------------- */

static uint16_t reg16(sd2iec_board_t *b, int r)
{
    return b->mem[r] | b->mem[r + 1] << 8;
}

static void set_reg16(sd2iec_board_t *b, int r, uint16_t val)
{
    b->mem[r] = val & 0xff;
    b->mem[r + 1] = val >> 8;
}

static void push(sd2iec_board_t *b, uint8_t val)
{
    uint16_t sp = reg16(b, SPL);

    if (sp < 0x100 || sp > RAMEND) {
        crash(b, "stack overflow", sp);
        return;
    }
    b->mem[sp] = val;
    set_reg16(b, SPL, sp - 1);
}

static uint8_t pop(sd2iec_board_t *b)
{
    uint16_t sp = reg16(b, SPL) + 1;

    if (sp < 0x100 || sp > RAMEND) {
        crash(b, "stack underflow", sp);
        return 0;
    }
    set_reg16(b, SPL, sp);
    return b->mem[sp];
}

/* The start after a reset. The RAM keeps its content. */
static void reset(sd2iec_board_t *b)
{
    int port;

    memset(b->mem, 0, 0x100);
    set_reg16(b, SPL, RAMEND);
    b->pc = 0;
    b->sleeping = b->irq_delay = 0;
    b->spi_active = 0;
    b->timer1_next = b->timer2_overflow = b->eeprom_done = 0;
    b->fast_next = NEVER;
    b->fast_low = b->fast_in_edges = b->fast_out_bits = 0;
    sd_deselect(b);
    inputs_changed(b);
    for (port = 0; port < PORTS; port++) {
        b->level[port] = port_level(b, port);
    }
    b->mem[EIFR] = b->mem[PCIFR] = 0;
}

static void jump(sd2iec_board_t *b, uint32_t target)
{
    if (!target || target >= BOOTLOADER / 2) {
        reset(b);                       /* the firmware restarts this way */
    } else {
        b->pc = target;
    }
}

static void call(sd2iec_board_t *b, uint32_t target)
{
    push(b, b->pc & 0xff);
    push(b, b->pc >> 8 & 0xff);
    jump(b, target);
}

static void ret(sd2iec_board_t *b)
{
    uint32_t high = pop(b);

    jump(b, high << 8 | pop(b));
}

static uint16_t opcode(sd2iec_board_t *b, uint32_t addr)
{
    addr = addr * 2 & (SD2IEC_FLASH_SIZE - 1);
    return b->flash[addr] | b->flash[addr + 1] << 8;
}

static uint8_t flash_byte(sd2iec_board_t *b, uint32_t addr)
{
    return b->flash[addr & (SD2IEC_FLASH_SIZE - 1)];
}

static void skip(sd2iec_board_t *b)
{
    uint16_t op = opcode(b, b->pc);
    int two = (op & 0xfc0f) == 0x9000 || (op & 0xfe0c) == 0x940c;

    b->pc += 1 + two;
    b->cycles += 1 + two;
}

/* Set the flags in mask, S is N xor V */
static void set_flags(sd2iec_board_t *b, uint8_t mask, uint8_t f)
{
    if (!!(f & FN) != !!(f & FV)) {
        f |= FS;
    }
    b->mem[SREG] = (b->mem[SREG] & ~mask) | (f & mask);
}

static uint8_t flags_nz(uint8_t r)
{
    return (r ? 0 : FZ) | (r & 0x80 ? FN : 0);
}

static uint8_t add(sd2iec_board_t *b, uint8_t x, uint8_t y, uint8_t carry)
{
    uint8_t r = x + y + carry;
    uint8_t c = (x & y) | (y & ~r) | (~r & x);
    uint8_t v = (x & y & ~r) | (~x & ~y & r);

    set_flags(b, FC | FZ | FN | FV | FS | FH,
              flags_nz(r) | (c & 0x80 ? FC : 0) | (c & 8 ? FH : 0) | (v & 0x80 ? FV : 0));
    return r;
}

/* chain: with the carry, Z only stays set (cpc, sbc) */
static uint8_t sub(sd2iec_board_t *b, uint8_t x, uint8_t y, int chain)
{
    uint8_t r = x - y - (chain ? b->mem[SREG] & FC : 0);
    uint8_t c = (~x & y) | (y & r) | (r & ~x);
    uint8_t v = (x & ~y & ~r) | (~x & y & r);
    uint8_t f = flags_nz(r) | (c & 0x80 ? FC : 0) | (c & 8 ? FH : 0) | (v & 0x80 ? FV : 0);

    if (chain && !(b->mem[SREG] & FZ)) {
        f &= ~FZ;
    }
    set_flags(b, FC | FZ | FN | FV | FS | FH, f);
    return r;
}

static uint8_t logic(sd2iec_board_t *b, uint8_t r)
{
    set_flags(b, FZ | FN | FV | FS, flags_nz(r));
    return r;
}

static uint8_t shift_right(sd2iec_board_t *b, uint8_t r, int carry)
{
    uint8_t f = flags_nz(r) | (carry ? FC : 0);

    if (!!(f & FN) != !!carry) {
        f |= FV;
    }
    set_flags(b, FC | FZ | FN | FV | FS, f);
    return r;
}

static void mul_result(sd2iec_board_t *b, uint16_t r)
{
    set_reg16(b, 0, r);
    set_flags(b, FC | FZ, (r ? 0 : FZ) | (r & 0x8000 ? FC : 0));
    b->cycles++;
}

static void load_store(sd2iec_board_t *b, uint16_t op, uint16_t addr)
{
    int d = op >> 4 & 31;

    if (op & 0x200) {
        write_mem(b, addr, b->mem[d]);
    } else {
        b->mem[d] = read_mem(b, addr);
    }
    b->cycles++;
}

/* ld, st, lds, sts, lpm, elpm, push, pop: 1001 00xd dddd xxxx */
static int op_memory(sd2iec_board_t *b, uint16_t op)
{
    static const uint8_t pointer[4] = { 30, 0, 28, 26 };
    int d = op >> 4 & 31;
    int mode = op & 15;
    int r = pointer[mode >> 2];
    uint16_t addr;
    uint32_t z;

    if (mode == 0) {
        load_store(b, op, opcode(b, b->pc++));
    } else if (mode == 15) {
        if (op & 0x200) {
            push(b, b->mem[d]);
        } else {
            b->mem[d] = pop(b);
        }
        b->cycles++;
    } else if (mode >= 4 && mode <= 7) {
        if (op & 0x200) {
            return 0;
        }
        z = reg16(b, 30);
        if (mode & 2) {
            z |= (uint32_t)(b->mem[RAMPZ] & 1) << 16;
        }
        b->mem[d] = flash_byte(b, z);
        if (mode & 1) {
            z++;
            set_reg16(b, 30, z & 0xffff);
            if (mode & 2) {
                b->mem[RAMPZ] = z >> 16;
            }
        }
        b->cycles += 2;
    } else {
        if (!r || (mode & 3) == 3 || mode == 8) {
            return 0;
        }
        addr = reg16(b, r);
        if ((mode & 3) == 2) {
            set_reg16(b, r, --addr);
        }
        load_store(b, op, addr);
        if ((mode & 3) == 1) {
            set_reg16(b, r, addr + 1);
        }
    }
    return 1;
}

/* 1001 010x xxxx xxxx */
static int op_single(sd2iec_board_t *b, uint16_t op)
{
    int d = op >> 4 & 31;
    uint8_t x = b->mem[d];
    uint8_t bit = 1 << (op >> 4 & 7);
    uint32_t target;

    switch (op) {
        case 0x9508:                    /* ret */
            b->cycles += 3;
            ret(b);
            return 1;
        case 0x9518:                    /* reti */
            b->cycles += 3;
            b->mem[SREG] |= FI;
            b->irq_delay = 1;
            ret(b);
            return 1;
        case 0x9588:
            b->sleeping = 1;
            return 1;
        case 0x95a8:                    /* wdr */
            return 1;
        case 0x95c8:                    /* lpm r0 */
            b->mem[0] = flash_byte(b, reg16(b, 30));
            b->cycles += 2;
            return 1;
        case 0x95d8:                    /* elpm r0 */
            b->mem[0] = flash_byte(b, (uint32_t)(b->mem[RAMPZ] & 1) << 16 | reg16(b, 30));
            b->cycles += 2;
            return 1;
        case 0x9409:                    /* ijmp */
            b->cycles++;
            jump(b, reg16(b, 30));
            return 1;
        case 0x9509:                    /* icall */
            b->cycles += 2;
            call(b, reg16(b, 30));
            return 1;
    }
    if ((op & 0xff8f) == 0x9408) {      /* set a flag */
        b->mem[SREG] |= bit;
        if (bit == FI) {
            b->irq_delay = 1;
        }
        return 1;
    }
    if ((op & 0xff8f) == 0x9488) {      /* clear a flag */
        b->mem[SREG] &= ~bit;
        return 1;
    }
    if ((op & 0xfe0c) == 0x940c) {      /* jmp, call */
        target = (uint32_t)(op & 1) << 16 | opcode(b, b->pc++);
        b->cycles += op & 2 ? 3 : 2;
        if (op & 2) {
            call(b, target);
        } else {
            jump(b, target);
        }
        return 1;
    }

    switch (op & 15) {
        case 0:                         /* com */
            b->mem[d] = logic(b, ~x);
            b->mem[SREG] |= FC;
            break;
        case 1:                         /* neg */
            b->mem[d] = sub(b, 0, x, 0);
            break;
        case 2:                         /* swap */
            b->mem[d] = x << 4 | x >> 4;
            break;
        case 3:                         /* inc */
            b->mem[d] = x + 1;
            set_flags(b, FZ | FN | FV | FS, flags_nz(b->mem[d]) | (x == 0x7f ? FV : 0));
            break;
        case 5:                         /* asr */
            b->mem[d] = shift_right(b, x >> 1 | (x & 0x80), x & 1);
            break;
        case 6:                         /* lsr */
            b->mem[d] = shift_right(b, x >> 1, x & 1);
            break;
        case 7:                         /* ror */
            b->mem[d] = shift_right(b, x >> 1 | (b->mem[SREG] & FC) << 7, x & 1);
            break;
        case 10:                        /* dec */
            b->mem[d] = x - 1;
            set_flags(b, FZ | FN | FV | FS, flags_nz(b->mem[d]) | (x == 0x80 ? FV : 0));
            break;
        default:
            return 0;
    }
    return 1;
}

/* adiw, sbiw */
static void op_word(sd2iec_board_t *b, uint16_t op)
{
    int r = 24 + (op >> 4 & 3) * 2;
    uint16_t k = (op & 15) | (op >> 2 & 0x30);
    uint16_t x = reg16(b, r);
    uint16_t res;
    uint8_t f;

    if (op & 0x100) {
        res = x - k;
        f = (res & ~x & 0x8000 ? FC : 0) | (x & ~res & 0x8000 ? FV : 0);
    } else {
        res = x + k;
        f = (~res & x & 0x8000 ? FC : 0) | (~x & res & 0x8000 ? FV : 0);
    }
    set_reg16(b, r, res);
    set_flags(b, FC | FZ | FN | FV | FS, f | (res ? 0 : FZ) | (res & 0x8000 ? FN : 0));
    b->cycles++;
}

static int op_1001(sd2iec_board_t *b, uint16_t op)
{
    int io = 0x20 + (op >> 3 & 31);
    uint8_t bit = 1 << (op & 7);

    switch (op >> 9 & 7) {
        case 0:
        case 1:
            return op_memory(b, op);
        case 2:
            return op_single(b, op);
        case 3:
            op_word(b, op);
            return 1;
        case 4:
        case 5:
            if (op & 0x100) {           /* sbic, sbis */
                if (!!(read_mem(b, io) & bit) == !!(op & 0x200)) {
                    skip(b);
                }
            } else {                    /* cbi, sbi */
                change_bit(b, io, bit, op & 0x200);
                b->cycles++;
            }
            return 1;
    }
    return 0;
}

static int op_1111(sd2iec_board_t *b, uint16_t op)
{
    int d = op >> 4 & 31;
    uint8_t *mem = b->mem;
    uint8_t bit = 1 << (op & 7);

    if (!(op & 0x800)) {                /* branches */
        if (!!(mem[SREG] & bit) == !(op & 0x400)) {
            b->pc += (int8_t)(op >> 2 & 0xfe) / 2;
            b->cycles++;
        }
        return 1;
    }
    if (op & 8) {
        return 0;
    }
    if (op & 0x400) {                   /* sbrc, sbrs */
        if (!!(mem[d] & bit) == !!(op & 0x200)) {
            skip(b);
        }
    } else if (op & 0x200) {            /* bst */
        set_flags(b, FT, mem[d] & bit ? FT : 0);
    } else {                            /* bld */
        mem[d] = (mem[d] & ~bit) | (mem[SREG] & FT ? bit : 0);
    }
    return 1;
}

static int op_0000(sd2iec_board_t *b, uint16_t op)
{
    uint8_t *mem = b->mem;

    if (op == 0) {                      /* nop */
        return 1;
    }
    if (op >> 8 == 1) {                 /* movw */
        set_reg16(b, (op >> 4 & 15) * 2, reg16(b, (op & 15) * 2));
        return 1;
    }
    if (op >> 8 == 2) {                 /* muls */
        mul_result(b, (int8_t)mem[16 + (op >> 4 & 15)] * (int8_t)mem[16 + (op & 15)]);
        return 1;
    }
    if ((op & 0xff88) == 0x300) {       /* mulsu */
        mul_result(b, (int8_t)mem[16 + (op >> 4 & 7)] * mem[16 + (op & 7)]);
        return 1;
    }
    return 0;
}

/* Returns 0 if the opcode is unknown */
static int execute(sd2iec_board_t *b, uint16_t op)
{
    uint8_t *mem = b->mem;
    int d = op >> 4 & 31;
    int r = (op & 15) | (op >> 5 & 16);
    int dh = 16 + (op >> 4 & 15);
    int k = (op & 15) | (op >> 4 & 0xf0);
    int rel = (op & 0x7ff) - (op & 0x800);

    switch (op >> 10) {
        case 0x00: return op_0000(b, op);
        case 0x01: sub(b, mem[d], mem[r], 1); return 1;                 /* cpc */
        case 0x02: mem[d] = sub(b, mem[d], mem[r], 1); return 1;        /* sbc */
        case 0x03: mem[d] = add(b, mem[d], mem[r], 0); return 1;        /* add */
        case 0x04:                                                      /* cpse */
            if (mem[d] == mem[r]) {
                skip(b);
            }
            return 1;
        case 0x05: sub(b, mem[d], mem[r], 0); return 1;                 /* cp */
        case 0x06: mem[d] = sub(b, mem[d], mem[r], 0); return 1;        /* sub */
        case 0x07: mem[d] = add(b, mem[d], mem[r], mem[SREG] & FC); return 1; /* adc */
        case 0x08: mem[d] = logic(b, mem[d] & mem[r]); return 1;        /* and */
        case 0x09: mem[d] = logic(b, mem[d] ^ mem[r]); return 1;        /* eor */
        case 0x0a: mem[d] = logic(b, mem[d] | mem[r]); return 1;        /* or */
        case 0x0b: mem[d] = mem[r]; return 1;                           /* mov */
        case 0x27: mul_result(b, mem[d] * mem[r]); return 1;            /* mul */
    }

    switch (op >> 12) {
        case 0x3: sub(b, mem[dh], k, 0); return 1;                      /* cpi */
        case 0x4: mem[dh] = sub(b, mem[dh], k, 1); return 1;            /* sbci */
        case 0x5: mem[dh] = sub(b, mem[dh], k, 0); return 1;            /* subi */
        case 0x6: mem[dh] = logic(b, mem[dh] | k); return 1;            /* ori */
        case 0x7: mem[dh] = logic(b, mem[dh] & k); return 1;            /* andi */
        case 0xe: mem[dh] = k; return 1;                                /* ldi */
        case 0x8:                                                       /* ldd, std */
        case 0xa:
            load_store(b, op, reg16(b, op & 8 ? 28 : 30) + ((op & 7) | (op >> 7 & 0x18) | (op >> 8 & 0x20)));
            return 1;
        case 0xb:                                                       /* in, out */
            k = 0x20 + ((op & 15) | (op >> 5 & 0x30));
            if (op & 0x800) {
                write_mem(b, k, mem[d]);
            } else {
                mem[d] = read_mem(b, k);
            }
            return 1;
        case 0xc:                                                       /* rjmp */
            b->cycles++;
            jump(b, (b->pc + rel) & 0xffff);
            return 1;
        case 0xd:                                                       /* rcall */
            b->cycles += 2;
            call(b, (b->pc + rel) & 0xffff);
            return 1;
        case 0x9: return op_1001(b, op);
        case 0xf: return op_1111(b, op);
    }
    return 0;
}

static void interrupt(sd2iec_board_t *b, int vector, int flags, int bit)
{
    b->mem[flags] &= ~(1 << bit);
    push(b, b->pc & 0xff);
    push(b, b->pc >> 8 & 0xff);
    b->mem[SREG] &= ~FI;
    b->pc = vector * 2;
    b->cycles += 5;
    b->sleeping = 0;
}

static void check_interrupts(sd2iec_board_t *b)
{
    const uint8_t *mem = b->mem;
    int external = mem[EIFR] & mem[EIMSK];
    int pins = mem[PCIFR] & mem[PCICR];
    int i;

    for (i = 0; external && i < 3; i++) {
        if (external & 1 << i) {
            interrupt(b, 1 + i, EIFR, i);
            return;
        }
    }
    for (i = 0; pins && i < PORTS; i++) {
        if (pins & 1 << i) {
            interrupt(b, 4 + i, PCIFR, i);
            return;
        }
    }
    if (mem[TIFR1] & mem[TIMSK1] & 2) {
        interrupt(b, 13, TIFR1, 1);
    }
}

const char *sd2iec_board_run(sd2iec_board_t *b, uint64_t cycles)
{
    b->target += cycles;
    while (b->cycles < b->target && !b->crash[0]) {
        if (b->timer1_next && b->cycles >= b->timer1_next) {
            b->mem[TIFR1] |= 2;
            b->timer1_next += timer1_period(b);
        }
        if (b->cycles >= b->fast_next) {
            fast_edge(b);
        }
        if ((b->mem[SREG] & FI) && !b->irq_delay) {
            check_interrupts(b);
        }
        b->irq_delay = 0;

        if (b->sleeping) {
            b->cycles += 4;
        } else {
            uint16_t op = opcode(b, b->pc++);

            b->cycles++;
            if (!execute(b, op)) {
                b->pc--;
                crash(b, "unknown opcode", op);
            }
        }
    }
    return b->crash[0] ? b->crash : NULL;
}

/* ------------------------------------------------------------------------- */
/*  Board                                                                    */
/* ------------------------------------------------------------------------- */

sd2iec_board_t *sd2iec_board_new(const sd2iec_host_t *host)
{
    sd2iec_board_t *b = lib_calloc(1, sizeof(sd2iec_board_t));

    b->host = *host;
    memset(b->flash, 0xff, sizeof(b->flash));
    memset(b->eeprom, 0xff, sizeof(b->eeprom));
    sd2iec_board_power_on(b, SD2IEC_BOARD_LARSP, SD2IEC_LCD_HD44780, SD2IEC_CLOCK_DS1307, 0);
    return b;
}

void sd2iec_board_destroy(sd2iec_board_t *b)
{
    lib_free(b);
}

const char *sd2iec_board_name(int type)
{
    return type >= 0 && type < SD2IEC_BOARD_NUM ? boards[type].name : NULL;
}

int sd2iec_board_has_ieee(int type)
{
    return boards[type].flags & PETSD;
}

int sd2iec_board_has_select(int type)
{
    return boards[type].flags & PETSD;
}

int sd2iec_board_has_lcd_choice(int type)
{
    return boards[type].lcd == &lcd;
}

int sd2iec_board_has_clock(int type)
{
    return boards[type].chips & CHIP_CLOCK;
}

int sd2iec_board_type(sd2iec_board_t *b)
{
    return (int)(b->board - boards);
}

int sd2iec_board_lcd(sd2iec_board_t *b)
{
    return b->lcd_type;
}

int sd2iec_board_clock(sd2iec_board_t *b)
{
    return b->clock_type;
}

/* The end of a firmware has the device ID, the version and the CRC */
int sd2iec_board_matches(int type, const uint8_t *firmware, size_t size)
{
    return (size >= 8) && (memcmp(firmware + size - 8, boards[type].id, 4) == 0);
}

uint8_t *sd2iec_board_flash(sd2iec_board_t *b)
{
    return b->flash;
}

uint8_t *sd2iec_board_eeprom(sd2iec_board_t *b)
{
    return b->eeprom;
}

unsigned int sd2iec_board_mhz(sd2iec_board_t *b)
{
    return mhz(b);
}

void sd2iec_board_power_on(sd2iec_board_t *b, int type, int lcd_type, int clock_type, unsigned int device)
{
    b->device = device;
    b->board = &boards[type];
    b->lcd_type = sd2iec_board_has_lcd_choice(type) ? lcd_type : SD2IEC_LCD_HD44780;
    if (sd2iec_board_has_clock(type) && clock_type != b->clock_type) {  /* another chip */
        b->clock_type = clock_type;
        b->clock_set = 0;
        memset(b->clock, 0, sizeof(b->clock));
        if (clock_type == SD2IEC_CLOCK_DS3231) {
            b->clock[DS3231_TEMP] = 25;
        }
    }
    b->crash[0] = 0;
    b->target = b->cycles;
    memset(b->mem, 0xaa, sizeof(b->mem));       /* the RAM is random */
    memset(b->lcd_ddram, ' ', sizeof(b->lcd_ddram));
    b->lcd_control = b->lcd_4bit = b->lcd_second = b->lcd_in_cgram = b->lcd_table = b->lcd_in_icons = 0;
    b->lcd_addr = 0;
    b->lcd_contrast = 32;
    b->lcd_ready = 0;
    memset(b->pwm, 0, sizeof(b->pwm));
    b->pwm[PWM_CONTRAST] = 2;
    b->i2c_state = I2C_IDLE;
    b->i2c_bits = b->i2c_low = b->i2c_sending = b->clock_written = 0;
    b->i2c_scl = b->i2c_sda = 1;
    b->sd_idle = 1;
    b->sd_acmd = 0;
    b->card_new = 1;
    reset(b);
}

/* ------------------------------------------------------------------------- */
/*  Snapshot                                                                 */
/* ------------------------------------------------------------------------- */

static int snapshot_bytes(snapshot_module_t *m, int save, uint8_t *p, unsigned int size)
{
    return save ? SMW_BA(m, p, size) : SMR_BA(m, p, size);
}

static int snapshot_number(snapshot_module_t *m, int save, uint64_t *value)
{
    return save ? SMW_QW(m, *value) : SMR_QW(m, value);
}

/* The state is loaded into a copy, so a broken snapshot does not change the board */
static int snapshot_state(sd2iec_board_t *b, snapshot_module_t *m, int save)
{
    uint8_t *const bytes[] = { &b->spi_in, &b->fast_in, &b->fast_out, &b->lcd_addr, &b->lcd_nibble, &b->lcd_out,
                               &b->lcd_contrast, &b->i2c_byte, &b->i2c_reg };
    uint64_t *const times[] = { &b->cycles, &b->target, &b->spi_done, &b->timer1_next, &b->timer2_overflow,
                                &b->eeprom_done, &b->fast_next, &b->fast_out_time, &b->lcd_ready,
                                &b->clock_offset };
    uint32_t *const numbers[] = { &b->pc, &b->bus_low, &b->buttons, &b->device, &b->fast_low, &b->card_sectors,
                                  &b->sd_sector, &b->sd_state };
    int *const ints[] = { &b->sleeping, &b->irq_delay, &b->spi_active, &b->fast_in_edges, &b->fast_out_bits,
                          &b->card_read_only, &b->card_new, &b->sd_cmdlen, &b->sd_answerlen, &b->sd_answerpos,
                          &b->sd_idle, &b->sd_acmd, &b->sd_blocklen, &b->lcd_in_cgram, &b->lcd_control, &b->lcd_4bit,
                          &b->lcd_second, &b->lcd_type, &b->lcd_table, &b->lcd_in_icons, &b->i2c_scl, &b->i2c_sda, &b->i2c_low, &b->i2c_state, &b->i2c_chip,
                          &b->i2c_sending, &b->i2c_bits, &b->clock_written, &b->clock_set,
                          &b->clock_type, &b->clock_day };
    uint64_t value = (uint64_t)(b->board - boards);
    unsigned int i;

    if (snapshot_number(m, save, &value) < 0 || value >= SD2IEC_BOARD_NUM
        || snapshot_bytes(m, save, b->flash, sizeof(b->flash)) < 0
        || snapshot_bytes(m, save, b->eeprom, sizeof(b->eeprom)) < 0
        || snapshot_bytes(m, save, b->mem, sizeof(b->mem)) < 0
        || snapshot_bytes(m, save, b->input, sizeof(b->input)) < 0
        || snapshot_bytes(m, save, b->level, sizeof(b->level)) < 0
        || snapshot_bytes(m, save, b->sd_cmd, sizeof(b->sd_cmd)) < 0
        || snapshot_bytes(m, save, b->sd_answer, sizeof(b->sd_answer)) < 0
        || snapshot_bytes(m, save, b->sd_block, sizeof(b->sd_block)) < 0
        || snapshot_bytes(m, save, b->lcd_ddram, sizeof(b->lcd_ddram)) < 0
        || snapshot_bytes(m, save, b->lcd_cgram, sizeof(b->lcd_cgram)) < 0
        || snapshot_bytes(m, save, b->lcd_icons, sizeof(b->lcd_icons)) < 0
        || snapshot_bytes(m, save, b->clock, sizeof(b->clock)) < 0
        || snapshot_bytes(m, save, b->pwm, sizeof(b->pwm)) < 0) {
        return -1;
    }
    b->board = &boards[value];
    for (i = 0; i < sizeof(bytes) / sizeof(bytes[0]); i++) {
        if (snapshot_bytes(m, save, bytes[i], 1) < 0) {
            return -1;
        }
    }
    for (i = 0; i < sizeof(times) / sizeof(times[0]); i++) {
        if (snapshot_number(m, save, times[i]) < 0) {
            return -1;
        }
    }
    for (i = 0; i < sizeof(numbers) / sizeof(numbers[0]); i++) {
        value = *numbers[i];
        if (snapshot_number(m, save, &value) < 0) {
            return -1;
        }
        *numbers[i] = (uint32_t)value;
    }
    for (i = 0; i < sizeof(ints) / sizeof(ints[0]); i++) {
        value = (uint64_t)*ints[i];
        if (snapshot_number(m, save, &value) < 0 || value > INT_MAX) {
            return -1;
        }
        *ints[i] = (int)value;
    }
    return 0;
}

/* The values that are an index or the end of a loop */
static int snapshot_valid(const sd2iec_board_t *b)
{
    return b->pc < SD2IEC_FLASH_SIZE / 2 && b->target < b->cycles + 1000 && b->device < 4
           && b->sd_state <= SD_DATA && b->sd_cmdlen < (int)sizeof(b->sd_cmd)
           && b->sd_answerlen <= (int)sizeof(b->sd_answer) && b->sd_answerpos <= b->sd_answerlen
           && b->sd_blocklen < (int)sizeof(b->sd_block) && b->fast_in_edges <= 16 && b->fast_out_bits < 8
           && b->lcd_addr < sizeof(b->lcd_ddram) && b->lcd_type < SD2IEC_LCD_NUM && b->lcd_contrast < 64
           && b->clock_type < SD2IEC_CLOCK_NUM && b->clock_day < 7 && b->i2c_bits <= 9;
}

int sd2iec_board_snapshot(sd2iec_board_t *b, snapshot_module_t *m, int save)
{
    sd2iec_board_t *copy;
    int result;

    if (save) {
        return snapshot_state(b, m, save);
    }
    copy = lib_malloc(sizeof(*copy));
    *copy = *b;
    result = snapshot_state(copy, m, save);
    if (result == 0 && !snapshot_valid(copy)) {
        result = -1;
    }
    if (result == 0) {
        copy->crash[0] = 0;
        *b = *copy;
    }
    lib_free(copy);
    return result;
}

uint32_t sd2iec_board_card_sectors(sd2iec_board_t *b)
{
    return b->card_sectors;
}

void sd2iec_board_set_bus(sd2iec_board_t *b, unsigned int low)
{
    if (low != b->bus_low) {
        b->bus_low = low;
        inputs_changed(b);
    }
}

void sd2iec_board_insert_card(sd2iec_board_t *b, uint32_t sectors, int read_only)
{
    b->card_sectors = 0;                /* the old card leaves first */
    inputs_changed(b);
    b->card_sectors = sectors;
    b->card_read_only = read_only;
    b->card_new = 1;
    b->sd_idle = 1;
    sd_deselect(b);
    inputs_changed(b);
}

void sd2iec_board_protect_card(sd2iec_board_t *b, int read_only)
{
    b->card_read_only = read_only;
    inputs_changed(b);
}

void sd2iec_board_set_buttons(sd2iec_board_t *b, unsigned int pressed)
{
    b->buttons = pressed;
    inputs_changed(b);
}

static int led_on(sd2iec_board_t *b, pin_t pin)
{
    return b->board->flags & LED_HIGH ? b->mem[DDR(pin.port)] & b->mem[PORT(pin.port)] & pin.mask : pulls(b, pin);
}

unsigned int sd2iec_board_leds(sd2iec_board_t *b)
{
    return (led_on(b, b->board->busy_led) ? SD2IEC_LED_BUSY : 0)
           | (led_on(b, b->board->dirty_led) ? SD2IEC_LED_DIRTY : 0);
}
