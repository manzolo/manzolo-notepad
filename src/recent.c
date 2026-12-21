/* recent.c - the files of the tabs closed lately. See recent.h. */
#include "recent.h"

#include <glib/gstdio.h>

#include "history.h"

#define GROUP "recent"
#define KEY   "files"

gchar *
recent_default_store (void)
{
  return g_build_filename (g_get_user_data_dir (), "manzolo-notepad",
                           "recent.ini", NULL);
}

GPtrArray *
recent_load (const gchar *store)
{
  GPtrArray *paths = g_ptr_array_new_with_free_func (g_free);
  GKeyFile  *kf = g_key_file_new ();
  gchar    **list;
  gint       i;

  if (g_key_file_load_from_file (kf, store, G_KEY_FILE_NONE, NULL) &&
      (list = g_key_file_get_string_list (kf, GROUP, KEY, NULL, NULL)))
    {
      /* Oldest first, so that each one added goes in front of it. */
      for (i = (gint) g_strv_length (list) - 1; i >= 0; i--)
        recent_add (paths, list[i]);
      g_strfreev (list);
    }
  g_key_file_unref (kf);
  return paths;
}

gboolean
recent_save (const gchar *store, GPtrArray *paths)
{
  GKeyFile *kf;
  gchar    *folder, *data;
  gsize     length;
  gboolean  ok;

  if (paths->len == 0)
    {
      g_remove (store);
      return TRUE;
    }
  folder = g_path_get_dirname (store);
  g_mkdir_with_parents (folder, 0700);
  g_free (folder);
  kf = g_key_file_new ();
  g_key_file_set_string_list (kf, GROUP, KEY,
                              (const gchar *const *) paths->pdata, paths->len);
  data = g_key_file_to_data (kf, &length, NULL);
  ok = g_file_set_contents_full (store, data, length,
                                 G_FILE_SET_CONTENTS_CONSISTENT, 0600, NULL);
  g_free (data);
  g_key_file_unref (kf);
  return ok;
}

void
recent_add (GPtrArray *paths, const gchar *path)
{
  history_add (paths, path, RECENT_MAX);
}

gboolean
recent_remove (GPtrArray *paths, const gchar *path)
{
  guint i;

  for (i = 0; path != NULL && i < paths->len; i++)
    if (g_str_equal (g_ptr_array_index (paths, i), path))
      {
        g_ptr_array_remove_index (paths, i);
        return TRUE;
      }
  return FALSE;
}
