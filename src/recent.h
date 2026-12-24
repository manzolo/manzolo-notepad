/* recent.h - the files of the tabs closed lately, the last closed first,
 * for File > Recently Closed. No display needed. */
#ifndef MANZOLO_NOTEPAD_RECENT_H
#define MANZOLO_NOTEPAD_RECENT_H

#include <glib.h>

#define RECENT_MAX 10

/* $XDG_DATA_HOME/manzolo-notepad/recent.ini */
gchar *recent_default_store (void);

/* The paths kept in `store` (gchar*, freed by the array), at most
 * RECENT_MAX, repeats and empty ones left out; a missing or damaged store
 * gives an empty list. */
GPtrArray *recent_load (const gchar *store);

/* Writes the list, the folder made if needed, readable by the owner only:
 * the names of files may be private. An empty list removes the store. */
gboolean recent_save (const gchar *store, GPtrArray *paths);

/* `path` first, taken out of where it was; no more than RECENT_MAX. */
void recent_add (GPtrArray *paths, const gchar *path);

/* `path` out of the list: TRUE if it was in it. */
gboolean recent_remove (GPtrArray *paths, const gchar *path);

#endif
