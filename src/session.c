/* session.c - what was open, kept across restarts. */
#include "session.h"

#include <glib/gstdio.h>
#include <errno.h>
#include <string.h>

#ifdef G_OS_WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

#define LOCK_NAME   "lock"
#define INDEX_NAME  "session.ini"
#define TEXT_PREFIX "unsaved-"
#define TEXT_SUFFIX ".txt"

static void
tab_free (gpointer data)
{
  SessionTab *tab = data;

  g_free (tab->path);
  g_free (tab->text);
  g_free (tab->etag);
  g_free (tab->encoding);
  g_free (tab->line_ending);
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

SessionTab *
session_add (Session *session, const gchar *path, const gchar *text,
             gint cursor)
{
  SessionTab *tab = g_new0 (SessionTab, 1);

  tab->path = g_strdup (path);
  tab->text = g_strdup (text);
  tab->cursor = MAX (0, cursor);
  g_ptr_array_add (session->tabs, tab);
  return tab;
}

/* ---- one folder, one program --------------------------------------------- */

typedef enum { LOCK_OURS, LOCK_BUSY, LOCK_NONE } Lock;

/* The lock lasts as long as the program: the file is never closed, and the
 * system lets go of it even after a crash. LOCK_NONE: locks do not work
 * there (a folder that cannot be written, some network disks), which is no
 * reason to do without a session. */
static Lock
lock_dir (const gchar *dir)
{
  gchar *path = g_build_filename (dir, LOCK_NAME, NULL);
  Lock   lock;

#ifdef G_OS_WIN32
  gunichar2 *wide = g_utf8_to_utf16 (path, -1, NULL, NULL, NULL);
  HANDLE     file = CreateFileW ((const wchar_t *) wide, GENERIC_WRITE, 0,
                                 NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL,
                                 NULL);

  lock = file != INVALID_HANDLE_VALUE                 ? LOCK_OURS
         : GetLastError () == ERROR_SHARING_VIOLATION ? LOCK_BUSY
                                                      : LOCK_NONE;
  g_free (wide);
#else
  int file = open (path, O_RDWR | O_CREAT | O_CLOEXEC, 0600);

  lock = LOCK_NONE;
  if (file >= 0)
    {
      if (flock (file, LOCK_EX | LOCK_NB) == 0)
        lock = LOCK_OURS;
      else
        {
          lock = errno == EWOULDBLOCK ? LOCK_BUSY : LOCK_NONE;
          close (file);
        }
    }
#endif
  g_free (path);
  return lock;
}

/* More programs of one person at once than there will ever be. */
#define MOST_DIRS 50

static gchar *
nth_dir (const gchar *base, gint n)
{
  return n == 1 ? g_strdup (base) : g_strdup_printf ("%s-%d", base, n);
}

gchar *
session_claim_dir (const gchar *base)
{
  gint n;

  for (n = 1; n < MOST_DIRS; n++)
    {
      gchar *dir = nth_dir (base, n);

      if (g_mkdir_with_parents (dir, 0700) != 0 || lock_dir (dir) != LOCK_BUSY)
        return dir;
      g_free (dir);
    }
  return nth_dir (base, MOST_DIRS);
}

static gchar *
base_dir (void)
{
  return g_build_filename (g_get_user_data_dir (), "manzolo-notepad",
                           "session", NULL);
}

gchar *
session_default_dir (void)
{
  static gchar *ours;

  if (ours == NULL)
    {
      gchar *base = base_dir ();

      ours = session_claim_dir (base);
      g_free (base);
    }
  return g_strdup (ours);
}

static GPtrArray *adopted;      /* folders, ours by their lock */

guint
session_adopt (Session *session, const gchar *base)
{
  gchar *own_base = base == NULL ? base_dir () : g_strdup (base);
  guint  added = 0;
  gint   n;

  for (n = 1; n <= MOST_DIRS; n++)
    {
      gchar   *dir = nth_dir (own_base, n);
      Session *left;

      /* Ours, or another program's: busy both. */
      if (!g_file_test (dir, G_FILE_TEST_IS_DIR) || lock_dir (dir) != LOCK_OURS)
        {
          g_free (dir);
          continue;
        }
      left = session_load (dir);
      added += left->tabs->len;
      while (left->tabs->len > 0)
        g_ptr_array_add (session->tabs, g_ptr_array_steal_index (left->tabs, 0));
      session_free (left);
      if (adopted == NULL)
        adopted = g_ptr_array_new_with_free_func (g_free);
      g_ptr_array_add (adopted, dir);
    }
  g_free (own_base);
  return added;
}

void
session_clear_adopted (void)
{
  Session *none = session_new ();
  guint    i;

  for (i = 0; adopted != NULL && i < adopted->len; i++)
    session_save (none, g_ptr_array_index (adopted, i), NULL);
  g_clear_pointer (&adopted, g_ptr_array_unref);
  session_free (none);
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
      if (tab->etag != NULL)
        g_key_file_set_string (index, group, "etag", tab->etag);
      if (tab->encoding != NULL)
        g_key_file_set_string (index, group, "encoding", tab->encoding);
      if (tab->line_ending != NULL)
        g_key_file_set_string (index, group, "line-ending", tab->line_ending);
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
          SessionTab *tab;

          if (i == current)
            session->current = session->tabs->len;
          tab = session_add (session, path, text, cursor);
          tab->etag = g_key_file_get_string (index, group, "etag", NULL);
          tab->encoding = g_key_file_get_string (index, group, "encoding",
                                                 NULL);
          tab->line_ending = g_key_file_get_string (index, group,
                                                    "line-ending", NULL);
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
