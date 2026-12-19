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

typedef struct _SearchBar SearchBar;

SearchBar *search_bar_new  (Editor *editor);
void       search_bar_free (SearchBar *bar);

GtkWidget *search_bar_get_widget (SearchBar *bar);

/* The editor to search in: the one of the tab now in front. */
void search_bar_set_editor (SearchBar *bar, Editor *editor);

/* Shows the bar and puts the cursor in it. */
void search_bar_open (SearchBar *bar);
/* The next or the previous match of the text in the bar. */
void search_bar_find (SearchBar *bar, gboolean forward);

#endif
