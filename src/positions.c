/* positions.c - where the cursor was in each file. See positions.h. */
#include "positions.h"

#include <glib/gstdio.h>
#include <stdio.h>

#define GROUP "positions"

static gchar *
store_path (const gchar *store)
{
  if (store != NULL)
    return g_strdup (store);
  return g_build_filename (g_get_user_data_dir (), "manzolo-notepad",
                           "positions.ini", NULL);
}

/* The key of a file: its path would tell what was opened. */
static gchar *
key_of (const gchar *path)
{
  return g_compute_checksum_for_string (G_CHECKSUM_SHA256, path, -1);
}

/* "line;column;when" */
static gboolean
parse (const gchar *value, gint *line, gint *column, gint64 *when)
{
  gint64 l, c, t;

  if (value == NULL || sscanf (value, "%" G_GINT64_FORMAT ";%" G_GINT64_FORMAT
                                      ";%" G_GINT64_FORMAT, &l, &c, &t) != 3 ||
      l < 1 || c < 1 || l > G_MAXINT || c > G_MAXINT)
    return FALSE;
  *line = (gint) l;
  *column = (gint) c;
  *when = t;
  return TRUE;
}

gboolean
positions_recall (const gchar *store, const gchar *path, gint *line,
                  gint *column)
{
  gchar    *file = store_path (store);
  gchar    *key = key_of (path);
  GKeyFile *kf = g_key_file_new ();
  gchar    *value = NULL;
  gint64    when;
  gboolean  found = FALSE;

  if (g_key_file_load_from_file (kf, file, G_KEY_FILE_NONE, NULL))
    {
      value = g_key_file_get_string (kf, GROUP, key, NULL);
      found = parse (value, line, column, &when);
    }
  g_free (value);
  g_key_file_free (kf);
  g_free (key);
  g_free (file);
  return found;
}

/* Forgets the oldest until at most POSITIONS_MAX are left. */
static void
trim (GKeyFile *kf)
{
  gsize   n;
  gchar **keys = g_key_file_get_keys (kf, GROUP, &n, NULL);

  while (keys != NULL && n > POSITIONS_MAX)
    {
      const gchar *oldest = NULL;
      gint64       oldest_when = G_MAXINT64;
      gsize        i;

      for (i = 0; keys[i] != NULL; i++)
        {
          gchar *value = g_key_file_get_string (kf, GROUP, keys[i], NULL);
          gint   line, column;
          gint64 when;

          if (!parse (value, &line, &column, &when))
            when = G_MININT64;          /* damaged: the first to go */
          if (when < oldest_when || oldest == NULL)
            {
              oldest = keys[i];
              oldest_when = when;
            }
          g_free (value);
        }
      g_key_file_remove_key (kf, GROUP, oldest, NULL);
      g_strfreev (keys);
      keys = g_key_file_get_keys (kf, GROUP, &n, NULL);
    }
  g_strfreev (keys);
}

gboolean
positions_remember (const gchar *store, const gchar *path, gint line,
                    gint column)
{
  gchar    *file = store_path (store);
  gchar    *dir = g_path_get_dirname (file);
  gchar    *key = key_of (path);
  GKeyFile *kf = g_key_file_new ();
  gchar    *value;
  gboolean  ok;

  g_key_file_load_from_file (kf, file, G_KEY_FILE_NONE, NULL);
  value = g_strdup_printf ("%d;%d;%" G_GINT64_FORMAT, MAX (line, 1),
                           MAX (column, 1), g_get_real_time ());
  g_key_file_set_string (kf, GROUP, key, value);
  trim (kf);
  g_mkdir_with_parents (dir, 0700);
  ok = g_key_file_save_to_file (kf, file, NULL);
  if (ok)
    g_chmod (file, 0600);

  g_free (value);
  g_key_file_free (kf);
  g_free (key);
  g_free (dir);
  g_free (file);
  return ok;
}

/* A number of at least 1, too large ones made G_MAXINT; NULL if none. */
static const gchar *
read_number (const gchar *text, gint *number)
{
  gint64 value = 0;

  if (!g_ascii_isdigit (*text))
    return NULL;
  for (; g_ascii_isdigit (*text); text++)
    value = MIN (value * 10 + (*text - '0'), G_MAXINT);
  *number = (gint) value;
  return value > 0 ? text : NULL;
}

static const gchar *
skip_spaces (const gchar *text)
{
  while (g_ascii_isspace (*text))
    text++;
  return text;
}

gboolean
position_parse (const gchar *text, gint *line, gint *column)
{
  *column = 1;
  text = read_number (skip_spaces (text), line);
  if (text == NULL)
    return FALSE;
  text = skip_spaces (text);
  if (*text == '\0')
    return TRUE;
  if (*text == ':' || *text == ',')
    text = skip_spaces (text + 1);
  text = read_number (text, column);
  return text != NULL && *skip_spaces (text) == '\0';
}
