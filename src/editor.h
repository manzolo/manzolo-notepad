/* editor.h - the text area: a GtkTextView with undo, line numbers and the
 * highlight of the current line. */
#ifndef MANZOLO_NOTEPAD_EDITOR_H
#define MANZOLO_NOTEPAD_EDITOR_H

#include <gtk/gtk.h>

#include "palette.h"

/* The room around the text, in pixels: at its sides, above and below. */
#define EDITOR_MARGIN_SIDE 10
#define EDITOR_MARGIN_TOP  8

typedef struct _Editor Editor;

Editor *editor_new  (void);
void    editor_free (Editor *editor);

/* The widget to pack in the window: the text view inside its scroll bars. */
GtkWidget     *editor_get_widget (Editor *editor);
GtkTextView   *editor_get_view   (Editor *editor);
GtkTextBuffer *editor_get_buffer (Editor *editor);

/* Replaces the whole text as a freshly loaded document: no undo history,
 * not modified, cursor at the top. */
void   editor_set_text (Editor *editor, const gchar *text);
/* Free with g_free(). */
gchar *editor_get_text (Editor *editor);

/* Replaces the whole text as an edit: one step that can be undone. */
void   editor_replace_text (Editor *editor, const gchar *text);

gboolean editor_can_undo (Editor *editor);
gboolean editor_can_redo (Editor *editor);
void     editor_undo     (Editor *editor);
void     editor_redo     (Editor *editor);

/* The colours every page is drawn with (see palette.h). */
const Palette *editor_palette (void);

/* New colours for every page: then editor_refresh_colors() on each. */
void editor_set_palette (const Palette *palette);
void editor_refresh_colors (Editor *e);

/* Replaces the characters from `start` to `end` (offsets in the text) with
 * `length` bytes of `text`, as an edit: one step that can be undone. The
 * cursor is left alone. */
void   editor_replace_range (Editor *editor, gint start, gint end,
                             const gchar *text, gint length);

/* The text is now what is on disk: clears the "modified" flag. */
void editor_mark_saved (Editor *editor);

void editor_set_wrap           (Editor *editor, gboolean wrap);
void editor_set_line_numbers   (Editor *editor, gboolean show);
void editor_set_highlight_line (Editor *editor, gboolean highlight);
/* Marks the end of every line: an arrow, with "CR" before it where the
 * line ends as in Windows files. */
void editor_set_show_line_endings (Editor *editor, gboolean show);
/* Tab stops every `width` columns (1 to 16); `spaces`: the Tab key types
 * spaces up to the next stop instead of a tab. */
void editor_set_tabs           (Editor *editor, gint width, gboolean spaces);
gint editor_get_tab_width      (Editor *editor);
/* What Enter types: "\n", or "\r\n" in a file of Windows line endings. */
void editor_set_newline        (Editor *editor, const gchar *newline);
/* `family` NULL or empty: the desktop's monospace font. */
void editor_set_font           (Editor *editor, const gchar *family,
                                gint points);

/* The style of a text view of the program in that font: the colours of the
 * palette whatever the theme, the dark one included. A family name that
 * could break the CSS is left out, and monospace is used. Free with
 * g_free(). */
gchar *editor_view_css (const gchar *family, gint points);

/* Line and column of the cursor, counted from 1. */
void editor_get_cursor (Editor *editor, gint *line, gint *column);
/* The cursor as a character offset from the start of the text. */
gint editor_get_cursor_offset (Editor *editor);
void editor_set_cursor_offset (Editor *editor, gint offset);
/* Line and column from 1; brought back inside the text if beyond it. */
void editor_set_cursor (Editor *editor, gint line, gint column);
/* How much is selected, in characters and lines; 0 and 0 if nothing. A
 * column block counts its characters and all its lines. */
void editor_get_selection_size (Editor *editor, gint *chars, gint *lines);
/* Called when the selection or the column block changes. */
void editor_on_selection_changed (Editor *editor, void (*callback) (gpointer),
                                  gpointer user_data);

void editor_scroll_to_cursor (Editor *editor);
void editor_grab_focus       (Editor *editor);

/* The column selection: Alt+drag with the mouse, Alt+Shift+arrows from the
 * keyboard. Typing, Backspace and Delete act on every line of it; copy,
 * cut and paste (the view's signals) take and put a block of lines. Any
 * other key, a click or a change made otherwise ends it. Lines and columns
 * count from 0; columns may lie past the end of a line. */
void     editor_column_select   (Editor *editor,
                                 gint anchor_line, gint anchor_col,
                                 gint moving_line, gint moving_col);
gboolean editor_column_active   (Editor *editor);
/* Column mode: a plain drag and Shift+arrows select columns, no Alt
 * needed. Turning it off ends a column selection. */
void     editor_set_column_mode (Editor *editor, gboolean on);
gchar   *editor_column_get_text (Editor *editor);   /* NULL if none */
void     editor_column_paste    (Editor *editor, const gchar *text);
void     editor_column_delete   (Editor *editor);

#endif
