/*
 * sd2iec.h - The sd2iec as a drive.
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

#ifndef VICE_SD2IEC_H
#define VICE_SD2IEC_H

#include "types.h"

struct diskunit_context_s;
struct sd2iec_context_s;

/** \brief  Allocate the context of the sd2iec of a disk unit
 *
 * \param[in,out] unit  disk unit
 */
void sd2iec_setup_context(struct diskunit_context_s *unit);

/** \brief  Free the context of the sd2iec of a disk unit
 *
 * \param[in,out] unit  disk unit
 */
void sd2iec_shutdown(struct diskunit_context_s *unit);

/** \brief  Register the resources of the sd2iec
 *
 * \return  0 on success, -1 on failure
 */
int sd2iec_resources_init(void);

/** \brief  Free the resources of the sd2iec
 */
void sd2iec_resources_shutdown(void);

/** \brief  Register the command line options of the sd2iec
 *
 * \return  0 on success, -1 on failure
 */
int sd2iec_cmdline_options_init(void);

/** \brief  Switch the power off and on at the next execute
 *
 * \param[in,out] sd2iec  context of the sd2iec
 */
void sd2iec_reset(struct sd2iec_context_s *sd2iec);

/** \brief  Switch the power off and close the card image
 *
 * \param[in,out] sd2iec  context of the sd2iec
 */
void sd2iec_power_off(struct sd2iec_context_s *sd2iec);

/** \brief  Release all lines of the IEEE-488 bus
 *
 * Without true drive emulation the drive must not hold the bus.
 *
 * \param[in,out] sd2iec  context of the sd2iec
 */
void sd2iec_release_ieee(struct sd2iec_context_s *sd2iec);

/** \brief  Emulate the sd2iec until a time of the computer
 *
 * \param[in,out] unit       disk unit
 * \param[in]     clk_value  time of the computer
 */
void sd2iec_execute(struct diskunit_context_s *unit, CLOCK clk_value);

/** \brief  Check if the board has the button Select
 *
 * \param[in] sd2iec  context of the sd2iec
 *
 * \return  1 if it has the button, 0 if not
 */
int sd2iec_has_select(struct sd2iec_context_s *sd2iec);

/** \brief  Hold buttons until the next call
 *
 * The firmware sees even a short press.
 *
 * \param[in,out] sd2iec   context of the sd2iec
 * \param[in]     buttons  DRIVE_BUTTON_NEXT, _PREV and _SELECT
 */
void sd2iec_set_buttons(struct sd2iec_context_s *sd2iec, unsigned int buttons);

/** \brief  Get the text of the display
 *
 * \param[in] sd2iec  context of the sd2iec
 *
 * \return  lines with a line feed between them, free with lib_free(),
 *          or NULL without a display
 */
char *sd2iec_get_display(struct sd2iec_context_s *sd2iec);

/** \brief  Get the problems with the files of the sd2iec
 *
 * \param[in] sd2iec  context of the sd2iec
 *
 * \return  lines with a line feed between them, free with lib_free(),
 *          or NULL without a problem
 */
char *sd2iec_get_problems(struct sd2iec_context_s *sd2iec);

struct drive_display_s;

/** \brief  Get the dots, the brightness and the contrast of the display
 *
 * \param[in]  sd2iec   context of the sd2iec
 * \param[out] display  is not changed if the sd2iec does not run
 */
void sd2iec_get_display_dots(struct sd2iec_context_s *sd2iec, struct drive_display_s *display);

/** \brief  Receive a byte that the computer has sent on the fast serial bus
 *
 * \param[in,out] sd2iec  context of the sd2iec
 * \param[in]     data    the byte
 */
void sd2iec_fast_byte(struct sd2iec_context_s *sd2iec, uint8_t data);

struct snapshot_s;

/** \brief  Write the sd2iec to a snapshot
 *
 * The firmware and the EEPROM are in the snapshot, the card is not.
 *
 * \param[in,out] sd2iec  context of the sd2iec
 * \param[in,out] s       snapshot
 *
 * \return  0 on success, -1 on failure
 */
int sd2iec_snapshot_write_module(struct sd2iec_context_s *sd2iec, struct snapshot_s *s);

/** \brief  Read the sd2iec from a snapshot
 *
 * \param[in,out] sd2iec  context of the sd2iec
 * \param[in,out] s       snapshot
 *
 * \return  0 on success, -1 on failure
 */
int sd2iec_snapshot_read_module(struct sd2iec_context_s *sd2iec, struct snapshot_s *s);

#endif
