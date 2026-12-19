/* app.h - the application: its actions, its menu bar and its shortcuts. */
#ifndef MANZOLO_NOTEPAD_APP_H
#define MANZOLO_NOTEPAD_APP_H

#include <gtk/gtk.h>

/* The application, ready for g_application_run(). `flags` are added to the
 * ones it needs (the tests pass G_APPLICATION_NON_UNIQUE). */
GtkApplication *notepad_app_new (GApplicationFlags flags);

#endif
