/* window.h - a notepad window: one document, with its menu actions. */
#ifndef MANZOLO_NOTEPAD_WINDOW_H
#define MANZOLO_NOTEPAD_WINDOW_H

#include <gtk/gtk.h>

/* A new window with an empty document. */
GtkWidget *notepad_window_new (GtkApplication *app);

/* Loads `file` in the window. A file that does not exist yet opens as an
 * empty document with that name. Returns FALSE, after telling the user, if
 * the file cannot be read. */
gboolean notepad_window_open_file (GtkWidget *window, GFile *file);

/* TRUE for an untouched, unnamed, empty document: a window that a file can
 * be opened into instead of opening another one. */
gboolean notepad_window_is_pristine (GtkWidget *window);

/* Closes the window, asking first if there are unsaved changes. Returns
 * FALSE if the user changed their mind. */
gboolean notepad_window_try_close (GtkWidget *window);

/* Applies the current settings (wrap, line numbers, font...) to the window. */
void notepad_window_apply_settings (GtkWidget *window);

#endif
