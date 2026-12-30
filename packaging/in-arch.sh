#!/bin/sh
# The part of build-linux.sh that runs inside Arch: makepkg compiles, runs
# the tests that need no display, and makes the .pkg.tar.zst.
set -eu

name=manzolo-notepad
pacman -Syu --noconfirm --needed base-devel meson  \
  $(echo "'gtk3' 'gtksourceview4' 'librsvg'" | tr -d "'") >/dev/null

# makepkg refuses to run as root.
useradd -m maker
mkdir /work
tar -C /src --exclude=./build --exclude=./dist --exclude=./.git -cf - . |
  tar -C /work -xf -
version=$(sed -n "s/^  version: '\(.*\)',$/\1/p" /work/meson.build)
[ -n "$version" ] || { echo "no version in meson.build" >&2; exit 1; }

mkdir /package
cat > /package/PKGBUILD <<PKGBUILD
pkgname=$name
pkgver=$version
pkgrel=1
pkgdesc='Minimal, lightweight text editor'
arch=(x86_64)
url='https://github.com/manzolo/$name'
license=(MIT)
options=(!debug)
depends=('gtk3' 'gtksourceview4' 'librsvg')
makedepends=(meson)
optdepends=('vte3: the terminal at the bottom of the window' 'clang-format: format C' 'libxml2: format XML' 'tidy: format HTML' 'shfmt: format shell scripts')

build() {
  meson setup /tmp/build /work --prefix=/usr --buildtype=release
  meson compile -C /tmp/build
}

check() {
  meson test -C /tmp/build --no-suite window --print-errorlogs
}

package() {
  DESTDIR="\$pkgdir" meson install -C /tmp/build --no-rebuild
  install -D -m 644 /work/LICENSE "\$pkgdir/usr/share/licenses/$name/LICENSE"
}
PKGBUILD
chown -R maker /work /package
su maker -c 'cd /package && PACKAGER="Manzolo <manzolo@libero.it>" makepkg --noconfirm'
cp /package/*.pkg.tar.zst /out/
chown "$HOST_UID:$HOST_GID" /out/*.pkg.tar.zst
ls /package/*.pkg.tar.zst
