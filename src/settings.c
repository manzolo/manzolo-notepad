/* settings.c - the few preferences kept between runs, in a key file. */
#include "settings.h"

#define GROUP_VIEW   "view"
#define GROUP_WINDOW "window"
#define GROUP_COLORS "colors"
#define GROUP_FILES  "files"

static Settings app_settings;
static gboolean app_settings_ready = FALSE;

Settings *
settings_get (void)
{
  if (!app_settings_ready)
    {
      settings_set_defaults (&app_settings);
      app_settings_ready = TRUE;
    }
  return &app_settings;
}

void
settings_set_defaults (Settings *s)
{
  s->wrap = FALSE;
  s->line_numbers = TRUE;
  s->highlight_line = TRUE;
  s->line_endings = FALSE;
  s->toolbar = TRUE;
  s->activity_log = FALSE;
  s->dark_theme = FALSE;
  s->manzolo_icons = FALSE;
  s->reopen_where_left = TRUE;
  s->warn_unsaved = TRUE;
  s->font_size = SETTINGS_FONT_SIZE_DEFAULT;
  s->font_family[0] = '\0';
  s->width = 800;
  s->height = 600;
  s->colors = *palette_defaults ();
}

gchar *
settings_default_path (void)
{
  return g_build_filename (g_get_user_config_dir (), "manzolo-notepad",
                           "settings.ini", NULL);
}

/* The value of a key, or `fallback` when it is missing or unreadable. */
static gboolean
read_boolean (GKeyFile *kf, const gchar *group, const gchar *key,
              gboolean fallback)
{
  GError  *error = NULL;
  gboolean value = g_key_file_get_boolean (kf, group, key, &error);

  if (error != NULL)
    {
      g_error_free (error);
      return fallback;
    }
  return value;
}

static gint
read_integer (GKeyFile *kf, const gchar *group, const gchar *key,
              gint fallback, gint min, gint max)
{
  GError *error = NULL;
  gint    value = g_key_file_get_integer (kf, group, key, &error);

  if (error != NULL)
    {
      g_error_free (error);
      return fallback;
    }
  return CLAMP (value, min, max);
}

/* Each colour that is there and readable; the others stay. */
static void
read_colors (GKeyFile *kf, Palette *colors)
{
  guint i;

  for (i = 0; i < palette_n_entries; i++)
    {
      gchar  *text = g_key_file_get_string (kf, GROUP_COLORS,
                                            palette_entries[i].key, NULL);
      guint32 color;

      if (palette_parse (text, &color))
        palette_set (colors, &palette_entries[i], color);
      g_free (text);
    }
}

void
settings_load_from (Settings *s, const gchar *path)
{
  GKeyFile *kf = g_key_file_new ();

  if (g_key_file_load_from_file (kf, path, G_KEY_FILE_NONE, NULL))
    {
      s->wrap = read_boolean (kf, GROUP_VIEW, "wrap", s->wrap);
      s->line_numbers = read_boolean (kf, GROUP_VIEW, "line-numbers",
                                      s->line_numbers);
      s->highlight_line = read_boolean (kf, GROUP_VIEW, "highlight-line",
                                        s->highlight_line);
      s->line_endings = read_boolean (kf, GROUP_VIEW, "line-endings",
                                      s->line_endings);
      s->toolbar = read_boolean (kf, GROUP_VIEW, "toolbar", s->toolbar);
      s->activity_log = read_boolean (kf, GROUP_VIEW, "activity-log",
                                      s->activity_log);
      s->dark_theme = read_boolean (kf, GROUP_VIEW, "dark-theme",
                                    s->dark_theme);
      s->manzolo_icons = read_boolean (kf, GROUP_VIEW, "manzolo-icons",
                                       s->manzolo_icons);
      s->reopen_where_left = read_boolean (kf, GROUP_FILES,
                                           "reopen-where-left",
                                           s->reopen_where_left);
      s->warn_unsaved = read_boolean (kf, GROUP_FILES, "warn-unsaved",
                                      s->warn_unsaved);
      s->font_size = read_integer (kf, GROUP_VIEW, "font-size", s->font_size,
                                   SETTINGS_FONT_SIZE_MIN,
                                   SETTINGS_FONT_SIZE_MAX);
      s->width = read_integer (kf, GROUP_WINDOW, "width", s->width,
                               300, 10000);
      s->height = read_integer (kf, GROUP_WINDOW, "height", s->height,
                                200, 10000);
      read_colors (kf, &s->colors);
      {
        gchar *family = g_key_file_get_string (kf, GROUP_VIEW, "font-family",
                                               NULL);

        if (family != NULL)
          g_strlcpy (s->font_family, family, sizeof s->font_family);
        g_free (family);
      }
    }
  g_key_file_free (kf);
}

gboolean
settings_save_to (const Settings *s, const gchar *path)
{
  GKeyFile *kf = g_key_file_new ();
  gchar    *dir = g_path_get_dirname (path);
  gboolean  ok;
  guint     i;

  g_key_file_set_boolean (kf, GROUP_VIEW, "wrap", s->wrap);
  g_key_file_set_boolean (kf, GROUP_VIEW, "line-numbers", s->line_numbers);
  g_key_file_set_boolean (kf, GROUP_VIEW, "highlight-line", s->highlight_line);
  g_key_file_set_boolean (kf, GROUP_VIEW, "line-endings", s->line_endings);
  g_key_file_set_boolean (kf, GROUP_VIEW, "toolbar", s->toolbar);
  g_key_file_set_boolean (kf, GROUP_VIEW, "activity-log", s->activity_log);
  g_key_file_set_boolean (kf, GROUP_VIEW, "dark-theme", s->dark_theme);
  g_key_file_set_boolean (kf, GROUP_VIEW, "manzolo-icons", s->manzolo_icons);
  g_key_file_set_boolean (kf, GROUP_FILES, "reopen-where-left",
                          s->reopen_where_left);
  g_key_file_set_boolean (kf, GROUP_FILES, "warn-unsaved", s->warn_unsaved);
  g_key_file_set_integer (kf, GROUP_VIEW, "font-size", s->font_size);
  g_key_file_set_string (kf, GROUP_VIEW, "font-family", s->font_family);
  g_key_file_set_integer (kf, GROUP_WINDOW, "width", s->width);
  g_key_file_set_integer (kf, GROUP_WINDOW, "height", s->height);
  for (i = 0; i < palette_n_entries; i++)
    {
      gchar *text = palette_format (palette_get (&s->colors,
                                                 &palette_entries[i]));

      g_key_file_set_string (kf, GROUP_COLORS, palette_entries[i].key, text);
      g_free (text);
    }

  g_mkdir_with_parents (dir, 0700);
  ok = g_key_file_save_to_file (kf, path, NULL);

  g_free (dir);
  g_key_file_free (kf);
  return ok;
}
