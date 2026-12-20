/* history.h - the searches and replacements typed, most recent first. */
#ifndef MANZOLO_NOTEPAD_HISTORY_H
#define MANZOLO_NOTEPAD_HISTORY_H

#include <glib.h>

#define HISTORY_MAX 20

/* Puts `text` first in `items` (gchar*, freed by the array), taking it out
 * of where it was, and keeps no more than `max`. Empty text is left out. */
void history_add (GPtrArray *items, const gchar *text, guint max);

/* The two lists from the file, at most HISTORY_MAX each, empty texts and
 * repeats left out; a missing or damaged file gives empty lists. */
void history_load (const gchar *path, GPtrArray *find, GPtrArray *replace);

/* Writes both lists, the folder made if needed, readable by the owner
 * only: what was searched may be private. */
gboolean history_save (const gchar *path, GPtrArray *find,
                       GPtrArray *replace);

#endif
