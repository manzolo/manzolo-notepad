/* session.c - what was open, kept across restarts. */
#include "session.h"

#include <glib/gstdio.h>
#include <errno.h>
#include <string.h>

#define INDEX_NAME  "session.ini"
#define TEXT_PREFIX "unsaved-"
#define TEXT_SUFFIX ".txt"

static void
tab_free (gpointer data)
{
  SessionTab *tab = data;

  g_free (tab->path);
  g_free (tab->text);
  g_free (tab);
}

Session *
session_new (void)
{
  Session *session = g_new0 (Session, 1);

  session->tabs = g_ptr_array_new_with_free_func (tab_free);
  return session;
}

void
session_free (Session *session)
{
  if (session == NULL)
    return;
  g_ptr_array_unref (session->tabs);
  g_free (session);
}

void
session_add (Session *session, const gchar *path, const gchar *text,
             gint cursor)
{
  SessionTab *tab = g_new0 (SessionTab, 1);

  tab->path = g_strdup (path);
  tab->text = g_strdup (text);
  tab->cursor = MAX (0, cursor);
  g_ptr_array_add (session->tabs, tab);
}

gchar *
session_default_dir (void)
{
  return g_build_filename (g_get_user_data_dir (), "manzolo-notepad",
                           "session", NULL);
}

/* Deletes the kept texts of `dir` that `keep` does not list. */
static void
delete_stale_texts (const gchar *dir, GHashTable *keep)
{
  GDir        *folder = g_dir_open (dir, 0, NULL);
  const gchar *name;

  if (folder == NULL)
    return;
  while ((name = g_dir_read_name (folder)) != NULL)
    if (g_str_has_prefix (name, TEXT_PREFIX) &&
        g_str_has_suffix (name, TEXT_SUFFIX) &&
        !g_hash_table_contains (keep, name))
      {
        gchar *path = g_build_filename (dir, name, NULL);

        g_unlink (path);
        g_free (path);
      }
  g_dir_close (folder);
}

gboolean
session_save (const Session *session, const gchar *dir, GError **error)
{
  GKeyFile   *index = g_key_file_new ();
  GHashTable *keep = g_hash_table_new_full (g_str_hash, g_str_equal, g_free,
                                            NULL);
  gchar      *index_path = NULL, *data = NULL;
  gboolean    ok = FALSE;
  guint       i;

  if (g_mkdir_with_parents (dir, 0700) != 0)
    {
      g_set_error (error, G_FILE_ERROR, g_file_error_from_errno (errno),
                   "Could not make %s", dir);
      goto out;
    }

  g_key_file_set_integer (index, "session", "current", session->current);
  g_key_file_set_integer (index, "session", "tabs", session->tabs->len);
  for (i = 0; i < session->tabs->len; i++)
    {
      SessionTab *tab = g_ptr_array_index (session->tabs, i);
      gchar      *group = g_strdup_printf ("tab %u", i);

      if (tab->path != NULL)
        g_key_file_set_string (index, group, "path", tab->path);
      g_key_file_set_integer (index, group, "cursor", tab->cursor);
      if (tab->text != NULL)
        {
          /* A name of its own for every save: the index never points at a
           * text that is being written. */
          gchar *name = g_strdup_printf (TEXT_PREFIX "%u-%" G_GINT64_FORMAT
                                         TEXT_SUFFIX, i,
                                         g_get_real_time ());
          gchar *path = g_build_filename (dir, name, NULL);
          gboolean written = g_file_set_contents_full (
              path, tab->text, -1,
              G_FILE_SET_CONTENTS_CONSISTENT | G_FILE_SET_CONTENTS_DURABLE,
              0600, error);

          g_free (path);
          if (!written)
            {
              g_free (name);
              g_free (group);
              goto out;
            }
          g_key_file_set_string (index, group, "text", name);
          g_hash_table_add (keep, name);
        }
      g_free (group);
    }

  data = g_key_file_to_data (index, NULL, NULL);
  index_path = g_build_filename (dir, INDEX_NAME, NULL);
  if (!g_file_set_contents_full (index_path, data, -1,
                                 G_FILE_SET_CONTENTS_CONSISTENT |
                                     G_FILE_SET_CONTENTS_DURABLE,
                                 0600, error))
    goto out;
  /* Only now that the index points at the new texts can the old go. */
  delete_stale_texts (dir, keep);
  ok = TRUE;

out:
  g_free (data);
  g_free (index_path);
  g_hash_table_unref (keep);
  g_key_file_unref (index);
  return ok;
}

Session *
session_load (const gchar *dir)
{
  Session  *session = session_new ();
  GKeyFile *index = g_key_file_new ();
  gchar    *index_path = g_build_filename (dir, INDEX_NAME, NULL);
  gint      n, i, current;

  if (!g_key_file_load_from_file (index, index_path, G_KEY_FILE_NONE, NULL))
    goto out;
  n = g_key_file_get_integer (index, "session", "tabs", NULL);
  current = g_key_file_get_integer (index, "session", "current", NULL);
  for (i = 0; i < n; i++)
    {
      gchar *group = g_strdup_printf ("tab %d", i);
      gchar *path = g_key_file_get_string (index, group, "path", NULL);
      gchar *name = g_key_file_get_string (index, group, "text", NULL);
      gint   cursor = g_key_file_get_integer (index, group, "cursor", NULL);
      gchar *text = NULL;
      gboolean usable = TRUE;

      if (name != NULL)
        {
          gchar *text_path;

          /* Only a name made by session_save(), never a path elsewhere. */
          usable = strchr (name, G_DIR_SEPARATOR) == NULL &&
                   g_str_has_prefix (name, TEXT_PREFIX);
          text_path = g_build_filename (dir, name, NULL);
          if (usable)
            usable = g_file_get_contents (text_path, &text, NULL, NULL) &&
                     g_utf8_validate (text, -1, NULL);
          g_free (text_path);
        }
      else
        usable = path != NULL;

      if (usable)
        {
          if (i == current)
            session->current = session->tabs->len;
          session_add (session, path, text, cursor);
        }
      g_free (text);
      g_free (name);
      g_free (path);
      g_free (group);
    }

out:
  g_free (index_path);
  g_key_file_unref (index);
  return session;
}
