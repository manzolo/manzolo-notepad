#!/bin/bash
# drag-drop.sh - a file dragged with the mouse onto the text opens in a tab,
# and is not pasted. A real drag, on an X server nobody sees (Xvfb), driven
# by xdotool: GTK hands a drop on only in a target the widget accepts, which
# a test calling the handlers cannot see (the bug of 0.15.0 and 0.15.1).
# Skipped (77) where xvfb-run or xdotool is missing.
#
#   GUI_SNAPSHOT_BUILD=build tests/drag-drop.sh
set -u
build=${GUI_SNAPSHOT_BUILD:-build}
for tool in xvfb-run xdotool; do
  command -v $tool >/dev/null || { echo "no $tool: skipped"; exit 77; }
done
if [ -z "${DRAG_DROP_INSIDE:-}" ]; then
  export DRAG_DROP_INSIDE=1
  exec xvfb-run -a -s "-screen 0 1000x600x24" "$0" "$@"
fi

work=$(mktemp -d); trap 'kill $source $notepad 2>/dev/null; rm -rf "$work"' EXIT
mkdir -p "$work/config" "$work/data"
printf 'dropped\n' > "$work/dropped.txt"
printf 'start\n' > "$work/start.txt"
export XDG_CONFIG_HOME=$work/config XDG_DATA_HOME=$work/data \
       XDG_STATE_HOME=$work/data DBUS_SESSION_BUS_ADDRESS=disabled: \
       GDK_BACKEND=x11 NO_AT_BRIDGE=1 GTK_THEME=Adwaita

"$build/drag-source" "$work/dropped.txt" & source=$!
"$build/manzolo-notepad" "$work/start.txt" >"$work/log" 2>&1 & notepad=$!

window_named () {        # the id of the window with this title, waiting
  local i id
  for i in $(seq 50); do
    id=$(xdotool search --name "^$1\$" 2>/dev/null | head -1)
    [ -n "$id" ] && { echo "$id"; return 0; }
    sleep 0.2
  done
  return 1
}
win=$(window_named "start.txt — Manzolo Notepad") ||
  { echo "FAILED: the notepad did not open"; cat "$work/log"; exit 1; }
window_named drag-source >/dev/null ||
  { echo "FAILED: no drag source"; exit 1; }
xdotool windowmove "$win" 300 0 windowsize "$win" 600 400
sleep 1

# Press on the source, move in steps (GTK starts a drag after a few
# pixels), and let go in the middle of the text.
xdotool mousemove 100 100 mousedown 1; sleep 0.3
for i in $(seq 20); do xdotool mousemove $((100 + i * 15)) 120; sleep 0.05; done
xdotool mousemove 600 250; sleep 0.3
xdotool mousemove 605 252; sleep 0.5
xdotool mouseup 1

if ! window_named "dropped.txt — Manzolo Notepad" >/dev/null; then
  echo "FAILED: the file dropped on the text did not open"
  xdotool search --name "Manzolo Notepad" getwindowname %@
  exit 1
fi
echo "ok: the file dropped on the text opened in a tab"
