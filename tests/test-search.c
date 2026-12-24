/* test-search.c - find text: a known text, the matches expected in order. */
#include <gtk/gtk.h>

#include "search.h"
#include "undo.h"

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

  g_assert_true (search_find (buffer, "uno", 0, TRUE, FALSE, &wrapped));
  assert_selection (buffer, 0, 3);
  g_assert_false (wrapped);

  /* Case is ignored. */
  g_assert_true (search_find (buffer, "uno", 0, TRUE, FALSE, &wrapped));
  assert_selection (buffer, 8, 11);

  g_assert_true (search_find (buffer, "uno", 0, TRUE, FALSE, &wrapped));
  assert_selection (buffer, 20, 23);
  g_assert_false (wrapped);

  /* Past the last one: back to the first. */
  g_assert_true (search_find (buffer, "uno", 0, TRUE, FALSE, &wrapped));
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
  g_assert_true (search_find (buffer, "due", 0, FALSE, FALSE, &wrapped));
  assert_selection (buffer, 12, 15);
  g_assert_true (wrapped);

  g_assert_true (search_find (buffer, "due", 0, FALSE, FALSE, &wrapped));
  assert_selection (buffer, 4, 7);
  g_assert_false (wrapped);

  g_object_unref (buffer);
}

/* Searching while typing: a longer needle keeps the match it is on. */
static void
test_from_selection_start (void)
{
  GtkTextBuffer *buffer = new_buffer ();

  g_assert_true (search_find (buffer, "du", 0, TRUE, TRUE, NULL));
  assert_selection (buffer, 4, 6);
  g_assert_true (search_find (buffer, "due", 0, TRUE, TRUE, NULL));
  assert_selection (buffer, 4, 7);

  /* While the plain "next" moves on. */
  g_assert_true (search_find (buffer, "due", 0, TRUE, FALSE, NULL));
  assert_selection (buffer, 12, 15);

  g_object_unref (buffer);
}

static void
test_not_found (void)
{
  GtkTextBuffer *buffer = new_buffer ();
  gboolean       wrapped = TRUE;

  g_assert_true (search_find (buffer, "tre", 0, TRUE, FALSE, NULL));
  assert_selection (buffer, 16, 19);

  /* No match, an empty needle: FALSE, and the selection stays. */
  g_assert_false (search_find (buffer, "quattro", 0, TRUE, FALSE, &wrapped));
  g_assert_false (wrapped);
  assert_selection (buffer, 16, 19);
  g_assert_false (search_find (buffer, "quattro", 0, FALSE, FALSE, NULL));
  g_assert_false (search_find (buffer, "", 0, TRUE, FALSE, NULL));
  g_assert_false (search_find (buffer, NULL, 0, TRUE, FALSE, NULL));
  assert_selection (buffer, 16, 19);

  g_object_unref (buffer);
}

static void
assert_text (GtkTextBuffer *buffer, const gchar *expected)
{
  GtkTextIter start, end;
  gchar      *text;

  gtk_text_buffer_get_bounds (buffer, &start, &end);
  text = gtk_text_buffer_get_text (buffer, &start, &end, TRUE);
  g_assert_cmpstr (text, ==, expected);
  g_free (text);
}

/* The first press finds, the second replaces and moves on, case ignored. */
static void
test_replace_one_by_one (void)
{
  GtkTextBuffer *buffer = new_buffer ();
  gboolean       wrapped = TRUE;

  /* Nothing selected: nothing replaced, the first match selected. */
  g_assert_false (search_replace (buffer, "uno", 0, "UN", &wrapped));
  assert_text (buffer, TEXT);
  assert_selection (buffer, 0, 3);

  g_assert_true (search_replace (buffer, "uno", 0, "UN", &wrapped));
  assert_text (buffer, "UN due Uno due\ntre uno");
  assert_selection (buffer, 7, 10);           /* "Uno" */
  g_assert_false (wrapped);

  g_assert_true (search_replace (buffer, "uno", 0, "UN", &wrapped));
  assert_text (buffer, "UN due UN due\ntre uno");
  assert_selection (buffer, 18, 21);

  /* The last one: "UN" is not "uno", so nothing is left to select. */
  g_assert_true (search_replace (buffer, "uno", 0, "UN", &wrapped));
  assert_text (buffer, "UN due UN due\ntre UN");
  g_assert_false (gtk_text_buffer_get_has_selection (buffer));

  g_assert_false (search_replace (buffer, "uno", 0, "UN", &wrapped));
  assert_text (buffer, "UN due UN due\ntre UN");
  g_object_unref (buffer);
}

/* A selection that is not a match is never replaced. */
static void
test_replace_leaves_other_selections (void)
{
  GtkTextBuffer *buffer = new_buffer ();
  GtkTextIter    start, end;

  gtk_text_buffer_get_iter_at_offset (buffer, &start, 4);
  gtk_text_buffer_get_iter_at_offset (buffer, &end, 7);   /* "due" */
  gtk_text_buffer_select_range (buffer, &start, &end);
  g_assert_false (search_replace (buffer, "uno", 0, "X", NULL));
  assert_text (buffer, TEXT);
  assert_selection (buffer, 8, 11);

  /* Part of a match is not a match either. */
  gtk_text_buffer_get_iter_at_offset (buffer, &start, 0);
  gtk_text_buffer_get_iter_at_offset (buffer, &end, 2);   /* "un" */
  gtk_text_buffer_select_range (buffer, &start, &end);
  g_assert_false (search_replace (buffer, "uno", 0, "X", NULL));
  assert_text (buffer, TEXT);

  g_assert_false (search_replace (buffer, "", 0, "X", NULL));
  assert_text (buffer, TEXT);
  g_object_unref (buffer);
}

static void
test_replace_all (void)
{
  GtkTextBuffer *buffer = new_buffer ();
  UndoStack     *undo = undo_stack_new (buffer);

  g_assert_cmpuint (search_replace_all (buffer, "UNO", 0, "1"), ==, 3);
  assert_text (buffer, "1 due 1 due\ntre 1");

  /* One step to undo, all of it. */
  undo_stack_undo (undo);
  assert_text (buffer, TEXT);
  g_assert_false (undo_stack_can_undo (undo));

  g_assert_cmpuint (search_replace_all (buffer, "nessuno", 0, "x"), ==, 0);
  g_assert_cmpuint (search_replace_all (buffer, "", 0, "x"), ==, 0);
  assert_text (buffer, TEXT);

  /* Deleting: an empty replacement. */
  g_assert_cmpuint (search_replace_all (buffer, " due", 0, ""), ==, 2);
  assert_text (buffer, "uno Uno\ntre uno");

  undo_stack_free (undo);
  g_object_unref (buffer);
}

/* What is put in is not searched again: "a" -> "aa" doubles each "a" once,
 * and ends. */
static void
test_replace_all_does_not_loop (void)
{
  GtkTextBuffer *buffer = gtk_text_buffer_new (NULL);

  gtk_text_buffer_set_text (buffer, "a-a-A", -1);
  g_assert_cmpuint (search_replace_all (buffer, "a", 0, "aa"), ==, 3);
  assert_text (buffer, "aa-aa-aa");
  g_assert_cmpuint (search_replace_all (buffer, "aa", 0, "a"), ==, 3);
  assert_text (buffer, "a-a-a");
  g_object_unref (buffer);
}

/* Capitals and whole words, both ways, in counting and in replacing. */
static void
test_options (void)
{
  static const struct {
    SearchOptions options;
    guint         count;
    gint          first, last;          /* where they start */
    const gchar  *replaced;
  } cases[] = {
    { 0, 7, 0, 31, "X Xs X_ X caffX sX X" },
    { SEARCH_CASE, 5, 4, 31, "Art Xs X_ ART caffX sX X" },
    { SEARCH_WORD, 3, 0, 31, "X arts art_ X caffart sart X" },
    { SEARCH_CASE | SEARCH_WORD, 1, 31, 31, "Art arts art_ ART caffart sart X" },
  };
  gsize i;

  for (i = 0; i < G_N_ELEMENTS (cases); i++)
    {
      GtkTextBuffer *b = gtk_text_buffer_new (NULL);
      GtkTextIter    at, start, end;
      gboolean       wrapped, more;
      guint          current, n;
      gchar         *text;

      gtk_text_buffer_set_text (b, "Art arts art_ ART caffart sart art", -1);
      gtk_text_buffer_get_start_iter (b, &at);
      gtk_text_buffer_place_cursor (b, &at);
      g_assert_true (search_find (b, "art", cases[i].options, TRUE, FALSE,
                                  &wrapped));
      g_assert_false (wrapped);
      gtk_text_buffer_get_selection_bounds (b, &start, &end);
      g_assert_cmpint (gtk_text_iter_get_offset (&start), ==, cases[i].first);
      n = search_count (b, "art", cases[i].options, &current, &more);
      g_assert_cmpuint (n, ==, cases[i].count);
      g_assert_cmpuint (current, ==, 1);
      g_assert_false (more);
      /* Backward from the first: round to the last. */
      g_assert_true (search_find (b, "art", cases[i].options, FALSE, FALSE,
                                  &wrapped));
      g_assert_true (wrapped);
      gtk_text_buffer_get_selection_bounds (b, &start, &end);
      g_assert_cmpint (gtk_text_iter_get_offset (&start), ==, cases[i].last);
      search_count (b, "art", cases[i].options, &current, &more);
      g_assert_cmpuint (current, ==, cases[i].count);
      g_assert_cmpuint (search_replace_all (b, "art", cases[i].options, "X"),
                        ==, cases[i].count);
      gtk_text_buffer_get_bounds (b, &start, &end);
      text = gtk_text_buffer_get_text (b, &start, &end, TRUE);
      g_assert_cmpstr (text, ==, cases[i].replaced);
      g_free (text);
      g_object_unref (b);
    }
}

/* Too many to be counted: said, and in a moment. */
static void
test_count_most (void)
{
  GtkTextBuffer *b = gtk_text_buffer_new (NULL);
  gchar         *many = g_strnfill (300000, 'a');
  gboolean       more;
  guint          current, n;

  gtk_text_buffer_set_text (b, many, -1);
  g_test_timer_start ();
  n = search_count (b, "a", 0, &current, &more);
  g_assert_cmpfloat (g_test_timer_elapsed (), <, 1.5);
  g_assert_true (more);
  g_assert_cmpuint (n, <=, SEARCH_COUNT_MAX);
  g_assert_cmpuint (current, ==, 0);
  g_assert_cmpuint (search_count (b, "b", 0, &current, &more), ==, 0);
  g_assert_false (more);
  g_free (many);
  g_object_unref (b);
}

static void
test_escapes (void)
{
  static const struct { const gchar *typed, *meant; } cases[] = {
    { "a↵b", "a\nb" },
    { "⇥|␍↵", "\t|\r\n" },
    { "C:\\new", "C:\\new" },       /* a backslash is a backslash */
    { "→ ↳ stay", "→ ↳ stay" },     /* other arrows are text */
    { "\\↵ \\⇥ \\␍", "↵ ⇥ ␍" },     /* the signs themselves */
    { "end\\\\↵", "end\\\n" },      /* a backslash, then a line break */
    { "\\\\\\↵", "\\↵" },         /* a backslash, then the sign */
    { "\\\\x\\", "\\\\x\\" },
    { "", "" },
  };
  gsize i;

  for (i = 0; i < G_N_ELEMENTS (cases); i++)
    {
      gchar *meant = search_unescape (cases[i].typed);
      gchar *back = search_escape (cases[i].meant);

      g_assert_cmpstr (meant, ==, cases[i].meant);
      g_assert_cmpstr (back, ==, cases[i].typed);
      g_free (meant);
      g_free (back);
    }
}

/* Line breaks and tabs can be searched and replaced like anything else. */
static void
test_line_breaks (void)
{
  GtkTextBuffer *buffer = gtk_text_buffer_new (NULL);
  gboolean       wrapped;

  gtk_text_buffer_set_text (buffer, "a\tb\nc\td\ne", -1);
  g_assert_true (search_find (buffer, "b\nc", 0, TRUE, FALSE, &wrapped));
  assert_selection (buffer, 2, 5);
  g_assert_cmpuint (search_replace_all (buffer, "\n", 0, ", "), ==, 2);
  assert_text (buffer, "a\tb, c\td, e");
  g_assert_cmpuint (search_replace_all (buffer, "\t", 0, "="), ==, 2);
  assert_text (buffer, "a=b, c=d, e");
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
  g_test_add_func ("/search/replace-one-by-one", test_replace_one_by_one);
  g_test_add_func ("/search/replace-leaves-other-selections",
                   test_replace_leaves_other_selections);
  g_test_add_func ("/search/replace-all", test_replace_all);
  g_test_add_func ("/search/escapes", test_escapes);
  g_test_add_func ("/search/line-breaks", test_line_breaks);
  g_test_add_func ("/search/replace-all-does-not-loop",
                   test_replace_all_does_not_loop);

  g_test_add_func ("/search/options", test_options);
  g_test_add_func ("/search/count-most", test_count_most);
  return g_test_run ();
}
