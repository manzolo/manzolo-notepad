/* session.h - what was open, kept across restarts.
 *
 * The tabs of the last session in order: the file of each, and for a
 * document with changes not saved (or never saved) a copy of its text, so
 * that nothing typed is lost when the program or the computer stops. The
 * session lives in a folder of its own: session.ini lists the tabs, and
 * each text kept is a file next to it.
 */
#ifndef MANZOLO_NOTEPAD_SESSION_H
#define MANZOLO_NOTEPAD_SESSION_H

#include <glib.h>

typedef struct {
  gchar   *path;        /* the document's file; NULL if never saved */
  gchar   *text;        /* the text not saved; NULL if it is the file's */
  gint     cursor;      /* character offset of the cursor */
} SessionTab;

typedef struct {
  GPtrArray *tabs;      /* of SessionTab */
  gint       current;   /* index of the tab in front */
} Session;

Session *session_new  (void);
void     session_free (Session *session);
/* Adds a tab; `path` and `text` are copied. */
void     session_add  (Session *session, const gchar *path, const gchar *text,
                       gint cursor);

/* $XDG_DATA_HOME/manzolo-notepad/session. Free with g_free(). */
gchar *session_default_dir (void);

/* Writes the session into `dir`, made if missing. Every file is written
 * aside and renamed over the old one, so a computer that stops halfway
 * leaves the previous session whole. Texts no longer listed are deleted. */
gboolean session_save (const Session *session, const gchar *dir,
                       GError **error);

/* Reads the session of `dir`; an empty one if there is none. A tab whose
 * kept text is missing or unreadable is dropped, the others stay. */
Session *session_load (const gchar *dir);

#endif
