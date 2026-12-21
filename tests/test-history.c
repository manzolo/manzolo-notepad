/* test-history.c - the list of searches: order, repeats, the most kept,
 * and the file, odd texts included. */
#include <glib/gstdio.h>
#include <sys/stat.h>

#include "history.h"

static GPtrArray *
list_new (void)
{
  return g_ptr_array_new_with_free_func (g_free);
}

/* The list as "a|b|c". */
static gchar *
joined (GPtrArray *items)
{
  GString *text = g_string_new (NULL);
  guint    i;

  for (i = 0; i < items->len; i++)
    g_string_append_printf (text, "%s%s", i > 0 ? "|" : "",
                            (const gchar *) g_ptr_array_index (items, i));
  return g_string_free (text, FALSE);
}

static void
check (GPtrArray *items, const gchar *expected)
{
  gchar *text = joined (items);

  g_assert_cmpstr (text, ==, expected);
  g_free (text);
}

static void
test_add (void)
{
  GPtrArray *items = list_new ();

  history_add (items, "one", 3);
  history_add (items, "two", 3);
  check (items, "two|one");
  history_add (items, "one", 3);          /* again: back to the top */
  check (items, "one|two");
  history_add (items, "", 3);             /* empty: left out */
  history_add (items, NULL, 3);
  check (items, "one|two");
  history_add (items, "three", 3);
  history_add (items, "four", 3);         /* the oldest goes */
  check (items, "four|three|one");
  history_add (items, "One", 3);          /* case counts */
  check (items, "One|four|three");
  g_ptr_array_unref (items);
}

static gchar *
temp_path (void)
{
  gchar *dir = g_dir_make_tmp ("notepad-history-XXXXXX", NULL);
  gchar *path = g_build_filename (dir, "sub", "searches.ini", NULL);

  g_free (dir);
  return path;
}

/* Texts a key file must escape come back as they were. */
static void
test_round_trip (void)
{
  gchar      *path = temp_path ();
  GPtrArray  *find = list_new (), *replace = list_new ();
  GPtrArray  *find_back = list_new (), *replace_back = list_new ();
  GStatBuf    st;

  history_add (find, "plain", HISTORY_MAX);
  history_add (find, "semi;colon", HISTORY_MAX);
  history_add (find, "back\\slash", HISTORY_MAX);
  history_add (find, "line\u21b5break  ", HISTORY_MAX);
  history_add (find, "àèì €", HISTORY_MAX);
  history_add (replace, "x", HISTORY_MAX);
  g_assert_true (history_save (path, find, replace));
  g_assert_cmpint (g_stat (path, &st), ==, 0);
#ifdef G_OS_UNIX
  g_assert_cmpint (st.st_mode & 0777, ==, 0600);   /* the owner only */
#endif

  history_load (path, find_back, replace_back);
  check (find_back, "àèì €|line\u21b5break  |back\\slash|semi;colon|plain");
  check (replace_back, "x");

  /* Nothing in either: two empty lists. */
  g_ptr_array_set_size (find, 0);
  g_ptr_array_set_size (replace, 0);
  g_assert_true (history_save (path, find, replace));
  history_load (path, find_back, replace_back);
  g_assert_cmpuint (find_back->len, ==, 0);
  g_assert_cmpuint (replace_back->len, ==, 0);

  g_ptr_array_unref (find);
  g_ptr_array_unref (replace);
  g_ptr_array_unref (find_back);
  g_ptr_array_unref (replace_back);
  g_free (path);
}

/* A file written by hand: repeats, empty items, too many, a missing key;
 * a missing or damaged file. */
static void
test_odd_files (void)
{
  gchar     *path = temp_path ();
  gchar     *dir = g_path_get_dirname (path);
  GString   *many = g_string_new ("[history]\nfind=");
  GPtrArray *find = list_new (), *replace = list_new ();
  gint       i;

  g_mkdir_with_parents (dir, 0700);
  for (i = 1; i <= 25; i++)
    g_string_append_printf (many, "s%d;", i);
  g_string_append (many, "\n");
  g_assert_true (g_file_set_contents (path, many->str, -1, NULL));
  history_load (path, find, replace);
  g_assert_cmpuint (find->len, ==, HISTORY_MAX);    /* the first 20 */
  g_assert_cmpstr (g_ptr_array_index (find, 0), ==, "s1");
  g_assert_cmpstr (g_ptr_array_index (find, 19), ==, "s20");
  g_assert_cmpuint (replace->len, ==, 0);

  g_assert_true (g_file_set_contents (
      path, "[history]\nfind=a;;b;a;c;\nreplace=r;r;\n", -1, NULL));
  history_load (path, find, replace);
  check (find, "a|b|c");
  check (replace, "r");

  g_assert_true (g_file_set_contents (path, "not a key file\x01", -1, NULL));
  history_load (path, find, replace);
  g_assert_cmpuint (find->len, ==, 0);
  history_load ("/nonexistent/searches.ini", find, replace);
  g_assert_cmpuint (find->len, ==, 0);

  g_string_free (many, TRUE);
  g_ptr_array_unref (find);
  g_ptr_array_unref (replace);
  g_free (dir);
  g_free (path);
}

int
main (int argc, char *argv[])
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/history/add", test_add);
  g_test_add_func ("/history/round-trip", test_round_trip);
  g_test_add_func ("/history/odd-files", test_odd_files);
  return g_test_run ();
}
