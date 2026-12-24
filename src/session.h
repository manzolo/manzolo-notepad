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
  /* What the text was made from, for the tabs that have one; NULL when not
   * known (a session of 0.18.0 or before). */
  gchar   *etag;        /* the version of the file; "" if there was none */
  gchar   *encoding;    /* what it is to be saved in */
  gchar   *line_ending;
} SessionTab;

typedef struct {
  GPtrArray *tabs;      /* of SessionTab */
  gint       current;   /* index of the tab in front */
} Session;

Session *session_new  (void);
void     session_free (Session *session);
/* Adds a tab; `path` and `text` are copied. The rest is the caller's to set
 * (with g_strdup()) in what is returned. */
SessionTab *session_add (Session *session, const gchar *path, const gchar *text,
                       gint cursor);

/* The folder of this run: $XDG_DATA_HOME/manzolo-notepad/session, or
 * "session-2" and so on when another running program has that one (the same
 * person in two desktop sessions). Free with g_free(). */
gchar *session_default_dir (void);

/* The first of `base`, `base`-2, `base`-3... that no running program has,
 * made if missing and kept for this one until it ends. Free with g_free(). */
gchar *session_claim_dir (const gchar *base);

/* Adds to `session` the tabs left in the other folders of `base` by a
 * program that is no longer running. Returns how many. They stay there too,
 * until session_clear_adopted() is told that they are safe elsewhere. */
guint session_adopt         (Session *session, const gchar *base);
void  session_clear_adopted (void);

/* Writes the session into `dir`, made if missing. Every file is written
 * aside and renamed over the old one, so a computer that stops halfway
 * leaves the previous session whole. Texts no longer listed are deleted. */
gboolean session_save (const Session *session, const gchar *dir,
                       GError **error);

/* Reads the session of `dir`; an empty one if there is none. A tab whose
 * kept text is missing or unreadable is dropped, the others stay. */
Session *session_load (const gchar *dir);

#endif
