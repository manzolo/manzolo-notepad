/* undo.c - undo/redo history for a GtkTextBuffer. See undo.h. */
#include "undo.h"

#include <string.h>

/* One recorded change: `text` was inserted at, or deleted from, the character
 * offset `offset`. Changes that belong to the same user action share a group
 * and are undone together. */
typedef struct {
  gboolean is_insert;
  gint     offset;
  gchar   *text;
  gint     n_chars;
  guint    group;
  gboolean sealed;        /* never merge further typing into this one */
} UndoOp;

struct _UndoStack {
  GtkTextBuffer *buffer;
  GPtrArray     *undo;    /* UndoOp*, the most recent last */
  GPtrArray     *redo;    /* UndoOp*, the next to redo last */
  guint          group;
  gint           user_depth;
  gint           ops_in_action;   /* changes recorded in this user action */
  gint           frozen;
  gint           saved_len;   /* length of `undo` at the saved point, or -1 */
};

static void
undo_op_free (gpointer data)
{
  UndoOp *op = data;

  g_free (op->text);
  g_free (op);
}

static UndoOp *
stack_top (GPtrArray *stack)
{
  return stack->len > 0 ? g_ptr_array_index (stack, stack->len - 1) : NULL;
}

/* Typing is undone a word at a time: a single typed character joins the
 * insertion before it, unless it starts a new word or a new line. */
static gboolean
try_merge_insert (UndoOp *top, gint offset, const gchar *text)
{
  gunichar ch = g_utf8_get_char (text);
  gunichar last;

  if (!top->is_insert || offset != top->offset + top->n_chars)
    return FALSE;
  if (ch == '\n' || ch == '\r')
    return FALSE;

  last = g_utf8_get_char (g_utf8_prev_char (top->text + strlen (top->text)));
  if (last == '\n' || last == '\r')
    return FALSE;
  if (g_unichar_isspace (last) && !g_unichar_isspace (ch))
    return FALSE;

  gchar *joined = g_strconcat (top->text, text, NULL);
  g_free (top->text);
  top->text = joined;
  top->n_chars++;
  return TRUE;
}

/* A run of Backspace or Delete presses is one deletion. */
static gboolean
try_merge_delete (UndoOp *top, gint offset, const gchar *text)
{
  gchar *joined;

  if (top->is_insert || *text == '\n' || *text == '\r' ||
      strchr (top->text, '\n') != NULL)
    return FALSE;

  if (offset + 1 == top->offset)          /* Backspace: the char before */
    {
      joined = g_strconcat (text, top->text, NULL);
      top->offset = offset;
    }
  else if (offset == top->offset)         /* Delete: the char after */
    joined = g_strconcat (top->text, text, NULL);
  else
    return FALSE;

  g_free (top->text);
  top->text = joined;
  top->n_chars++;
  return TRUE;
}

/* Takes ownership of `text`. */
static void
record (UndoStack *us, gboolean is_insert, gint offset, gchar *text)
{
  gint    n_chars = g_utf8_strlen (text, -1);
  UndoOp *op;

  if (us->frozen > 0 || n_chars == 0)
    {
      g_free (text);
      return;
    }

  /* A new change throws the redo history away. If the saved state was in
   * there, it can no longer be reached. */
  if (us->redo->len > 0)
    {
      if (us->saved_len > (gint) us->undo->len)
        us->saved_len = -1;
      g_ptr_array_set_size (us->redo, 0);
    }

  op = g_new0 (UndoOp, 1);
  op->is_insert = is_insert;
  op->offset = offset;
  op->text = text;
  op->n_chars = n_chars;
  /* A change made outside a user action stands on its own. */
  op->group = us->user_depth > 0 ? us->group : ++us->group;
  g_ptr_array_add (us->undo, op);
  if (us->user_depth > 0)
    us->ops_in_action++;
}

/* A key press that typed or deleted one character joins the run before it,
 * so that undo goes back a word and not a letter.
 *
 * Decided when the user action ends, not when the change arrives: only
 * then is it known that the change was the whole action. The deletion that
 * opens "type over the selection" must stay with the insertion that
 * follows it, and not go to the run of deletions before. */
static void
merge_key_press (UndoStack *us)
{
  UndoOp *op, *below;

  if (us->ops_in_action != 1 || us->undo->len < 2)
    return;
  op = g_ptr_array_index (us->undo, us->undo->len - 1);
  below = g_ptr_array_index (us->undo, us->undo->len - 2);
  if (below->sealed || op->n_chars != 1)
    return;

  if (op->is_insert ? try_merge_insert (below, op->offset, op->text)
                    : try_merge_delete (below, op->offset, op->text))
    g_ptr_array_set_size (us->undo, us->undo->len - 1);
}

static void
on_insert_text (GtkTextBuffer *buffer,
                GtkTextIter   *location,
                gchar         *text,
                gint           len,
                gpointer       user_data)
{
  record (user_data, TRUE, gtk_text_iter_get_offset (location),
          g_strndup (text, len));
}

static void
on_delete_range (GtkTextBuffer *buffer,
                 GtkTextIter   *start,
                 GtkTextIter   *end,
                 gpointer       user_data)
{
  record (user_data, FALSE, gtk_text_iter_get_offset (start),
          gtk_text_buffer_get_text (buffer, start, end, TRUE));
}

static void
on_begin_user_action (GtkTextBuffer *buffer, gpointer user_data)
{
  UndoStack *us = user_data;

  if (us->user_depth++ == 0)
    {
      us->group++;
      us->ops_in_action = 0;
    }
}

static void
on_end_user_action (GtkTextBuffer *buffer, gpointer user_data)
{
  UndoStack *us = user_data;

  if (us->user_depth > 0 && --us->user_depth == 0)
    {
      merge_key_press (us);
      us->ops_in_action = 0;
    }
}

UndoStack *
undo_stack_new (GtkTextBuffer *buffer)
{
  UndoStack *us = g_new0 (UndoStack, 1);

  us->buffer = g_object_ref (buffer);
  us->undo = g_ptr_array_new_with_free_func (undo_op_free);
  us->redo = g_ptr_array_new_with_free_func (undo_op_free);

  /* These signals run their default handler last: ours see the buffer as
   * it is before the change, which is what the offsets refer to. */
  g_signal_connect (buffer, "insert-text", G_CALLBACK (on_insert_text), us);
  g_signal_connect (buffer, "delete-range", G_CALLBACK (on_delete_range), us);
  g_signal_connect (buffer, "begin-user-action",
                    G_CALLBACK (on_begin_user_action), us);
  g_signal_connect (buffer, "end-user-action",
                    G_CALLBACK (on_end_user_action), us);
  return us;
}

void
undo_stack_free (UndoStack *us)
{
  if (us == NULL)
    return;

  g_signal_handlers_disconnect_by_data (us->buffer, us);
  g_object_unref (us->buffer);
  g_ptr_array_unref (us->undo);
  g_ptr_array_unref (us->redo);
  g_free (us);
}

gboolean
undo_stack_can_undo (UndoStack *us)
{
  return us->undo->len > 0;
}

gboolean
undo_stack_can_redo (UndoStack *us)
{
  return us->redo->len > 0;
}

/* Plays a change backwards (`reverse`) or forwards, and leaves the cursor
 * where the change happened. */
static void
apply (UndoStack *us, const UndoOp *op, gboolean reverse)
{
  GtkTextIter start, end;

  gtk_text_buffer_get_iter_at_offset (us->buffer, &start, op->offset);

  if (op->is_insert != reverse)
    gtk_text_buffer_insert (us->buffer, &start, op->text, -1);
  else
    {
      gtk_text_buffer_get_iter_at_offset (us->buffer, &end,
                                          op->offset + op->n_chars);
      gtk_text_buffer_delete (us->buffer, &start, &end);
    }
  /* Both calls leave `start` valid: after the inserted text, or where the
   * deleted text was. */
  gtk_text_buffer_place_cursor (us->buffer, &start);
}

/* Moves the most recent group from one stack to the other, applying it. */
static gboolean
step (UndoStack *us, GPtrArray *from, GPtrArray *to, gboolean reverse)
{
  UndoOp *op = stack_top (from);
  guint   group;

  if (op == NULL)
    return FALSE;
  group = op->group;

  us->frozen++;
  while ((op = stack_top (from)) != NULL && op->group == group)
    {
      g_ptr_array_steal_index (from, from->len - 1);
      apply (us, op, reverse);
      op->sealed = TRUE;
      g_ptr_array_add (to, op);
    }
  us->frozen--;

  gtk_text_buffer_set_modified (us->buffer, !undo_stack_is_at_saved (us));
  return TRUE;
}

gboolean
undo_stack_undo (UndoStack *us)
{
  return step (us, us->undo, us->redo, TRUE);
}

gboolean
undo_stack_redo (UndoStack *us)
{
  return step (us, us->redo, us->undo, FALSE);
}

void
undo_stack_clear (UndoStack *us)
{
  g_ptr_array_set_size (us->undo, 0);
  g_ptr_array_set_size (us->redo, 0);
  us->saved_len = -1;
}

void
undo_stack_freeze (UndoStack *us)
{
  us->frozen++;
}

void
undo_stack_thaw (UndoStack *us)
{
  if (us->frozen > 0)
    us->frozen--;
}

void
undo_stack_mark_saved (UndoStack *us)
{
  UndoOp *top = stack_top (us->undo);

  /* Further typing must become a step of its own, or undoing it would
   * jump over the saved state. */
  if (top != NULL)
    top->sealed = TRUE;
  us->saved_len = us->undo->len;
}

gboolean
undo_stack_is_at_saved (UndoStack *us)
{
  return us->saved_len == (gint) us->undo->len;
}
