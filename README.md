# Manzolo Notepad

A minimal, lightweight text editor for Linux and Windows, written in C with
GTK3.
A classic menu bar, one document or several in tabs, and nothing else in the
way.

It uses GTK3 and GtkSourceView 4 for optional syntax highlighting. The
interface is in English.

## Screenshots

![Four files in tabs, a C file coloured by its syntax](docs/screenshots/tabs.png)

**Tabs, a light page, syntax colours.** Every file in its own tab, line
numbers, the current line marked; the page is light even on a dark
desktop, until the dark theme is chosen. Code is coloured by its language (here C, with the Kate scheme).
The status bar has the position, the line endings, the encoding and the
language: a click on the position goes to a line, one on the line endings or
the encoding changes them. On the left it offers to open the address or the
file at the cursor, or to run the command selected. How many lines, words and
characters there are is in the tooltip of the position. The rest is there only when it has something to
say. The file's path is in the tooltip of its tab.

![The find and replace bar over the text](docs/screenshots/find-replace.png)

**Find and replace (Ctrl+F, Ctrl+H).** The match is selected in the text;
Replace changes one, Replace All every one.
Line breaks and tabs can be searched too. Esc closes the bar.

![Show Changes: removed lines in red, added lines in green](docs/screenshots/show-changes.png)

**Show Changes (Ctrl+Shift+D).** What changed since the file was saved,
line by line: removed in red, added in green, with the line numbers of
both. From there, save, or discard the changes and go back to the file.
Closing a tab with changes offers it too.

![Two versions of a file side by side](docs/screenshots/compare.png)

**Compare With….** Two files side by side in one tab, scrolling together;
both stay editable. Stop Comparing puts them back in their own tabs.

![A block of three lines selected as a column](docs/screenshots/column-selection.png)

**Column selection.** Alt+drag, Alt+Shift+arrows, or the column mode from
the toolbar: a rectangle across lines, to type, delete, copy or paste on
all of them at once. The status bar counts what is selected and on how many
lines.

![The bytes of a file in hexadecimal, with their text beside them](docs/screenshots/hex-view.png)

**Hexadecimal view (Ctrl+Shift+H).** The bytes of the file, sixteen a line,
with their text beside them; the status bar has the offset and the value of
the one under the cursor. A key writes over it, on either side. Binary files
open like this.

![The activity log open under the text, in the dark theme](docs/screenshots/dark-activity-log.png)

**Activity Log (View › Activity Log).** Off by default. On, the Activity
button opens a strip with what happened, each with its time: opened,
saved, reloaded, closed, changes discarded. The newest shows for a moment
in the status bar. Shown here in the dark theme, with the invisible
characters on (tabs `⇥`, spaces `·`, line ends `↵`).

![The Preferences window, on its Appearance tab](docs/screenshots/preferences.png)

**Preferences (Edit › Preferences…).** Everything there is to choose, on four
tabs: *Appearance* (the colors, the dark theme, with a dark or a light page,
the icons, the font, the colors of the page and of code), *View* (what the
window and the page show: toolbar, activity log, word wrap, line numbers,
the current line, syntax highlighting, invisible characters), *Editing* (the
Tab key, whether searches are remembered) and *Files* (the encoding and line
endings of new files; how files open and close). Every choice takes effect,
and is kept, at once. The View menu has what is switched while working too,
with the hexadecimal view, full screen (F11) and zoom.

## What it does

- Syntax highlighting (*View › Syntax highlighting*), on by default and
  remembered as `syntax-highlighting` in the `[view]` group of `settings.ini`.
  The language is detected from the file name and content type, including
  JSON, C/C++, PHP, HTML/XML, JavaScript, CSS, Python, shell, Markdown,
  Meson, Makefile and INI. Save As and reload detect it again. The status
  bar shows the language, or *Plain text* when none is detected. The colour
  scheme is chosen in *Preferences › Appearance › Syntax colors* (Kate by
  default; also Classic, Tango, Solarized Light), kept as `syntax-scheme`; on
  a dark page each gives way to a dark one (Oblivion, Cobalt, Solarized
  Dark); the palette still controls plain text and the page.
  Above 1 MiB (file bytes or decoded UTF-8), or 4,096 characters on any line,
  parsing is disabled and the language field says *no colours: too long*.
  Pasting and joining lines enforce the same limits before parsing. After
  shortening a document, save, reload or toggle the option to recheck it
- Very long lines, such as a JSON of one line: opening such a file turns
  Word Wrap on (View shows it, and turns it off again); arrows, Ctrl+arrows
  and double clicks stay quick on them; on a line over 2,000 characters the
  invisible characters show only its end
- New, open, save, save as; the file name in the title bar, with a `*` while
  there are unsaved changes
- Nothing typed is lost: the tabs open when the program stops, by Quit, by
  the close button or by the computer shutting down, open again at the next
  start, with their changes not saved and the documents never saved. Their
  text is kept aside (in `~/.local/share/manzolo-notepad/session/`) a
  moment after each change (at least every five seconds while typing), so
  even a crash loses a few seconds at most; a file that changed or went
  meanwhile is told, never written over in silence; they
  stay documents to be saved, with their `*`. Only closing a tab, which asks
  first, lets one go. Starting with a file opens it next to them. Closing
  the window or quitting with unsaved changes says so first, naming them,
  with Cancel to save them (*Edit › Preferences…* turns that off); a
  shutdown never waits for an answer
- *File › Show Changes…* (Ctrl+Shift+D): what changed since the file was
  saved, line by line, the lines removed in red and those added in green,
  each change with three lines around it and the rest folded; from there
  save, or discard the changes and go back to the file. Closing a tab with
  changes offers it too, before deciding
- *File › Recently Closed*: the files of the tabs closed lately, the last closed
  first (ten at most), shared by every window; Ctrl+Shift+T opens the last
  one again. A file opened again leaves the list, one no longer there is told
  and taken out, and *Clear List* empties it. Kept in
  `~/.local/share/manzolo-notepad/recent.ini`, readable by its owner only
- *Tools › Format › Format Document* (Ctrl+Shift+L): the document laid out again, in
  one step of Undo. JSON is done by the editor itself, with the indent of
  *Preferences › Editing* (a tab, or spaces), strings and numbers as written;
  a broken JSON is told with its line and column and left as it is. Other
  languages go to the formatter installed for them, if any: `clang-format`
  for C, C++, Objective-C, Java, C#, JavaScript and TypeScript (the project's
  `.clang-format` when it has one), `html-beautify` or `tidy` for HTML,
  `css-beautify` for CSS, `xmllint` for XML, `black` for Python, `shfmt` for
  shell scripts. When none is installed, the message names the package to
  install (`clang-format`, `node-js-beautify`, `tidy`, `libxml2-utils`,
  `black`, `shfmt`); for PHP, Debian and Ubuntu have none; YAML is left alone on purpose
  (`yamlfix`, the one packaged, rewrites values, not only the indent). *Tools › Format ›
  Compact JSON* (Ctrl+Shift+Alt+L) does the opposite: every space and line break
  between the values taken out, to make the file smaller. After either, the
  colours are checked again: a long line laid out gets them back *Tools* also
  converts the line endings to LF (Unix) or CRLF (Windows)
- *Tools › Open Selection* (Ctrl+Shift+O): the web or e-mail address
  selected opens in the desktop's program; a file opens in a tab, at its line
  if written as `main.c:12:5`; a folder in the file manager; pictures, sound,
  video and PDF in their programs. Relative names start from the folder of
  the document. With nothing selected it takes the word at the cursor. No
  program is ever started this way
- *Tools › Run Selection in Terminal…* (Ctrl+Shift+R, not on Windows): the
  command selected, or the line of the cursor, is written at the prompt of the
  terminal at the bottom of the window, and **runs only when you press Enter**
  there. For a file of another folder than the last one a `cd` goes before it,
  to be seen too; for the same file the shell stays where you took it. The
  `$ ` of a copied prompt is left out. *Run Selection in External Terminal…*
  runs it in a window of its own, after showing it and asking, in the folder
  of the document. That is also what happens without the VTE library, with
  hidden characters in the command, and with more than one line in a shell
  other than bash, zsh and fish. Its button, last in the
  toolbar, lights up when a command is selected (not an address, a folder or a
  file that cannot be run). Both commands are also in
  the menu of the right button on the text
- *Tools › Terminal* (F4, not on Windows) shows and hides the terminal at the
  bottom, and the × in its corner hides it: one shell, for as long as the window is open. While it has the focus
  all the keys are its own, but F4, F11, Ctrl+Shift+C and Ctrl+Shift+V. Closing
  the window with a command running asks first. It needs the VTE library
  (`libvte-2.91-0` on Debian and Ubuntu, `vte291` on Fedora, `vte3` on Arch),
  looked for only when the terminal is asked for
- Files dragged onto the window open in tabs, wherever they are dropped
- Undo and redo, a word at a time; undoing back to the saved text clears the `*`
- Cut, copy, paste, select all
- Find, next and previous, going round at the end of the text; the bar says
  which match it is and of how many (`3 of 17`). *Aa* tells capitals from
  small letters, *“ab”* takes whole words only; without them any match goes
- *Search › Go to Line…* (Ctrl+I, or a click on the position in the status
  bar): a line, or line and column as `12:5`
- *File › Save All* (Ctrl+Alt+S) saves every tab of the window with changes;
  *Open* takes several files at once
- The bracket that goes with the one at the cursor is lit
- Replace (Ctrl+H): one match at a time (the first press shows the match,
  the next replaces it and moves on) or all at once, undone in one step.
  Line breaks and tabs can be looked for and put in too: in the boxes they
  show as `↵` and `⇥` (and `␍` a carriage return), and are typed with
  Ctrl+Enter and Ctrl+Shift+Enter, or from the right button. Selected text
  goes in the box with them already there. The signs themselves are looked
  for with a backslash before them (`\↵`). Esc closes the bar, from its
  boxes or from the text
- Searches remembered: the last 20 searched for and the last 20 replacements,
  most recent first. Up and Down in the boxes go through them and back to
  what was being typed; typing suggests from them. They are kept for the
  next start in `~/.local/share/manzolo-notepad/searches.ini` (readable by
  the owner only); with *Remember searches* off they last until the program
  closes and the file is removed
- Tabs: the width of a tab (1 to 16 spaces, 8 by default) and, if chosen,
  Tab types the spaces that reach the next tab stop, undone in one step;
  tabs already in the text stay tabs
- Tab on a selected block moves its lines one step to the right, Shift+Tab to
  the left; the block stays selected, and each step is undone at once. With
  nothing selected Shift+Tab moves the line of the cursor
- New files in the encoding and line endings chosen (UTF-8, with or without
  BOM, Windows-1252, ISO-8859-15; LF or CRLF). Enter writes the line ending
  of the file, so a Windows file stays CRLF and never becomes mixed
- Column selection: hold Alt and drag, or Alt+Shift+arrows from the
  keyboard; or turn on *Edit › Column Selection* (also an icon of the bar),
  and a plain drag and Shift+arrows select columns. With word wrap on, the
  lines stop wrapping while it lasts. The block shows whole,
  past the end of short lines too. Typing, Backspace and Delete act on every
  line of it (short lines are filled with spaces to reach the column), and
  go on doing so after a deletion; copy and cut take the block as lines,
  and pasting puts one line on each line of the block, or the same text on
  all of them. Any other key, a click or Esc ends it
- A bar of icons under the menus for the commands used most (*View ›
  Toolbar* hides it), drawn as one set (the same as Manzolo Commander's) and
  coloured with the theme in use. The few other icons are the desktop's;
  *Edit › Preferences… › Manzolo icons* takes them from the
  [Manzolo icon theme](https://github.com/manzolo/manzolo-icons), the dark
  variant with a dark interface: offered when that theme is installed
- A menu on the right button of a tab: copy the path or the name of its
  file, open the folder that holds it, close it, the others, or those to
  its right. The middle button on a tab closes it, as its ×; a double click
  on the strip, past the last tab, starts a new one
- Ctrl+mouse wheel zooms the text, as Ctrl+plus and Ctrl+minus
- English throughout, GTK's own words too (the About window, the file
  chooser), whatever the language of the system; *Help › Keyboard
  Shortcuts* lists every key, read from the menus themselves
- Offered in *Open With* for text files of many kinds: logs, Markdown,
  CSV, JSON, YAML, source code, scripts. *File › Make Default Text
  Editor…* makes it the program those files open in, after asking
- *Font* in *Edit › Preferences…* picks the font and its size among the monospaced ones
  (column selection and the invisible characters count on letters all as
  wide); *Default* goes back to the desktop's monospace font
- Every file opens again where it was left: line and column, with the
  page scrolled there. Kept for the last 500 files, in
  `~/.local/share/manzolo-notepad/positions.ini`, under a checksum of the
  path rather than the path itself. *Edit › Preferences…* can have every
  file, and every tab of the last session, open at its start instead
- Large files stay quick: above 50 MB a file opens read-only (*Edit
  Anyway* lifts it); above 200 MB it is read 4 MB at a time, on whole
  lines, and a slider moves along the file. A 500 MB log opens in under a
  second, in about 100 MB of memory
- A soft page: cream instead of white, line numbers on a grey column of
  their own, a light selection that keeps the text dark and readable, the
  column block in a colour of its own. Every colour can be changed in
  *Colors* in *Edit › Preferences…*, and *Restore Defaults* brings these back; they are
  kept in the `[colors]` group of the settings file
- *View › Colors* changes the whole look in one go: seven quiet colours
  (indigo, ocean, sage, honey, terracotta, rose, slate, the same as Manzolo
  Commander's) for the menus, the bars, the icons and a page tinted to
  match, or the cream page in a window with the desktop's colours. A colour
  of the page chosen by hand stays
- Line numbers, word wrap and text size in the *View* menu; the dark theme
  and the highlight of the current line in *Edit › Preferences…*; all
  remembered between runs. The theme is
  the program's own choice: with the dark theme off it is light even on a
  dark desktop (the light twin of the desktop's theme, as Yaru-purple for
  Yaru-purple-dark, or Adwaita)
- Several files in one window, each in a tab. With a single document there
  is no tab bar at all. A file that is already open is brought to the front,
  not opened twice. Tabs have softly raised, rounded edges; the active tab
  is lit and meets the page in its chosen colour, in light and dark themes
- Two files side by side (*View › Compare With…*, or the menu of a tab):
  scrolling one scrolls the other to the same line, until *Scroll together*
  is unticked. Each side is a document as any other: typed in, saved,
  searched (the side last clicked is the one the commands work on). *Close
  Tab* closes that side and leaves the other; *Stop Comparing* puts each
  file back in its own tab
- Invisible characters can be shown (*View › Show Invisible Characters*):
  `·` for a space, `⇥` for a tab, an arrow at the end of each line for a
  Unix line feed, `CR` before it for the carriage return of Windows files. The status bar says which kind the file has (LF, CRLF, CR
  or mixed), and *Edit* converts them all to one kind, as an edit that
  can be undone
- A hexadecimal view (Ctrl+Shift+H): the bytes the document would be
  saved as, sixteen a line with the text beside them. Selecting bytes on
  one side marks them on the other: the digits of the characters selected,
  the characters of the digits. A key writes over the byte under the
  cursor: two hexadecimal digits on the left, a character on the right.
  Bytes are never added or removed, so the file keeps its length; Ctrl+Z
  and Ctrl+Y undo and redo a byte at a time. In a text, each byte written
  is an edit of the text, and one that would make it no longer a text in
  its encoding (half a UTF-8 character) is not written: the status bar
  says so
- The dark theme darkens the window, and the page stays light: cream, or
  the light tint of the look (*View › Colors › Light Page with the Dark
  Theme*, on unless you turn it off). Without it the page is dark too, and
  *Show Changes* with it: the dark page has colours of its own, a set for
  each look, and those chosen by hand while it is on are kept apart from the
  light page's (`[colors-dark]`)
- A file changed by another program is noticed when the window comes back
  to the front: a bar offers to read it again. And saving never writes over
  such a change without asking: overwrite, reload from disk, or cancel.
  The same for a file that did not exist when its document was started and
  that another program has created since
- A status bar with, on the left, what can be done at the cursor (*Open* an
  address, a file or a folder; *Run…* the command selected), then line and
  column (how many lines, words and characters there are is in its tooltip; the
  path of the file is the tooltip of its tab), how many
  characters and lines are selected (in a column block too), the kind of
  line endings, the encoding and the detected language. Other things are
  there only while they have something to say: the character under the
  cursor with its Unicode code point when it is not a plain one (`è
  U+00E8`, a no-break space; in the hexadecimal view the byte: where it
  is, in hexadecimal and in decimal), **OVR** while typing writes over (the
  Insert key; a click goes back to inserting), **CAPS** while Caps Lock is
  on, **NUM OFF** while Num Lock is off
- *View › Activity Log* enables an optional activity history (off by
  default). The small **Activity** button in the status bar slides the
  strip open and closed; new messages appear briefly on the left of the bar.
  Each entry has a local time and records a completed action: opening,
  saving, reloading (including changes on disk), closing a tab, restoring
  a session, changing encoding or line endings, or discarding edits.
  Each window keeps its last 200 entries in memory, including while the
  log is hidden; entries are never written to disk and disappear when
  the window closes. Only the visibility preference is saved, as
  `activity-log` in the `[view]` group of `settings.ini`. Turning it off
  removes the strip and its button entirely. Typing adds no log work
- Reads UTF-8 (with or without a byte order mark), UTF-16 with a byte order
  mark, WINDOWS-1252 and ISO-8859-15, and saves a file back in the encoding it
  had. A binary file is not shown as garbage: it opens in the hexadecimal
  view, where its bytes can be written over and saved. Unlike a text, the
  bytes written over and not saved are not kept for the next start:
  closing asks to save them
- `manzolo-notepad notes.txt` opens the file, or starts it if it is not there.
  Starting the program again, while it runs, brings its window to the front;
  with a file, adds a tab to it

| Keys | Action |
|---|---|
| Ctrl+N / Ctrl+Shift+N | New tab / new window |
| Ctrl+O | Open |
| Ctrl+S / Ctrl+Shift+S / Ctrl+Alt+S | Save / save as / save all |
| Ctrl+Shift+D | Show the changes not saved yet |
| Ctrl+Shift+T | Open the tab closed last again |
| Ctrl+Shift+L | Indent the document (Format) |
| Ctrl+Shift+Alt+L | Compact a JSON document |
| Ctrl+Shift+O | Open the address, file or folder selected |
| Ctrl+Shift+R | Write the selected command in the terminal |
| F4 | Show or hide the terminal |
| F5 | Read the file again from disk |
| Ctrl+W or Ctrl+F4 / Ctrl+Shift+W / Ctrl+Q | Close the tab / the window / quit |
| Ctrl+PgDn or Ctrl+Tab / Ctrl+PgUp or Ctrl+Shift+Tab | Next / previous tab |
| Ctrl+Shift+H | Hexadecimal view |
| F11 | Full screen, and back |
| Ctrl+Z / Ctrl+Y (or Ctrl+Shift+Z) | Undo / redo |
| Ctrl+X, Ctrl+C, Ctrl+V, Ctrl+A | Cut, copy, paste, select all |
| Ctrl+F | Find |
| Ctrl+I | Go to a line |
| Ctrl+H | Replace |
| Alt+drag / Alt+Shift+arrows | Column selection |
| Ctrl+G or F3 / Ctrl+Shift+G or Shift+F3 | Next / previous match |
| Ctrl++ / Ctrl+- / Ctrl+0 | Larger / smaller / normal text |

*Help › Keyboard Shortcuts* (F1) lists them all, searches them by command or
by keys, and changes them: click a command and press the new ones. A key
taken from another command is said before; each one, or all, can go back to
the default. They are kept in `~/.config/manzolo-notepad/shortcuts.ini`.

## Download

A Debian package for Debian 13, Ubuntu 26.04 and newer (amd64) comes with
every [release](https://github.com/manzolo/manzolo-notepad/releases/latest):

```sh
sudo apt install ./manzolo-notepad_*_amd64.deb
```

Fedora and Arch (and what is made from it: Manjaro, EndeavourOS) have their
own packages in the same release:

```sh
sudo dnf install ./manzolo-notepad-*.x86_64.rpm
sudo pacman -U manzolo-notepad-*-x86_64.pkg.tar.zst
```

For Windows 10 and 11 (64 bit) the same release has
`manzolo-notepad-*-windows-x64.zip`: unzip it anywhere (a USB stick too)
and start `bin\manzolo-notepad.exe`. Nothing is installed; settings and
the open tabs are kept in `%LOCALAPPDATA%\manzolo-notepad`, and deleting
the folder removes the program.

Each one is built and tested by GitHub Actions
(`.github/workflows/release.yml`): every test, the window test too, in a
clean Debian 13, then the package installed and started on Debian 13 and
Ubuntu 26.04; on Windows, the same sources built with MSYS2 and the tests
that need no display, then the zip (`packaging/windows/bundle.sh`).

## Build

You need a C compiler, Meson, Ninja, GTK3 (3.22 or later) and GtkSourceView 4
development files (`pkg-config gtksourceview-4`).

| Distribution | Packages |
|---|---|
| Debian, Ubuntu | `sudo apt install build-essential meson ninja-build libgtk-3-dev libgtksourceview-4-dev` |
| Fedora | `sudo dnf install gcc meson ninja-build gtk3-devel gtksourceview4-devel` |
| Arch | `sudo pacman -S base-devel meson gtk3 gtksourceview4` |

```sh
meson setup build
meson compile -C build
./build/manzolo-notepad            # run it from the build folder
sudo meson install -C build        # or install it (default prefix: /usr/local)
```

The `Makefile` wraps the same commands: `make build`, `make run`,
`make test`, `make install`, `make clean` (`make help` lists them).

To remove an installed copy: `sudo ninja -C build uninstall`.

### On Windows

In an [MSYS2](https://www.msys2.org) UCRT64 shell:

```sh
pacman -S zip mingw-w64-ucrt-x86_64-{gcc,meson,ninja,pkgconf,gtk3,gtksourceview4,librsvg,adwaita-icon-theme}
meson setup build
meson compile -C build
meson test -C build --no-suite window
packaging/windows/bundle.sh build 0.0.0     # dist/manzolo-notepad-0.0.0-windows-x64.zip
```

The window tests (the `window` suite) need Broadway and Xvfb: Linux only.

## Tests

```sh
meson test -C build        # or: make test
```

Eleven groups, none of which needs a display: the undo history (`test-undo`),
encodings, files, line endings and the hexadecimal dump (`test-fileio`), the
search (`test-search`), the remembered searches (`test-history`), the
preferences (`test-settings`), column editing and tab stops (`test-column`), the session kept across restarts (`test-session`), remembered
positions (`test-positions`), text differences (`test-diff`), the bounded
activity history (`test-activity`), and syntax size/line limits and language
detection (`test-syntax`), JSON laid out and the formatter chosen for each
language (`test-format`), and the list of files closed lately and its store
(`test-recent`). Each checks
known inputs against the expected result, and the inputs that must be
refused: among them, a save over a file that another program has changed.

`tests/drag-drop.sh` drags a file with the mouse, for real, from another
window onto the text, on an X server nobody sees (Xvfb, driven by
`xdotool`): it must open in a tab. Skipped where either is missing.

`tests/gui-snapshot.sh` is a smoke test of the window itself: it opens the real
application on a Broadway display (GTK's own, drawn in memory, so nothing
appears on screen), drives it through its menu actions, checks the result and
saves pictures in `build/snapshots/`. It opens files in tabs, converts line
endings, looks at the hexadecimal view, changes a file behind the editor's
back and answers the questions that follow; on a desktop whose theme is
dark, it checks that the program is light until told otherwise. It closes
the window with a text not saved, then starts the program itself again with
no file and stops it with SIGTERM, as a shutdown would: the text must come
back and be kept again. It needs `broadwayd` (`libgtk-3-bin` on Debian and
Ubuntu) and `dbus-run-session`. It also checks that the activity log takes no
room when disabled, persists its visibility setting, records save/reload
in order, keeps cancelled operations out, and expires its status message.
The new appearance is captured in `build/snapshots/50-look-light.png`,
`build/snapshots/51-look-dark.png` and `build/snapshots/52-activity-log.png`.
Syntax checks open JSON and C, verify actual colour tags, toggle colours off,
exercise Save As/reload and the size/long-line guards, and keep the editor's
undo working. Their pictures are `53-syntax-json.png`, `54-syntax-c.png`
(dark interface) and `55-syntax-off.png` in the same folder.
For concurrent runs, select a separate Broadway display:
`GUI_DISPLAY=:96 make test`.

## The source

```
src/main.c       starts the application
src/activity.c   the last 200 activity entries, held only in memory
src/app.c        the application: actions, menu bar, shortcuts, settings
src/window.c     a window: the tabs, opening and saving, the status bar
src/document.c   a document: its file, its views, the watch on the disk
src/compare.c    two documents side by side, scrolling together
src/changes.c    the changes not saved yet, coloured, for File › Show Changes
src/diff.c       what changed between two texts, line by line (Myers)
src/editor.c     the text area: line numbers, current line, line endings,
                 the column selection on screen
src/column.c     what the column selection does to the text
src/terminal.c   the terminal at the bottom, with VTE if it is there
src/undo.c       the undo history of a text buffer
src/syntax.c     language detection, colours and bounded parsing guards
src/search.c     find text, and the search bar
src/history.c    the searches remembered, in ~/.local/share/manzolo-notepad/
src/recent.c     the files of the tabs closed lately, for File › Recently Closed
src/format.c     Tools › Format: JSON laid out or compact, the other formatters
src/fileio.c     files, encodings, line endings, the hexadecimal dump
src/settings.c   the preferences, in ~/.config/manzolo-notepad/settings.ini
src/shortcuts.c  the keys of the commands, and the window that changes them
data/            desktop entry, icon, the drawings of the toolbar
tests/           the tests
```

GtkSourceView supplies syntax colours. The existing editor still supplies
its own undo, gutter, current-line band and column selection; GtkSourceView's
undo, line numbers, current-line highlight and bracket matching are disabled.

## Limits

- The whole file is loaded in memory: fine for some megabytes (an 8 MB file
  of 120,000 lines opens in a moment and takes about 75 MB), not for gigabytes.
- A change on disk is looked for when the window comes to the front, when
  a tab is chosen and when saving: not while the window just sits there.
  What tells one version of a file from another is the time of its last
  change, as the file system records it.
- The hexadecimal view shows the first 8 MB of a file; a larger one is
  shown only, and so is a file opened read-only or a part at a time. Bytes
  are written over, never inserted or deleted. When the computer shuts
  down, the bytes written over in a binary file and not saved are lost.
- Typing Enter always adds a Unix line feed, even in a Windows file: the
  status bar will say "Mixed" at the next save, and *Edit* converts.
- An empty last line is not highlighted as the current line.
- Some desktops move the window on Alt+drag (labwc, Xfce, MATE): there the
  column selection comes from the keyboard, or Alt is left to the program in
  the desktop's settings. Columns count characters, and a tab is one: with
  tabs in the text, a block lines up by characters, not on the screen.
- Compare shows the two files line by line, without marking where they
  differ: lines added on one side shift the rest.
- No regular expressions in searches.
- On Windows: the program cannot make itself the default text editor
  (Windows leaves that to the person: *Open with* > *Choose another app*,
  or *Settings* > *Apps* > *Default apps*); the zip is not signed, so
  SmartScreen may ask once before the first start; the first start after
  unzipping takes a few seconds more.

## License

MIT, see [LICENSE](LICENSE).
