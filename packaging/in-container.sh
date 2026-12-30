#!/bin/sh
# The part of build-deb.sh that runs inside the container: compiles, runs
# the tests, and puts the installed files in a .deb under /out.
set -eu

name=manzolo-notepad
export DEBIAN_FRONTEND=noninteractive

apt-get update -qq
apt-get install -y -qq --no-install-recommends \
  build-essential meson ninja-build pkg-config libgtk-3-dev \
  libgtksourceview-4-dev dpkg-dev >/dev/null

# A copy to work on: the source is mounted read-only.
mkdir /work
tar -C /src --exclude=./build --exclude=./dist --exclude=./.git -cf - . |
  tar -C /work -xf -
cd /work

version=$(sed -n "s/^  version: '\(.*\)',$/\1/p" meson.build)
arch=$(dpkg --print-architecture)
[ -n "$version" ] || { echo "no version in meson.build" >&2; exit 1; }

meson setup /tmp/build --prefix=/usr --buildtype=release -Dstrip=true >/dev/null
meson compile -C /tmp/build
# A package is not made of a program that fails its tests.
meson test -C /tmp/build --print-errorlogs

pkg=/tmp/pkg
DESTDIR=$pkg meson install -C /tmp/build --no-rebuild >/dev/null

install -D -m 644 LICENSE "$pkg/usr/share/doc/$name/copyright"

# The libraries the program needs, including libgtksourceview-4-0 (which
# depends on the language definitions and styles in libgtksourceview-4-common).
mkdir -p /tmp/shlibs/debian
printf 'Source: %s\n\nPackage: %s\nArchitecture: any\n' "$name" "$name" \
  > /tmp/shlibs/debian/control
depends=$(cd /tmp/shlibs && dpkg-shlibdeps -O "$pkg/usr/bin/$name" |
  sed -n 's/^shlibs:Depends=//p')
[ -n "$depends" ] || { echo "no dependencies found" >&2; exit 1; }
# The icons are SVG (the program's own, and the symbolic ones Adwaita 48
# keeps for actions): GTK draws them only with this loader, which GTK
# merely recommends, and a system installed without recommends lacks.
depends="$depends, librsvg2-common"

mkdir "$pkg/DEBIAN"
cat > "$pkg/DEBIAN/control" <<CONTROL
Package: $name
Version: $version
Architecture: $arch
Maintainer: Manzolo <manzolo@libero.it>
Installed-Size: $(du -sk --exclude=DEBIAN "$pkg" | cut -f1)
Depends: $depends
Recommends: libvte-2.91-0
Suggests: clang-format, node-js-beautify, tidy, libxml2-utils, black, shfmt
Section: editors
Priority: optional
Description: minimal, lightweight text editor
 A small text editor in C and GTK3, with a classic menu bar and a bar of
 icons: documents in tabs, undo and redo, find and replace (line breaks and
 tabs too), column selection, line numbers, visible line endings, a
 read-only hexadecimal view, and a warning when another program changes a
 file that is open. The tabs left open come back at the next start, with
 their unsaved changes. Optional syntax highlighting uses GtkSourceView 4.
CONTROL

deb=/out/${name}_${version}_${arch}.deb
dpkg-deb --root-owner-group --build "$pkg" "$deb" >/dev/null
chown "$HOST_UID:$HOST_GID" "$deb"
echo "built $deb"
