/* terminal.c - see terminal.h. */
#include "terminal.h"

#ifdef G_OS_UNIX

#include <gmodule.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "app.h"
#include "launch.h"

/* A prompt is taken as ready when nothing more is written for this long;
 * a shell that writes nothing at all is not waited for forever. */
#define PROMPT_QUIET_MS 250
#define PROMPT_MOST_MS  3000
#define SCROLLBACK      10000

struct _Terminal {
  GtkWidget    *box, *view;
  TerminalEnded ended;
  gpointer      user_data;
  gchar        *shell;
  gboolean      starting;       /* asked for, no answer yet */
  GPid          pid;            /* 0: no shell */
  gboolean      ready;          /* the first prompt was seen */
  guint         ready_timer;
  gchar        *waiting;        /* to be written when ready */
  gchar        *folder;         /* of the last command, or of the start */
  gchar        *left;           /* where the shell was before the "cd" to
                                 * it; NULL if there was none */
  gboolean      gone;           /* destroyed: only the memory is left */
};

/* ---- the library --------------------------------------------------------- */

/* As in <vte/vte.h>, with GtkWidget for VteTerminal: nothing of VTE is
 * needed to build. These have been the same since VTE 0.50. */
typedef void (*SpawnDone) (GtkWidget *view, GPid pid, GError *error,
                           gpointer user_data);
static struct {
  GtkWidget *(*new_) (void);
  void (*spawn_async) (GtkWidget *view, gint pty_flags, const gchar *folder,
                       gchar **argv, gchar **envv, GSpawnFlags flags,
                       GSpawnChildSetupFunc setup, gpointer setup_data,
                       GDestroyNotify setup_destroy, gint timeout,
                       GCancellable *cancellable, SpawnDone done,
                       gpointer user_data);
  void (*feed_child) (GtkWidget *view, const gchar *text, gssize length);
  void (*set_font) (GtkWidget *view, const PangoFontDescription *font);
  void (*set_colors) (GtkWidget *view, const GdkRGBA *text,
                      const GdkRGBA *page, const GdkRGBA *palette,
                      gsize palette_size);
  void (*set_scrollback_lines) (GtkWidget *view, glong lines);
  void (*copy_clipboard_format) (GtkWidget *view, gint format);
  void (*paste_clipboard) (GtkWidget *view);
  gboolean (*get_has_selection) (GtkWidget *view);
  void (*reset) (GtkWidget *view, gboolean tabs, gboolean history);
  gpointer (*get_pty) (GtkWidget *view);
  gint (*pty_get_fd) (gpointer pty);
} vte;

gboolean
terminal_available (void)
{
  static gint found = -1;
  const struct {
    const gchar *name;
    gpointer    *where;
  } symbols[] = {
    { "vte_terminal_new", (gpointer *) &vte.new_ },
    { "vte_terminal_spawn_async", (gpointer *) &vte.spawn_async },
    { "vte_terminal_feed_child", (gpointer *) &vte.feed_child },
    { "vte_terminal_set_font", (gpointer *) &vte.set_font },
    { "vte_terminal_set_colors", (gpointer *) &vte.set_colors },
    { "vte_terminal_set_scrollback_lines",
      (gpointer *) &vte.set_scrollback_lines },
    { "vte_terminal_copy_clipboard_format",
      (gpointer *) &vte.copy_clipboard_format },
    { "vte_terminal_paste_clipboard", (gpointer *) &vte.paste_clipboard },
    { "vte_terminal_get_has_selection",
      (gpointer *) &vte.get_has_selection },
    { "vte_terminal_reset", (gpointer *) &vte.reset },
    { "vte_terminal_get_pty", (gpointer *) &vte.get_pty },
    { "vte_pty_get_fd", (gpointer *) &vte.pty_get_fd },
  };
  GModule *module;
  gsize    i;

  if (found >= 0)
    return found;
  found = FALSE;
  module = g_module_open ("libvte-2.91.so.0",
                          G_MODULE_BIND_LAZY | G_MODULE_BIND_LOCAL);
  if (module == NULL)
    return FALSE;
  /* Its types stay registered: it is never unloaded. */
  g_module_make_resident (module);
  for (i = 0; i < G_N_ELEMENTS (symbols); i++)
    if (!g_module_symbol (module, symbols[i].name, symbols[i].where))
      return FALSE;
  found = TRUE;
  return TRUE;
}

/* ---- the shell ----------------------------------------------------------- */

static void
type_now (Terminal *t, const gchar *command)
{
  /* Between the marks of a paste, where the shell knows them: line breaks
   * and tabs are then part of the text, not keys. */
  if (launch_shell_takes_pastes (t->shell))
    {
      gchar *marked = g_strdup_printf ("\033[200~%s\033[201~", command);

      vte.feed_child (t->view, marked, -1);
      g_free (marked);
    }
  else
    vte.feed_child (t->view, command, -1);
}

static gboolean
on_ready (gpointer user_data)
{
  Terminal *t = user_data;

  t->ready_timer = 0;
  t->ready = TRUE;
  if (t->waiting != NULL)
    type_now (t, t->waiting);
  g_clear_pointer (&t->waiting, g_free);
  return G_SOURCE_REMOVE;
}

static void
wait_for_prompt (Terminal *t, guint ms)
{
  if (t->ready_timer != 0)
    g_source_remove (t->ready_timer);
  t->ready_timer = g_timeout_add (ms, on_ready, t);
}

static void
on_contents_changed (GtkWidget *view, gpointer user_data)
{
  Terminal *t = user_data;

  if (t->pid != 0 && !t->ready)
    wait_for_prompt (t, PROMPT_QUIET_MS);
}

static void
forget_shell (Terminal *t)
{
  if (t->ready_timer != 0)
    g_source_remove (t->ready_timer);
  t->ready_timer = 0;
  t->ready = FALSE;
  t->starting = FALSE;
  t->pid = 0;
  g_clear_pointer (&t->waiting, g_free);
}

static void
on_child_exited (GtkWidget *view, gint status, gpointer user_data)
{
  Terminal *t = user_data;

  forget_shell (t);
  t->ended (NULL, t->user_data);
}

static void
on_spawned (GtkWidget *view, GPid pid, GError *error, gpointer user_data)
{
  Terminal *t = user_data;

  /* Gone meanwhile; with no view, `t` too. */
  if (view == NULL || t->gone)
    return;
  if (error != NULL)
    {
      forget_shell (t);
      t->ended (error, t->user_data);
      return;
    }
  t->starting = FALSE;
  t->pid = pid;
  wait_for_prompt (t, PROMPT_MOST_MS);
}

void
terminal_start (Terminal *t, const gchar *shell, const gchar *folder)
{
  gchar *argv[] = { (gchar *) shell, NULL };
  GAppLaunchContext *context;
  gchar            **env;

  if (t->pid != 0 || t->starting)
    return;
  t->starting = TRUE;
  g_free (t->shell);
  t->shell = g_strdup (shell);
  g_free (t->folder);
  t->folder = g_strdup (folder);
  g_clear_pointer (&t->left, g_free);
  vte.reset (t->view, TRUE, TRUE);
  context = notepad_app_launch_context ();
  env = g_app_launch_context_get_environment (context);
  vte.spawn_async (t->view, 0, folder, argv, env, G_SPAWN_DEFAULT, NULL,
                   NULL, NULL, -1, NULL, on_spawned, t);
  g_strfreev (env);
  g_object_unref (context);
}

gboolean
terminal_is_busy (Terminal *t)
{
  gpointer pty = t->pid != 0 ? vte.get_pty (t->view) : NULL;
  pid_t    front = pty != NULL ? tcgetpgrp (vte.pty_get_fd (pty)) : -1;

  /* The shell leads its own group, in front when it is at the prompt. */
  return front > 0 && front != t->pid;
}

/* Where the shell is now; NULL if the system does not say. */
static gchar *
shell_folder (Terminal *t)
{
  gchar *link = g_strdup_printf ("/proc/%d/cwd", (gint) t->pid);
  gchar *folder = t->pid != 0 ? g_file_read_link (link, NULL) : NULL;

  g_free (link);
  return folder;
}

/* The two may differ by a symbolic link. */
static gboolean
same_folder (const gchar *now, const gchar *folder)
{
  gchar   *real = realpath (folder, NULL);
  gboolean same = g_strcmp0 (now, real != NULL ? real : folder) == 0;

  free (real);
  return same;
}

gchar *
terminal_line_for (Terminal *t, const gchar *command, const gchar *folder)
{
  gchar   *now, *quoted, *line;
  gboolean there;

  if (folder == NULL || t->pid == 0)    /* a new shell starts in it */
    return g_strdup (command);
  now = shell_folder (t);
  there = now != NULL && same_folder (now, folder);
  /* Already brought to it, unless that "cd" was never run: then the shell
   * is still where it was. */
  if (!there && g_strcmp0 (t->folder, folder) == 0)
    there = t->left == NULL || g_strcmp0 (t->left, now) != 0;
  g_free (now);
  if (there)
    return g_strdup (command);
  quoted = g_shell_quote (folder);
  line = g_strdup_printf ("cd %s && %s", quoted, command);
  g_free (quoted);
  return line;
}

void
terminal_type (Terminal *t, const gchar *command, const gchar *folder)
{
  if (folder != NULL && t->pid != 0 && g_strcmp0 (t->folder, folder) != 0)
    {
      g_free (t->folder);
      t->folder = g_strdup (folder);
      g_free (t->left);
      t->left = shell_folder (t);
    }
  if (t->ready)
    {
      type_now (t, command);
      return;
    }
  g_free (t->waiting);
  t->waiting = g_strdup (command);
}

/* ---- the widget ---------------------------------------------------------- */

static void
on_destroy (GtkWidget *view, gpointer user_data)
{
  Terminal *t = user_data;

  t->gone = TRUE;
  g_signal_handlers_disconnect_by_data (view, t);
  forget_shell (t);
}

static void
terminal_free (gpointer data)
{
  Terminal *t = data;

  g_free (t->shell);
  g_free (t->folder);
  g_free (t->left);
  g_free (t);
}

Terminal *
terminal_new (TerminalEnded ended, gpointer user_data)
{
  static const GdkRGBA text = { 0.87, 0.87, 0.87, 1 };
  static const GdkRGBA page = { 0x1c / 255.0, 0x1c / 255.0, 0x1f / 255.0, 1 };
  /* VTE's own blue is too dark to read on, or under, a prompt. */
  static const gchar *const colours[16] = {
    "#171421", "#d0393f", "#2fa66f", "#b5874f", "#4a86cf", "#b05cc6",
    "#2aa1b3", "#d0cfcc", "#6e6c74", "#f66151", "#33da7a", "#e9ad0c",
    "#6ba5ec", "#c98ad8", "#33c7de", "#ffffff"
  };
  GdkRGBA   palette[16];
  GtkWidget *well, *side, *close;
  gsize     i;
  Terminal *t;

  if (!terminal_available ())
    return NULL;
  t = g_new0 (Terminal, 1);
  t->ended = ended;
  t->user_data = user_data;
  t->view = vte.new_ ();
  gtk_widget_set_name (t->view, "terminal");
  /* Dark whatever the page: the colours of prompts and programs are made
   * for that. */
  for (i = 0; i < G_N_ELEMENTS (palette); i++)
    gdk_rgba_parse (&palette[i], colours[i]);
  vte.set_colors (t->view, &text, &page, palette, G_N_ELEMENTS (palette));
  vte.set_scrollback_lines (t->view, SCROLLBACK);
  /* Set into the window: a dark well with room around it, which holds the
   * button and the scrollbar too. Its look is in load_chrome_style(); the
   * ground there is `page`. */
  t->box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  well = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 4);
  gtk_widget_set_name (well, "terminal-well");
  gtk_box_pack_start (GTK_BOX (t->box), well, TRUE, TRUE, 0);
  gtk_box_pack_start (GTK_BOX (well), t->view, TRUE, TRUE, 0);
  /* The close button over the scrollbar: no line of text is lost to it. It
   * does what F4 does, and the shell goes on. */
  side = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  close = gtk_button_new_from_icon_name ("window-close-symbolic",
                                         GTK_ICON_SIZE_MENU);
  gtk_widget_set_name (close, "terminal-close");
  gtk_button_set_relief (GTK_BUTTON (close), GTK_RELIEF_NONE);
  gtk_widget_set_focus_on_click (close, FALSE);
  gtk_widget_set_tooltip_text (close, "Hide the terminal: its shell goes on");
  gtk_actionable_set_action_name (GTK_ACTIONABLE (close), "win.terminal");
  gtk_box_pack_start (GTK_BOX (side), close, FALSE, FALSE, 0);
  gtk_box_pack_start (
      GTK_BOX (side),
      gtk_scrollbar_new (GTK_ORIENTATION_VERTICAL,
                         gtk_scrollable_get_vadjustment (
                             GTK_SCROLLABLE (t->view))),
      TRUE, TRUE, 0);
  gtk_box_pack_start (GTK_BOX (well), side, FALSE, FALSE, 0);
  gtk_widget_show_all (t->box);
  /* The memory goes with the view, after VTE's own callbacks. */
  g_object_set_data_full (G_OBJECT (t->view), "notepad-terminal", t,
                          terminal_free);
  g_signal_connect (t->view, "contents-changed",
                    G_CALLBACK (on_contents_changed), t);
  g_signal_connect (t->view, "child-exited", G_CALLBACK (on_child_exited), t);
  g_signal_connect (t->view, "destroy", G_CALLBACK (on_destroy), t);
  return t;
}

GtkWidget *
terminal_get_widget (Terminal *t)
{
  return t->box;
}

void
terminal_set_font (Terminal *t, const gchar *family, gint points)
{
  PangoFontDescription *font = pango_font_description_new ();

  pango_font_description_set_family (font, *family != '\0' ? family
                                                           : "monospace");
  pango_font_description_set_size (font, points * PANGO_SCALE);
  vte.set_font (t->view, font);
  pango_font_description_free (font);
}

void
terminal_grab_focus (Terminal *t)
{
  gtk_widget_grab_focus (t->view);
}

gboolean
terminal_has_focus (Terminal *t)
{
  return gtk_widget_is_focus (t->view);
}

void
terminal_copy (Terminal *t)
{
  if (vte.get_has_selection (t->view))
    vte.copy_clipboard_format (t->view, 1);     /* VTE_FORMAT_TEXT */
}

void
terminal_paste (Terminal *t)
{
  vte.paste_clipboard (t->view);
}

#endif
