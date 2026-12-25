# Data folder

A game keeps the player's files beside its program unless it is told otherwise.
A data folder moves all of them somewhere else, so the program folder can be
read-only: an AppImage, a shared install, or a launcher that gives each game one
place to write.

Name the folder in one of these ways. The first that applies is used:

1. `--data-dir PATH`. A relative path counts from the program folder.
2. The environment variable `RECOMP_DATA_DIR`, an absolute path.
3. The environment variable `RECOMPLAUNCHER_DATA`, an absolute path.

A missing folder is created. If the folder given by option cannot be created or
written, the game does not start (`data_dir` in
[RUN_REPORT_START.md](RUN_REPORT_START.md)). A variable that names such a folder
is passed over, with a line in the log. With none of the three, nothing changes.

## What goes where

| In the data folder | Stays in the program folder |
| --- | --- |
| `settings.toml`, `input.ini`, `keybinds.ini`, `config.ini`, `disc.cfg`, `bios.cfg` | `game.toml`, `assets/`, libraries |
| memory cards, save states, replays | `bios/` as shipped |
| `mods/state.toml`, `mods/installed/`, `mods/texture-packs/` | `mods/bundled/` |
| `cache/`, `diagnostics/`, overlay captures, crash and freeze reports | compiled overlays in `cache/` |

- **Relative paths** in `settings.toml` (memory card folder, disc, BIOS) count
  from the data folder. A relative `memcard_dir` in `game.toml` names the same
  place inside the data folder, and so does a relative `--memcard-dir`. Without a
  data folder both count from the program folder. A relative `--disc` counts from
  the working folder.
- **Mods** are listed from both folders. The player's copy of a version wins over
  the shipped one. Packages in the program folder cannot be removed from the game.
- **A BIOS dump** is looked for in the data folder first, then as before.
- **`config.ini`** in the program folder is read while the data folder has none.
- **A restart from the menu** keeps the folder.

Files are never moved or copied between the two folders. A player who starts to
use a data folder starts with new settings and an empty memory card until the
old files are copied over. The game says so once, and where the old files are,
when there are settings or memory cards beside the program and none in the data
folder. A `settings.toml`, `input.ini` or `keybinds.ini` that
a release ships beside the program is not read when there is a data folder; put
a title's defaults in `game.toml`.

## In title code

`psx_mod_data_dir()` (`mod_plugins.h`) gives the folder as absolute UTF-8 that
ends with a separator, or the program folder when there is no data folder. Use it
for a title's own settings and the player's own media. It is empty in code that
runs before `main()`.

Runtime code uses `player_dir_from_argv()` in `main.cpp` for files it writes and
`exe_dir_from_argv()` for shipped ones, `psx_host_data_dir()` (`host_data_dir.h`)
elsewhere in C++, and `psx_host_report_path()` (`host_report_path.h`) in C.
