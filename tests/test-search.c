/* test-search.c - find text: a known text, the matches expected in order. */
#include <gtk/gtk.h>

#include "search.h"

/*                      0         1         2
 *                      0123456789012345678901234 */
static const gchar TEXT[] = "uno due Uno due\ntre uno";

static GtkTextBuffer *
new_buffer (void)
{
  GtkTextBuffer *buffer = gtk_text_buffer_new (NULL);
  GtkTextIter    start;

  gtk_text_buffer_set_text (buffer, TEXT, -1);
  gtk_text_buffer_get_start_iter (buffer, &start);
  gtk_text_buffer_place_cursor (buffer, &start);
  return buffer;
}

static void
assert_selection (GtkTextBuffer *buffer, gint from, gint to)
{
  GtkTextIter start, end;

  gtk_text_buffer_get_selection_bounds (buffer, &start, &end);
  g_assert_cmpint (gtk_text_iter_get_offset (&start), ==, from);
  g_assert_cmpint (gtk_text_iter_get_offset (&end), ==, to);
}

static void
test_forward (void)
{
  GtkTextBuffer *buffer = new_buffer ();
  gboolean       wrapped = TRUE;

  g_assert_true (search_find (buffer, "uno", TRUE, FALSE, &wrapped));
  assert_selection (buffer, 0, 3);
  g_assert_false (wrapped);

  /* Case is ignored. */
  g_assert_true (search_find (buffer, "uno", TRUE, FALSE, &wrapped));
  assert_selection (buffer, 8, 11);

  g_assert_true (search_find (buffer, "uno", TRUE, FALSE, &wrapped));
  assert_selection (buffer, 20, 23);
  g_assert_false (wrapped);

  /* Past the last one: back to the first. */
  g_assert_true (search_find (buffer, "uno", TRUE, FALSE, &wrapped));
  assert_selection (buffer, 0, 3);
  g_assert_true (wrapped);

  g_object_unref (buffer);
}

static void
test_backward (void)
{
  GtkTextBuffer *buffer = new_buffer ();
  gboolean       wrapped = FALSE;

  /* Nothing before the start: the last match, going round. */
  g_assert_true (search_find (buffer, "due", FALSE, FALSE, &wrapped));
  assert_selection (buffer, 12, 15);
  g_assert_true (wrapped);

  g_assert_true (search_find (buffer, "due", FALSE, FALSE, &wrapped));
  assert_selection (buffer, 4, 7);
  g_assert_false (wrapped);

  g_object_unref (buffer);
}

/* Searching while typing: a longer needle keeps the match it is on. */
static void
test_from_selection_start (void)
{
  GtkTextBuffer *buffer = new_buffer ();

  g_assert_true (search_find (buffer, "du", TRUE, TRUE, NULL));
  assert_selection (buffer, 4, 6);
  g_assert_true (search_find (buffer, "due", TRUE, TRUE, NULL));
  assert_selection (buffer, 4, 7);

  /* While the plain "next" moves on. */
  g_assert_true (search_find (buffer, "due", TRUE, FALSE, NULL));
  assert_selection (buffer, 12, 15);

  g_object_unref (buffer);
}

static void
test_not_found (void)
{
  GtkTextBuffer *buffer = new_buffer ();
  gboolean       wrapped = TRUE;

  g_assert_true (search_find (buffer, "tre", TRUE, FALSE, NULL));
  assert_selection (buffer, 16, 19);

  /* No match, an empty needle: FALSE, and the selection stays. */
  g_assert_false (search_find (buffer, "quattro", TRUE, FALSE, &wrapped));
  g_assert_false (wrapped);
  assert_selection (buffer, 16, 19);
  g_assert_false (search_find (buffer, "quattro", FALSE, FALSE, NULL));
  g_assert_false (search_find (buffer, "", TRUE, FALSE, NULL));
  g_assert_false (search_find (buffer, NULL, TRUE, FALSE, NULL));
  assert_selection (buffer, 16, 19);

  g_object_unref (buffer);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);

  g_test_add_func ("/search/forward", test_forward);
  g_test_add_func ("/search/backward", test_backward);
  g_test_add_func ("/search/from-selection-start", test_from_selection_start);
  g_test_add_func ("/search/not-found", test_not_found);

  return g_test_run ();
}
