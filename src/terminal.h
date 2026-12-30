/* terminal.h - the terminal at the bottom of the window (F4): one shell, in
 * the terminal widget of GNOME (VTE). The library is looked for when the
 * terminal is first asked for: without it the program works all the same,
 * and only this part is missing. Not on Windows, where VTE does not exist. */
#ifndef MANZOLO_NOTEPAD_TERMINAL_H
#define MANZOLO_NOTEPAD_TERMINAL_H

#include <gtk/gtk.h>

#ifdef G_OS_UNIX

typedef struct _Terminal Terminal;

/* The shell ended, by itself or because it did not start (`error`, else
 * NULL). */
typedef void (*TerminalEnded) (const GError *error, gpointer user_data);

/* Is the library there? */
gboolean terminal_available (void);

/* NULL if the library is missing. Freed together with its widget. */
Terminal  *terminal_new        (TerminalEnded ended, gpointer user_data);
GtkWidget *terminal_get_widget (Terminal *t);

/* The font of the page; an empty family is the desktop's monospace. */
void terminal_set_font (Terminal *t, const gchar *family, gint points);

/* Starts `shell` in `folder`, unless there is one already. */
void terminal_start (Terminal *t, const gchar *shell, const gchar *folder);

/* Is a program running in it, in place of the prompt? */
gboolean terminal_is_busy (Terminal *t);

/* `command` as it is to be written for a document in `folder` (NULL: it has
 * none): with a "cd" before it when the last command was for another folder.
 * For the same one the shell stays where the user took it. Free with
 * g_free(). */
gchar *terminal_line_for (Terminal *t, const gchar *command,
                          const gchar *folder);

/* Writes `command` at the prompt, without Enter: the user does that. A
 * shell just started gets it when its prompt is there. Only for what
 * launch_fits_prompt() accepts, and when not busy. */
void terminal_type (Terminal *t, const gchar *command, const gchar *folder);

void     terminal_grab_focus (Terminal *t);
gboolean terminal_has_focus  (Terminal *t);
void     terminal_copy       (Terminal *t);
void     terminal_paste      (Terminal *t);

#endif
#endif
