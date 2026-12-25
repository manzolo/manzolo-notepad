/* settings.c - the few preferences kept between runs, in a key file. */
#include "settings.h"

#define GROUP_VIEW   "view"
#define GROUP_WINDOW "window"
#define GROUP_COLORS "colors"
#define GROUP_DARK_COLORS "colors-dark"
#define GROUP_FILES  "files"
#define GROUP_EDIT   "editing"
#define GROUP_SEARCH "search"

const gchar *const settings_new_encodings[] = {
  "UTF-8", "UTF-8 BOM", "WINDOWS-1252", "ISO-8859-15", NULL
};
const gchar *const settings_new_line_endings[] = { "LF", "CRLF", NULL };
const gchar *const settings_syntax_schemes[] = {
  "kate", "classic", "tango", "solarized-light", NULL
};
/* One for each of those, in their order. */
const gchar *const settings_dark_syntax_schemes[] = {
  "oblivion", "cobalt", "oblivion", "solarized-dark", NULL
};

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
  s->syntax_highlighting = TRUE;
  g_strlcpy (s->syntax_scheme, settings_syntax_schemes[0],
             sizeof s->syntax_scheme);
  s->line_endings = FALSE;
  s->toolbar = TRUE;
  s->activity_log = FALSE;
  s->dark_theme = FALSE;
  s->light_page = TRUE;       /* a dark window, a page to read */
  s->manzolo_icons = FALSE;
  s->reopen_where_left = TRUE;
  s->warn_unsaved = TRUE;
  s->tab_width = SETTINGS_TAB_WIDTH_DEFAULT;
  s->tab_spaces = FALSE;
  g_strlcpy (s->new_encoding, settings_new_encodings[0],
             sizeof s->new_encoding);
  g_strlcpy (s->new_line_ending, settings_new_line_endings[0],
             sizeof s->new_line_ending);
  s->remember_searches = TRUE;
  s->font_size = SETTINGS_FONT_SIZE_DEFAULT;
  s->font_family[0] = '\0';
  s->width = 800;
  s->height = 600;
  s->look = looks[0].id;
  s->own_colors = s->own_dark_colors = 0;
  settings_set_look (s, &looks[0]);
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

/* A value that must be one of `choices`: anything else leaves `target`. */
static void
read_choice (GKeyFile *kf, const gchar *group, const gchar *key,
             const gchar *const *choices, gchar *target, gsize size)
{
  gchar *text = g_key_file_get_string (kf, group, key, NULL);

  if (text != NULL && g_strv_contains (choices, text))
    g_strlcpy (target, text, size);
  g_free (text);
}

gboolean
settings_page_is_dark (const Settings *s)
{
  return s->dark_theme && !s->light_page;
}

Palette *
settings_page (Settings *s)
{
  return settings_page_is_dark (s) ? &s->dark_colors : &s->colors;
}

guint *
settings_own_colors (Settings *s)
{
  return settings_page_is_dark (s) ? &s->own_dark_colors : &s->own_colors;
}

void
settings_set_look (Settings *s, const Look *look)
{
  s->look = look->id;
  look_change (&s->colors, look, FALSE, s->own_colors);
  look_change (&s->dark_colors, look, TRUE, s->own_dark_colors);
}

/* Each colour that is there and readable; the others are the look's.
 * Returns those chosen by hand: the ones that are not the look's, and the
 * ones in the list, which may be the look's all the same. */
static guint
read_colors (GKeyFile *kf, const gchar *group, const Look *look,
             gboolean dark, Palette *colors)
{
  gchar **list = g_key_file_get_string_list (kf, group, "own", NULL, NULL);
  guint   i, own;

  *colors = look_palette (look, dark);

  for (i = 0; i < palette_n_entries; i++)
    {
      gchar  *text = g_key_file_get_string (kf, group, palette_entries[i].key,
                                            NULL);
      guint32 color;

      if (palette_parse (text, &color))
        palette_set (colors, &palette_entries[i], color);
      g_free (text);
    }
  own = look_own_colors (colors, look, dark);
  for (i = 0; list != NULL && i < palette_n_entries; i++)
    if (g_strv_contains ((const gchar *const *) list, palette_entries[i].key))
      own |= 1u << i;
  g_strfreev (list);
  return own;
}

static void
write_colors (GKeyFile *kf, const gchar *group, const Palette *colors,
              guint own)
{
  const gchar *list[32];
  gsize        n = 0;
  guint        i;

  for (i = 0; i < palette_n_entries; i++)
    {
      gchar *text = palette_format (palette_get (colors, &palette_entries[i]));

      g_key_file_set_string (kf, group, palette_entries[i].key, text);
      g_free (text);
      if ((own & 1u << i) != 0)
        list[n++] = palette_entries[i].key;
    }
  if (n > 0)
    g_key_file_set_string_list (kf, group, "own", list, n);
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
      s->syntax_highlighting = read_boolean (kf, GROUP_VIEW,
          "syntax-highlighting", s->syntax_highlighting);
      read_choice (kf, GROUP_VIEW, "syntax-scheme", settings_syntax_schemes,
                   s->syntax_scheme, sizeof s->syntax_scheme);
      s->line_endings = read_boolean (kf, GROUP_VIEW, "line-endings",
                                      s->line_endings);
      s->toolbar = read_boolean (kf, GROUP_VIEW, "toolbar", s->toolbar);
      s->activity_log = read_boolean (kf, GROUP_VIEW, "activity-log",
                                      s->activity_log);
      s->dark_theme = read_boolean (kf, GROUP_VIEW, "dark-theme",
                                    s->dark_theme);
      s->light_page = read_boolean (kf, GROUP_VIEW, "light-page",
                                    s->light_page);
      s->manzolo_icons = read_boolean (kf, GROUP_VIEW, "manzolo-icons",
                                       s->manzolo_icons);
      s->reopen_where_left = read_boolean (kf, GROUP_FILES,
                                           "reopen-where-left",
                                           s->reopen_where_left);
      s->warn_unsaved = read_boolean (kf, GROUP_FILES, "warn-unsaved",
                                      s->warn_unsaved);
      s->tab_width = read_integer (kf, GROUP_EDIT, "tab-width", s->tab_width,
                                   SETTINGS_TAB_WIDTH_MIN,
                                   SETTINGS_TAB_WIDTH_MAX);
      s->tab_spaces = read_boolean (kf, GROUP_EDIT, "tab-spaces",
                                    s->tab_spaces);
      read_choice (kf, GROUP_FILES, "new-encoding", settings_new_encodings,
                   s->new_encoding, sizeof s->new_encoding);
      read_choice (kf, GROUP_FILES, "new-line-ending",
                   settings_new_line_endings, s->new_line_ending,
                   sizeof s->new_line_ending);
      s->remember_searches = read_boolean (kf, GROUP_SEARCH, "remember",
                                           s->remember_searches);
      s->font_size = read_integer (kf, GROUP_VIEW, "font-size", s->font_size,
                                   SETTINGS_FONT_SIZE_MIN,
                                   SETTINGS_FONT_SIZE_MAX);
      s->width = read_integer (kf, GROUP_WINDOW, "width", s->width,
                               300, 10000);
      s->height = read_integer (kf, GROUP_WINDOW, "height", s->height,
                                200, 10000);
      {
        gchar *look = g_key_file_get_string (kf, GROUP_VIEW, "look", NULL);

        if (look != NULL)
          s->look = look_find (look)->id;
        g_free (look);
      }
      s->own_colors = read_colors (kf, GROUP_COLORS, look_find (s->look),
                                   FALSE, &s->colors);
      s->own_dark_colors = read_colors (kf, GROUP_DARK_COLORS,
                                        look_find (s->look), TRUE,
                                        &s->dark_colors);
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

  g_key_file_set_boolean (kf, GROUP_VIEW, "wrap", s->wrap);
  g_key_file_set_boolean (kf, GROUP_VIEW, "line-numbers", s->line_numbers);
  g_key_file_set_boolean (kf, GROUP_VIEW, "highlight-line", s->highlight_line);
  g_key_file_set_boolean (kf, GROUP_VIEW, "syntax-highlighting",
                          s->syntax_highlighting);
  g_key_file_set_string (kf, GROUP_VIEW, "syntax-scheme", s->syntax_scheme);
  g_key_file_set_string (kf, GROUP_VIEW, "look", s->look);
  g_key_file_set_boolean (kf, GROUP_VIEW, "line-endings", s->line_endings);
  g_key_file_set_boolean (kf, GROUP_VIEW, "toolbar", s->toolbar);
  g_key_file_set_boolean (kf, GROUP_VIEW, "activity-log", s->activity_log);
  g_key_file_set_boolean (kf, GROUP_VIEW, "dark-theme", s->dark_theme);
  g_key_file_set_boolean (kf, GROUP_VIEW, "light-page", s->light_page);
  g_key_file_set_boolean (kf, GROUP_VIEW, "manzolo-icons", s->manzolo_icons);
  g_key_file_set_boolean (kf, GROUP_FILES, "reopen-where-left",
                          s->reopen_where_left);
  g_key_file_set_boolean (kf, GROUP_FILES, "warn-unsaved", s->warn_unsaved);
  g_key_file_set_integer (kf, GROUP_EDIT, "tab-width", s->tab_width);
  g_key_file_set_boolean (kf, GROUP_EDIT, "tab-spaces", s->tab_spaces);
  g_key_file_set_string (kf, GROUP_FILES, "new-encoding", s->new_encoding);
  g_key_file_set_string (kf, GROUP_FILES, "new-line-ending",
                         s->new_line_ending);
  g_key_file_set_boolean (kf, GROUP_SEARCH, "remember",
                          s->remember_searches);
  g_key_file_set_integer (kf, GROUP_VIEW, "font-size", s->font_size);
  g_key_file_set_string (kf, GROUP_VIEW, "font-family", s->font_family);
  g_key_file_set_integer (kf, GROUP_WINDOW, "width", s->width);
  g_key_file_set_integer (kf, GROUP_WINDOW, "height", s->height);
  write_colors (kf, GROUP_COLORS, &s->colors, s->own_colors);
  write_colors (kf, GROUP_DARK_COLORS, &s->dark_colors, s->own_dark_colors);

  g_mkdir_with_parents (dir, 0700);
  ok = g_key_file_save_to_file (kf, path, NULL);

  g_free (dir);
  g_key_file_free (kf);
  return ok;
}
