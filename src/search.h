/* search.h - "find text": the search itself and the bar that drives it. */
#ifndef MANZOLO_NOTEPAD_SEARCH_H
#define MANZOLO_NOTEPAD_SEARCH_H

#include <gtk/gtk.h>

#include "editor.h"

/* Looks for `needle` in the buffer, ignoring case, and selects the match.
 *
 * Forward, the search starts after the selection, or at its beginning when
 * `from_selection_start` is set (search while typing: the current match must
 * stay if it still fits). Backward, it starts before the selection. At the
 * end of the text it starts again from the other end, and says so in
 * `*wrapped` (which may be NULL).
 *
 * Returns FALSE, and leaves the selection alone, when there is no match. */
gboolean search_find (GtkTextBuffer *buffer,
                      const gchar   *needle,
                      gboolean       forward,
                      gboolean       from_selection_start,
                      gboolean      *wrapped);

/* Replace. Each change is one user action, so it is undone in one step.
 *
 * search_replace() replaces the selection if it is a match of `needle`
 * (case ignored, as in the search), then selects the next match. A
 * selection that is not a match is left alone: the call only finds the
 * next one, so the first press shows what the second would replace.
 * Returns TRUE if something was replaced. */
gboolean search_replace (GtkTextBuffer *buffer,
                         const gchar   *needle,
                         const gchar   *replacement,
                         gboolean      *wrapped);

/* Replaces every match in the text, from the top, as a single step to
 * undo. What has been put in is not searched again, so a replacement that
 * contains `needle` ends. Returns how many were replaced. */
guint search_replace_all (GtkTextBuffer *buffer,
                          const gchar   *needle,
                          const gchar   *replacement);

/* Escapes, for text that cannot be typed in a one-line box: "\n" is a line
 * break, "\r" a carriage return, "\t" a tab, "\\" a backslash. A
 * backslash before anything else stays as it is. Free with g_free(). */
gchar *search_unescape (const gchar *text);
/* The other way: the text as it would be written with escapes. */
gchar *search_escape   (const gchar *text);

typedef struct _SearchBar SearchBar;

SearchBar *search_bar_new  (Editor *editor);
void       search_bar_free (SearchBar *bar);

GtkWidget *search_bar_get_widget (SearchBar *bar);

/* The editor to search in: the one of the tab now in front. */
void search_bar_set_editor (SearchBar *bar, Editor *editor);

/* Shows the bar and puts the cursor in it; with `replace`, also the row
 * to replace what is found, otherwise without it. */
void search_bar_open (SearchBar *bar, gboolean replace);
/* Is the bar open? */
gboolean search_bar_is_open (SearchBar *bar);
/* Closes it, and the cursor goes back to the text. */
void     search_bar_close   (SearchBar *bar);

/* The next or the previous match of the text in the bar. */
void search_bar_find (SearchBar *bar, gboolean forward);

#endif
