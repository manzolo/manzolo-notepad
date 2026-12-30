#!/bin/sh
# Opens the real window on a Broadway display (GTK's own, drawn in memory:
# nothing appears on screen), drives it through its actions and saves a
# picture of every step.
#
#   tests/gui-snapshot.sh [OUTPUT_DIR]      default: build/snapshots
#
# Needs broadwayd (Debian/Ubuntu: libgtk-3-bin). Exits non-zero if one of
# the checks made along the way fails.
set -eu

root=$(cd "$(dirname "$0")/.." && pwd)
out=${1:-$root/build/snapshots}
# GUI_DISPLAY: another number, for two runs at once.
display=${GUI_DISPLAY:-:97}

# Without broadwayd there is nothing to run on: skipped (77, for meson).
command -v broadwayd >/dev/null 2>&1 || {
  echo "broadwayd is missing: the window test is skipped" >&2
  exit 77
}
# Run by "meson test" (make test), the programs are built already.
build=${GUI_SNAPSHOT_BUILD:-$root/build}
if [ -z "${GUI_SNAPSHOT_BUILD:-}" ] &&
   ! log=$(meson compile -C "$build" gui-snapshot manzolo-notepad 2>&1); then
  printf '%s\n' "$log" >&2
  exit 1
fi
mkdir -p "$out"

# The settings of the person at the keyboard stay out of it.
config=$(mktemp -d)
broadwayd "$display" >/dev/null 2>&1 &
server=$!
trap 'kill "$server" 2>/dev/null; rm -rf "$config"' EXIT
# Our .desktop file, ahead of any installed one: the test makes it the
# default for its kinds of files, in this config only.
mkdir -p "$config/data/applications"
cp "$root/data/it.manzolo.Notepad.desktop" "$config/data/applications/"
# A terminal to be found where none is installed (the containers); the test
# records what would run, and never starts it.
mkdir -p "$config/bin"
printf '#!/bin/sh\nexit 1\n' >"$config/bin/xdg-terminal-exec"
chmod +x "$config/bin/xdg-terminal-exec"
# The shell of the terminal at the bottom: none of the person's files, and
# nothing left in their history.
mkdir -p "$config/shell"
cat >"$config/shell/bash" <<'SHELL'
#!/bin/sh
exec env HISTFILE= PS1='ready> ' /bin/bash --norc --noprofile -i "$@"
SHELL
chmod +x "$config/shell/bash"
sleep 1

# A GTK critical is a bug: it stops the run.
# The program just built first on the PATH: a .desktop file is valid for
# GIO only if the program it runs is found, and it must be this one, not
# one installed on the computer.
G_DEBUG=fatal-criticals GDK_BACKEND=broadway BROADWAY_DISPLAY=$display \
  XDG_CONFIG_HOME=$config XDG_DATA_HOME=$config/data \
  PATH="$build:$config/bin:$PATH" SHELL="$config/shell/bash" \
  "$build/gui-snapshot" "$out"

# The driver opens JSON and C with colours, then disables them through View.
for picture in 53-syntax-json.png 54-syntax-c.png 55-syntax-off.png; do
  test -s "$out/$picture" || {
    echo "FAILED: missing syntax snapshot $picture" >&2
    exit 1
  }
done

# Closing the window kept the text typed last, not saved anywhere else.
session=$config/data/manzolo-notepad/session
before=$(ls "$session" | grep '^unsaved-')
grep -qs "typed before quitting" "$session/$before" || {
  echo "FAILED: closing did not keep the text typed before it" >&2
  exit 1
}

# The program itself, started again with no file: it opens the tabs kept,
# and a SIGTERM (the computer shutting down) writes them again. A bus of its
# own, so that it cannot hand over to a notepad already open on the desktop.
G_DEBUG=fatal-criticals GDK_BACKEND=broadway BROADWAY_DISPLAY=$display \
  XDG_CONFIG_HOME=$config XDG_DATA_HOME=$config/data \
  dbus-run-session -- bash -c '"$0" & pid=$!; sleep 2; kill -TERM $pid; wait $pid' \
  "$build/manzolo-notepad" 2>/dev/null
status=$?
after=$(ls "$session" | grep '^unsaved-')
if [ $status -ne 0 ] || [ -z "$after" ] || [ "$after" = "$before" ] ||
   ! grep -qs "typed before quitting" "$session/$after"; then
  echo "FAILED: a new start did not open the session and keep it on SIGTERM" \
       "(exit $status, before $before, after $after)" >&2
  exit 1
fi
