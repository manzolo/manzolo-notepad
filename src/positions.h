/* positions.h - where the cursor was in each file, to go back there when
 * the file is opened again. */
#ifndef MANZOLO_NOTEPAD_POSITIONS_H
#define MANZOLO_NOTEPAD_POSITIONS_H

#include <glib.h>

/* How many files are remembered: the oldest is forgotten first. */
#define POSITIONS_MAX 500

/* The store is a key file: `store` NULL means
 * $XDG_DATA_HOME/manzolo-notepad/positions.ini. Lines and columns count
 * from 1. The path of each file is kept only as a checksum. */
gboolean positions_remember (const gchar *store, const gchar *path,
                             gint line, gint column);
gboolean positions_recall (const gchar *store, const gchar *path,
                           gint *line, gint *column);

/* A place typed by hand: "12", or "12:5" for a column too ("12,5" and "12 5"
 * are the same). Counted from 1; FALSE for anything else. */
gboolean position_parse (const gchar *text, gint *line, gint *column);

#endif
