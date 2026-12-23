#!/bin/sh
# The Windows package: a folder that runs wherever it is put, zipped.
# Runs in an MSYS2 UCRT64 shell (the GitHub Action, or by hand) after
# "meson setup build && meson compile -C build":
#
#   packaging/windows/bundle.sh BUILD_DIR VERSION
#
# Makes dist/manzolo-notepad-VERSION-windows-x64.zip with
#   bin/    the program, the DLLs it loads (read with ldd), gdbus.exe (the
#           session bus that keeps one window per run, as on Linux)
#   lib/    the image loaders of gdk-pixbuf (the SVG icons need them)
#   share/  GTK's settings schemas (the file dialogs need them), the
#           Adwaita and hicolor icons, GtkSourceView's languages and
#           styles, the program's own icons
set -eu

build=$1
version=$2
root=$(cd "$(dirname "$0")/../.." && pwd)
prefix=${MINGW_PREFIX:-/ucrt64}
name=manzolo-notepad-$version-windows-x64
stage=$root/dist/$name
rm -rf "$stage" "$root/dist/$name.zip"
mkdir -p "$stage/bin" "$stage/share" "$stage/lib"

# Every DLL a file loads that comes from MSYS2 (Windows' own stay out).
dlls() {
    for f in "$@"; do
        ldd "$f" | awk '{print $3}' | grep -i "^$prefix/bin/.*\.dll$" || true
    done | sort -u
}

cp "$build/manzolo-notepad.exe" "$stage/bin/"
for helper in gdbus.exe gspawn-win64-helper.exe gspawn-win64-helper-console.exe; do
    [ -f "$prefix/bin/$helper" ] && cp "$prefix/bin/$helper" "$stage/bin/"
done

# gdk-pixbuf's loaders, and their list with paths relative to the folder.
loaders=lib/gdk-pixbuf-2.0/2.10.0
mkdir -p "$stage/$loaders/loaders"
cp "$prefix/$loaders"/loaders/*.dll "$stage/$loaders/loaders/"
(cd "$stage" && GDK_PIXBUF_MODULEDIR="$loaders/loaders" gdk-pixbuf-query-loaders \
    | sed "s|$(cygpath -m "$stage")/||; s|$stage/||" > "$loaders/loaders.cache")

# The DLLs, twice: a DLL can bring another one.
for _ in 1 2; do
    for dll in $(dlls "$stage"/bin/*.exe "$stage"/bin/*.dll "$stage/$loaders"/loaders/*.dll 2>/dev/null); do
        cp -n "$dll" "$stage/bin/" 2>/dev/null || true
    done
done

# Settings schemas: only GTK's and GLib's own, compiled.
mkdir -p "$stage/share/glib-2.0/schemas"
cp "$prefix"/share/glib-2.0/schemas/org.gtk.*.xml "$stage/share/glib-2.0/schemas/"
glib-compile-schemas "$stage/share/glib-2.0/schemas"

# Icons: Adwaita (GTK's own theme) without its biggest sizes, hicolor, ours.
mkdir -p "$stage/share/icons"
cp -r "$prefix/share/icons/Adwaita" "$stage/share/icons/"
rm -rf "$stage"/share/icons/Adwaita/256x256 "$stage"/share/icons/Adwaita/512x512 \
       "$stage"/share/icons/Adwaita/cursors
cp -r "$prefix/share/icons/hicolor" "$stage/share/icons/"
mkdir -p "$stage/share/icons/hicolor/scalable/apps" "$stage/share/manzolo-notepad/icons/toolbar"
cp "$root/data/it.manzolo.Notepad.svg" "$stage/share/icons/hicolor/scalable/apps/"
cp "$root"/data/toolbar/*.svg "$stage/share/manzolo-notepad/icons/toolbar/"
# Only the folders that hold something: hicolor comes with some 690 empty
# ones, and GTK looks into each of them at every start (measured with Manzolo
# Commander on Windows 11 and its antivirus: 8 s to the window with them,
# 3.7 s without). And no icon-theme.cache: unpacking the zip gives the
# folders the date of that moment, newer than the cache, which GTK then
# takes for outdated and does not read.
rm -f "$stage"/share/icons/*/icon-theme.cache
find "$stage/share/icons" -type d -empty -delete

# The languages and colour styles of GtkSourceView.
cp -r "$prefix/share/gtksourceview-4" "$stage/share/"

cp "$root/LICENSE" "$stage/LICENSE.txt"
cat > "$stage/README.txt" <<EOF
Manzolo Notepad $version for Windows (64 bit)

Start it with bin\\manzolo-notepad.exe. The folder can live anywhere (a USB
stick too): nothing is installed, and deleting the folder removes it.
Settings and the open tabs are kept in %LOCALAPPDATA%\\manzolo-notepad.

https://github.com/manzolo/manzolo-notepad
EOF

(cd "$root/dist" && zip -qr9 "$name.zip" "$name")
echo "package: dist/$name.zip, $(du -h "$root/dist/$name.zip" | cut -f1) ($(du -sh "$stage" | cut -f1) unpacked)"
