# sd2iec

The drive type `sd2iec` runs the firmware of a real [sd2iec](https://github.com/pulchart/sd2iec) with an SD card image.

```sh
x64sc -drive8type 5344 -dossd2ieclarsp sd2iec-larsp.bin -drive8sd2ieccard card.img
```

`mkfs.fat -C card.img 65536` creates a card and `mcopy -i card.img game.d64 ::` copies a file to it.

## Options

| Option, also for the units 9 to 11 | Meaning |
|---|---|
| `-drive8sd2ieccard` | image of the whole SD card with FAT, writes go to the file at once |
| `-drive8sd2iecboard` | board, see below |
| `-drive8sd2ieclcd` | controller of the display on LarsP LCD and evo2 LCD, 0 is HD44780 and 1 is ST7036 |
| `-drive8sd2iecclock` | clock, 0 is DS1307, 1 is DS3231, 2 is PCF8583 and 3 is none |

## Boards and firmware

Each board has its own firmware, the `.bin` file of a release. The interfaces have the files in the list sd2iec ROMs of the ROM settings. VICE does not include them, but finds the default names in the directory `DRIVES`.

| `-drive8sd2iecboard` | Board | Option for the firmware | Default name |
|---|---|---|---|
| 0 | LarsP | `-dossd2ieclarsp` | `sd2iec-larsp.bin` |
| 1 | LarsP LCD | `-dossd2ieclarsplcd` | `sd2iec-larsp-lcd.bin` |
| 2 | LarsP OLED | `-dossd2ieclarspoled` | `sd2iec-larsp-oled.bin` |
| 3 | evo2 | `-dossd2iecevo2` | `sd2iec-evo2.bin` |
| 4 | evo2 LCD | `-dossd2iecevo2lcd` | `sd2iec-evo2-lcd.bin` |
| 5 | evo2 OLED | `-dossd2iecevo2oled` | `sd2iec-evo2-oled.bin` |
| 6 | sd2iec-plus | `-dossd2iecplus` | `sd2iec-plus.bin` |
| 7 | sw1 | `-dossd2iecsw1` | `sd2iec-sw1.bin` |
| 8 | sw2 | `-dossd2iecsw2` | `sd2iec-sw2.bin` |
| 9 | petSD+ | `-dossd2iecpetsdplus` | `sd2iec-petsd-plus.bin` |
| 10 | cbmSD-mini | `-dossd2ieccbmsdmini` | `sd2iec-cbmsd-mini.bin` |

The petSD+ and the cbmSD-mini have a display with 4 lines, the third button Select and a menu. A new EEPROM selects the IEEE-488 bus and the device number 11, so they work at once as unit 11 of the PET and the CBM-II, where the other boards have no bus. For the IEC bus of the other computers press Select, choose Select IEC/IEEE-488, then IEC, and save the settings. This is necessary only once.

## Display and buttons

In GTK the menu of the drive in the status bar opens a window with the display and the buttons Prev, Next, Both, Select and Reset, in SDL they are in the settings of the drive. The actions `sd2iec-prev-8`, `sd2iec-next-8`, `sd2iec-select-8` and `sd2iec-home-8` (Prev and Next together) can have hotkeys. In the monitor `sd2iec 8` shows the display and `sd2iec 8 next` presses a button.

The petSD+ also has the chip that controls its display, so the window shows the brightness and the contrast that its menu sets. With an ST7036 the window shows the contrast that the command `XC` sets, from 0 to 63. How strong a contrast looks is only an approximation of the real display.

## Clock

LarsP, the three evo2, sd2iec-plus, sw2 and petSD+ have a clock with the time of the computer. Only the firmware of LarsP, sw2 and petSD+ knows the PCF8583, the others find no clock with it. Up to version 1.208.2 the firmware takes a PCF8583 as not set after each power on, `T-RI` returns the error 31 until a new time is set. `T-RI` reads the clock, and new files get its date. A time that is set with `T-W` counts until VICE ends and does not change the clock of the computer.

## EEPROM

Like a real one each board has its own EEPROM for the settings of its menu and of `XW`. VICE keeps it without any option in `~/.local/state/vice`, for example `sd2iec-evo2-lcd.eeprom`, and the PET and the CBM-II use `sd2iec-petsd-plus-ieee.eeprom`. The files are listed under sd2iec EEPROMs next to the sd2iec ROMs, and the options have the names of the firmware options with `-eeprom` in place of `-dos`, for example `-eepromsd2iecevo2lcd`. Write `./` before the name of a file in the current directory. Delete the file for a new EEPROM. A file that is not such an EEPROM is not used and stays unchanged. Two drives with the same board share the file, and the settings that were saved last are valid.

## Problems with the files

A firmware that is missing or for another board, a wrong EEPROM file and a card image that cannot be opened are named in the log, by the monitor command `sd2iec 8`, and in GTK below the board in the drive settings.

## Addresses

The unit number sets the address jumpers. With a `DRIVES.CFG` on the card one sd2iec answers on more addresses, the units of VICE with these addresses must have the drive type none and no other device. Two units must not use the same card image.

## Reset and snapshots

A reset of the computer does not restart the sd2iec, a power cycle does. A snapshot has the firmware and the EEPROM, but not the card, so keep the card image together with it.
