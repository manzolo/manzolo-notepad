/* app.h - the application: its actions, its menu bar and its shortcuts. */
#ifndef MANZOLO_NOTEPAD_APP_H
#define MANZOLO_NOTEPAD_APP_H

#include <gtk/gtk.h>

/* The application, ready for g_application_run(). `flags` are added to the
 * ones it needs (the tests pass G_APPLICATION_NON_UNIQUE). */
GtkApplication *notepad_app_new (GApplicationFlags flags);

/* For a program started from here: the language of the system, not the
 * English this program sets for itself. Free with g_object_unref(). */
GAppLaunchContext *notepad_app_launch_context (void);

/* File > Recently Closed, shared by every window: the file of a tab closed
 * goes first in it, a file opened leaves it. The path last closed, or NULL.
 * Kept in recent.ini, like the searches. */
void         notepad_app_recent_closed (GApplication *app, const gchar *path);
void         notepad_app_recent_opened (GApplication *app, const gchar *path);
const gchar *notepad_app_recent_last   (GApplication *app);

/* The folder of the drawings of the toolbar, where they are installed: on
 * Windows next to the program (share/ beside bin/), wherever the folder was
 * put. Free with g_free(). */
gchar *notepad_app_toolbar_icons_dir (void);

/* Which fonts the font chooser offers: the monospaced ones. */
gboolean notepad_font_filter (const PangoFontFamily *family,
                              const PangoFontFace *face, gpointer data);

#endif
