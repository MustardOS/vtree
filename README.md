# vTree Gold

A gamepad-driven file manager for MustardOS handhelds (AArch64), written in C with SDL2.

## Features

- **Dual-pane or single-pane** browsing, with marking in one or both panes
- **File operations:** copy, cut, paste, symlink, rename, delete, new file and new folder
- **Viewers and editors:** text viewer with line editing and search, hex viewer with byte editing, and an image viewer with zoom and pan
- **Information:** file, folder and selection details, and disk usage with folder sizes
- **Scripts:** optionally run `.sh` files
- **Appearance:** themes, custom fonts, adjustable font sizes, screen rotation and interface sounds
- **Languages:** English, Dutch, Polish, Spanish and Vietnamese
- **Controls:** remappable buttons, an on-screen keyboard, and a keyboard mode for desktop use

## Controls

Default buttons:

| Screen | Buttons |
|---|---|
| File list | D-pad Up/Down move, Left/Right change pane; L1/R1 page; **A** open; **B** clear marks, else go up; **Select** mark; **Y** menu |
| Menus and dialogs | D-pad choose; **A** confirm; **B** or **Y** back |
| Settings | L1/R1 change tab; D-pad Left/Right change value; **A** select; **B** close; **Y** clear a key binding (Keys tab) |
| Text viewer | D-pad Up/Down move; Left/Right previous/next search match, or scroll sideways if there is no search; L1/R1 page; **A** edit line; **Y** new, duplicate or delete line, search, and format (JSON); **X** match case; **Start** save; **B** close |
| Hex viewer | D-pad move; L1/R1 page; **A** edit byte; **Select** go to offset; **Start** save; **B** close. While editing or choosing an offset: Up/Down ±1, Left/Right −16/+16, **A** accept, **B** cancel |
| Image viewer | D-pad pan; L1/R1 previous/next image; **Y**/**X** zoom in/out; **A** actual size/fit; **Select** fit; **B** close |
| On-screen keyboard | D-pad move; **A** type; **X** backspace; **Y** ABC, abc, symbols; L1/R1 move caret; **Start** insert/overwrite; **Select** hide/show keys; **B** cancel |

To finish typing, choose **ENTER** on the keyboard, or hide the keys with Select and press A.

## Using vTree

### Browsing and opening

Opening a file offers the viewers that suit it, File Info and, for scripts, Execute. For a folder's details, or combined totals, mark items and then press A on any file or folder (not `..`).

With **Two Menu Mode** on, Y opens the file operations directly and Guide opens Settings, About, Disk Usage and Exit.

### File operations

- **Copy** and **Cut** take the marked items, or the highlighted one. Choosing the same operation again empties the clipboard.
- **Paste** goes into the current folder. With two panes showing different folders, it asks which pane to use, with the other pane preselected. **Always Paste to Opposite Pane** skips the question.
- When names already exist you can choose **Overwrite**, **Keep Both**, **Skip** or **Cancel**. Copying a folder with Overwrite merges it into the existing one.
- **B** cancels a paste in progress.
- **Symlink** is available after Copy, on filesystems that support links.
- **Delete** is chosen twice to confirm, and is permanent. It removes the marked items in both visible panes, or the highlighted item if nothing is marked.

### Viewing and editing

- Closing an editor with unsaved changes asks **Save**, **Discard** or **Cancel**.
- The text viewer is view-only for files over 2 MB, files with binary content, and files without write permission. Lines of up to 255 bytes can be edited.
- **Format** in the text viewer's menu re-indents a `.json` file, keeping a tab or 2, 4 or 8 space indent and otherwise using 2 spaces. **Start** saves the result. For a file without write permission it formats the view only.
- The hex viewer edits bytes in place without changing the file's length, and shows up to the first 16 MB of a file.

### Running scripts

Turn on **Execute Scripts** in Settings. A `.sh` file needs execute permission. It runs from its own folder, and vTree closes when the script ends.

## Configuration

Change settings in **Settings** and choose **Save Config**, or copy `config.ini.example` to `config.ini` and edit it. Comments go on their own lines. Saving from vTree rewrites the file.

| Key | Default | Meaning |
|---|---|---|
| `ShowHidden` | `false` | Show dotfiles |
| `RememberDirs` | `false` | Reopen the last folders next time |
| `ExecScripts` | `false` | Allow running `.sh` files |
| `SinglePane` | `false` | One full-width pane |
| `PasteToOpposite` | `false` | Paste into the other pane without asking |
| `TwoMenuMode` | `false` | Separate file and system menus |
| `TintIcons` | `true` | Icons Follow Theme Colours: the white icons take the theme's colours for their state |
| `UISounds` | `true` | Interface sounds |
| `Language` | `English` | Name of a file in `lang/`, without `.ini` |
| `ConfigVersion` | `2` | Format of the file: from 2, the font sizes are `auto` or pixels |
| `ScreenWidth`, `ScreenHeight` | `0` | Physical size; `0` detects it (saved as `0` unless you set a size) |
| `Rotation` | `0` | `0` none, `1` 90°, `2` 180°, `3` 270° clockwise |
| `FontSizeList`, `FontSizeHeader`, `FontSizeFooter`, `FontSizeMenu` | `auto` | `auto` scales with the screen (18 px at 640x480); or a size in pixels, 8 to 128 |
| `FontSizeHex` | `auto` | Fallback only; the hex viewer sizes text to the screen |
| `FontFile` | blank | File name in `fonts/`, or `system/<path>` for a system font; blank uses the first |
| `ShowSystemFonts` | `false` | Show system fonts: also offer the fonts in `/opt/muos/share/font` |
| `StartDirectoryLeft` / `Right` | `/`, `/mnt/mmc` | Starting folders |
| `GameControllerDB` | blank | Mapping file; blank tries `gamecontrollerdb.txt` beside the program, then `/usr/lib/` |
| `ActiveTheme` | `Dark` | Theme name |
| `ExtraImageExts`, `ExtraTextExts` | blank | Extra extensions, separated by spaces or commas |

### Remapping buttons

Use **Settings → Keys**, or set these keys in `config.ini` using SDL button names such as `a`, `b`, `x`, `y`, `back` (Select), `start`, `guide`, `leftshoulder` and `rightshoulder`.

- File list and menus: `KeyConfirm=a`, `KeyBack=b`, `KeyMenu=y`, `KeyMenu2=guide`, `KeyMark=back`, `KeyPgUp=leftshoulder`, `KeyPgDn=rightshoulder`
- On-screen keyboard: `OskKeyType=a`, `OskKeyBksp=x`, `OskKeyShift=y`, `OskKeyCancel=b`, `OskKeyToggle=back`, `OskKeyIns=start`

The D-pad and the viewer-specific buttons are fixed.

### Themes, fonts and languages

- **Themes:** `.ini` files in `theme/`, each with a `[Theme.Name]` section. Colours are `#RRGGBB` or `#RRGGBBAA`: `Bg`, `AltBg`, `HeaderBg`, `Text`, `TextDisabled`, `LinkText`, `HighlightBg`, `HighlightText`, `MarkedText`, `MenuBg`, `MenuBorder`, an optional `Accent` (pane titles, selection bars, switches and box edges; `LinkText` is used if it is left out), and for the hex viewer `HexZero`, `HexCtrl`, `HexSpace`, `HexPunct`, `HexDigit`, `HexLetter`, `HexHigh`, `HexFull`.
- **Fonts:** put `.ttf` or `.otf` files in `fonts/`, restart, and pick one under Settings → Display. Where `/opt/muos/share/font` exists, **Show system fonts** adds the fonts in it and its subfolders to the choice. The hex viewer always uses the bundled JetBrains Mono.
- **Languages:** copy `lang/English.ini` to `lang/Name.ini` and translate the values, keeping every key and the `%` placeholders.

## Command line

```
vtree [--help] [--version] [--config FILE] [--rotate=0-3] [--debug] [--logfile FILE] [--perf] [--keyb]
```

`--config` takes an existing file. `--perf` adds frame rate, draw time, CPU and memory figures to the debug log every 5 seconds. `--keyb` uses a keyboard: arrows, Return (A), Escape (B), M (Y), Tab (Select), Page Up/Down, F1 (Guide), Backspace (X) and Insert (Start). These can be remapped with the `Kbd...` keys shown in `config.ini.example`.

The MustardOS launcher logs to `vtree.log` in the app folder.

## Building

Requires the SDL2, SDL2_ttf and SDL2_image development files (`libsdl2-dev`, `libsdl2-ttf-dev` and `libsdl2-image-dev` on Debian/Ubuntu).

```sh
make                 # debug build with AddressSanitizer and UBSan
make release         # optimised build
make clean           # run this when switching between debug and release
make release CC=aarch64-buildroot-linux-gnu-gcc   # cross-compile
```

To run it, keep `vtree` together with `res/`, `fonts/`, `lang/` and `theme/`, and start it from that folder.

### Packaging for MustardOS

```sh
./package.sh         # needs zip
```

This creates `vTree Gold <version>.muxapp` from the built `vtree`. It stages the files in a temporary `vTree Gold` folder, replacing any folder of that name. The package does not include a `config.ini` or `gamecontrollerdb.txt`.

## Licence and credits

vTree is distributed under the GNU General Public License version 3; see `LICENSE`.

- Default font: [JetBrains Mono](https://www.jetbrains.com/lp/mono/), SIL Open Font License 1.1 (`OFL.txt`)
- Icons: [LineIcons](https://lineicons.com)
- Controller mapping format: [SDL_GameControllerDB](https://github.com/mdqinc/SDL_GameControllerDB) (not bundled)
