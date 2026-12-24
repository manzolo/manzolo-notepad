#!/bin/bash
# redraw.sh - closing Replace leaves no black band under the text. With lines
# wider than the window, GTK3 showed the part of the page the bar had covered
# without painting it. On an X server nobody sees (Xvfb): Broadway does not
# show it. Skipped (77) where xvfb-run or xdotool is missing.
#
#   GUI_SNAPSHOT_BUILD=build tests/redraw.sh
set -u
export LC_ALL=C.UTF-8     # or xdotool does not find the title's dash
build=${GUI_SNAPSHOT_BUILD:-build}
for tool in xvfb-run xdotool; do
  command -v $tool >/dev/null || { echo "no $tool: skipped"; exit 77; }
done
if [ -z "${REDRAW_INSIDE:-}" ]; then
  export REDRAW_INSIDE=1
  exec xvfb-run -a -s "-screen 0 1000x900x24" "$0" "$@"
fi

work=$(mktemp -d); trap 'kill $notepad 2>/dev/null; rm -rf "$work"' EXIT
mkdir -p "$work/config/manzolo-notepad" "$work/data"
printf '[view]\nwrap=false\n' > "$work/config/manzolo-notepad/settings.ini"
for i in $(seq 20); do
  printf 'line %d %s\n' "$i" "$(printf 'wider than the window %.0s' $(seq 12))"
done > "$work/wide.txt"
export XDG_CONFIG_HOME=$work/config XDG_DATA_HOME=$work/data \
       XDG_STATE_HOME=$work/data DBUS_SESSION_BUS_ADDRESS=disabled: \
       GDK_BACKEND=x11 NO_AT_BRIDGE=1 GTK_THEME=Adwaita

"$build/manzolo-notepad" "$work/wide.txt" >"$work/log" 2>&1 & notepad=$!
for i in $(seq 50); do
  win=$(xdotool search --name '^wide.txt — Manzolo Notepad$' 2>/dev/null | head -1)
  [ -n "$win" ] && break
  sleep 0.2
done
[ -n "$win" ] ||
  { echo "FAILED: the notepad did not open"; cat "$work/log"; exit 1; }
xdotool windowmove "$win" 0 0 windowsize "$win" 900 880 windowfocus "$win"
sleep 1

# A column of the page's empty part, from under the text to over the bar.
page () { "$build/screen-colour" 500 560 820 | sort -u | tr '\n' ' '; }
before=$(page)
top () { "$build/screen-colour" 500 60 200 | cksum; }
xdotool key ctrl+End; sleep 0.5
closed=$(top)
xdotool key ctrl+h; sleep 1
[ "$(top)" != "$closed" ] ||
  { echo "FAILED: Ctrl+H did not open the bar"; exit 1; }
xdotool key Escape; sleep 1
[ "$(top)" = "$closed" ] ||
  { echo "FAILED: Escape did not close the bar"; exit 1; }
after=$(page)
if [ "$before" != "$after" ] || [ "$(wc -w <<< "$after")" != 1 ]; then
  echo "FAILED: the empty page is \"$after\", it was \"$before\""
  exit 1
fi
echo "ok: the page is whole after Replace is closed ($after)"
