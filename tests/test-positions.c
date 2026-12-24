/* test-positions.c - where the cursor was, file by file: kept, found again,
 * the oldest forgotten, nothing of the path written down. */
#include <glib/gstdio.h>
#include <string.h>
#include <sys/stat.h>

#include "positions.h"

static gchar *
temp_store (void)
{
  gchar *dir = g_dir_make_tmp ("manzolo-positions-XXXXXX", NULL);
  gchar *store;

  g_assert_nonnull (dir);
  /* A folder not there yet: remembering makes it. */
  store = g_build_filename (dir, "deeper", "positions.ini", NULL);
  g_free (dir);
  return store;
}

static void
remove_store (gchar *store)
{
  gchar *deeper = g_path_get_dirname (store);
  gchar *dir = g_path_get_dirname (deeper);

  g_remove (store);
  g_rmdir (deeper);
  g_rmdir (dir);
  g_free (deeper);
  g_free (dir);
  g_free (store);
}

static void
test_round_trip (void)
{
  gchar      *store = temp_store ();
  gint        line = 0, column = 0;
  gchar      *contents = NULL;
  GStatBuf    st;

  g_assert_false (positions_recall (store, "/home/x/notes.txt", &line,
                                    &column));
  g_assert_true (positions_remember (store, "/home/x/notes.txt", 2000, 7));
  g_assert_true (positions_remember (store, "/home/x/other.txt", 3, 1));
  g_assert_true (positions_recall (store, "/home/x/notes.txt", &line,
                                   &column));
  g_assert_cmpint (line, ==, 2000);
  g_assert_cmpint (column, ==, 7);

  /* Moved since: the new place wins. */
  g_assert_true (positions_remember (store, "/home/x/notes.txt", 12, 4));
  g_assert_true (positions_recall (store, "/home/x/notes.txt", &line,
                                   &column));
  g_assert_cmpint (line, ==, 12);
  g_assert_cmpint (column, ==, 4);
  g_assert_true (positions_recall (store, "/home/x/other.txt", &line,
                                   &column));
  g_assert_cmpint (line, ==, 3);

  /* Nothing of the names on disk, and for the owner only. */
  g_assert_true (g_file_get_contents (store, &contents, NULL, NULL));
  g_assert_null (strstr (contents, "notes"));
  g_assert_null (strstr (contents, "/home"));
  g_free (contents);
  g_assert_cmpint (g_stat (store, &st), ==, 0);
#ifdef G_OS_UNIX
  g_assert_cmpint (st.st_mode & 0777, ==, 0600);
#endif

  remove_store (store);
}

/* No more than POSITIONS_MAX: the oldest goes, the newest stay. */
static void
test_oldest_forgotten (void)
{
  gchar *store = temp_store ();
  gint   line, column, i;

  for (i = 0; i < POSITIONS_MAX + 5; i++)
    {
      gchar *path = g_strdup_printf ("/file-%d", i);

      g_assert_true (positions_remember (store, path, i + 1, 1));
      g_free (path);
      g_usleep (2);   /* each one later than the last */
    }
  for (i = 0; i < 5; i++)
    {
      gchar *path = g_strdup_printf ("/file-%d", i);

      g_assert_false (positions_recall (store, path, &line, &column));
      g_free (path);
    }
  g_assert_true (positions_recall (store, "/file-5", &line, &column));
  g_assert_cmpint (line, ==, 6);
  g_assert_true (positions_recall (store, "/file-504", &line, &column));
  g_assert_cmpint (line, ==, 505);

  remove_store (store);
}

/* A store edited by hand, badly: the damaged entry is not used. */
static void
test_damaged (void)
{
  gchar *store = temp_store ();
  gchar *dir = g_path_get_dirname (store);
  gchar *key = g_compute_checksum_for_string (G_CHECKSUM_SHA256, "/a", -1);
  gchar *text = g_strdup_printf ("[positions]\n%s=dieci;3;0\n", key);
  gint   line, column;

  g_mkdir_with_parents (dir, 0700);
  g_assert_true (g_file_set_contents (store, text, -1, NULL));
  g_assert_false (positions_recall (store, "/a", &line, &column));
  g_free (text);
  text = g_strdup_printf ("[positions]\n%s=10;3\n", key);     /* cut short */
  g_assert_true (g_file_set_contents (store, text, -1, NULL));
  g_assert_false (positions_recall (store, "/a", &line, &column));
  /* Not a store at all. */
  g_assert_true (g_file_set_contents (store, "\x01\x02 garbage", -1, NULL));
  g_assert_false (positions_recall (store, "/a", &line, &column));
  g_assert_true (positions_remember (store, "/a", 5, 2));
  g_assert_true (positions_recall (store, "/a", &line, &column));
  g_assert_cmpint (line, ==, 5);

  g_free (text);
  g_free (key);
  g_free (dir);
  remove_store (store);
}

static void
test_parse (void)
{
  static const struct {
    const gchar *text;
    gint         line, column;          /* 0: refused */
  } cases[] = {
    { "12", 12, 1 },      { " 12 ", 12, 1 },  { "12:5", 12, 5 },
    { "12, 5", 12, 5 },   { "12 5", 12, 5 },  { "99999999999", G_MAXINT, 1 },
    { "", 0, 0 },         { "0", 0, 0 },      { "-3", 0, 0 },
    { "12:", 0, 0 },      { "12:0", 0, 0 },   { "a12", 0, 0 },
    { "12:5x", 0, 0 },    { "12:5:7", 0, 0 },
  };
  gsize i;

  for (i = 0; i < G_N_ELEMENTS (cases); i++)
    {
      gint     line = 0, column = 0;
      gboolean ok = position_parse (cases[i].text, &line, &column);

      g_test_message ("“%s”", cases[i].text);
      g_assert_cmpint (ok, ==, cases[i].line != 0);
      if (!ok)
        continue;
      g_assert_cmpint (line, ==, cases[i].line);
      g_assert_cmpint (column, ==, cases[i].column);
    }
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);

  g_test_add_func ("/positions/round-trip", test_round_trip);
  g_test_add_func ("/positions/oldest-forgotten", test_oldest_forgotten);
  g_test_add_func ("/positions/damaged", test_damaged);

  g_test_add_func ("/positions/parse", test_parse);
  return g_test_run ();
}
