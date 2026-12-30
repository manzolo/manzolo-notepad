project('manzolo-notepad', 'c',
  version: '0.25.0',
  license: 'MIT',
  meson_version: '>= 0.56',
  default_options: [
    'c_std=gnu11',
    'warning_level=2',
    'buildtype=release',
  ],
)

app_id = 'it.manzolo.Notepad'

# GTK3 brings GLib, GIO, Pango and Cairo; GtkSourceView adds language colours.
gtk = dependency('gtk+-3.0', version: '>= 3.22')
sourceview = dependency('gtksourceview-4', version: '>= 4.0')
# To look for VTE, the terminal, when it is asked for: not needed to build.
gmodule = dependency('gmodule-no-export-2.0')

icons_dir = get_option('prefix') / get_option('datadir') / 'manzolo-notepad' / 'icons'

add_project_arguments(
  '-DAPP_ID="@0@"'.format(app_id),
  '-DTOOLBAR_ICONS_DIR="@0@"'.format(icons_dir / 'toolbar'),
  '-DSOURCE_TOOLBAR_ICONS_DIR="@0@"'.format(meson.current_source_dir() / 'data' / 'toolbar'),
  '-DAPP_VERSION="@0@"'.format(meson.project_version()),
  # GTK callbacks rarely use all of their arguments.
  '-Wno-unused-parameter',
  # The tables of actions leave their last fields empty on purpose.
  '-Wno-missing-field-initializers',
  language: 'c',
)

# Everything but main() is a library, so that the tests can link it.
core = static_library('notepad-core',
  'src/app.c',
  'src/activity.c',
  'src/changes.c',
  'src/column.c',
  'src/compare.c',
  'src/diff.c',
  'src/document.c',
  'src/editor.c',
  'src/fileio.c',
  'src/format.c',
  'src/history.c',
  'src/launch.c',
  'src/looks.c',
  'src/palette.c',
  'src/positions.c',
  'src/recent.c',
  'src/search.c',
  'src/session.c',
  'src/settings.c',
  'src/shortcuts.c',
  'src/syntax.c',
  'src/terminal.c',
  'src/undo.c',
  'src/window.c',
  dependencies: [gtk, sourceview, gmodule],
)
core_dep = declare_dependency(
  link_with: core,
  include_directories: include_directories('src'),
  dependencies: [gtk, sourceview, gmodule],
)

# On Windows: the icon inside the .exe, and no console window behind it.
notepad_sources = ['src/main.c']
if host_machine.system() == 'windows'
  notepad_sources += import('windows').compile_resources(
    'data' / 'windows' / 'manzolo-notepad.rc',
    depend_files: 'data' / 'windows' / 'manzolo-notepad.ico',
  )
endif

notepad_exe = executable('manzolo-notepad', notepad_sources,
  dependencies: core_dep,
  win_subsystem: 'windows',
  install: true,
)

install_data('data' / app_id + '.desktop',
  install_dir: get_option('datadir') / 'applications',
)
install_data('data' / app_id + '.svg',
  install_dir: get_option('datadir') / 'icons' / 'hicolor' / 'scalable' / 'apps',
)

# None of the tests needs a display.
foreach name : ['undo', 'fileio', 'search', 'settings', 'column', 'session',
               'positions', 'diff', 'activity', 'history', 'syntax', 'format', 'recent',
               'launch']
  test(name,
    executable('test-' + name, 'tests' / 'test-' + name + '.c',
      dependencies: [core_dep,
                     meson.get_compiler('c').find_library('m', required: false)],
    ),
  )
endforeach

# Not a test: opens the real window on a display that nobody sees and saves
# pictures of it. See tests/gui-snapshot.sh.
gui_snapshot = executable('gui-snapshot', 'tests' / 'gui-snapshot.c',
  dependencies: [core_dep, meson.get_compiler('c').find_library('m')],
  build_by_default: false,
)
# ...and run by "meson test" too, so that a green "make test" covers the
# window: skipped where broadwayd is missing.
test('gui', find_program('tests' / 'gui-snapshot.sh'),
  args: [meson.current_build_dir() / 'snapshots'],
  env: ['GUI_SNAPSHOT_BUILD=' + meson.current_build_dir()],
  depends: [gui_snapshot, notepad_exe],
  timeout: 600,
  is_parallel: false,
  suite: 'window',
)

# A real drag with the mouse, on Xvfb: skipped where it or xdotool is
# missing. See tests/drag-drop.sh.
drag_source = executable('drag-source', 'tests' / 'drag-source.c',
  dependencies: dependency('gtk+-3.0'),
  build_by_default: false,
)
test('drag-drop', find_program('tests' / 'drag-drop.sh'),
  env: ['GUI_SNAPSHOT_BUILD=' + meson.current_build_dir()],
  depends: [drag_source, notepad_exe],
  timeout: 60,
  is_parallel: false,
  suite: 'window',
)

# The page drawn whole after the search bar closes: see tests/redraw.sh.
screen_colour = executable('screen-colour', 'tests' / 'screen-colour.c',
  dependencies: dependency('gtk+-3.0'),
  build_by_default: false,
)
test('redraw', find_program('tests' / 'redraw.sh'),
  env: ['GUI_SNAPSHOT_BUILD=' + meson.current_build_dir()],
  depends: [screen_colour, notepad_exe],
  timeout: 60,
  is_parallel: false,
  suite: 'window',
)

# The icons of the toolbar: one set, drawn for it on the grid and in the
# colours of Manzolo Commander's.
install_data(
  'data' / 'toolbar' / 'column.svg',
  'data' / 'toolbar' / 'copy.svg',
  'data' / 'toolbar' / 'cut.svg',
  'data' / 'toolbar' / 'find.svg',
  'data' / 'toolbar' / 'new.svg',
  'data' / 'toolbar' / 'open.svg',
  'data' / 'toolbar' / 'paste.svg',
  'data' / 'toolbar' / 'redo.svg',
  'data' / 'toolbar' / 'replace.svg',
  'data' / 'toolbar' / 'run.svg',
  'data' / 'toolbar' / 'save.svg',
  'data' / 'toolbar' / 'undo.svg',
  install_dir: icons_dir / 'toolbar',
)
