/* test-column.c - the column selection: a known text, a rectangle, the
 * text expected after each operation. */
#include <gtk/gtk.h>

#include "column.h"
#include "undo.h"

/*                    col 0123456789 */
static const gchar TEXT[] = "alpha one\n"
                            "be\n"
                            "gamma two\n"
                            "delta six";

static GtkTextBuffer *
new_buffer (const gchar *text)
{
  GtkTextBuffer *buffer = gtk_text_buffer_new (NULL);

  gtk_text_buffer_set_text (buffer, text, -1);
  return buffer;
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

static void
test_corners (void)
{
  ColumnRect r = column_rect_from_corners (3, 7, 1, 2);

  g_assert_cmpint (r.first_line, ==, 1);
  g_assert_cmpint (r.last_line, ==, 3);
  g_assert_cmpint (r.start_col, ==, 2);
  g_assert_cmpint (r.end_col, ==, 7);
}

/* The short line gives what it has, or nothing past its end. */
static void
test_get_text (void)
{
  GtkTextBuffer *buffer = new_buffer (TEXT);
  ColumnRect     r = column_rect_from_corners (0, 1, 3, 4);
  gchar         *text = column_get_text (buffer, &r);

  g_assert_cmpstr (text, ==, "lph\ne\namm\nelt");
  g_free (text);

  r = column_rect_from_corners (0, 6, 3, 9);
  text = column_get_text (buffer, &r);
  g_assert_cmpstr (text, ==, "one\n\ntwo\nsix");
  g_free (text);

  /* A rectangle below the last line stops at it. */
  r = column_rect_from_corners (2, 0, 9, 5);
  text = column_get_text (buffer, &r);
  g_assert_cmpstr (text, ==, "gamma\ndelta");
  g_free (text);
  g_object_unref (buffer);
}

static void
test_delete_is_one_step (void)
{
  GtkTextBuffer *buffer = new_buffer (TEXT);
  UndoStack     *undo = undo_stack_new (buffer);
  ColumnRect     r = column_rect_from_corners (0, 5, 3, 9);

  column_delete (buffer, &r);
  assert_text (buffer, "alpha\nbe\ngamma\ndelta");
  g_assert_cmpint (r.start_col, ==, 5);
  g_assert_cmpint (r.end_col, ==, 5);

  undo_stack_undo (undo);
  assert_text (buffer, TEXT);
  g_assert_false (undo_stack_can_undo (undo));
  undo_stack_free (undo);
  g_object_unref (buffer);
}

/* Typing on a column of cursors: short lines are padded to reach it, and
 * the cursors move on after what was typed. */
static void
test_insert_pads_short_lines (void)
{
  GtkTextBuffer *buffer = new_buffer (TEXT);
  ColumnRect     r = column_rect_from_corners (0, 6, 2, 6);

  column_insert (buffer, &r, "#");
  assert_text (buffer, "alpha #one\nbe    #\ngamma #two\ndelta six");
  g_assert_cmpint (r.start_col, ==, 7);
  column_insert (buffer, &r, "!");
  assert_text (buffer, "alpha #!one\nbe    #!\ngamma #!two\ndelta six");
  g_object_unref (buffer);
}

/* Typing over a selected rectangle replaces it. */
static void
test_insert_replaces (void)
{
  GtkTextBuffer *buffer = new_buffer (TEXT);
  ColumnRect     r = column_rect_from_corners (0, 0, 3, 5);

  column_insert (buffer, &r, "X");
  assert_text (buffer, "X one\nX\nX two\nX six");
  g_object_unref (buffer);
}

static void
test_paste (void)
{
  GtkTextBuffer *buffer = new_buffer (TEXT);
  ColumnRect     r = column_rect_from_corners (0, 0, 3, 0);

  /* As many lines as the rectangle: one each. The trailing newline of the
   * copied text adds no line. */
  column_paste (buffer, &r, "1.\n2.\n3.\n4.\n", FALSE);
  assert_text (buffer, "1.alpha one\n2.be\n3.gamma two\n4.delta six");
  g_assert_cmpint (r.start_col, ==, 2);

  /* Fewer lines: over again from the first. */
  column_paste (buffer, &r, "a\nbb", FALSE);
  assert_text (buffer, "1.aalpha one\n2.bbbe\n3.agamma two\n4.bbdelta six");
  g_assert_cmpint (r.start_col, ==, 4);
  g_object_unref (buffer);
}

/* The line breaks of Windows are line breaks; the empty last line of a
 * block is a line, that of any other text is not. */
static void
test_paste_line_ends (void)
{
  static const struct {
    const gchar *text;
    gboolean     block;
    const gchar *expected;
  } cases[] = {
    { "A\r\nB", FALSE, "A1\nB2" },
    { "A\r\nB\r\n", FALSE, "A1\nB2" },
    { "A\n", FALSE, "A1\nA2" },
    { "A\n", TRUE, "A1\n2" },
  };
  gsize i;

  for (i = 0; i < G_N_ELEMENTS (cases); i++)
    {
      GtkTextBuffer *buffer = new_buffer ("x1\nx2");
      ColumnRect     r = column_rect_from_corners (0, 0, 1, 1);

      column_paste (buffer, &r, cases[i].text, cases[i].block);
      assert_text (buffer, cases[i].expected);
      g_object_unref (buffer);
    }
}

/* Copy then paste moves a column of text somewhere else unchanged. */
static void
test_copy_paste_round_trip (void)
{
  GtkTextBuffer *buffer = new_buffer ("ab12\ncd34\n");
  ColumnRect     r = column_rect_from_corners (0, 2, 1, 4);
  gchar         *copied = column_get_text (buffer, &r);

  column_delete (buffer, &r);
  r = column_rect_from_corners (0, 0, 1, 0);
  column_paste (buffer, &r, copied, TRUE);
  assert_text (buffer, "12ab\n34cd\n");
  g_free (copied);
  g_object_unref (buffer);
}

static void
test_backspace_and_delete (void)
{
  GtkTextBuffer *buffer = new_buffer (TEXT);
  ColumnRect     r = column_rect_from_corners (0, 5, 2, 5);

  /* "be" has no character before column 5: it stays. */
  column_backspace (buffer, &r);
  assert_text (buffer, "alph one\nbe\ngamm two\ndelta six");
  g_assert_cmpint (r.start_col, ==, 4);

  column_delete_forward (buffer, &r);
  assert_text (buffer, "alphone\nbe\ngammtwo\ndelta six");
  g_assert_cmpint (r.start_col, ==, 4);

  /* At the start of the lines there is nothing before. */
  r = column_rect_from_corners (0, 0, 3, 0);
  column_backspace (buffer, &r);
  assert_text (buffer, "alphone\nbe\ngammtwo\ndelta six");
  g_object_unref (buffer);
}

/* Spaces to the next tab stop: known lines, known counts. */
static void
test_spaces_to_tab_stop (void)
{
  static const struct {
    const gchar *before;
    gint         width;
    gint         spaces;
  } cases[] = {
    { "", 4, 4 },
    { "a", 4, 3 },
    { "abc", 4, 1 },
    { "abcd", 4, 4 },
    { "\t", 4, 4 },          /* a tab already reaches the stop */
    { "a\t", 4, 4 },
    { "a\tb", 4, 3 },
    { "ab\tcdefg", 8, 3 },   /* 8 + 5 = 13: three to 16 */
    { "àè", 2, 2 },          /* characters, not bytes */
    { "x", 1, 1 },
    { "xy", 0, 1 },          /* a width below 1 counts as 1 */
  };
  gsize i;

  for (i = 0; i < G_N_ELEMENTS (cases); i++)
    g_assert_cmpint (column_spaces_to_tab_stop (cases[i].before,
                                                cases[i].width),
                     ==, cases[i].spaces);
}

int
main (int argc, char *argv[])
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/column/corners", test_corners);
  g_test_add_func ("/column/spaces-to-tab-stop", test_spaces_to_tab_stop);
  g_test_add_func ("/column/get-text", test_get_text);
  g_test_add_func ("/column/delete-is-one-step", test_delete_is_one_step);
  g_test_add_func ("/column/insert-pads-short-lines",
                   test_insert_pads_short_lines);
  g_test_add_func ("/column/insert-replaces", test_insert_replaces);
  g_test_add_func ("/column/paste", test_paste);
  g_test_add_func ("/column/paste-line-ends", test_paste_line_ends);
  g_test_add_func ("/column/copy-paste-round-trip",
                   test_copy_paste_round_trip);
  g_test_add_func ("/column/backspace-and-delete", test_backspace_and_delete);
  return g_test_run ();
}
