/* shortcuts.h - the keys of the commands: which, and the window that shows
 * and changes them. */
#ifndef MANZOLO_NOTEPAD_SHORTCUTS_H
#define MANZOLO_NOTEPAD_SHORTCUTS_H

#include <gtk/gtk.h>

/* Every command of the menu bar gets its keys: those of `path` (a key file;
 * only what differs from the defaults is in it), else the defaults. */
void shortcuts_init (GtkApplication *app, const gchar *path);

/* The window: what each command answers to. A row chosen asks for new
 * keys. */
void shortcuts_show (GtkApplication *app, GtkWindow *parent);

/* One key for `action` in the place of those it has (NULL: none), taken
 * from the command that had it; or the defaults again. Kept at once. */
void shortcuts_set       (const gchar *action, const gchar *accel);
void shortcuts_reset     (const gchar *action);
void shortcuts_reset_all (void);

/* Can this be the key of a command? NULL if it can, else why not. */
const gchar *shortcuts_refusal (guint key, GdkModifierType mods);

/* What the command that answers to this key is called, or NULL. */
const gchar *shortcuts_owner (guint key, GdkModifierType mods);

/* "Save (Ctrl+S)", or "Save" if it has no key. Free with g_free(). */
gchar *shortcuts_describe (const gchar *label, const gchar *action);

#endif
