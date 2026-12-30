/* window.h - a notepad window: documents in tabs, with their menu actions. */
#ifndef MANZOLO_NOTEPAD_WINDOW_H
#define MANZOLO_NOTEPAD_WINDOW_H

#include <gtk/gtk.h>

/* A new window with one empty document. */
GtkWidget *notepad_window_new (GtkApplication *app);

/* Opens `file` in a tab of the window: the current one if it holds an
 * untouched empty document, a new one otherwise. A file already open is
 * brought to the front instead; one that does not exist yet opens as an
 * empty document with that name. Returns FALSE, after telling the user, if
 * the file cannot be read. */
gboolean notepad_window_open_file (GtkWidget *window, GFile *file);

/* Closes the window. The last window keeps its tabs for next time, unsaved
 * changes included, without asking (see session.h); any other asks first
 * about each document with unsaved changes. Returns FALSE if the user
 * changed their mind. */
gboolean notepad_window_try_close (GtkWidget *window);

/* ---- the session -------------------------------------------------------- */

/* Writes the tabs of every window of `app` into the session folder, now.
 * The windows do it by themselves, a moment after each change. */
void notepad_session_save_now (GtkApplication *app);

/* The same before quitting. When it cannot be written and there is text not
 * saved, says so and asks. TRUE to go on. */
gboolean notepad_session_save_to_quit (GtkApplication *app);

/* From now on nothing changes the session: the program is quitting, and
 * its windows going away must not empty it. */
void notepad_session_freeze (void);

/* Opens in `window` the tabs of the last session. Returns how many. */
gint notepad_window_restore_session (GtkWidget *window);

/* Applies the current settings (wrap, line numbers, font...) to every tab. */
void notepad_window_apply_settings (GtkWidget *window);

/* Looks whether the file of the current tab changed on disk, and offers to
 * read it again if so. The window does it by itself whenever it comes to
 * the front. */
void notepad_window_check_disk (GtkWidget *window);

/* How "Open Containing Folder" opens a folder, and "Open Selection" an
 * address or what is not text; the tests put a recorder
 * here, NULL puts back the real one (the desktop's file manager). */
typedef gboolean (*NotepadFolderOpener) (const gchar *uri, GError **error);
void notepad_window_set_folder_opener (NotepadFolderOpener opener);

/* How "Run Selection in Terminal" starts the terminal; as above. */
typedef gboolean (*NotepadCommandRunner) (gchar **argv, GError **error);
void notepad_window_set_command_runner (NotepadCommandRunner runner);

/* The document in front and `file` side by side in one tab, scrolling
 * together (see compare.h); `file` is opened if it is not open yet.
 * FALSE if it could not be opened, or it is the one in front. */
gboolean notepad_window_compare_with (GtkWidget *window, GFile *file);

/* Before quitting with unsaved changes, when the preferences ask for it:
 * says they are kept for the next start, and asks. TRUE to go on. */
gboolean notepad_window_confirm_unsaved (GtkApplication *app);

/* Before quitting with a command running in the terminal of a window: asks.
 * TRUE to go on. */
gboolean notepad_window_confirm_running (GtkApplication *app);

/* How many documents are open. */
gint notepad_window_get_n_documents (GtkWidget *window);

/* The document of the tab in front. */
struct _Document *notepad_window_get_current_document (GtkWidget *window);

#endif
