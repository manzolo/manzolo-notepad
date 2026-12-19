/* settings.c - the few preferences kept between runs, in a key file. */
#include "settings.h"

#define GROUP_VIEW   "view"
#define GROUP_WINDOW "window"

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
  s->dark_theme = FALSE;
  s->font_size = SETTINGS_FONT_SIZE_DEFAULT;
  s->width = 800;
  s->height = 600;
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
      s->dark_theme = read_boolean (kf, GROUP_VIEW, "dark-theme",
                                    s->dark_theme);
      s->font_size = read_integer (kf, GROUP_VIEW, "font-size", s->font_size,
                                   SETTINGS_FONT_SIZE_MIN,
                                   SETTINGS_FONT_SIZE_MAX);
      s->width = read_integer (kf, GROUP_WINDOW, "width", s->width,
                               300, 10000);
      s->height = read_integer (kf, GROUP_WINDOW, "height", s->height,
                                200, 10000);
    }
  g_key_file_free (kf);
}

gboolean
settings_save_to (const Settings *s, const gchar *path)
{
  GKeyFile *kf = g_key_file_new ();
  gchar    *dir = g_path_get_dirname (path);
  gboolean  ok;

  g_key_file_set_boolean (kf, GROUP_VIEW, "wrap", s->wrap);
  g_key_file_set_boolean (kf, GROUP_VIEW, "line-numbers", s->line_numbers);
  g_key_file_set_boolean (kf, GROUP_VIEW, "highlight-line", s->highlight_line);
  g_key_file_set_boolean (kf, GROUP_VIEW, "line-endings", s->line_endings);
  g_key_file_set_boolean (kf, GROUP_VIEW, "toolbar", s->toolbar);
  g_key_file_set_boolean (kf, GROUP_VIEW, "dark-theme", s->dark_theme);
  g_key_file_set_integer (kf, GROUP_VIEW, "font-size", s->font_size);
  g_key_file_set_integer (kf, GROUP_WINDOW, "width", s->width);
  g_key_file_set_integer (kf, GROUP_WINDOW, "height", s->height);

  g_mkdir_with_parents (dir, 0700);
  ok = g_key_file_save_to_file (kf, path, NULL);

  g_free (dir);
  g_key_file_free (kf);
  return ok;
}
