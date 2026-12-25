/* test-settings.c - preferences: what is saved comes back, what is broken
 * falls back to something sane. */
#include <glib/gstdio.h>

#include <math.h>
#include <string.h>

#include "settings.h"

static gchar *
temp_path (void)
{
  gchar *dir = g_dir_make_tmp ("manzolo-notepad-XXXXXX", NULL);
  gchar *path;

  g_assert_nonnull (dir);
  /* A folder that does not exist yet: saving must create it. */
  path = g_build_filename (dir, "config", "settings.ini", NULL);
  g_free (dir);
  return path;
}

static void
remove_temp (gchar *path)
{
  gchar *config = g_path_get_dirname (path);
  gchar *dir = g_path_get_dirname (config);

  g_remove (path);
  g_rmdir (config);
  g_rmdir (dir);
  g_free (config);
  g_free (dir);
  g_free (path);
}

static void
test_defaults (void)
{
  Settings s;

  settings_set_defaults (&s);
  g_assert_false (s.wrap);
  g_assert_true (s.line_numbers);
  g_assert_true (s.highlight_line);
  g_assert_true (s.syntax_highlighting);
  g_assert_cmpstr (s.syntax_scheme, ==, "kate");
  g_assert_false (s.line_endings);
  g_assert_false (s.dark_theme);
  g_assert_true (s.light_page);
  g_assert_false (s.activity_log);
  g_assert_false (s.manzolo_icons);     /* the desktop's icons */
  g_assert_true (s.reopen_where_left);
  g_assert_true (s.warn_unsaved);
  g_assert_cmpint (s.tab_width, ==, 8);         /* GTK's own */
  g_assert_false (s.tab_spaces);
  g_assert_cmpstr (s.new_encoding, ==, "UTF-8");
  g_assert_cmpstr (s.new_line_ending, ==, "LF");
  g_assert_true (s.remember_searches);
  g_assert_cmpint (s.font_size, ==, 11);
  g_assert_cmpint (s.width, ==, 800);
  g_assert_cmpint (s.height, ==, 600);
}

static void
test_round_trip (void)
{
  gchar   *path = temp_path ();
  Settings saved, loaded;

  settings_set_defaults (&saved);
  saved.wrap = TRUE;
  saved.line_numbers = FALSE;
  saved.highlight_line = FALSE;
  saved.syntax_highlighting = FALSE;
  g_strlcpy (saved.syntax_scheme, "tango", sizeof saved.syntax_scheme);
  saved.line_endings = TRUE;
  saved.dark_theme = TRUE;
  saved.light_page = TRUE;
  saved.activity_log = TRUE;
  saved.manzolo_icons = TRUE;
  saved.reopen_where_left = FALSE;
  saved.warn_unsaved = FALSE;
  saved.font_size = 14;
  saved.tab_width = 4;
  saved.tab_spaces = TRUE;
  g_strlcpy (saved.new_encoding, "WINDOWS-1252", sizeof saved.new_encoding);
  g_strlcpy (saved.new_line_ending, "CRLF", sizeof saved.new_line_ending);
  saved.remember_searches = FALSE;
  saved.width = 1024;
  saved.height = 700;
  g_strlcpy (saved.font_family, "DejaVu Sans Mono",
             sizeof saved.font_family);
  saved.look = look_find ("sage")->id;
  saved.colors.page = 0x102030;
  saved.colors.column_text = 0xabcdef;
  g_assert_true (settings_save_to (&saved, path));
  {
    GKeyFile *kf = g_key_file_new ();
    GError *error = NULL;

    g_assert_true (g_key_file_load_from_file (kf, path, G_KEY_FILE_NONE, &error));
    g_assert_false (g_key_file_get_boolean (kf, "view", "syntax-highlighting",
                                           &error));
    g_assert_no_error (error);
    g_key_file_unref (kf);
  }

  settings_set_defaults (&loaded);
  settings_load_from (&loaded, path);
  g_assert_true (loaded.wrap);
  g_assert_false (loaded.line_numbers);
  g_assert_false (loaded.highlight_line);
  g_assert_false (loaded.syntax_highlighting);
  g_assert_cmpstr (loaded.syntax_scheme, ==, "tango");
  g_assert_true (loaded.line_endings);
  g_assert_true (loaded.dark_theme);
  g_assert_true (loaded.light_page);
  g_assert_true (loaded.activity_log);
  g_assert_true (loaded.manzolo_icons);
  g_assert_false (loaded.reopen_where_left);
  g_assert_false (loaded.warn_unsaved);
  g_assert_cmpint (loaded.font_size, ==, 14);
  g_assert_cmpint (loaded.tab_width, ==, 4);
  g_assert_true (loaded.tab_spaces);
  g_assert_cmpstr (loaded.new_encoding, ==, "WINDOWS-1252");
  g_assert_cmpstr (loaded.new_line_ending, ==, "CRLF");
  g_assert_false (loaded.remember_searches);
  g_assert_cmpint (loaded.width, ==, 1024);
  g_assert_cmpint (loaded.height, ==, 700);
  g_assert_cmpstr (loaded.font_family, ==, "DejaVu Sans Mono");
  g_assert_cmpstr (loaded.look, ==, "sage");
  g_assert_cmphex (loaded.colors.page, ==, 0x102030);
  g_assert_cmphex (loaded.colors.column_text, ==, 0xabcdef);
  /* The ones not changed come back as they were. */
  g_assert_cmphex (loaded.colors.selection, ==,
                   palette_defaults ()->selection);

  remove_temp (path);
}

static void
test_missing_file_keeps_defaults (void)
{
  Settings s;

  settings_set_defaults (&s);
  settings_load_from (&s, "/nonexistent/manzolo-notepad/settings.ini");
  g_assert_cmpint (s.font_size, ==, 11);
  g_assert_true (s.line_numbers);
  g_assert_true (s.syntax_highlighting);
}

/* A file edited by hand, badly: out of range, not a number, keys missing. */
static void
test_bad_values (void)
{
  gchar   *path = temp_path ();
  gchar   *dir = g_path_get_dirname (path);
  Settings s;

  g_mkdir_with_parents (dir, 0700);
  g_free (dir);
  g_assert_true (g_file_set_contents (path,
                                      "[view]\n"
                                      "font-size=999\n"
                                      "wrap=forse\n"
                                      "syntax-highlighting=forse\n"
                                      "syntax-scheme=cobalt\n"
                                      "activity-log=forse\n"
                                      "dark-theme=true\n"
                                      "[window]\n"
                                      "width=5\n"
                                      "height=molto\n"
                                      "[colors]\n"
                                      "page=#FFEEDD\n"
                                      "text=nero\n"
                                      "selection=#12345\n"
                                      "column=#12345g\n"
                                      "[editing]\n"
                                      "tab-width=0\n"
                                      "tab-spaces=boh\n"
                                      "[files]\n"
                                      "new-encoding=KOI8-R\n"
                                      "new-line-ending=CR\n"
                                      "[search]\n"
                                      "remember=false\n",
                                      -1, NULL));

  settings_set_defaults (&s);
  settings_load_from (&s, path);
  g_assert_cmpint (s.font_size, ==, SETTINGS_FONT_SIZE_MAX);
  g_assert_false (s.wrap);              /* unreadable: the default */
  g_assert_true (s.syntax_highlighting);
  g_assert_cmpstr (s.syntax_scheme, ==, "kate");
  g_assert_false (s.activity_log);
  g_assert_true (s.dark_theme);         /* the good key is still read */
  g_assert_true (s.line_numbers);       /* missing: the default */
  g_assert_cmpint (s.width, ==, 300);   /* too small: the minimum */
  g_assert_cmpint (s.tab_width, ==, 1);
  g_assert_false (s.tab_spaces);
  g_assert_cmpstr (s.new_encoding, ==, "UTF-8");   /* not offered */
  g_assert_cmpstr (s.new_line_ending, ==, "LF");
  g_assert_false (s.remember_searches);
  g_assert_cmpint (s.height, ==, 600);
  g_assert_cmphex (s.colors.page, ==, 0xffeedd);  /* upper case is fine */
  g_assert_cmphex (s.colors.text, ==, palette_defaults ()->text);
  g_assert_cmphex (s.colors.selection, ==, palette_defaults ()->selection);
  g_assert_cmphex (s.colors.column, ==, palette_defaults ()->column);
  g_assert_cmphex (s.colors.gutter, ==, palette_defaults ()->gutter);

  remove_temp (path);
}

/* Every colour has its own key, and each is read where it is written. */
static void
test_palette_entries (void)
{
  Palette     p = *palette_defaults ();
  GHashTable *keys = g_hash_table_new (g_str_hash, g_str_equal);
  guint       i;
  guint32     color;
  gchar      *text;

  g_assert_cmpuint (palette_n_entries * sizeof (guint32), ==, sizeof p);
  for (i = 0; i < palette_n_entries; i++)
    {
      g_assert_false (g_hash_table_contains (keys, palette_entries[i].key));
      g_hash_table_add (keys, (gpointer) palette_entries[i].key);
      palette_set (&p, &palette_entries[i], i + 1);
    }
  for (i = 0; i < palette_n_entries; i++)
    g_assert_cmphex (palette_get (&p, &palette_entries[i]), ==, i + 1);
  g_hash_table_unref (keys);

  text = palette_format (0x0a0b0c);
  g_assert_cmpstr (text, ==, "#0a0b0c");
  g_free (text);
  g_assert_true (palette_parse ("#0A0b0C", &color));
  g_assert_cmphex (color, ==, 0x0a0b0c);
  g_assert_false (palette_parse ("0a0b0c", &color));
  g_assert_false (palette_parse ("#0a0b0c0", &color));
  g_assert_false (palette_parse (NULL, &color));
}

static void
test_unwritable_path (void)
{
  Settings s;
  gchar   *file = NULL, *path;
  gint     fd = g_file_open_tmp ("notepad-XXXXXX", &file, NULL);

  /* Its folder is a file: no system can write there. */
  g_assert_cmpint (fd, >=, 0);
  g_close (fd, NULL);
  path = g_build_filename (file, "manzolo-notepad", "settings.ini", NULL);
  settings_set_defaults (&s);
  g_assert_false (settings_save_to (&s, path));
  g_remove (file);
  g_free (path);
  g_free (file);
}

/* Each look is easy to read, and leaves alone what was chosen by hand. */
static gdouble
luminance (guint32 colour)
{
  static const gdouble weight[] = { 0.0722, 0.7152, 0.2126 };
  gdouble              sum = 0;
  gint                 i;

  for (i = 0; i < 3; i++)
    {
      gdouble c = (colour >> (8 * i) & 0xff) / 255.0;

      sum += weight[i] *
             (c <= 0.03928 ? c / 12.92 : pow ((c + 0.055) / 1.055, 2.4));
    }
  return sum;
}

static gdouble
contrast (guint32 a, guint32 b)
{
  gdouble la = luminance (a), lb = luminance (b);

  return (MAX (la, lb) + 0.05) / (MIN (la, lb) + 0.05);
}

static void
test_looks (void)
{
  guint i;

  g_assert_cmpint (memcmp (&(Palette) PALETTE_DEFAULTS, palette_defaults (),
                           sizeof (Palette)), ==, 0);
  for (i = 0; i < n_looks; i++)
    {
      const Look *look = &looks[i];
      Palette     p = look_palette (look, FALSE), mine;
      gchar      *css = look_css (look);

      g_test_message ("%s", look->id);
      g_assert_true (look_find (look->id) == look);
      g_assert_true ((css == NULL) == (look->accent == 0));
      g_free (css);
      if (look->accent != 0)
        g_assert_cmpfloat (contrast (look->accent, 0xffffff), >=, 4.5);
      g_assert_cmpfloat (contrast (p.page, p.text), >=, 7.0);
      g_assert_cmpfloat (contrast (p.current_line, p.text), >=, 7.0);
      g_assert_cmpfloat (contrast (p.selection, p.selection_text), >=, 7.0);
      g_assert_cmpfloat (contrast (p.column, p.column_text), >=, 7.0);
      g_assert_cmpfloat (contrast (p.gutter, p.gutter_text), >=, 4.0);
      g_assert_cmphex (p.page, !=, p.current_line);
      g_assert_cmphex (p.column, !=, p.selection);

      /* there with a colour of one's own, and back */
      mine = *palette_defaults ();
      mine.text = 0x123456;
      look_change (&mine, look, FALSE, 1u << 1);
      g_assert_cmphex (mine.text, ==, 0x123456);
      g_assert_cmphex (mine.page, ==, p.page);
      g_assert_cmphex (mine.gutter_line, ==, p.gutter_line);
      look_change (&mine, &looks[0], FALSE, 1u << 1);
      g_assert_cmphex (mine.text, ==, 0x123456);
      g_assert_cmphex (mine.page, ==, palette_defaults ()->page);
    }
  /* The dark pages are dark, and as easy to read. */
  for (i = 0; i < n_looks; i++)
    {
      Palette light = look_palette (&looks[i], FALSE);
      Palette p = look_palette (&looks[i], TRUE);

      g_test_message ("%s, dark", looks[i].id);
      g_assert_false (palette_is_dark (&light));
      g_assert_true (palette_is_dark (&p));
      g_assert_cmpfloat (contrast (p.page, p.text), >=, 7.0);
      g_assert_cmpfloat (contrast (p.current_line, p.text), >=, 7.0);
      g_assert_cmpfloat (contrast (p.selection, p.selection_text), >=, 5.5);
      g_assert_cmpfloat (contrast (p.column, p.column_text), >=, 5.5);
      g_assert_cmpfloat (contrast (p.gutter, p.gutter_text), >=, 4.5);
      g_assert_cmphex (p.page, !=, p.current_line);
      g_assert_cmphex (p.column, !=, p.selection);
    }
  /* Each page keeps its own colours chosen by hand, through the file too;
   * one written before there was a dark page gets the look's. */
  {
    const Look *sage = look_find ("sage");
    gchar      *path = temp_path ();
    Settings    s, back;

    settings_set_defaults (&s);
    s.light_page = FALSE;       /* the dark page is what this is about */
    settings_page (&s)->text = 0x111111;
    *settings_own_colors (&s) |= 1u << 1;
    s.dark_theme = TRUE;
    g_assert_cmphex (settings_page (&s)->text, !=, 0x111111);
    settings_page (&s)->page = 0x000000;
    *settings_own_colors (&s) |= 1u << 0;
    settings_set_look (&s, sage);
    g_assert_true (settings_save_to (&s, path));
    settings_set_defaults (&back);
    settings_load_from (&back, path);
    g_assert_cmphex (settings_page (&back)->page, ==, 0x000000);
    g_assert_cmphex (settings_page (&back)->text, ==,
                     look_palette (sage, TRUE).text);
    /* A light page in a dark window is the light one, with what was chosen
     * by hand for it; the dark one is as it was when it comes back. */
    back.light_page = TRUE;
    g_assert_false (settings_page_is_dark (&back));
    g_assert_true (settings_page (&back) == &back.colors);
    g_assert_true (settings_own_colors (&back) == &back.own_colors);
    g_assert_cmphex (settings_page (&back)->text, ==, 0x111111);
    back.light_page = FALSE;
    g_assert_true (settings_page_is_dark (&back));
    g_assert_true (settings_own_colors (&back) == &back.own_dark_colors);
    g_assert_cmphex (settings_page (&back)->page, ==, 0x000000);
    back.light_page = TRUE;       /* nothing to say in a light window */
    back.dark_theme = FALSE;
    g_assert_false (settings_page_is_dark (&back));
    g_assert_cmphex (settings_page (&back)->page, ==,
                     look_palette (sage, FALSE).page);
    g_assert_cmphex (settings_page (&back)->text, ==, 0x111111);
    g_assert_true (g_file_set_contents (
        path, "[view]\ndark-theme=true\nlight-page=false\nlook=sage\n"
              "[colors]\npage=#ffffff\n",
        -1, NULL));
    settings_set_defaults (&back);
    settings_load_from (&back, path);
    g_assert_cmphex (settings_page (&back)->page, ==,
                     look_palette (sage, TRUE).page);
    g_assert_cmpuint (back.own_dark_colors, ==, 0);
    /* A file that says "dark" and nothing of the page (one written by
     * hand, or before there was the choice): the window dark, the page light. */
    g_assert_true (g_file_set_contents (path, "[view]\ndark-theme=true\n", -1,
                                        NULL));
    settings_set_defaults (&back);
    settings_load_from (&back, path);
    g_assert_true (back.dark_theme);
    g_assert_true (back.light_page);
    g_assert_false (settings_page_is_dark (&back));
    remove_temp (path);
  }
  /* A colour chosen that is also another look's stays, through that look
   * and through the settings file. */
  {
    const Look *ocean = look_find ("ocean"), *sage = look_find ("sage");
    gchar      *path = temp_path ();
    Settings    s, back;

    settings_set_defaults (&s);
    s.colors.page = look_palette (ocean, FALSE).page;
    s.own_colors = 1u << 0;
    look_change (&s.colors, ocean, FALSE, s.own_colors);
    s.look = ocean->id;
    g_assert_true (settings_save_to (&s, path));
    settings_set_defaults (&back);
    settings_load_from (&back, path);
    g_assert_cmpuint (back.own_colors, ==, 1u << 0);
    look_change (&back.colors, sage, FALSE, back.own_colors);
    g_assert_cmphex (back.colors.page, ==, look_palette (ocean, FALSE).page);
    g_assert_cmphex (back.colors.gutter, ==, look_palette (sage, FALSE).gutter);
    /* 0.18.0 did not write the list: what is not the look's is one's own. */
    g_assert_true (g_file_set_contents (
        path, "[view]\nlook=sage\n[colors]\ntext=#123456\n", -1, NULL));
    settings_set_defaults (&back);
    settings_load_from (&back, path);
    g_assert_cmpuint (back.own_colors, ==, 1u << 1);
    remove_temp (path);
  }
  g_assert_true (look_find ("mauve") == &looks[0]);
  g_assert_true (look_find (NULL) == &looks[0]);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);

  g_test_add_func ("/settings/defaults", test_defaults);
  g_test_add_func ("/settings/round-trip", test_round_trip);
  g_test_add_func ("/settings/missing-file-keeps-defaults",
                   test_missing_file_keeps_defaults);
  g_test_add_func ("/settings/bad-values", test_bad_values);
  g_test_add_func ("/settings/unwritable-path", test_unwritable_path);
  g_test_add_func ("/settings/palette-entries", test_palette_entries);
  g_test_add_func ("/settings/looks", test_looks);

  return g_test_run ();
}
