/* history.c - the searches and replacements typed. See history.h. */
#include "history.h"

#include <glib/gstdio.h>

#define GROUP "history"

void
history_add (GPtrArray *items, const gchar *text, guint max)
{
  guint i;

  if (text == NULL || *text == '\0')
    return;
  for (i = 0; i < items->len; i++)
    if (g_str_equal (g_ptr_array_index (items, i), text))
      {
        g_ptr_array_remove_index (items, i);
        break;
      }
  g_ptr_array_insert (items, 0, g_strdup (text));
  if (items->len > max)
    g_ptr_array_set_size (items, max);
}

static void
read_list (GKeyFile *kf, const gchar *key, GPtrArray *items)
{
  gchar **list = g_key_file_get_string_list (kf, GROUP, key, NULL, NULL);
  gint    i, n;

  g_ptr_array_set_size (items, 0);
  if (list == NULL)
    return;
  /* Added from the oldest, so that the first stays first. */
  n = (gint) g_strv_length (list);
  for (i = n - 1; i >= 0; i--)
    history_add (items, list[i], HISTORY_MAX);
  /* More than the most kept: the oldest go. */
  g_strfreev (list);
}

void
history_load (const gchar *path, GPtrArray *find, GPtrArray *replace)
{
  GKeyFile *kf = g_key_file_new ();

  g_ptr_array_set_size (find, 0);
  g_ptr_array_set_size (replace, 0);
  if (g_key_file_load_from_file (kf, path, G_KEY_FILE_NONE, NULL))
    {
      read_list (kf, "find", find);
      read_list (kf, "replace", replace);
    }
  g_key_file_free (kf);
}

gboolean
history_save (const gchar *path, GPtrArray *find, GPtrArray *replace)
{
  GKeyFile *kf = g_key_file_new ();
  gchar    *dir = g_path_get_dirname (path);
  gchar    *data;
  gsize     length;
  gboolean  ok;

  g_key_file_set_string_list (kf, GROUP, "find",
                              (const gchar *const *) find->pdata, find->len);
  g_key_file_set_string_list (kf, GROUP, "replace",
                              (const gchar *const *) replace->pdata,
                              replace->len);
  data = g_key_file_to_data (kf, &length, NULL);
  g_mkdir_with_parents (dir, 0700);
  ok = g_file_set_contents_full (path, data, (gssize) length,
                                 G_FILE_SET_CONTENTS_CONSISTENT, 0600, NULL);
  g_free (data);
  g_free (dir);
  g_key_file_free (kf);
  return ok;
}
