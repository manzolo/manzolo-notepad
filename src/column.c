/* column.c - the column selection. See column.h. */
#include <string.h>

#include "column.h"
#include "fileio.h"

ColumnRect
column_rect_from_corners (gint line_a, gint col_a, gint line_b, gint col_b)
{
  ColumnRect rect;

  rect.first_line = MIN (line_a, line_b);
  rect.last_line = MAX (line_a, line_b);
  rect.start_col = MAX (0, MIN (col_a, col_b));
  rect.end_col = MAX (0, MAX (col_a, col_b));
  return rect;
}

/* The iter at `col` on `line`, or at the end of the line if it is shorter;
 * returns how many characters the line lacks to reach the column. */
static gint
iter_at_column (GtkTextBuffer *buffer, GtkTextIter *iter, gint line, gint col)
{
  gint length;

  gtk_text_buffer_get_iter_at_line (buffer, iter, line);
  if (!gtk_text_iter_ends_line (iter))
    gtk_text_iter_forward_to_line_end (iter);
  length = gtk_text_iter_get_line_offset (iter);
  if (col >= length)
    return col - length;
  gtk_text_buffer_get_iter_at_line_offset (buffer, iter, line, col);
  return 0;
}

static gint
last_line (GtkTextBuffer *buffer, const ColumnRect *rect)
{
  return MIN (rect->last_line, gtk_text_buffer_get_line_count (buffer) - 1);
}

gchar *
column_get_text (GtkTextBuffer *buffer, const ColumnRect *rect)
{
  GString *out = g_string_new (NULL);
  gint     line;

  for (line = rect->first_line; line <= last_line (buffer, rect); line++)
    {
      GtkTextIter start, end;
      gchar      *piece;

      iter_at_column (buffer, &start, line, rect->start_col);
      iter_at_column (buffer, &end, line, rect->end_col);
      piece = gtk_text_buffer_get_text (buffer, &start, &end, TRUE);
      if (line > rect->first_line)
        g_string_append_c (out, '\n');
      g_string_append (out, piece);
      g_free (piece);
    }
  return g_string_free (out, FALSE);
}

/* Replaces the piece of `line` between the columns with `text`, padding a
 * short line with spaces when there is something to put in. */
static void
replace_piece (GtkTextBuffer *buffer, gint line, gint start_col,
               gint end_col, const gchar *text)
{
  GtkTextIter start, end;
  gint        missing;

  missing = iter_at_column (buffer, &start, line, start_col);
  if (missing == 0)
    {
      iter_at_column (buffer, &end, line, end_col);
      gtk_text_buffer_delete (buffer, &start, &end);
    }
  if (*text == '\0')
    return;
  if (missing > 0)
    {
      gchar *spaces = g_strnfill (missing, ' ');

      gtk_text_buffer_insert (buffer, &start, spaces, -1);
      g_free (spaces);
    }
  gtk_text_buffer_insert (buffer, &start, text, -1);
}

static void
replace_each (GtkTextBuffer *buffer, ColumnRect *rect, gchar **lines,
              gint start_col, gint end_col)
{
  guint n = g_strv_length (lines);
  gint  line, width = 0;

  gtk_text_buffer_begin_user_action (buffer);
  for (line = rect->first_line; line <= last_line (buffer, rect); line++)
    {
      const gchar *text = n > 0 ? lines[(line - rect->first_line) % n] : "";

      replace_piece (buffer, line, start_col, end_col, text);
      width = MAX (width, (gint) g_utf8_strlen (text, -1));
    }
  gtk_text_buffer_end_user_action (buffer);

  /* With one text for every line the cursors line up after it; with
   * different ones, after the longest. */
  rect->start_col = rect->end_col = start_col + width;
}

void
column_insert (GtkTextBuffer *buffer, ColumnRect *rect, const gchar *text)
{
  gchar *one[] = { (gchar *) text, NULL };

  replace_each (buffer, rect, one, rect->start_col, rect->end_col);
}

void
column_delete (GtkTextBuffer *buffer, ColumnRect *rect)
{
  column_insert (buffer, rect, "");
}

void
column_paste (GtkTextBuffer *buffer, ColumnRect *rect, const gchar *text,
              gboolean block)
{
  gchar  *plain = fileio_convert_line_endings (text, FILEIO_EOL_LF);
  gchar **lines = g_strsplit (plain, "\n", -1);
  guint   n;

  g_free (plain);
  n = g_strv_length (lines);
  /* Copied text often ends with a newline: no empty line for it. */
  if (!block && n > 1 && *lines[n - 1] == '\0')
    {
      g_free (lines[n - 1]);
      lines[n - 1] = NULL;
    }
  replace_each (buffer, rect, lines, rect->start_col, rect->end_col);
  g_strfreev (lines);
}

void
column_backspace (GtkTextBuffer *buffer, ColumnRect *rect)
{
  if (rect->start_col == rect->end_col)
    {
      if (rect->start_col == 0)
        return;
      rect->start_col--;
    }
  column_delete (buffer, rect);
}

void
column_delete_forward (GtkTextBuffer *buffer, ColumnRect *rect)
{
  if (rect->start_col == rect->end_col)
    rect->end_col++;
  column_delete (buffer, rect);
}

gint
column_spaces_to_tab_stop (const gchar *before, gint width)
{
  const gchar *p;
  gint         col = 0;

  if (width < 1)
    width = 1;
  for (p = before; p != NULL && *p != '\0'; p = g_utf8_next_char (p))
    col += g_utf8_get_char (p) == '\t' ? width - col % width : 1;
  return width - col % width;
}
