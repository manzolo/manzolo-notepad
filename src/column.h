/* column.h - the column (rectangular) selection: the text between two
 * columns on a run of lines, and what can be done to it.
 *
 * Columns count characters from the start of the line (a tab is one) and
 * may lie past the end of a line: a short line has an empty piece there,
 * and text put in there is preceded by the spaces that reach the column. */
#ifndef MANZOLO_NOTEPAD_COLUMN_H
#define MANZOLO_NOTEPAD_COLUMN_H

#include <gtk/gtk.h>

typedef struct {
  gint first_line;  /* first_line <= last_line */
  gint last_line;
  gint start_col;   /* start_col <= end_col; equal: a column of cursors */
  gint end_col;
} ColumnRect;

/* The rectangle between two corners given in any order. */
ColumnRect column_rect_from_corners (gint line_a, gint col_a,
                                     gint line_b, gint col_b);

/* The piece of each line, one per line, joined by "\n". */
gchar *column_get_text (GtkTextBuffer *buffer, const ColumnRect *rect);

/* Each operation below is one user action (one step to undo) and leaves
 * `rect` as the column of cursors where typing would go on. */

/* Removes the piece of each line. */
void column_delete (GtkTextBuffer *buffer, ColumnRect *rect);

/* Puts `text` (one line) in place of the piece of each line. */
void column_insert (GtkTextBuffer *buffer, ColumnRect *rect,
                    const gchar *text);

/* Pastes `text`: one line goes on every line; several lines go one per
 * line, over again from the first when the rectangle has more lines. An
 * empty last line counts only in a `block`, a text that column_get_text()
 * gave: other text just ends with a line break. */
void column_paste (GtkTextBuffer *buffer, ColumnRect *rect,
                   const gchar *text, gboolean block);

/* With an empty rectangle, the character before (backspace) or after
 * (delete) the column, on each line that has one; otherwise the same as
 * column_delete(). */
void column_backspace      (GtkTextBuffer *buffer, ColumnRect *rect);
void column_delete_forward (GtkTextBuffer *buffer, ColumnRect *rect);

/* How many spaces take a cursor after `before` (the line up to it) to the
 * next tab stop, stops every `width` columns, a tab in `before` reaching
 * the stop after it: what Tab inserts when it inserts spaces. */
gint column_spaces_to_tab_stop (const gchar *before, gint width);

#endif
