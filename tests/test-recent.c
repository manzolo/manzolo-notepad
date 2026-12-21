/* test-recent.c - the list of files closed lately, and its store. */
#include <glib/gstdio.h>
#include "recent.h"

static void
test_list (void)
{
  GPtrArray *paths = g_ptr_array_new_with_free_func (g_free);
  gchar      name[32];
  gint       i;

  recent_add (paths, "/a");
  recent_add (paths, "/b");
  recent_add (paths, "/a");             /* closed again: first, once */
  g_assert_cmpuint (paths->len, ==, 2);
  g_assert_cmpstr (g_ptr_array_index (paths, 0), ==, "/a");
  g_assert_cmpstr (g_ptr_array_index (paths, 1), ==, "/b");
  recent_add (paths, "");
  recent_add (paths, NULL);
  g_assert_cmpuint (paths->len, ==, 2);
  g_assert_true (recent_remove (paths, "/a"));
  g_assert_false (recent_remove (paths, "/a"));
  g_assert_cmpstr (g_ptr_array_index (paths, 0), ==, "/b");
  for (i = 0; i < 15; i++)
    {
      g_snprintf (name, sizeof name, "/f%d", i);
      recent_add (paths, name);
    }
  g_assert_cmpuint (paths->len, ==, RECENT_MAX);
  g_assert_cmpstr (g_ptr_array_index (paths, 0), ==, "/f14");
  g_assert_cmpstr (g_ptr_array_index (paths, RECENT_MAX - 1), ==, "/f5");
  g_ptr_array_unref (paths);
}

static void
test_store (void)
{
  gchar     *dir = g_dir_make_tmp ("recent-XXXXXX", NULL);
  gchar     *store = g_build_filename (dir, "sub", "recent.ini", NULL);
  gchar     *sub = g_path_get_dirname (store);
  GPtrArray *paths = recent_load (store);       /* missing: empty */
  GPtrArray *again;
  GStatBuf   st;

  g_assert_cmpuint (paths->len, ==, 0);
  recent_add (paths, "/old");
  recent_add (paths, "/home/x/città; a,b.txt");
  g_assert_true (recent_save (store, paths));
  g_assert_cmpint (g_stat (store, &st), ==, 0);
#ifdef G_OS_UNIX
  g_assert_cmpint (st.st_mode & 0777, ==, 0600);
#endif
  again = recent_load (store);
  g_assert_cmpuint (again->len, ==, 2);
  g_assert_cmpstr (g_ptr_array_index (again, 0), ==, "/home/x/città; a,b.txt");
  g_assert_cmpstr (g_ptr_array_index (again, 1), ==, "/old");
  g_ptr_array_unref (again);

  /* Damaged: empty. Cleared: the store goes. */
  g_assert_true (g_file_set_contents (store, "[recent\nfiles=", -1, NULL));
  again = recent_load (store);
  g_assert_cmpuint (again->len, ==, 0);
  g_ptr_array_unref (again);
  g_ptr_array_set_size (paths, 0);
  g_assert_true (recent_save (store, paths));
  g_assert_false (g_file_test (store, G_FILE_TEST_EXISTS));

  g_ptr_array_unref (paths);
  g_rmdir (sub);
  g_rmdir (dir);
  g_free (sub);
  g_free (store);
  g_free (dir);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/recent/list", test_list);
  g_test_add_func ("/recent/store", test_store);
  return g_test_run ();
}
