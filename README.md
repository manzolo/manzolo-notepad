# Manzolo Notepad

A minimal, lightweight text editor for Linux, written in C with GTK3.
One window, one document, a classic menu bar, and nothing else in the way.

It depends on GTK3 alone: no GtkSourceView, no other libraries. The binary is
about 80 KB and an empty window takes about 45 MB of memory, nearly all of it
GTK itself. The interface is in Italian.

## What it does

- New, open, save, save as; the file name in the title bar, with a `*` while
  there are unsaved changes, and a question before they would be lost
- Undo and redo, a word at a time; undoing back to the saved text clears the `*`
- Cut, copy, paste, select all
- Find (case is ignored), next and previous, going round at the end of the text
- Line numbers, highlight of the current line, word wrap, dark theme, text
  size: all in the *Visualizza* menu, and remembered between runs
- A status bar with the path of the file, line and column, and the encoding
- Reads UTF-8 (with or without a byte order mark), UTF-16 with a byte order
  mark, WINDOWS-1252 and ISO-8859-15, and saves a file back in the encoding it
  had. Binary files are refused instead of being shown as garbage
- `manzolo-notepad notes.txt` opens the file, or starts it if it is not there.
  Starting the program again while it runs opens a new window of the same
  process

| Keys | Action |
|---|---|
| Ctrl+N / Ctrl+Shift+N | New document / new window |
| Ctrl+O | Open |
| Ctrl+S / Ctrl+Shift+S | Save / save as |
| Ctrl+W / Ctrl+Q | Close the window / quit |
| Ctrl+Z / Ctrl+Y (or Ctrl+Shift+Z) | Undo / redo |
| Ctrl+X, Ctrl+C, Ctrl+V, Ctrl+A | Cut, copy, paste, select all |
| Ctrl+F | Find |
| Ctrl+G or F3 / Ctrl+Shift+G or Shift+F3 | Next / previous match |
| Ctrl++ / Ctrl+- / Ctrl+0 | Larger / smaller / normal text |

## Build

You need a C compiler, Meson, Ninja and the GTK3 development files
(GTK 3.22 or later).

| Distribution | Packages |
|---|---|
| Debian, Ubuntu | `sudo apt install build-essential meson ninja-build libgtk-3-dev` |
| Fedora | `sudo dnf install gcc meson ninja-build gtk3-devel` |
| Arch | `sudo pacman -S base-devel meson gtk3` |

```sh
meson setup build
meson compile -C build
./build/manzolo-notepad            # run it from the build folder
sudo meson install -C build        # or install it (default prefix: /usr/local)
```

The `Makefile` wraps the same commands: `make build`, `make run`,
`make test`, `make install`, `make clean` (`make help` lists them).

To remove an installed copy: `sudo ninja -C build uninstall`.

## Tests

```sh
meson test -C build        # or: make test
```

Four groups, none of which needs a display: the undo history (`test-undo`),
encodings and files (`test-fileio`), the search (`test-search`) and the
preferences (`test-settings`). Each checks known inputs against the expected
result, and the inputs that must be refused.

`tests/gui-snapshot.sh` is a smoke test of the window itself: it opens the real
application on a Broadway display (GTK's own, drawn in memory, so nothing
appears on screen), drives it through its menu actions, checks the result and
saves a picture of each step in `build/snapshots/`. It needs `broadwayd`
(`libgtk-3-bin` on Debian and Ubuntu).

## The source

```
src/main.c       starts the application
src/app.c        the application: actions, menu bar, shortcuts, settings
src/window.c     a window: one document, opening and saving, the status bar
src/editor.c     the text area: line numbers, current line, font
src/undo.c       the undo history of a text buffer
src/search.c     find text, and the search bar
src/fileio.c     reading and writing files, encodings
src/settings.c   the preferences, in ~/.config/manzolo-notepad/settings.ini
data/            desktop entry and icon
tests/           the tests
```

GTK3's plain text view has neither undo nor line numbers; those usually come
from GtkSourceView. Here they are a few hundred lines in `undo.c` and
`editor.c`, which is what keeps GTK3 the only dependency.

## Limits

- The whole file is loaded in memory: fine for some megabytes (an 8 MB file
  of 120,000 lines opens in a moment and takes about 75 MB), not for gigabytes.
- A file changed on disk by another program is not noticed.
- An empty last line is not highlighted as the current line.
- No replace, no syntax highlighting, no tabs: it is a notepad.

## License

MIT, see [LICENSE](LICENSE).
