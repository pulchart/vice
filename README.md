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
| `make` | both |
| `make test` | starts a C64 and a C128 and loads a program from an emulated drive |
