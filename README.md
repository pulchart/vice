# VICE GitHub Mirror
This is the official git mirror of the [VICE subversion repo](https://sourceforge.net/p/vice-emu/code/HEAD/tree/).

For news, documentation, developer information, [visit the VICE website](https://vice-emu.sourceforge.io/).

## Download VICE
* [Official Releases](https://vice-emu.sourceforge.io/#download)
* [Snapshot builds of the latest code](https://github.com/VICE-Team/svn-mirror/releases)


## This fork

The branch `jpu` builds VICE in a container, `main` is the unchanged mirror. It needs `make`, `podman` and `rsync`.

| Command | Result |
|---|---|
| `make headless` | `dist/headless/bin`, emulators without a window, for tests |
| `make gtk3` | `dist/gtk3/bin`, emulators with the GTK 3 interface |
| `make sdl2` | `dist/sdl2/bin`, emulators with the SDL 2 interface |
| `make` | all of them |
| `make test` | loads programs from emulated drives, also from an sd2iec with the firmware of a release |
| `make check` | static analysis of the sources that only this fork has |

### sd2iec

The drive type `sd2iec` runs the firmware of a real [sd2iec](https://github.com/pulchart/sd2iec) with an SD card image.

```sh
x64sc -drive8type 5344 -dossd2ieclarsp sd2iec-larsp.bin -drive8sd2ieccard card.img
```

The firmware is the `.bin` file of a release and is not included. The boards, the options, the display, the clock and the EEPROM are described in [vice/doc/sd2iec.md](vice/doc/sd2iec.md).
