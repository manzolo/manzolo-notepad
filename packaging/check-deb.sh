#!/bin/sh
# Installs the package in a clean container, as a user would, and starts
# the program there on a display nobody sees.
#
#   packaging/check-deb.sh FILE.deb [IMAGE]       default image: debian:13
#
# It passes if apt installs the package with its dependencies, the files a
# desktop needs are in their place (program, menu entry, icon) and the
# program is still running, with a window open, after three seconds.
set -eu

deb=$(readlink -f "$1")
image=${2:-debian:13}

docker run --rm -i -v "$deb:/tmp/package.deb:ro" "$image" sh -s <<'INSIDE'
set -eu
export DEBIAN_FRONTEND=noninteractive
apt-get update -qq
apt-get install -y -qq --no-install-recommends /tmp/package.deb libgtk-3-bin \
  >/dev/null

test -x /usr/bin/manzolo-notepad
# Installed without recommends, as a minimal system is: the SVG loader
# comes all the same, or the icons would be GTK's "missing" sign.
dpkg -s librsvg2-common >/dev/null 2>&1 ||
  { echo "librsvg2-common did not come with the package" >&2; exit 1; }
# The runtime library pulls in the bundled language definitions and styles.
dpkg -s libgtksourceview-4-0 >/dev/null
test -f /usr/share/gtksourceview-4/language-specs/json.lang
test -f /usr/share/gtksourceview-4/styles/classic.xml
test -f /usr/share/applications/it.manzolo.Notepad.desktop
test -f /usr/share/icons/hicolor/scalable/apps/it.manzolo.Notepad.svg
test -f /usr/share/doc/manzolo-notepad/copyright

broadwayd :5 >/dev/null 2>&1 &
sleep 1
printf 'prova\n' > /tmp/prova.txt
status=0
GDK_BACKEND=broadway BROADWAY_DISPLAY=:5 \
  timeout 3 manzolo-notepad /tmp/prova.txt 2>/tmp/errors || status=$?
# 124: still running when the time was up, which is what a healthy editor
# with a window open does.
if [ "$status" -ne 124 ]; then
  echo "the program ended by itself (status $status)" >&2
  cat /tmp/errors >&2
  exit 1
fi
if grep -E 'CRITICAL|cannot open display|error' /tmp/errors >&2; then
  exit 1
fi
. /etc/os-release
echo "ok: manzolo-notepad $(dpkg-query -W -f='${Version}' manzolo-notepad) installs and starts on $PRETTY_NAME"
INSIDE
