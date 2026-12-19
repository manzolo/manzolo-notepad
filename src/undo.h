/* undo.h - undo/redo history for a GtkTextBuffer.
 *
 * GTK3's plain GtkTextView has no undo of its own (that lives in
 * GtkSourceView, a dependency we do not want), so this module records the
 * insertions and deletions of a buffer and plays them back.
 */
#ifndef MANZOLO_NOTEPAD_UNDO_H
#define MANZOLO_NOTEPAD_UNDO_H

#include <gtk/gtk.h>

typedef struct _UndoStack UndoStack;

/* Starts recording the changes of `buffer`. Free with undo_stack_free(). */
UndoStack *undo_stack_new  (GtkTextBuffer *buffer);
void       undo_stack_free (UndoStack *stack);

gboolean undo_stack_can_undo (UndoStack *stack);
gboolean undo_stack_can_redo (UndoStack *stack);

/* Undo or redo one step: a whole user action (typing a word, a paste, a
 * replaced selection). Return FALSE when there is nothing to do. They also
 * keep the buffer's "modified" flag in step with the saved point. */
gboolean undo_stack_undo (UndoStack *stack);
gboolean undo_stack_redo (UndoStack *stack);

/* Forgets the whole history. */
void undo_stack_clear (UndoStack *stack);

/* Changes made between freeze and thaw are not recorded (loading a file). */
void undo_stack_freeze (UndoStack *stack);
void undo_stack_thaw   (UndoStack *stack);

/* The saved point: the state of the text that is on disk. */
void     undo_stack_mark_saved  (UndoStack *stack);
gboolean undo_stack_is_at_saved (UndoStack *stack);

#endif
