/* app.c - the application: its actions, its menu bar and its shortcuts. */
#include "app.h"

#include "settings.h"
#include "window.h"

#ifndef APP_ID
#define APP_ID "it.manzolo.Notepad"
#endif
#ifndef APP_VERSION
#define APP_VERSION "dev"
#endif

/* ---- settings shared by every window ----------------------------------- */

static void
apply_dark_theme (void)
{
  g_object_set (gtk_settings_get_default (),
                "gtk-application-prefer-dark-theme",
                settings_get ()->dark_theme, NULL);
}

static void
apply_settings_to_windows (GtkApplication *app)
{
  GList *l;

  for (l = gtk_application_get_windows (app); l != NULL; l = l->next)
    notepad_window_apply_settings (l->data);
}

/* The setting behind each check item of the "Visualizza" menu. */
static gboolean *
toggle_setting (const gchar *action_name)
{
  Settings *s = settings_get ();

  if (g_str_equal (action_name, "wrap"))
    return &s->wrap;
  if (g_str_equal (action_name, "line-numbers"))
    return &s->line_numbers;
  if (g_str_equal (action_name, "highlight-line"))
    return &s->highlight_line;
  if (g_str_equal (action_name, "line-endings"))
    return &s->line_endings;
  if (g_str_equal (action_name, "dark-theme"))
    return &s->dark_theme;
  return NULL;
}

static void
on_toggle_changed (GSimpleAction *action, GVariant *state, gpointer user_data)
{
  gboolean *setting = toggle_setting (g_action_get_name (G_ACTION (action)));

  if (setting == NULL)
    return;
  *setting = g_variant_get_boolean (state);
  g_simple_action_set_state (action, state);

  apply_dark_theme ();
  apply_settings_to_windows (user_data);
}

static void
set_font_size (GtkApplication *app, gint points)
{
  settings_get ()->font_size = CLAMP (points, SETTINGS_FONT_SIZE_MIN,
                                      SETTINGS_FONT_SIZE_MAX);
  apply_settings_to_windows (app);
}

static void
on_zoom_in (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  set_font_size (user_data, settings_get ()->font_size + 1);
}

static void
on_zoom_out (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  set_font_size (user_data, settings_get ()->font_size - 1);
}

static void
on_zoom_reset (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  set_font_size (user_data, SETTINGS_FONT_SIZE_DEFAULT);
}

/* ---- application actions ----------------------------------------------- */

static void
on_new_window (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  gtk_window_present (GTK_WINDOW (notepad_window_new (user_data)));
}

static void
on_quit (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  /* Closing a window changes the application's list: walk a copy. Stop at
   * the first window the user decides to keep. */
  GList *windows = g_list_copy (gtk_application_get_windows (user_data));
  GList *l;

  for (l = windows; l != NULL; l = l->next)
    if (!notepad_window_try_close (l->data))
      break;
  g_list_free (windows);
}

static void
on_about (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  gtk_show_about_dialog (gtk_application_get_active_window (user_data),
                         "program-name", "Manzolo Notepad",
                         "version", APP_VERSION,
                         "comments", "Un editor di testo minimale e leggero",
                         "copyright", "© 2026 Andrea Manzi",
                         "license-type", GTK_LICENSE_MIT_X11,
                         "logo-icon-name", APP_ID,
                         NULL);
}

static const GActionEntry app_actions[] = {
  { "new-window", on_new_window },
  { "quit", on_quit },
  { "about", on_about },
  { "zoom-in", on_zoom_in },
  { "zoom-out", on_zoom_out },
  { "zoom-reset", on_zoom_reset },
  { "wrap", NULL, NULL, "false", on_toggle_changed },
  { "line-numbers", NULL, NULL, "false", on_toggle_changed },
  { "highlight-line", NULL, NULL, "false", on_toggle_changed },
  { "line-endings", NULL, NULL, "false", on_toggle_changed },
  { "dark-theme", NULL, NULL, "false", on_toggle_changed },
};

/* ---- menu bar and shortcuts -------------------------------------------- */

typedef struct {
  const gchar *label;     /* NULL starts a new section (a separator) */
  const gchar *action;
} MenuItem;

static GMenu *
build_menu (const MenuItem *items, gsize n_items)
{
  GMenu *menu = g_menu_new ();
  GMenu *section = g_menu_new ();
  gsize  i;

  for (i = 0; i < n_items; i++)
    {
      if (items[i].label != NULL)
        {
          g_menu_append (section, items[i].label, items[i].action);
          continue;
        }
      g_menu_append_section (menu, NULL, G_MENU_MODEL (section));
      g_object_unref (section);
      section = g_menu_new ();
    }
  g_menu_append_section (menu, NULL, G_MENU_MODEL (section));
  g_object_unref (section);
  return menu;
}

static void
append_submenu (GMenu *bar, const gchar *label, const MenuItem *items,
                gsize n_items)
{
  GMenu *menu = build_menu (items, n_items);

  g_menu_append_submenu (bar, label, G_MENU_MODEL (menu));
  g_object_unref (menu);
}

static void
setup_menubar (GtkApplication *app)
{
  static const MenuItem file_items[] = {
    { "_Nuovo", "win.new" },
    { "Nuova _finestra", "app.new-window" },
    { "_Apri…", "win.open" },
    { "_Ricarica dal disco", "win.reload" },
    { NULL },
    { "_Salva", "win.save" },
    { "Salva _come…", "win.save-as" },
    { NULL },
    { "C_hiudi scheda", "win.close-tab" },
    { "Chiudi fi_nestra", "win.close" },
    { "_Esci", "app.quit" },
  };
  static const MenuItem edit_items[] = {
    { "_Annulla", "win.undo" },
    { "_Ripeti", "win.redo" },
    { NULL },
    { "_Taglia", "win.cut" },
    { "_Copia", "win.copy" },
    { "_Incolla", "win.paste" },
    { NULL },
    { "_Seleziona tutto", "win.select-all" },
    { NULL },
    { "Converti i fine riga in _LF (Unix)", "win.convert-lf" },
    { "Converti i fine riga in C_RLF (Windows)", "win.convert-crlf" },
  };
  static const MenuItem search_items[] = {
    { "_Trova…", "win.find" },
    { "Trova _successivo", "win.find-next" },
    { "Trova _precedente", "win.find-previous" },
  };
  static const MenuItem view_items[] = {
    { "_A capo automatico", "app.wrap" },
    { "_Numeri di riga", "app.line-numbers" },
    { "_Evidenzia la riga corrente", "app.highlight-line" },
    { "_Fine riga visibili", "app.line-endings" },
    { "_Tema scuro", "app.dark-theme" },
    { NULL },
    { "Vista e_sadecimale (sola lettura)", "win.hex-view" },
    { NULL },
    { "Scheda s_uccessiva", "win.next-tab" },
    { "Scheda _precedente", "win.previous-tab" },
    { NULL },
    { "_Ingrandisci il testo", "app.zoom-in" },
    { "_Riduci il testo", "app.zoom-out" },
    { "_Dimensione normale", "app.zoom-reset" },
  };
  static const MenuItem help_items[] = {
    { "_Informazioni", "app.about" },
  };
  GMenu *bar = g_menu_new ();

  append_submenu (bar, "_File", file_items, G_N_ELEMENTS (file_items));
  append_submenu (bar, "_Modifica", edit_items, G_N_ELEMENTS (edit_items));
  append_submenu (bar, "_Cerca", search_items, G_N_ELEMENTS (search_items));
  append_submenu (bar, "_Visualizza", view_items, G_N_ELEMENTS (view_items));
  append_submenu (bar, "A_iuto", help_items, G_N_ELEMENTS (help_items));

  gtk_application_set_menubar (app, G_MENU_MODEL (bar));
  g_object_unref (bar);
}

static void
setup_shortcuts (GtkApplication *app)
{
  static const struct {
    const gchar *action;
    const gchar *accels[4];
  } shortcuts[] = {
    { "win.new", { "<Primary>n" } },
    { "app.new-window", { "<Primary><Shift>n" } },
    { "win.open", { "<Primary>o" } },
    { "win.save", { "<Primary>s" } },
    { "win.save-as", { "<Primary><Shift>s" } },
    { "win.reload", { "F5" } },
    { "win.close-tab", { "<Primary>w" } },
    { "win.close", { "<Primary><Shift>w" } },
    { "win.hex-view", { "<Primary>h" } },
    { "win.next-tab", { "<Primary>Page_Down", "<Primary>Tab" } },
    { "win.previous-tab", { "<Primary>Page_Up", "<Primary><Shift>Tab",
                            "<Primary>ISO_Left_Tab" } },
    { "app.quit", { "<Primary>q" } },
    { "win.undo", { "<Primary>z" } },
    { "win.redo", { "<Primary>y", "<Primary><Shift>z" } },
    { "win.cut", { "<Primary>x" } },
    { "win.copy", { "<Primary>c" } },
    { "win.paste", { "<Primary>v" } },
    { "win.select-all", { "<Primary>a" } },
    { "win.find", { "<Primary>f" } },
    { "win.find-next", { "<Primary>g", "F3" } },
    { "win.find-previous", { "<Primary><Shift>g", "<Shift>F3" } },
    { "app.zoom-in", { "<Primary>plus", "<Primary>equal", "<Primary>KP_Add" } },
    { "app.zoom-out", { "<Primary>minus", "<Primary>KP_Subtract" } },
    { "app.zoom-reset", { "<Primary>0" } },
  };
  gsize i;

  for (i = 0; i < G_N_ELEMENTS (shortcuts); i++)
    gtk_application_set_accels_for_action (app, shortcuts[i].action,
                                           shortcuts[i].accels);
}

/* ---- application life -------------------------------------------------- */

static void
on_startup (GApplication *app, gpointer user_data)
{
  static const gchar *const toggles[] = {
    "wrap", "line-numbers", "highlight-line", "line-endings", "dark-theme"
  };
  gchar *path = settings_default_path ();
  gsize  i;

  settings_load_from (settings_get (), path);
  g_free (path);

  g_action_map_add_action_entries (G_ACTION_MAP (app), app_actions,
                                   G_N_ELEMENTS (app_actions), app);
  for (i = 0; i < G_N_ELEMENTS (toggles); i++)
    {
      GAction *action = g_action_map_lookup_action (G_ACTION_MAP (app),
                                                    toggles[i]);

      g_simple_action_set_state (
          G_SIMPLE_ACTION (action),
          g_variant_new_boolean (*toggle_setting (toggles[i])));
    }

  gtk_window_set_default_icon_name (APP_ID);
  apply_dark_theme ();
  setup_menubar (GTK_APPLICATION (app));
  setup_shortcuts (GTK_APPLICATION (app));
}

static void
on_activate (GApplication *app, gpointer user_data)
{
  gtk_window_present (GTK_WINDOW (notepad_window_new (GTK_APPLICATION (app))));
}

/* Files given on the command line, or by the file manager: each in a tab
 * of the window in front. */
static void
on_open (GApplication *app, GFile **files, gint n_files, const gchar *hint,
         gpointer user_data)
{
  GtkWindow *window =
      gtk_application_get_active_window (GTK_APPLICATION (app));
  gint       i;

  if (window == NULL)
    window = GTK_WINDOW (notepad_window_new (GTK_APPLICATION (app)));
  gtk_window_present (window);

  for (i = 0; i < n_files; i++)
    notepad_window_open_file (GTK_WIDGET (window), files[i]);
}

static void
on_shutdown (GApplication *app, gpointer user_data)
{
  gchar *path = settings_default_path ();

  settings_save_to (settings_get (), path);
  g_free (path);
}

GtkApplication *
notepad_app_new (GApplicationFlags flags)
{
  GtkApplication *app = gtk_application_new (APP_ID,
                                             G_APPLICATION_HANDLES_OPEN |
                                             flags);

  /* On Wayland a window is told apart by the name of its program: with
   * the application id there, docks and task bars find the menu entry and
   * the icon, which are named after it. */
  g_set_prgname (APP_ID);
  g_set_application_name ("Manzolo Notepad");
  g_signal_connect (app, "startup", G_CALLBACK (on_startup), NULL);
  g_signal_connect (app, "activate", G_CALLBACK (on_activate), NULL);
  g_signal_connect (app, "open", G_CALLBACK (on_open), NULL);
  g_signal_connect (app, "shutdown", G_CALLBACK (on_shutdown), NULL);
  return app;
}
