/* activity.c - no files, timers or work on the typing path. */
#include "activity.h"

struct _Activity {
  gchar *entries[ACTIVITY_LIMIT];
  guint  first;
  guint  count;
};

Activity *
activity_new (void)
{
  return g_new0 (Activity, 1);
}

void
activity_free (Activity *activity)
{
  guint i;

  if (activity == NULL)
    return;
  for (i = 0; i < ACTIVITY_LIMIT; i++)
    g_free (activity->entries[i]);
  g_free (activity);
}

const gchar *
activity_add (Activity *activity, const gchar *message)
{
  GDateTime *now = g_date_time_new_now_local ();
  gchar     *time = g_date_time_format (now, "%H:%M");
  gchar     *valid = g_utf8_make_valid (message, -1);
  GString   *line = g_string_new (time);
  const gchar *p;
  guint      slot;

  g_string_append_c (line, ' ');
  /* A file name may contain newlines or invalid bytes: one action must
   * still occupy one readable line. */
  for (p = valid; *p != '\0'; p = g_utf8_next_char (p))
    {
      gunichar c = g_utf8_get_char (p);

      g_string_append_unichar (line, g_unichar_iscntrl (c) ||
                                    c == 0x2028 || c == 0x2029 ? ' ' : c);
    }
  slot = (activity->first + activity->count) % ACTIVITY_LIMIT;
  g_free (activity->entries[slot]);
  activity->entries[slot] = g_string_free (line, FALSE);
  if (activity->count == ACTIVITY_LIMIT)
    activity->first = (activity->first + 1) % ACTIVITY_LIMIT;
  else
    activity->count++;
  g_free (valid);
  g_free (time);
  g_date_time_unref (now);
  return activity->entries[slot];
}

guint
activity_count (const Activity *activity)
{
  return activity->count;
}

const gchar *
activity_get (const Activity *activity, guint index)
{
  if (index >= activity->count)
    return NULL;
  return activity->entries[(activity->first + index) % ACTIVITY_LIMIT];
}
