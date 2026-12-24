/* Tests of the session kept across restarts. */
#include <glib.h>
#include <glib/gstdio.h>

#include "session.h"

static gchar *
temp_dir (void)
{
  return g_dir_make_tmp ("notepad-session-XXXXXX", NULL);
}

static guint
count_texts (const gchar *dir)
{
  GDir        *folder = g_dir_open (dir, 0, NULL);
  const gchar *name;
  guint        n = 0;

  while ((name = g_dir_read_name (folder)) != NULL)
    if (g_str_has_prefix (name, "unsaved-"))
      n++;
  g_dir_close (folder);
  return n;
}

static void
remove_dir (const gchar *dir)
{
  GDir        *folder = g_dir_open (dir, 0, NULL);
  const gchar *name;

  while (folder != NULL && (name = g_dir_read_name (folder)) != NULL)
    {
      gchar *path = g_build_filename (dir, name, NULL);

      g_unlink (path);
      g_free (path);
    }
  if (folder != NULL)
    g_dir_close (folder);
  g_rmdir (dir);
}

#define TAB(s, i) ((SessionTab *) g_ptr_array_index ((s)->tabs, (i)))

/* Saved and read back: the same tabs, in the same order. */
static void
test_round_trip (void)
{
  gchar   *dir = temp_dir ();
  gchar   *inner = g_build_filename (dir, "a", "b", NULL);
  Session *s = session_new (), *back;

  session_add (s, "/home/x/notes.txt", NULL, 12);
  session_add (s, NULL, "never saved\n\twith a tab\n", 3);
  session_add (s, "/home/x/draft.md", "changed, not saved: àèì ⇥", 0);
  s->current = 1;
  g_assert_true (session_save (s, inner, NULL));
  g_assert_cmpuint (count_texts (inner), ==, 2);

  back = session_load (inner);
  g_assert_cmpuint (back->tabs->len, ==, 3);
  g_assert_cmpint (back->current, ==, 1);
  g_assert_cmpstr (TAB (back, 0)->path, ==, "/home/x/notes.txt");
  g_assert_null (TAB (back, 0)->text);
  g_assert_cmpint (TAB (back, 0)->cursor, ==, 12);
  g_assert_null (TAB (back, 1)->path);
  g_assert_cmpstr (TAB (back, 1)->text, ==, "never saved\n\twith a tab\n");
  g_assert_cmpint (TAB (back, 1)->cursor, ==, 3);
  g_assert_cmpstr (TAB (back, 2)->path, ==, "/home/x/draft.md");
  g_assert_cmpstr (TAB (back, 2)->text, ==, "changed, not saved: àèì ⇥");

  session_free (back);
  session_free (s);
  remove_dir (inner);
  g_free (inner);
  inner = g_build_filename (dir, "a", NULL);
  g_rmdir (inner);
  g_free (inner);
  g_rmdir (dir);
  g_free (dir);
}

/* What a text was made from comes back with it. */
static void
test_origin (void)
{
  gchar      *dir = temp_dir ();
  Session    *s = session_new (), *back;
  SessionTab *tab = session_add (s, "/home/x/a.txt", "text", 0);

  tab->etag = g_strdup ("1766571234:5678");
  tab->encoding = g_strdup ("UTF-16BE");
  tab->line_ending = g_strdup ("CRLF");
  tab = session_add (s, "/home/x/new.txt", "text", 0);
  tab->etag = g_strdup ("");
  session_add (s, NULL, "text", 0);
  g_assert_true (session_save (s, dir, NULL));
  back = session_load (dir);
  g_assert_cmpstr (TAB (back, 0)->etag, ==, "1766571234:5678");
  g_assert_cmpstr (TAB (back, 0)->encoding, ==, "UTF-16BE");
  g_assert_cmpstr (TAB (back, 0)->line_ending, ==, "CRLF");
  g_assert_cmpstr (TAB (back, 1)->etag, ==, "");
  g_assert_null (TAB (back, 2)->etag);
  g_assert_null (TAB (back, 2)->encoding);
  session_free (back);
  session_free (s);
  remove_dir (dir);
  g_free (dir);
}

/* Each program has a folder of its own; what one that ended left is taken
 * by the next, and goes from there only when it is said to be safe. */
static void
test_one_folder_each (void)
{
  gchar   *dir = temp_dir ();
  gchar   *base = g_build_filename (dir, "session", NULL);
  gchar   *left = g_strconcat (base, "-3", NULL);
  gchar   *first = session_claim_dir (base);
  gchar   *second = session_claim_dir (base);
  gchar   *expected = g_strconcat (base, "-2", NULL);
  Session *s = session_new ();

  g_assert_cmpstr (first, ==, base);
  g_assert_cmpstr (second, ==, expected);

  session_add (s, NULL, "of a program that crashed", 0);
  g_assert_true (session_save (s, left, NULL));
  session_free (s);
  s = session_new ();
  session_add (s, NULL, "of one that runs", 0);
  g_assert_true (session_save (s, second, NULL));
  session_free (s);

  s = session_new ();
  g_assert_cmpuint (session_adopt (s, base), ==, 1);
  g_assert_cmpstr (TAB (s, 0)->text, ==, "of a program that crashed");
  g_assert_cmpuint (count_texts (left), ==, 1);
  session_clear_adopted ();
  g_assert_cmpuint (count_texts (left), ==, 0);
  g_assert_cmpuint (count_texts (second), ==, 1);
  session_free (s);

  remove_dir (first);
  remove_dir (second);
  remove_dir (left);
  g_rmdir (dir);
  g_free (expected);
  g_free (first);
  g_free (second);
  g_free (left);
  g_free (base);
  g_free (dir);
}

/* A text no longer in the session is deleted; an empty session empties
 * the folder of texts. */
static void
test_stale_texts_go (void)
{
  gchar   *dir = temp_dir ();
  Session *s = session_new (), *back;

  session_add (s, NULL, "one", 0);
  session_add (s, NULL, "two", 0);
  g_assert_true (session_save (s, dir, NULL));
  g_assert_cmpuint (count_texts (dir), ==, 2);
  session_free (s);

  s = session_new ();
  session_add (s, NULL, "two, edited", 0);
  g_assert_true (session_save (s, dir, NULL));
  g_assert_cmpuint (count_texts (dir), ==, 1);
  back = session_load (dir);
  g_assert_cmpuint (back->tabs->len, ==, 1);
  g_assert_cmpstr (TAB (back, 0)->text, ==, "two, edited");
  session_free (back);
  session_free (s);

  s = session_new ();
  g_assert_true (session_save (s, dir, NULL));
  g_assert_cmpuint (count_texts (dir), ==, 0);
  back = session_load (dir);
  g_assert_cmpuint (back->tabs->len, ==, 0);
  session_free (back);
  session_free (s);
  remove_dir (dir);
  g_free (dir);
}

/* No session yet, a text gone missing, a name that points elsewhere: what
 * can be used is used, the rest is left out. */
static void
test_damaged (void)
{
  gchar   *dir = temp_dir ();
  gchar   *index = g_build_filename (dir, "session.ini", NULL);
  Session *back = session_load (dir);

  g_assert_cmpuint (back->tabs->len, ==, 0);
  session_free (back);

  g_assert_true (g_file_set_contents (index,
      "[session]\ncurrent=2\ntabs=4\n"
      "[tab 0]\npath=/a.txt\ncursor=1\n"
      "[tab 1]\ntext=unsaved-1-1.txt\n"
      "[tab 2]\ntext=../../etc/passwd\n"
      "[tab 3]\npath=/d.txt\ntext=unsaved-3-1.txt\n", -1, NULL));
  {
    gchar *kept = g_build_filename (dir, "unsaved-3-1.txt", NULL);

    g_assert_true (g_file_set_contents (kept, "kept", -1, NULL));
    g_free (kept);
  }
  back = session_load (dir);
  g_assert_cmpuint (back->tabs->len, ==, 2);
  g_assert_cmpstr (TAB (back, 0)->path, ==, "/a.txt");
  g_assert_cmpstr (TAB (back, 1)->path, ==, "/d.txt");
  g_assert_cmpstr (TAB (back, 1)->text, ==, "kept");
  /* The tab in front was dropped: the first one is in front. */
  g_assert_cmpint (back->current, ==, 0);
  session_free (back);
  remove_dir (dir);
  g_free (index);
  g_free (dir);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/session/round-trip", test_round_trip);
  g_test_add_func ("/session/stale-texts-go", test_stale_texts_go);
  g_test_add_func ("/session/damaged", test_damaged);
  g_test_add_func ("/session/origin", test_origin);
  g_test_add_func ("/session/one-folder-each", test_one_folder_each);
  return g_test_run ();
}
