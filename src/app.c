/* app.c - the application: its actions, its menu bar and its shortcuts. */
#include "app.h"

#include <signal.h>
#ifdef G_OS_UNIX
#include <glib-unix.h>
#include <gio/gdesktopappinfo.h>
#endif
#include <string.h>

#include "search.h"
#include "recent.h"
#include "settings.h"
#include "window.h"

#ifndef APP_ID
#define APP_ID "it.manzolo.Notepad"
#endif
#ifndef APP_VERSION
#define APP_VERSION "dev"
#endif

/* ---- settings shared by every window ----------------------------------- */

/* The theme the desktop asked for, before this program changed it. */
static gchar *desktop_theme;
static gchar *desktop_icons;  /* the desktop's icon theme, as found */

/* Is there a GTK3 theme called `name` (Adwaita and HighContrast are built
 * into GTK)? */
static gboolean
gtk_theme_exists (const gchar *name)
{
  const gchar *const *dirs = g_get_system_data_dirs ();
  gchar              *path;
  gboolean            found;

  if (g_str_equal (name, "Adwaita") || g_str_equal (name, "HighContrast"))
    return TRUE;
  path = g_build_filename (g_get_user_data_dir (), "themes", name, "gtk-3.0",
                           NULL);
  found = g_file_test (path, G_FILE_TEST_IS_DIR);
  g_free (path);
  if (!found)
    {
      path = g_build_filename (g_get_home_dir (), ".themes", name, "gtk-3.0",
                               NULL);
      found = g_file_test (path, G_FILE_TEST_IS_DIR);
      g_free (path);
    }
  for (; !found && *dirs != NULL; dirs++)
    {
      path = g_build_filename (*dirs, "themes", name, "gtk-3.0", NULL);
      found = g_file_test (path, G_FILE_TEST_IS_DIR);
      g_free (path);
    }
  return found;
}

/* Is the icon theme `name` installed, for this user or for all? */
static gboolean
icon_theme_installed (const gchar *name)
{
  const gchar *const *dirs = g_get_system_data_dirs ();
  gchar              *path;
  gboolean            found;

  path = g_build_filename (g_get_user_data_dir (), "icons", name,
                           "index.theme", NULL);
  found = g_file_test (path, G_FILE_TEST_EXISTS);
  g_free (path);
  for (; !found && *dirs != NULL; dirs++)
    {
      path = g_build_filename (*dirs, "icons", name, "index.theme", NULL);
      found = g_file_test (path, G_FILE_TEST_EXISTS);
      g_free (path);
    }
  return found;
}

/* Light or dark as the setting says, whatever the desktop's theme: a dark
 * desktop theme ("Yaru-purple-dark") gives way to its light twin
 * ("Yaru-purple"), or to Adwaita if it has none; a light one, to its dark
 * twin, or to GTK's dark variant of it. The icons are the desktop's, or
 * Manzolo (Manzolo-Dark with the dark theme) when chosen and installed. */
static void
apply_dark_theme (void)
{
  GtkSettings *gtk = gtk_settings_get_default ();
  gboolean     dark = settings_get ()->dark_theme;
  gchar       *base, *theme;
  gboolean     prefer_dark = FALSE;

  if (desktop_theme == NULL)
    g_object_get (gtk, "gtk-theme-name", &desktop_theme, NULL);
  if (desktop_theme == NULL)
    desktop_theme = g_strdup ("Adwaita");
  if (desktop_icons == NULL)
    g_object_get (gtk, "gtk-icon-theme-name", &desktop_icons, NULL);

  base = g_strdup (desktop_theme);
  if (g_str_has_suffix (base, "-dark") || g_str_has_suffix (base, "-Dark"))
    base[strlen (base) - 5] = '\0';
  if (!gtk_theme_exists (base))
    {
      g_free (base);
      base = g_strdup ("Adwaita");
    }

  if (!dark)
    theme = g_strdup (base);
  else
    {
      theme = g_strconcat (base, "-dark", NULL);
      if (!gtk_theme_exists (theme))
        {
          g_free (theme);
          theme = g_strdup (base);
          prefer_dark = TRUE;
        }
    }
  g_object_set (gtk, "gtk-theme-name", theme,
                "gtk-application-prefer-dark-theme", prefer_dark, NULL);
  g_free (theme);
  g_free (base);

  {
    const gchar  *manzolo = dark ? "Manzolo-Dark" : "Manzolo";
    gboolean      installed = icon_theme_installed (manzolo);
    GApplication *app = g_application_get_default ();
    GAction      *choice = app != NULL
                               ? g_action_map_lookup_action (
                                     G_ACTION_MAP (app), "manzolo-icons")
                               : NULL;

    /* Offered only when there is something to switch to. */
    if (choice != NULL)
      g_simple_action_set_enabled (G_SIMPLE_ACTION (choice), installed);
    g_object_set (gtk, "gtk-icon-theme-name",
                  installed && settings_get ()->manzolo_icons ? manzolo
                                                              : desktop_icons,
                  NULL);
  }
}

static void
apply_settings_to_windows (GtkApplication *app)
{
  GList *l;

  for (l = gtk_application_get_windows (app); l != NULL; l = l->next)
    notepad_window_apply_settings (l->data);
}

/* The setting behind each check item of the "View" menu. */
static gboolean *
toggle_setting (const gchar *action_name)
{
  Settings *s = settings_get ();

  if (g_str_equal (action_name, "wrap"))
    return &s->wrap;
  if (g_str_equal (action_name, "line-numbers"))
    return &s->line_numbers;
  if (g_str_equal (action_name, "syntax-highlighting"))
    return &s->syntax_highlighting;
  if (g_str_equal (action_name, "highlight-line"))
    return &s->highlight_line;
  if (g_str_equal (action_name, "toolbar"))
    return &s->toolbar;
  if (g_str_equal (action_name, "line-endings"))
    return &s->line_endings;
  if (g_str_equal (action_name, "activity-log"))
    return &s->activity_log;
  if (g_str_equal (action_name, "dark-theme"))
    return &s->dark_theme;
  if (g_str_equal (action_name, "manzolo-icons"))
    return &s->manzolo_icons;
  return NULL;
}

static void save_settings_now (void);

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
  save_settings_now ();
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

/* Quitting keeps every tab of every window for the next start, unsaved
 * changes included. */
static void
quit_keeping_session (GtkApplication *app, gboolean ask)
{
  GList *windows, *l;

  /* Quit says so first, if the preferences ask for it; a shutdown never
   * waits for an answer. */
  if (ask && !notepad_window_confirm_unsaved (app))
    return;
  /* Closing a window changes the application's list: walk a copy. */
  windows = g_list_copy (gtk_application_get_windows (app));

  notepad_session_save_now (app);
  notepad_session_freeze ();
  for (l = windows; l != NULL; l = l->next)
    notepad_window_try_close (l->data);
  g_list_free (windows);
}

static void
on_quit (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  quit_keeping_session (user_data, TRUE);
}

#ifdef G_OS_UNIX
/* The computer shutting down, or a kill: the same as Quit. */
static gboolean
on_terminate (gpointer user_data)
{
  quit_keeping_session (user_data, FALSE);
  return G_SOURCE_CONTINUE;
}
#endif

static void
on_about (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  gtk_show_about_dialog (gtk_application_get_active_window (user_data),
                         "program-name", "Manzolo Notepad",
                         "version", APP_VERSION,
                         "comments", "A minimal, lightweight text editor",
                         "copyright", "© 2026 Andrea Manzi",
                         "license-type", GTK_LICENSE_MIT_X11,
                         "logo-icon-name", APP_ID,
                         NULL);
}

/* ---- the page of keyboard shortcuts ------------------------------------- */

/* What has no menu entry of its own. */
static const struct {
  const gchar *keys;
  const gchar *what;
} other_shortcuts[] = {
  { "Alt+drag, Alt+Shift+arrows", "Select a column" },
  { "Esc", "End a column selection, close the search bar" },
  { "Ctrl+mouse wheel", "Zoom the text in and out" },
  { "Ctrl+Enter", "A line break (↵) in a search box" },
  { "Ctrl+Shift+Enter", "A tab (⇥) in a search box" },
  { "Right click on a tab", "Copy its path, close the others…" },
};

/* "Save _As…" → "Save As" */
static gchar *
plain_label (const gchar *label)
{
  GString *out = g_string_new (NULL);

  for (; *label != '\0'; label++)
    if (*label != '_')
      g_string_append_c (out, *label);
  if (g_str_has_suffix (out->str, "…"))
    g_string_truncate (out, out->len - strlen ("…"));
  return g_string_free (out, FALSE);
}

static void
add_shortcut_row (GtkGrid *grid, gint row, const gchar *keys,
                  const gchar *what)
{
  GtkWidget *key_label = gtk_label_new (keys);
  GtkWidget *what_label = gtk_label_new (what);

  gtk_label_set_xalign (GTK_LABEL (key_label), 1.0);
  gtk_label_set_xalign (GTK_LABEL (what_label), 0.0);
  gtk_style_context_add_class (gtk_widget_get_style_context (key_label),
                               "dim-label");
  gtk_grid_attach (grid, key_label, 0, row, 1, 1);
  gtk_grid_attach (grid, what_label, 1, row, 1, 1);
}

/* Every menu entry with a shortcut, read from the menus themselves, so
 * that the page never says something the program does not do. */
static void
collect_shortcuts (GtkApplication *app, GMenuModel *menu, GtkGrid *grid,
                   gint *row)
{
  gint i;

  for (i = 0; i < g_menu_model_get_n_items (menu); i++)
    {
      GMenuModel *link;
      gchar      *label = NULL, *action = NULL;

      if ((link = g_menu_model_get_item_link (menu, i, G_MENU_LINK_SECTION)) ||
          (link = g_menu_model_get_item_link (menu, i, G_MENU_LINK_SUBMENU)))
        {
          collect_shortcuts (app, link, grid, row);
          g_object_unref (link);
          continue;
        }
      if (g_menu_model_get_item_attribute (menu, i, G_MENU_ATTRIBUTE_LABEL,
                                           "s", &label) &&
          g_menu_model_get_item_attribute (menu, i, G_MENU_ATTRIBUTE_ACTION,
                                           "s", &action))
        {
          gchar  **accels = gtk_application_get_accels_for_action (app,
                                                                   action);
          GString *keys = g_string_new (NULL);
          gsize    j;

          for (j = 0; accels[j] != NULL; j++)
            {
              guint           key;
              GdkModifierType mods;
              gchar          *shown;

              gtk_accelerator_parse (accels[j], &key, &mods);
              shown = gtk_accelerator_get_label (key, mods);
              if (keys->len > 0)
                g_string_append (keys, ", ");
              g_string_append (keys, shown);
              g_free (shown);
            }
          if (keys->len > 0)
            {
              gchar *what = plain_label (label);

              add_shortcut_row (grid, (*row)++, keys->str, what);
              g_free (what);
            }
          g_string_free (keys, TRUE);
          g_strfreev (accels);
        }
      g_free (label);
      g_free (action);
    }
}

static void
on_shortcuts (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  GtkApplication *app = user_data;
  GtkWidget      *dialog = gtk_dialog_new_with_buttons (
      "Keyboard Shortcuts", gtk_application_get_active_window (app),
      GTK_DIALOG_DESTROY_WITH_PARENT, "_Close", GTK_RESPONSE_CLOSE, NULL);
  GtkWidget      *grid = gtk_grid_new ();
  GtkWidget      *scroller = gtk_scrolled_window_new (NULL, NULL);
  gint            row = 0;
  gsize           i;

  gtk_grid_set_row_spacing (GTK_GRID (grid), 4);
  gtk_grid_set_column_spacing (GTK_GRID (grid), 16);
  g_object_set (grid, "margin", 12, NULL);
  collect_shortcuts (app, gtk_application_get_menubar (app), GTK_GRID (grid),
                     &row);
  for (i = 0; i < G_N_ELEMENTS (other_shortcuts); i++)
    add_shortcut_row (GTK_GRID (grid), row++, other_shortcuts[i].keys,
                      other_shortcuts[i].what);
  gtk_container_add (GTK_CONTAINER (scroller), grid);
  gtk_scrolled_window_set_min_content_height (GTK_SCROLLED_WINDOW (scroller),
                                              420);
  gtk_scrolled_window_set_propagate_natural_width (
      GTK_SCROLLED_WINDOW (scroller), TRUE);
  gtk_box_pack_start (
      GTK_BOX (gtk_dialog_get_content_area (GTK_DIALOG (dialog))), scroller,
      TRUE, TRUE, 0);
  g_signal_connect (dialog, "response", G_CALLBACK (gtk_widget_destroy), NULL);
  gtk_widget_show_all (dialog);
}

/* ---- colours of the page ------------------------------------------------ */

/* Where the searches typed are kept, when they are. */
static gchar *
searches_path (void)
{
  return g_build_filename (g_get_user_data_dir (), "manzolo-notepad",
                           "searches.ini", NULL);
}

static void
save_settings_now (void)
{
  gchar *path = settings_default_path ();

  settings_save_to (settings_get (), path);
  g_free (path);
}

static void
rgba_of (guint32 color, GdkRGBA *rgba)
{
  rgba->red = ((color >> 16) & 0xff) / 255.0;
  rgba->green = ((color >> 8) & 0xff) / 255.0;
  rgba->blue = (color & 0xff) / 255.0;
  rgba->alpha = 1.0;
}

static guint32
color_of (const GdkRGBA *rgba)
{
  return (guint32) (CLAMP (rgba->red, 0, 1) * 255 + 0.5) << 16 |
         (guint32) (CLAMP (rgba->green, 0, 1) * 255 + 0.5) << 8 |
         (guint32) (CLAMP (rgba->blue, 0, 1) * 255 + 0.5);
}

/* A colour picked: every window takes it, and it is kept at once. */
static void
on_color_set (GtkColorButton *button, gpointer user_data)
{
  const PaletteEntry *entry = g_object_get_data (G_OBJECT (button),
                                                 "palette-entry");
  GdkRGBA             rgba;

  gtk_color_chooser_get_rgba (GTK_COLOR_CHOOSER (button), &rgba);
  palette_set (&settings_get ()->colors, entry, color_of (&rgba));
  apply_settings_to_windows (user_data);
  save_settings_now ();
}

/* The buttons show the colours of the settings again. */
static void
show_colors (GtkWidget *grid)
{
  GList *children = gtk_container_get_children (GTK_CONTAINER (grid));
  GList *l;

  for (l = children; l != NULL; l = l->next)
    {
      const PaletteEntry *entry = g_object_get_data (l->data,
                                                     "palette-entry");
      GdkRGBA             rgba;

      if (entry == NULL)
        continue;
      rgba_of (palette_get (&settings_get ()->colors, entry), &rgba);
      gtk_color_chooser_set_rgba (GTK_COLOR_CHOOSER (l->data), &rgba);
    }
  g_list_free (children);
}

#define RESPONSE_DEFAULTS 1

static void
on_colors_response (GtkDialog *dialog, gint response, gpointer user_data)
{
  if (response != RESPONSE_DEFAULTS)
    {
      gtk_widget_destroy (GTK_WIDGET (dialog));
      return;
    }
  settings_get ()->colors = *palette_defaults ();
  show_colors (g_object_get_data (G_OBJECT (dialog), "grid"));
  apply_settings_to_windows (user_data);
  save_settings_now ();
}

static void
on_colors (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  GtkApplication *app = user_data;
  GtkWidget      *dialog = gtk_dialog_new_with_buttons (
      "Colors", gtk_application_get_active_window (app),
      GTK_DIALOG_DESTROY_WITH_PARENT, "Restore _Defaults", RESPONSE_DEFAULTS,
      "_Close", GTK_RESPONSE_CLOSE, NULL);
  GtkWidget      *grid = gtk_grid_new ();
  guint           i;

  gtk_grid_set_row_spacing (GTK_GRID (grid), 6);
  gtk_grid_set_column_spacing (GTK_GRID (grid), 16);
  g_object_set (grid, "margin", 12, NULL);
  for (i = 0; i < palette_n_entries; i++)
    {
      const PaletteEntry *entry = &palette_entries[i];
      GtkWidget          *label = gtk_label_new (entry->label);
      GtkWidget          *button = gtk_color_button_new ();

      gtk_label_set_xalign (GTK_LABEL (label), 0.0);
      gtk_color_chooser_set_use_alpha (GTK_COLOR_CHOOSER (button), FALSE);
      gtk_color_button_set_title (GTK_COLOR_BUTTON (button), entry->label);
      g_object_set_data (G_OBJECT (button), "palette-entry", (gpointer) entry);
      g_signal_connect (button, "color-set", G_CALLBACK (on_color_set), app);
      gtk_grid_attach (GTK_GRID (grid), label, 0, (gint) i, 1, 1);
      gtk_grid_attach (GTK_GRID (grid), button, 1, (gint) i, 1, 1);
    }
  show_colors (grid);
  g_object_set_data (G_OBJECT (dialog), "grid", grid);
  gtk_box_pack_start (
      GTK_BOX (gtk_dialog_get_content_area (GTK_DIALOG (dialog))), grid, TRUE,
      TRUE, 0);
  g_signal_connect (dialog, "response", G_CALLBACK (on_colors_response), app);
  gtk_widget_show_all (dialog);
}

/* ---- the font ----------------------------------------------------------- */

gboolean
notepad_font_filter (const PangoFontFamily *family, const PangoFontFace *face,
                     gpointer data)
{
  return pango_font_family_is_monospace ((PangoFontFamily *) family);
}

#define RESPONSE_DEFAULT_FONT 1

/* The font button of the Preferences window, while it is open. */
static GtkWidget *preferences_font;

/* "Monospace 11", or the desktop's monospace font. */
static gchar *
font_name (void)
{
  Settings *s = settings_get ();

  return s->font_family[0] != '\0'
             ? g_strdup_printf ("%s %d", s->font_family, s->font_size)
             : g_strdup_printf ("Desktop monospace %d", s->font_size);
}

static void
show_font_in_preferences (void)
{
  gchar *name;

  if (preferences_font == NULL)
    return;
  name = font_name ();
  gtk_button_set_label (GTK_BUTTON (preferences_font), name);
  g_free (name);
}

static void
on_font_response (GtkDialog *dialog, gint response, gpointer user_data)
{
  Settings *settings = settings_get ();

  if (response == GTK_RESPONSE_OK)
    {
      PangoFontDescription *font = gtk_font_chooser_get_font_desc (
          GTK_FONT_CHOOSER (dialog));

      if (font != NULL)
        {
          const gchar *family = pango_font_description_get_family (font);
          gint size = pango_font_description_get_size (font) / PANGO_SCALE;

          g_strlcpy (settings->font_family, family != NULL ? family : "",
                     sizeof settings->font_family);
          if (size > 0)
            settings->font_size = CLAMP (size, SETTINGS_FONT_SIZE_MIN,
                                         SETTINGS_FONT_SIZE_MAX);
          pango_font_description_free (font);
        }
    }
  else if (response == RESPONSE_DEFAULT_FONT)
    {
      settings->font_family[0] = '\0';
      settings->font_size = SETTINGS_FONT_SIZE_DEFAULT;
    }
  if (response == GTK_RESPONSE_OK || response == RESPONSE_DEFAULT_FONT)
    {
      apply_settings_to_windows (user_data);
      save_settings_now ();
      show_font_in_preferences ();
    }
  gtk_widget_destroy (GTK_WIDGET (dialog));
}

static void
on_font (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  Settings  *settings = settings_get ();
  GtkWidget *dialog = gtk_font_chooser_dialog_new (
      "Font", gtk_application_get_active_window (user_data));
  gchar     *now = g_strdup_printf (
      "%s %d", settings->font_family[0] != '\0' ? settings->font_family
                                                 : "Monospace",
      settings->font_size);

  /* Only fonts whose letters are all as wide: the column selection and
   * the invisible characters count on it. */
  gtk_font_chooser_set_filter_func (GTK_FONT_CHOOSER (dialog),
                                    notepad_font_filter, NULL, NULL);
  /* A family and a size: the text has no bold or italic of its own, so
   * the faces are not offered. */
  gtk_font_chooser_set_level (GTK_FONT_CHOOSER (dialog),
                              GTK_FONT_CHOOSER_LEVEL_FAMILY |
                                  GTK_FONT_CHOOSER_LEVEL_SIZE);
  gtk_font_chooser_set_font (GTK_FONT_CHOOSER (dialog), now);
  gtk_font_chooser_set_preview_text (
      GTK_FONT_CHOOSER (dialog), "for (i = 0; i < 10; i++)  // 0O 1lI |");
  gtk_dialog_add_button (GTK_DIALOG (dialog), "_Default",
                         RESPONSE_DEFAULT_FONT);
  g_signal_connect (dialog, "response", G_CALLBACK (on_font_response),
                    user_data);
  gtk_widget_show (dialog);
  g_free (now);
}

/* ---- preferences ------------------------------------------------------- */

static void
on_preference_toggled (GtkToggleButton *button, gpointer setting)
{
  *(gboolean *) setting = gtk_toggle_button_get_active (button);
  save_settings_now ();
}

/* A choice, with what it means underneath in smaller words. */
static GtkWidget *
preference (const gchar *label, const gchar *meaning, gboolean *setting)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 2);
  GtkWidget *check = gtk_check_button_new_with_mnemonic (label);
  GtkWidget *words = gtk_label_new (meaning);

  gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (check), *setting);
  g_signal_connect (check, "toggled", G_CALLBACK (on_preference_toggled),
                    setting);
  gtk_label_set_line_wrap (GTK_LABEL (words), TRUE);
  /* A least width too: a label that wraps would otherwise ask for a
   * few words per line, and the window would grow tall. */
  gtk_label_set_width_chars (GTK_LABEL (words), 44);
  gtk_label_set_max_width_chars (GTK_LABEL (words), 52);
  gtk_label_set_xalign (GTK_LABEL (words), 0.0);
  gtk_style_context_add_class (gtk_widget_get_style_context (words),
                               "dim-label");
  g_object_set (words, "margin-start", 26, NULL);
  gtk_box_pack_start (GTK_BOX (box), check, FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (box), words, FALSE, FALSE, 0);
  return box;
}

/* A choice that is an action of the program: the box follows its state,
 * from wherever it is changed. */
static GtkWidget *
action_preference (const gchar *label, const gchar *meaning,
                   const gchar *action)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 2);
  GtkWidget *check = gtk_check_button_new_with_mnemonic (label);
  GtkWidget *words = gtk_label_new (meaning);

  gtk_actionable_set_action_name (GTK_ACTIONABLE (check), action);
  gtk_label_set_line_wrap (GTK_LABEL (words), TRUE);
  /* A least width too: a label that wraps would otherwise ask for a
   * few words per line, and the window would grow tall. */
  gtk_label_set_width_chars (GTK_LABEL (words), 44);
  gtk_label_set_max_width_chars (GTK_LABEL (words), 52);
  gtk_label_set_xalign (GTK_LABEL (words), 0.0);
  gtk_style_context_add_class (gtk_widget_get_style_context (words),
                               "dim-label");
  g_object_set (words, "margin-start", 26, NULL);
  gtk_box_pack_start (GTK_BOX (box), check, FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (box), words, FALSE, FALSE, 0);
  return box;
}

/* A label on the left, a button on the right that opens a window. */
static GtkWidget *
button_preference (const gchar *label, GtkWidget *button)
{
  GtkWidget *row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 12);
  GtkWidget *words = gtk_label_new_with_mnemonic (label);

  gtk_label_set_mnemonic_widget (GTK_LABEL (words), button);
  gtk_label_set_xalign (GTK_LABEL (words), 0.0);
  gtk_widget_set_size_request (words, 90, -1);
  gtk_box_pack_start (GTK_BOX (row), words, FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (row), button, FALSE, FALSE, 0);
  return row;
}

static GtkWidget *
section_title (const gchar *text)
{
  GtkWidget *title = gtk_label_new (NULL);
  gchar     *markup = g_markup_printf_escaped ("<b>%s</b>", text);

  gtk_label_set_markup (GTK_LABEL (title), markup);
  gtk_label_set_xalign (GTK_LABEL (title), 0.0);
  g_free (markup);
  return title;
}

static void
on_tab_width_changed (GtkSpinButton *spin, gpointer app)
{
  settings_get ()->tab_width = gtk_spin_button_get_value_as_int (spin);
  apply_settings_to_windows (app);
  save_settings_now ();
}

static void
on_tab_spaces_toggled (GtkToggleButton *button, gpointer app)
{
  settings_get ()->tab_spaces = gtk_toggle_button_get_active (button);
  apply_settings_to_windows (app);
  save_settings_now ();
}

static void
on_remember_toggled (GtkToggleButton *button, gpointer app)
{
  gchar *path = searches_path ();

  settings_get ()->remember_searches = gtk_toggle_button_get_active (button);
  search_history_set_remember (path, settings_get ()->remember_searches);
  save_settings_now ();
  g_free (path);
}

/* A choice among a few words: the settings field it fills. */
static void
on_choice_changed (GtkComboBox *combo, gpointer target)
{
  const gchar *id = gtk_combo_box_get_active_id (combo);

  if (id == NULL)
    return;
  g_strlcpy (target, id, GPOINTER_TO_SIZE (g_object_get_data (
                             G_OBJECT (combo), "target-size")));
  save_settings_now ();
}

static GtkWidget *
choice (const gchar *const *ids, const gchar *const *labels, gchar *target,
        gsize size)
{
  GtkWidget *combo = gtk_combo_box_text_new ();
  gsize      i;

  for (i = 0; ids[i] != NULL; i++)
    gtk_combo_box_text_append (GTK_COMBO_BOX_TEXT (combo), ids[i], labels[i]);
  gtk_combo_box_set_active_id (GTK_COMBO_BOX (combo), target);
  g_object_set_data (G_OBJECT (combo), "target-size", GSIZE_TO_POINTER (size));
  g_signal_connect (combo, "changed", G_CALLBACK (on_choice_changed), target);
  return combo;
}

/* A check box with its explanation, on a setting that needs more than
 * being kept when it changes. */
static GtkWidget *
preference_with (const gchar *label, const gchar *meaning, gboolean on,
                 GCallback toggled, gpointer data)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 2);
  GtkWidget *check = gtk_check_button_new_with_mnemonic (label);
  GtkWidget *words = gtk_label_new (meaning);

  gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (check), on);
  g_signal_connect (check, "toggled", toggled, data);
  gtk_label_set_line_wrap (GTK_LABEL (words), TRUE);
  gtk_label_set_width_chars (GTK_LABEL (words), 44);
  gtk_label_set_max_width_chars (GTK_LABEL (words), 52);
  gtk_label_set_xalign (GTK_LABEL (words), 0.0);
  gtk_style_context_add_class (gtk_widget_get_style_context (words),
                               "dim-label");
  g_object_set (words, "margin-start", 26, NULL);
  gtk_box_pack_start (GTK_BOX (box), check, FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (box), words, FALSE, FALSE, 0);
  return box;
}

/* A tab of the Preferences window: a column of choices. */
static GtkWidget *
preferences_page (GtkWidget *pages, const gchar *title)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 14);

  g_object_set (box, "margin", 16, NULL);
  gtk_notebook_append_page (GTK_NOTEBOOK (pages), box,
                            gtk_label_new_with_mnemonic (title));
  return box;
}

static void
on_preferences_destroy (GtkWidget *dialog, gpointer user_data)
{
  preferences_font = NULL;
}

/* Edit > Preferences…: each choice takes effect, and is kept, at once. */
static void
on_preferences (GSimpleAction *action, GVariant *parameter,
                gpointer user_data)
{
  Settings  *s = settings_get ();
  GtkWidget *dialog = gtk_dialog_new_with_buttons (
      "Preferences", gtk_application_get_active_window (user_data),
      GTK_DIALOG_DESTROY_WITH_PARENT, "_Close", GTK_RESPONSE_CLOSE, NULL);
  GtkWidget *pages = gtk_notebook_new ();
  GtkWidget *box = NULL, *files;
  GtkWidget *colors;

  /* Its boxes are the program's actions: "app." must reach them. Not
   * gtk_window_set_application(): then it would count as a window of
   * documents (the session, Quit, the active window). */
  gtk_widget_insert_action_group (dialog, "app", G_ACTION_GROUP (user_data));
  box = preferences_page (pages, "_Appearance");
  gtk_box_pack_start (
      GTK_BOX (box),
      action_preference ("_Dark theme",
                         "The window dark; the page keeps its own colours "
                         "(Colors below).",
                         "app.dark-theme"),
      FALSE, FALSE, 0);
  gtk_box_pack_start (
      GTK_BOX (box),
      action_preference ("_Manzolo icons",
                         "The Manzolo icon theme instead of the desktop's: "
                         "offered when it is installed.",
                         "app.manzolo-icons"),
      FALSE, FALSE, 0);
  gtk_box_pack_start (
      GTK_BOX (box),
      action_preference ("_Highlight the current line",
                         "A band of colour under the line of the cursor.",
                         "app.highlight-line"),
      FALSE, FALSE, 0);
  {
    static const gchar *const scheme_labels[] = {
      "Kate", "Classic", "Tango", "Solarized light",
    };
    GtkWidget *scheme = choice (settings_syntax_schemes, scheme_labels,
                                s->syntax_scheme, sizeof s->syntax_scheme);

    gtk_widget_set_name (scheme, "syntax-scheme");
    gtk_widget_set_tooltip_text (scheme,
                                 "The colours of the syntax, when it is "
                                 "highlighted (View > Syntax highlighting)");
    /* After choice() has kept it: the open documents take it at once. */
    g_signal_connect_data (scheme, "changed",
                           G_CALLBACK (apply_settings_to_windows), user_data,
                           NULL, G_CONNECT_SWAPPED | G_CONNECT_AFTER);
    gtk_box_pack_start (GTK_BOX (box),
                        button_preference ("_Syntax colours", scheme), FALSE,
                        FALSE, 0);
  }
  preferences_font = gtk_button_new ();
  gtk_actionable_set_action_name (GTK_ACTIONABLE (preferences_font),
                                  "app.font");
  gtk_widget_set_tooltip_text (preferences_font,
                               "A font whose letters are all as wide");
  show_font_in_preferences ();
  gtk_box_pack_start (GTK_BOX (box),
                      button_preference ("_Font", preferences_font), FALSE,
                      FALSE, 0);
  colors = gtk_button_new_with_label ("Page, text, selection…");
  gtk_actionable_set_action_name (GTK_ACTIONABLE (colors), "app.colors");
  gtk_box_pack_start (GTK_BOX (box), button_preference ("C_olors", colors),
                      FALSE, FALSE, 0);

  box = preferences_page (pages, "_Editing");
  {
    GtkWidget *spin = gtk_spin_button_new_with_range (SETTINGS_TAB_WIDTH_MIN,
                                                      SETTINGS_TAB_WIDTH_MAX,
                                                      1);

    gtk_spin_button_set_value (GTK_SPIN_BUTTON (spin), s->tab_width);
    gtk_widget_set_name (spin, "tab-width");
    g_signal_connect (spin, "value-changed",
                      G_CALLBACK (on_tab_width_changed), user_data);
    gtk_box_pack_start (GTK_BOX (box),
                        button_preference ("_Tab width", spin), FALSE, FALSE,
                        0);
  }
  gtk_box_pack_start (
      GTK_BOX (box),
      preference_with ("Tab inserts _spaces",
                       "As many as reach the next tab stop. Tabs already in "
                       "the text stay tabs.",
                       s->tab_spaces, G_CALLBACK (on_tab_spaces_toggled),
                       user_data),
      FALSE, FALSE, 0);

  box = files = preferences_page (pages, "_Files");
  gtk_box_pack_start (GTK_BOX (box), section_title ("New files"), FALSE,
                      FALSE, 0);
  {
    static const gchar *const encoding_labels[] = {
      "UTF-8", "UTF-8 with BOM", "Windows-1252 (Western)",
      "ISO-8859-15 (Western)",
    };
    static const gchar *const ending_labels[] = {
      "LF (Linux, macOS)", "CRLF (Windows)",
    };
    GtkWidget *encoding = choice (settings_new_encodings, encoding_labels,
                                  s->new_encoding, sizeof s->new_encoding);
    GtkWidget *ending = choice (settings_new_line_endings, ending_labels,
                                s->new_line_ending,
                                sizeof s->new_line_ending);

    gtk_widget_set_name (encoding, "new-encoding");
    gtk_widget_set_name (ending, "new-line-ending");
    gtk_box_pack_start (GTK_BOX (box),
                        button_preference ("_Encoding", encoding), FALSE,
                        FALSE, 0);
    gtk_box_pack_start (GTK_BOX (box),
                        button_preference ("Line _endings", ending), FALSE,
                        FALSE, 0);
  }

  box = preferences_page (pages, "_Search");
  gtk_box_pack_start (
      GTK_BOX (box),
      preference_with ("Re_member searches",
                       "The last 20 searches and replacements, for the next "
                       "start: Up and Down in the boxes go through them, "
                       "typing suggests from them. Off: they last until the "
                       "program closes, and the file that kept them is "
                       "removed.",
                       s->remember_searches, G_CALLBACK (on_remember_toggled),
                       user_data),
      FALSE, FALSE, 0);

  box = files;
  gtk_box_pack_start (GTK_BOX (box), section_title ("Opening and closing"),
                      FALSE, FALSE, 6);
  gtk_box_pack_start (
      GTK_BOX (box),
      preference ("_Reopen files where they were left",
                  "Line and column as they were when the file was closed, "
                  "for files opened again and for the tabs of the last "
                  "session. Off: every file opens at its start.",
                  &s->reopen_where_left),
      FALSE, FALSE, 0);
  gtk_box_pack_start (
      GTK_BOX (box),
      preference ("_Warn about unsaved changes when closing",
                  "Closing the window or quitting keeps unsaved changes "
                  "for the next start anyway: this says so first, with a "
                  "chance to save them.",
                  &s->warn_unsaved),
      FALSE, FALSE, 0);
  g_object_set (pages, "margin", 8, NULL);
  gtk_box_pack_start (
      GTK_BOX (gtk_dialog_get_content_area (GTK_DIALOG (dialog))), pages,
      TRUE, TRUE, 0);
  g_signal_connect (dialog, "response", G_CALLBACK (gtk_widget_destroy), NULL);
  g_signal_connect (dialog, "destroy", G_CALLBACK (on_preferences_destroy),
                    NULL);
  gtk_window_set_position (GTK_WINDOW (dialog), GTK_WIN_POS_CENTER_ON_PARENT);
  gtk_widget_show_all (dialog);
}

/* ---- the default text editor ------------------------------------------- */

#define DESKTOP_ID "it.manzolo.Notepad.desktop"

/* Every kind of file our .desktop file says we open; the number done, or
 * -1 with `error` set. */
static gint
make_default_editor (GError **error)
{
#ifdef G_OS_WIN32
  /* Windows lets no program make itself the default: the person does. */
  g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
                       "On Windows the person chooses it: right click on a "
                       "text file, Open with, Choose another app, Manzolo "
                       "Notepad, Always; or Settings, Apps, Default apps.");
  return -1;
#else
  GDesktopAppInfo   *info = g_desktop_app_info_new (DESKTOP_ID);
  const gchar      **types;
  gint               done = 0;

  if (info == NULL)
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND,
                   "%s is not installed: the system cannot find it.",
                   DESKTOP_ID);
      return -1;
    }
  for (types = g_app_info_get_supported_types (G_APP_INFO (info));
       types != NULL && *types != NULL; types++)
    {
      if (!g_app_info_set_as_default_for_type (G_APP_INFO (info), *types,
                                               error))
        {
          g_object_unref (info);
          return -1;
        }
      done++;
    }
  g_object_unref (info);
  return done;
#endif
}

static void
tell (GtkWindow *parent, GtkMessageType type, const gchar *what,
      const gchar *detail)
{
  GtkWidget *dialog = gtk_message_dialog_new (
      parent, GTK_DIALOG_DESTROY_WITH_PARENT, type, GTK_BUTTONS_CLOSE, "%s",
      what);

  gtk_message_dialog_format_secondary_text (GTK_MESSAGE_DIALOG (dialog), "%s",
                                            detail);
  g_signal_connect (dialog, "response", G_CALLBACK (gtk_widget_destroy), NULL);
  gtk_widget_show (dialog);
}

static void
on_make_default_response (GtkDialog *dialog, gint response,
                          gpointer user_data)
{
  GtkWindow *parent = gtk_window_get_transient_for (GTK_WINDOW (dialog));
  GError    *error = NULL;
  gint       done;
  gchar     *detail;

  gtk_widget_destroy (GTK_WIDGET (dialog));
  if (response != GTK_RESPONSE_ACCEPT)
    return;
  done = make_default_editor (&error);
  if (done < 0)
    {
      tell (parent, GTK_MESSAGE_ERROR, "Could not make it the default",
            error->message);
      g_error_free (error);
      return;
    }
  detail = g_strdup_printf ("Text files of %d kinds now open in Manzolo "
                            "Notepad. Any other program can take them back "
                            "from its own settings, or from your file "
                            "manager's “Open With”.", done);
  tell (parent, GTK_MESSAGE_INFO, "Manzolo Notepad is the default", detail);
  g_free (detail);
}

static void
on_make_default (GSimpleAction *action, GVariant *parameter,
                 gpointer user_data)
{
  GAppInfo  *now = g_app_info_get_default_for_type ("text/plain", FALSE);
  GtkWidget *dialog = gtk_message_dialog_new (
      gtk_application_get_active_window (user_data),
      GTK_DIALOG_DESTROY_WITH_PARENT, GTK_MESSAGE_QUESTION, GTK_BUTTONS_NONE,
      "Make Manzolo Notepad the default text editor?");
  gchar     *detail = g_strdup_printf (
      "Plain text, logs, Markdown, JSON, source code and the like will open "
      "here when you double-click them. Now they open in %s.",
      now != NULL ? g_app_info_get_display_name (now) : "no program");

  gtk_message_dialog_format_secondary_text (GTK_MESSAGE_DIALOG (dialog), "%s",
                                            detail);
  gtk_dialog_add_buttons (GTK_DIALOG (dialog), "_Cancel", GTK_RESPONSE_CANCEL,
                          "_Make Default", GTK_RESPONSE_ACCEPT, NULL);
  gtk_dialog_set_default_response (GTK_DIALOG (dialog), GTK_RESPONSE_ACCEPT);
  g_signal_connect (dialog, "response",
                    G_CALLBACK (on_make_default_response), user_data);
  gtk_widget_show (dialog);
  g_free (detail);
  if (now != NULL)
    g_object_unref (now);
}

/* ---- File > Open Recent ------------------------------------------------- */

static GPtrArray *recent_paths;     /* the last closed first */
static GMenu     *recent_items;     /* the section of the menu with them */

/* "name — folder", the folder with ~ for the home; underscores doubled,
 * or GTK would take them for mnemonics. */
static gchar *
recent_label (const gchar *path)
{
  gchar       *name = g_path_get_basename (path);
  gchar       *folder = g_path_get_dirname (path);
  const gchar *home = g_get_home_dir ();
  gchar       *shown, *label, **parts;

  if (g_str_has_prefix (folder, home) &&
      (folder[strlen (home)] == '\0' || G_IS_DIR_SEPARATOR (folder[strlen (home)])))
    shown = g_strconcat ("~", folder + strlen (home), NULL);
  else
    shown = g_strdup (folder);
  label = g_strdup_printf ("%s — %s", name, shown);
  parts = g_strsplit (label, "_", -1);
  g_free (label);
  label = g_strjoinv ("__", parts);
  g_strfreev (parts);
  g_free (shown);
  g_free (folder);
  g_free (name);
  return label;
}

static void
recent_changed (GApplication *app)
{
  GAction *clear = g_action_map_lookup_action (G_ACTION_MAP (app),
                                               "clear-recent");
  gchar   *store = recent_default_store ();
  guint    i;

  recent_save (store, recent_paths);
  g_free (store);
  g_menu_remove_all (recent_items);
  for (i = 0; i < recent_paths->len; i++)
    {
      const gchar *path = g_ptr_array_index (recent_paths, i);
      gchar       *label = recent_label (path);
      GMenuItem   *item = g_menu_item_new (label, NULL);

      g_menu_item_set_action_and_target_value (item, "win.open-recent",
                                               g_variant_new_string (path));
      g_menu_append_item (recent_items, item);
      g_object_unref (item);
      g_free (label);
    }
  if (recent_paths->len == 0)          /* an action nobody has: greyed */
    g_menu_append (recent_items, "No Recent Files", "app.no-recent-files");
  if (clear != NULL)
    g_simple_action_set_enabled (G_SIMPLE_ACTION (clear),
                                 recent_paths->len > 0);
}

void
notepad_app_recent_closed (GApplication *app, const gchar *path)
{
  if (recent_paths == NULL || path == NULL)
    return;
  recent_add (recent_paths, path);
  recent_changed (app);
}

void
notepad_app_recent_opened (GApplication *app, const gchar *path)
{
  if (recent_paths != NULL && recent_remove (recent_paths, path))
    recent_changed (app);
}

const gchar *
notepad_app_recent_last (GApplication *app)
{
  return recent_paths != NULL && recent_paths->len > 0
             ? g_ptr_array_index (recent_paths, 0)
             : NULL;
}

static void
on_clear_recent (GSimpleAction *action, GVariant *parameter,
                 gpointer user_data)
{
  g_ptr_array_set_size (recent_paths, 0);
  recent_changed (G_APPLICATION (user_data));
}

static const GActionEntry app_actions[] = {
  { "clear-recent", on_clear_recent },
  { "font", on_font },
  { "make-default", on_make_default },
  { "colors", on_colors },
  { "new-window", on_new_window },
  { "quit", on_quit },
  { "about", on_about },
  { "shortcuts", on_shortcuts },
  { "preferences", on_preferences },
  { "zoom-in", on_zoom_in },
  { "zoom-out", on_zoom_out },
  { "zoom-reset", on_zoom_reset },
  { "wrap", NULL, NULL, "false", on_toggle_changed },
  { "line-numbers", NULL, NULL, "false", on_toggle_changed },
  { "highlight-line", NULL, NULL, "false", on_toggle_changed },
  { "syntax-highlighting", NULL, NULL, "true", on_toggle_changed },
  { "line-endings", NULL, NULL, "false", on_toggle_changed },
  { "toolbar", NULL, NULL, "false", on_toggle_changed },
  { "activity-log", NULL, NULL, "false", on_toggle_changed },
  { "dark-theme", NULL, NULL, "false", on_toggle_changed },
  { "manzolo-icons", NULL, NULL, "false", on_toggle_changed },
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
    { "_New Tab", "win.new" },
    { "New _Window", "app.new-window" },
    { "_Open…", "win.open" },
    { "_Reload from Disk", "win.reload" },
    { NULL },
    { "_Save", "win.save" },
    { "Save _As…", "win.save-as" },
    { "Show C_hanges…", "win.show-changes" },
    { NULL },
    { "Make _Default Text Editor…", "app.make-default" },
    { NULL },
    { "_Close Tab", "win.close-tab" },
    { "Close Win_dow", "win.close" },
    { "_Quit", "app.quit" },
  };
  static const MenuItem edit_items[] = {
    { "_Undo", "win.undo" },
    { "_Redo", "win.redo" },
    { NULL },
    { "Cu_t", "win.cut" },
    { "_Copy", "win.copy" },
    { "_Paste", "win.paste" },
    { NULL },
    { "Select _All", "win.select-all" },
    { "Co_lumn Selection", "win.column-mode" },
    { NULL },
    { "Pr_eferences…", "app.preferences" },
  };
  static const MenuItem search_items[] = {
    { "_Find…", "win.find" },
    { "_Replace…", "win.replace" },
    { "Find _Next", "win.find-next" },
    { "Find _Previous", "win.find-previous" },
  };
  static const MenuItem view_items[] = {
    { "_Toolbar", "app.toolbar" },
    { "Activity _Log", "app.activity-log" },
    { "_Word Wrap", "app.wrap" },
    { "Line _Numbers", "app.line-numbers" },
    { "Syntax _highlighting", "app.syntax-highlighting" },
    { "Show _Invisible Characters", "app.line-endings" },
    { NULL },
    { "He_xadecimal View (Read-Only)", "win.hex-view" },
    { "Co_mpare With…", "win.compare" },
    { NULL },
    { "Ne_xt Tab", "win.next-tab" },
    { "Pre_vious Tab", "win.previous-tab" },
    { NULL },
    { "F_ull Screen", "win.fullscreen" },
    { "Zoom _In", "app.zoom-in" },
    { "Zoom _Out", "app.zoom-out" },
    { "_Reset Zoom", "app.zoom-reset" },
  };
  static const MenuItem tools_items[] = {
    { "Convert Line Endings to _LF (Unix)", "win.convert-lf" },
    { "Convert Line Endings to C_RLF (Windows)", "win.convert-crlf" },
  };
  static const MenuItem help_items[] = {
    { "_Keyboard Shortcuts", "app.shortcuts" },
    { "_About", "app.about" },
  };
  GMenu *bar = g_menu_new ();
  GMenu *file_menu = build_menu (file_items, G_N_ELEMENTS (file_items));
  GMenu *recent_menu = g_menu_new ();
  GMenu *clear = g_menu_new ();
  GMenu *first;

  /* Open Recent, after Open: the files, then Clear List. */
  recent_items = g_menu_new ();
  g_menu_append_section (recent_menu, NULL, G_MENU_MODEL (recent_items));
  g_menu_append (clear, "_Clear List", "app.clear-recent");
  g_menu_append_section (recent_menu, NULL, G_MENU_MODEL (clear));
  first = G_MENU (g_menu_model_get_item_link (G_MENU_MODEL (file_menu), 0,
                                              G_MENU_LINK_SECTION));
  g_menu_insert_submenu (first, 3, "Open _Recent", G_MENU_MODEL (recent_menu));
  g_object_unref (first);
  g_object_unref (clear);
  g_object_unref (recent_menu);
  g_menu_append_submenu (bar, "_File", G_MENU_MODEL (file_menu));
  g_object_unref (file_menu);
  append_submenu (bar, "_Edit", edit_items, G_N_ELEMENTS (edit_items));
  append_submenu (bar, "_Search", search_items, G_N_ELEMENTS (search_items));
  append_submenu (bar, "_View", view_items, G_N_ELEMENTS (view_items));
  {
    /* Tools: Format, a submenu (laid out, or compact), then the line
     * endings. */
    static const MenuItem format_items[] = {
      { "_Indent Document", "win.format" },
      { "_Compact JSON", "win.compact" },
    };
    GMenu *tools = build_menu (tools_items, G_N_ELEMENTS (tools_items));
    GMenu *format = build_menu (format_items, G_N_ELEMENTS (format_items));
    GMenu *section = g_menu_new ();

    g_menu_append_submenu (section, "_Format", G_MENU_MODEL (format));
    g_menu_prepend_section (tools, NULL, G_MENU_MODEL (section));
    g_menu_append_submenu (bar, "_Tools", G_MENU_MODEL (tools));
    g_object_unref (section);
    g_object_unref (format);
    g_object_unref (tools);
  }
  append_submenu (bar, "_Help", help_items, G_N_ELEMENTS (help_items));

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
    { "win.close-tab", { "<Primary>w", "<Primary>F4" } },
    { "win.close", { "<Primary><Shift>w" } },
    { "win.hex-view", { "<Primary><Shift>x" } },
    { "win.fullscreen", { "F11" } },
    { "win.show-changes", { "<Primary><Shift>d" } },
    { "win.format", { "<Primary><Shift>l" } },
    { "win.compact", { "<Primary><Shift><Alt>l" } },
    { "win.reopen-closed", { "<Primary><Shift>t" } },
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
    { "win.replace", { "<Primary>h" } },
    { "win.find-next", { "<Primary>g", "F3" } },
    { "win.find-previous", { "<Primary><Shift>g", "<Shift>F3" } },
    { "app.zoom-in", { "<Primary>plus", "<Primary>equal", "<Primary>KP_Add" } },
    { "app.zoom-out", { "<Primary>minus", "<Primary>KP_Subtract" } },
    { "app.zoom-reset", { "<Primary>0" } },
    { "app.shortcuts", { "<Primary>question", "F1" } },
  };
  gsize i;

  for (i = 0; i < G_N_ELEMENTS (shortcuts); i++)
    gtk_application_set_accels_for_action (app, shortcuts[i].action,
                                           shortcuts[i].accels);
}

/* ---- application life -------------------------------------------------- */

/* A little room in the window's own parts, over whatever theme: colours
 * stay the theme's. Loaded once; the text's colours are the palette's. */
static void
load_chrome_style (void)
{
  static const gchar css[] =
      "notebook.notepad-tabs > header {"
      "  padding: 0; margin: 0; border: 0;"
      "  background: shade(@theme_bg_color, 0.94);"
      "  box-shadow: none;"
      "}"
      "notebook.notepad-tabs > header > tabs {"
      "  padding: 0; margin: 0; border: 0;"
      "}"
      "notebook.notepad-tabs > header > tabs > tab {"
      "  min-height: 0; min-width: 0; padding: 2px 6px; margin: 0;"
      "  border: 1px solid alpha(@theme_fg_color, 0.12);"
      "  border-left-width: 0; border-bottom-width: 0;"
      "  border-radius: 4px 4px 0 0;"
      "  background: mix(@theme_bg_color, @theme_fg_color, 0.10);"
      "  color: alpha(@theme_fg_color, 0.85);"
      "  box-shadow: none;"
      "}"
      "notebook.notepad-tabs > header > tabs > tab:hover {"
      "  color: @theme_fg_color;"
      "  background: mix(@theme_bg_color, @theme_fg_color, 0.18);"
      "}"
      "notebook.notepad-tabs > header > tabs > tab:checked {"
      "  color: @theme_fg_color;"
      "  border-bottom-color: @theme_bg_color;"
      "  background: @theme_bg_color;"
      "  box-shadow: none;"
      "}"
      "notebook.notepad-tabs > header > tabs > tab button {"
      "  min-height: 16px; min-width: 16px; padding: 2px; margin: 0;"
      "  border-radius: 2px; color: inherit;"
      "}"
      "notebook.notepad-tabs > stack > box > stack > scrolledwindow.frame {"
      "  border-style: solid; border-radius: 5px;"
      "  margin: 0 0 4px 0; padding: 3px;"
      "  border-width: 1px 1px 1px 0; border-top-left-radius: 0;"
      "  border-top-color: shade(@theme_bg_color, 0.85);"
      "  border-left-color: shade(@theme_bg_color, 0.85);"
      "  border-bottom-color: shade(@theme_bg_color, 1.22);"
      "  border-right-color: shade(@theme_bg_color, 1.22);"
      "  box-shadow: inset 1px 1px 2px alpha(black, 0.18);"
      "}"
      "notebook.notepad-tabs > header > tabs > tab label.notepad-modified {"
      "  font-weight: bold;"
      "}"
      "notebook.notepad-tabs > header > tabs > tab label.notepad-modified-dot {"
      "  color: #c87563; font-size: 0.8em;"
      "}"
      ".notepad-status-field {"
      "  padding: 3px 8px; border-radius: 4px;"
      "  border: 1px solid alpha(@theme_fg_color, 0.18);"
      "  background: shade(@theme_bg_color, 0.96);"
      "  box-shadow: inset 0 1px 3px alpha(black, 0.14),"
      "    0 1px alpha(white, 0.12);"
      "}"
      "textview.notepad-activity, textview.notepad-activity text {"
      "  background-color: @theme_base_color; color: @theme_text_color;"
      "}"
      "revealer.notepad-activity {"
      "  border-top: 1px solid alpha(@theme_fg_color, 0.18);"
      "}"
      "button.notepad-activity { padding: 2px 8px; min-height: 0; }"
      /* The buttons as in Manzolo Commander, with whom they share the
       * drawings: flat, a light ground under the pointer. */
      ".notepad-toolbar { padding: 1px 3px; }"
      ".notepad-toolbar toolbutton > button {"
      "  padding: 3px 5px; border-radius: 4px; border: 1px solid transparent;"
      "  background-image: none; box-shadow: none;"
      "}"
      ".notepad-toolbar toolbutton > button:hover {"
      "  background-color: alpha(@theme_fg_color, 0.07);"
      "  border-color: alpha(@theme_fg_color, 0.14);"
      "}"
      ".notepad-toolbar toolbutton > button:disabled image { opacity: 0.30; }"
      ".notepad-toolbar toolbutton > button:checked {"
      "  background-color: alpha(@theme_selected_bg_color, 0.16);"
      "  border-color: alpha(@theme_selected_bg_color, 0.45);"
      "}";
  GtkCssProvider *provider = gtk_css_provider_new ();

  gtk_css_provider_load_from_data (provider, css, -1, NULL);
  gtk_style_context_add_provider_for_screen (
      gdk_screen_get_default (), GTK_STYLE_PROVIDER (provider),
      GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
  g_object_unref (provider);
}

gchar *
notepad_app_toolbar_icons_dir (void)
{
#ifdef G_OS_WIN32
  gchar *base = g_win32_get_package_installation_directory_of_module (NULL);
  gchar *dir = g_build_filename (base, "share", "manzolo-notepad", "icons",
                                 "toolbar", NULL);

  g_free (base);
  return dir;
#else
  return g_strdup (TOOLBAR_ICONS_DIR);
#endif
}

static void
on_startup (GApplication *app, gpointer user_data)
{
  static const gchar *const toggles[] = {
    "wrap", "line-numbers", "highlight-line", "line-endings", "toolbar",
    "dark-theme", "manzolo-icons", "activity-log", "syntax-highlighting"
  };
  gchar *path = settings_default_path ();
  gsize  i;

#ifdef G_OS_UNIX
  g_unix_signal_add (SIGTERM, on_terminate, app);
  g_unix_signal_add (SIGHUP, on_terminate, app);
  g_unix_signal_add (SIGINT, on_terminate, app);
#endif

  settings_load_from (settings_get (), path);
  g_free (path);
  path = searches_path ();
  search_history_init (path, settings_get ()->remember_searches);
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
  load_chrome_style ();
  apply_dark_theme ();
  setup_menubar (GTK_APPLICATION (app));
  path = recent_default_store ();
  recent_paths = recent_load (path);
  g_free (path);
  recent_changed (app);
  setup_shortcuts (GTK_APPLICATION (app));
}

/* The first window of a run opens the tabs left open last time. */
static GtkWidget *
first_window (GtkApplication *app)
{
  GtkWidget *window = notepad_window_new (app);

  notepad_window_restore_session (window);
  return window;
}

static void
on_activate (GApplication *app, gpointer user_data)
{
  GtkWindow *window =
      gtk_application_get_active_window (GTK_APPLICATION (app));

  if (window == NULL)
    window = GTK_WINDOW (first_window (GTK_APPLICATION (app)));
  gtk_window_present (window);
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
    window = GTK_WINDOW (first_window (GTK_APPLICATION (app)));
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

static gchar *original_language;   /* "" if it was not set */

GAppLaunchContext *
notepad_app_launch_context (void)
{
  GdkAppLaunchContext *context =
      gdk_display_get_app_launch_context (gdk_display_get_default ());

  if (original_language == NULL || *original_language == '\0')
    g_app_launch_context_unsetenv (G_APP_LAUNCH_CONTEXT (context), "LANGUAGE");
  else
    g_app_launch_context_setenv (G_APP_LAUNCH_CONTEXT (context), "LANGUAGE",
                                 original_language);
  return G_APP_LAUNCH_CONTEXT (context);
}

GtkApplication *
notepad_app_new (GApplicationFlags flags)
{
  GtkApplication *app;

  /* The interface is in English, GTK's own words too (the About window,
   * the file chooser, the menu of a text box): without this they follow
   * the language of the system, half and half. A program started from
   * here (the folder of a file) gets the language of the system back:
   * see notepad_app_launch_context(). */
  if (original_language == NULL)
    original_language = g_strdup (g_getenv ("LANGUAGE") != NULL
                                      ? g_getenv ("LANGUAGE") : "");
  g_setenv ("LANGUAGE", "en", TRUE);

  app = gtk_application_new (APP_ID, G_APPLICATION_HANDLES_OPEN | flags);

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
