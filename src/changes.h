/* changes.h - the changes not saved yet, as a reader sees them: the lines
 * removed in red, those added in green, three unchanged lines around each
 * change and the rest folded away.
 */
#ifndef MANZOLO_NOTEPAD_CHANGES_H
#define MANZOLO_NOTEPAD_CHANGES_H

#include <gtk/gtk.h>

/* At most this many lines removed and added are shown one by one. */
#define CHANGES_MAX 5000

/* A scrolled, read-only view of what turns `saved` into `now`. `*summary`
 * receives one line saying how much changed (free with g_free()). */
GtkWidget *changes_view_new (const gchar *saved, const gchar *now,
                             gchar **summary);

/* The text the view shows: for the tests. */
gchar *changes_view_get_text (GtkWidget *view);

#endif
