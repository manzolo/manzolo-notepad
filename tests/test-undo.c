/* test-undo.c - the undo history: known edits in, expected text out. */
#include <gtk/gtk.h>

#include "undo.h"

typedef struct {
  GtkTextBuffer *buffer;
  UndoStack     *undo;
} Fixture;

static void
setup (Fixture *f, gconstpointer data)
{
  f->buffer = gtk_text_buffer_new (NULL);
  f->undo = undo_stack_new (f->buffer);
}

static void
teardown (Fixture *f, gconstpointer data)
{
  undo_stack_free (f->undo);
  g_object_unref (f->buffer);
}

static void
assert_text (Fixture *f, const gchar *expected)
{
  GtkTextIter start, end;
  gchar      *text;

  gtk_text_buffer_get_bounds (f->buffer, &start, &end);
  text = gtk_text_buffer_get_text (f->buffer, &start, &end, TRUE);
  g_assert_cmpstr (text, ==, expected);
  g_free (text);
}

/* Types like the keyboard does: one user action for each character. */
static void
type (Fixture *f, const gchar *text)
{
  const gchar *p;

  for (p = text; *p != '\0'; p = g_utf8_next_char (p))
    {
      gtk_text_buffer_begin_user_action (f->buffer);
      gtk_text_buffer_insert_at_cursor (f->buffer, p,
                                        g_utf8_next_char (p) - p);
      gtk_text_buffer_end_user_action (f->buffer);
    }
}

/* Deletes the characters [from, to) as one key press would. */
static void
delete_chars (Fixture *f, gint from, gint to)
{
  GtkTextIter start, end;

  gtk_text_buffer_get_iter_at_offset (f->buffer, &start, from);
  gtk_text_buffer_get_iter_at_offset (f->buffer, &end, to);
  gtk_text_buffer_begin_user_action (f->buffer);
  gtk_text_buffer_delete (f->buffer, &start, &end);
  gtk_text_buffer_end_user_action (f->buffer);
}

static void
test_empty (Fixture *f, gconstpointer data)
{
  g_assert_false (undo_stack_can_undo (f->undo));
  g_assert_false (undo_stack_can_redo (f->undo));
  g_assert_false (undo_stack_undo (f->undo));
  g_assert_false (undo_stack_redo (f->undo));
}

static void
test_typing_is_undone_by_word (Fixture *f, gconstpointer data)
{
  type (f, "ciao mondo");
  assert_text (f, "ciao mondo");

  g_assert_true (undo_stack_undo (f->undo));
  assert_text (f, "ciao ");
  g_assert_true (undo_stack_undo (f->undo));
  assert_text (f, "");
  g_assert_false (undo_stack_can_undo (f->undo));

  g_assert_true (undo_stack_redo (f->undo));
  assert_text (f, "ciao ");
  g_assert_true (undo_stack_redo (f->undo));
  assert_text (f, "ciao mondo");
  g_assert_false (undo_stack_can_redo (f->undo));
}

static void
test_new_line_is_a_step (Fixture *f, gconstpointer data)
{
  type (f, "uno\ndue");
  undo_stack_undo (f->undo);
  assert_text (f, "uno\n");
  undo_stack_undo (f->undo);
  assert_text (f, "uno");
  undo_stack_undo (f->undo);
  assert_text (f, "");
}

static void
test_delete_is_restored (Fixture *f, gconstpointer data)
{
  gtk_text_buffer_set_text (f->buffer, "uno due tre", -1);
  undo_stack_clear (f->undo);

  delete_chars (f, 4, 8);
  assert_text (f, "uno tre");
  g_assert_true (undo_stack_undo (f->undo));
  assert_text (f, "uno due tre");
  g_assert_true (undo_stack_redo (f->undo));
  assert_text (f, "uno tre");
}

static void
test_backspace_run_is_one_step (Fixture *f, gconstpointer data)
{
  gtk_text_buffer_set_text (f->buffer, "abcdef", -1);
  undo_stack_clear (f->undo);

  delete_chars (f, 5, 6);   /* Backspace three times from the end */
  delete_chars (f, 4, 5);
  delete_chars (f, 3, 4);
  assert_text (f, "abc");
  undo_stack_undo (f->undo);
  assert_text (f, "abcdef");
  g_assert_false (undo_stack_can_undo (f->undo));
}

static void
test_delete_key_run_is_one_step (Fixture *f, gconstpointer data)
{
  gtk_text_buffer_set_text (f->buffer, "abcdef", -1);
  undo_stack_clear (f->undo);

  delete_chars (f, 1, 2);   /* Delete three times with the cursor after "a" */
  delete_chars (f, 1, 2);
  delete_chars (f, 1, 2);
  assert_text (f, "aef");
  undo_stack_undo (f->undo);
  assert_text (f, "abcdef");
}

/* Typing over a selection deletes and inserts in one user action. */
static void
test_replaced_selection_is_one_step (Fixture *f, gconstpointer data)
{
  GtkTextIter start, end;

  gtk_text_buffer_set_text (f->buffer, "uno due tre", -1);
  undo_stack_clear (f->undo);

  gtk_text_buffer_get_iter_at_offset (f->buffer, &start, 4);
  gtk_text_buffer_get_iter_at_offset (f->buffer, &end, 7);
  gtk_text_buffer_begin_user_action (f->buffer);
  gtk_text_buffer_delete (f->buffer, &start, &end);
  gtk_text_buffer_insert (f->buffer, &start, "DUE", -1);
  gtk_text_buffer_end_user_action (f->buffer);
  assert_text (f, "uno DUE tre");

  undo_stack_undo (f->undo);
  assert_text (f, "uno due tre");
  g_assert_false (undo_stack_can_undo (f->undo));
  undo_stack_redo (f->undo);
  assert_text (f, "uno DUE tre");
}

/* Backspace, then typing over a selection right before it: the deletion
 * that opens the second action belongs to it, not to the run of
 * Backspaces. Undo must never show a text that was never there. */
static void
test_replacement_after_backspace (Fixture *f, gconstpointer data)
{
  GtkTextIter start, end;

  gtk_text_buffer_set_text (f->buffer, "abc", -1);
  undo_stack_clear (f->undo);

  delete_chars (f, 2, 3);                       /* Backspace on "c" */
  assert_text (f, "ab");

  gtk_text_buffer_get_iter_at_offset (f->buffer, &start, 1);
  gtk_text_buffer_get_iter_at_offset (f->buffer, &end, 2);
  gtk_text_buffer_begin_user_action (f->buffer);
  gtk_text_buffer_delete (f->buffer, &start, &end);
  gtk_text_buffer_insert (f->buffer, &start, "X", -1);
  gtk_text_buffer_end_user_action (f->buffer);
  assert_text (f, "aX");

  undo_stack_undo (f->undo);
  assert_text (f, "ab");
  undo_stack_undo (f->undo);
  assert_text (f, "abc");
  g_assert_false (undo_stack_can_undo (f->undo));

  undo_stack_redo (f->undo);
  assert_text (f, "ab");
  undo_stack_redo (f->undo);
  assert_text (f, "aX");
}

static void
test_new_edit_drops_redo (Fixture *f, gconstpointer data)
{
  type (f, "uno");
  undo_stack_undo (f->undo);
  g_assert_true (undo_stack_can_redo (f->undo));
  type (f, "x");
  g_assert_false (undo_stack_can_redo (f->undo));
  assert_text (f, "x");
}

static void
test_frozen_changes_are_not_recorded (Fixture *f, gconstpointer data)
{
  undo_stack_freeze (f->undo);
  gtk_text_buffer_set_text (f->buffer, "un file appena aperto", -1);
  undo_stack_thaw (f->undo);
  g_assert_false (undo_stack_can_undo (f->undo));

  type (f, "!");
  g_assert_true (undo_stack_can_undo (f->undo));
}

/* Offsets are counted in characters, not bytes. */
static void
test_multibyte_characters (Fixture *f, gconstpointer data)
{
  type (f, "caffè €5");
  delete_chars (f, 4, 5);
  assert_text (f, "caff €5");
  undo_stack_undo (f->undo);
  assert_text (f, "caffè €5");
  undo_stack_undo (f->undo);
  assert_text (f, "caffè ");
}

/* Undoing back to what is on disk clears the "modified" flag. */
static void
test_saved_point (Fixture *f, gconstpointer data)
{
  type (f, "uno");
  undo_stack_mark_saved (f->undo);
  gtk_text_buffer_set_modified (f->buffer, FALSE);

  type (f, "due");
  g_assert_true (gtk_text_buffer_get_modified (f->buffer));

  undo_stack_undo (f->undo);
  assert_text (f, "uno");
  g_assert_false (gtk_text_buffer_get_modified (f->buffer));

  undo_stack_undo (f->undo);
  assert_text (f, "");
  g_assert_true (gtk_text_buffer_get_modified (f->buffer));

  undo_stack_redo (f->undo);
  g_assert_false (gtk_text_buffer_get_modified (f->buffer));
}

/* The saved text was undone and something else typed over it: the history
 * is as long as when it was saved, but the text is not the saved one. */
static void
test_saved_point_lost (Fixture *f, gconstpointer data)
{
  type (f, "a");
  undo_stack_mark_saved (f->undo);
  undo_stack_undo (f->undo);
  type (f, "b");
  assert_text (f, "b");
  g_assert_false (undo_stack_is_at_saved (f->undo));

  undo_stack_undo (f->undo);
  g_assert_true (gtk_text_buffer_get_modified (f->buffer));
}

#define ADD(name, func) \
  g_test_add ("/undo/" name, Fixture, NULL, setup, func, teardown)

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);

  ADD ("empty", test_empty);
  ADD ("typing-is-undone-by-word", test_typing_is_undone_by_word);
  ADD ("new-line-is-a-step", test_new_line_is_a_step);
  ADD ("delete-is-restored", test_delete_is_restored);
  ADD ("backspace-run-is-one-step", test_backspace_run_is_one_step);
  ADD ("delete-key-run-is-one-step", test_delete_key_run_is_one_step);
  ADD ("replaced-selection-is-one-step", test_replaced_selection_is_one_step);
  ADD ("new-edit-drops-redo", test_new_edit_drops_redo);
  ADD ("frozen-changes-are-not-recorded",
       test_frozen_changes_are_not_recorded);
  ADD ("replacement-after-backspace", test_replacement_after_backspace);
  ADD ("multibyte-characters", test_multibyte_characters);
  ADD ("saved-point", test_saved_point);
  ADD ("saved-point-lost", test_saved_point_lost);

  return g_test_run ();
}
