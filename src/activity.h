/* activity.h - a bounded, memory-only history of completed actions. */
#ifndef MANZOLO_NOTEPAD_ACTIVITY_H
#define MANZOLO_NOTEPAD_ACTIVITY_H

#include <glib.h>

#define ACTIVITY_LIMIT 200

typedef struct _Activity Activity;

Activity   *activity_new   (void);
void        activity_free  (Activity *activity);
/* Adds a local HH:MM timestamp; line breaks in names become spaces.
 * Returned strings belong to the history, until evicted or freed. */
const gchar *activity_add  (Activity *activity, const gchar *message);
guint        activity_count (const Activity *activity);
/* Oldest first; NULL for an index outside the history. */
const gchar *activity_get  (const Activity *activity, guint index);

#endif
