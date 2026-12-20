/* test-activity.c - ordered, bounded, single-line history without GTK. */
#include "activity.h"

static void
test_history (void)
{
  Activity *activity = activity_new ();
  const gchar *line;
  guint i;

  g_assert_cmpuint (activity_count (activity), ==, 0);
  g_assert_null (activity_get (activity, 0));
  line = activity_add (activity, "Saved notes.txt");
  g_assert_true (g_regex_match_simple ("^[0-2][0-9]:[0-5][0-9] Saved notes.txt$",
                                      line, 0, 0));
  activity_add (activity, "Reloaded notes.txt (changed on disk)");
  g_assert_cmpstr (activity_get (activity, 0) + 6, ==, "Saved notes.txt");
  g_assert_cmpstr (activity_get (activity, 1) + 6, ==,
                   "Reloaded notes.txt (changed on disk)");
  for (i = 0; i < ACTIVITY_LIMIT * 3; i++)
    {
      gchar *message = g_strdup_printf ("Event %u", i);

      activity_add (activity, message);
      g_free (message);
    }
  g_assert_cmpuint (activity_count (activity), ==, ACTIVITY_LIMIT);
  for (i = 0; i < ACTIVITY_LIMIT; i++)
    {
      gchar *expected = g_strdup_printf ("Event %u", i + ACTIVITY_LIMIT * 2);

      g_assert_cmpstr (activity_get (activity, i) + 6, ==, expected);
      g_free (expected);
    }
  g_assert_null (activity_get (activity, ACTIVITY_LIMIT));
  activity_free (activity);
}

static void
test_single_line (void)
{
  Activity *activity = activity_new ();
  gchar message[] = "Opened café\n\r\tfile\342\200\250name.txt";
  const gchar *line = activity_add (activity, message);

  message[0] = 'X';
  g_assert_cmpstr (line + 6, ==, "Opened café   file name.txt");
  line = activity_add (activity, "Opened bad\xff.txt");
  g_assert_true (g_utf8_validate (line, -1, NULL));
  activity_free (activity);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/activity/history", test_history);
  g_test_add_func ("/activity/single-line", test_single_line);
  return g_test_run ();
}
