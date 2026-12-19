/* gui-snapshot.c - the real window, driven through its actions, with a
 * picture saved at every step. Run it with tests/gui-snapshot.sh, which
 * gives it a display nobody sees.
 *
 * It is a smoke test of what the unit tests cannot reach: the menu bar, the
 * line numbers, the highlight, the dark theme, the search bar.
 */
#include <glib/gstdio.h>
#include <gtk/gtk.h>

#include "app.h"

static const gchar SAMPLE[] =
    "Manzolo Notepad\n"
    "===============\n"
    "\n"
    "Un editor di testo minimale e leggero.\n"
    "\n"
    "  - apre e salva file di testo\n"
    "  - annulla e ripete\n"
    "  - trova il testo\n"
    "\n"
    "Una riga lunga, per vedere l'a capo automatico quando è acceso: "
    "il testo continua, continua, continua ancora e poi ancora un po', "
    "finché non supera il bordo destro della finestra.\n"
    "\n"
    "Ultima riga, il testo che cerchiamo è qui: leggero.\n";

static GtkApplication *app;
static const gchar    *out_dir;
static gchar          *sample_path;
static gint            failures;
static guint           step;

#define CHECK(cond) \
  G_STMT_START { \
    if (!(cond)) \
      { \
        g_printerr ("FAILED (step %u): %s\n", step, #cond); \
        failures++; \
      } \
  } G_STMT_END

static GtkWidget *
find_descendant (GtkWidget *widget, GType type)
{
  GtkWidget *found = NULL;
  GList     *children, *l;

  if (G_TYPE_CHECK_INSTANCE_TYPE (widget, type))
    return widget;
  if (!GTK_IS_CONTAINER (widget))
    return NULL;

  children = gtk_container_get_children (GTK_CONTAINER (widget));
  for (l = children; l != NULL && found == NULL; l = l->next)
    found = find_descendant (l->data, type);
  g_list_free (children);
  return found;
}

static GtkWidget *
window (void)
{
  return GTK_WIDGET (gtk_application_get_active_window (app));
}

static GtkTextBuffer *
buffer (void)
{
  return gtk_text_view_get_buffer (
      GTK_TEXT_VIEW (find_descendant (window (), GTK_TYPE_TEXT_VIEW)));
}

static const gchar *pending_snapshot;

/* The picture is taken at the beginning of the next step, when the window
 * has had the time to lay itself out and draw. */
static void
snapshot (const gchar *name)
{
  pending_snapshot = name;
}

static void
take_snapshot (const gchar *name)
{
  GtkWidget       *win = window ();
  gint             width = gtk_widget_get_allocated_width (win);
  gint             height = gtk_widget_get_allocated_height (win);
  cairo_surface_t *surface =
      cairo_image_surface_create (CAIRO_FORMAT_RGB24, width, height);
  cairo_t         *cr = cairo_create (surface);
  gchar           *path = g_build_filename (out_dir, name, NULL);

  gtk_widget_draw (win, cr);
  CHECK (cairo_surface_write_to_png (surface, path) == CAIRO_STATUS_SUCCESS);
  g_print ("%s  (%s)\n", path, gtk_window_get_title (GTK_WINDOW (win)));

  g_free (path);
  cairo_destroy (cr);
  cairo_surface_destroy (surface);
}

static void
win_action (const gchar *name)
{
  g_action_group_activate_action (G_ACTION_GROUP (window ()), name, NULL);
}

static void
app_toggle (const gchar *name, gboolean value)
{
  g_action_group_change_action_state (G_ACTION_GROUP (app), name,
                                      g_variant_new_boolean (value));
}

static gboolean
win_action_enabled (const gchar *name)
{
  return g_action_group_get_action_enabled (G_ACTION_GROUP (window ()), name);
}

static void
type_text (const gchar *text)
{
  gtk_text_buffer_begin_user_action (buffer ());
  gtk_text_buffer_insert_at_cursor (buffer (), text, -1);
  gtk_text_buffer_end_user_action (buffer ());
}

static gboolean
title_starts_with (const gchar *prefix)
{
  return g_str_has_prefix (gtk_window_get_title (GTK_WINDOW (window ())),
                           prefix);
}

/* One step every half second, so that the window has drawn the one before. */
static gboolean
next_step (gpointer user_data)
{
  GtkTextIter start, end;
  GtkWidget  *entry;

  if (pending_snapshot != NULL)
    {
      take_snapshot (pending_snapshot);
      pending_snapshot = NULL;
    }

  switch (++step)
    {
    case 1:     /* a file just opened */
      CHECK (!gtk_text_buffer_get_modified (buffer ()));
      CHECK (title_starts_with ("sample.txt"));
      CHECK (!win_action_enabled ("undo"));
      snapshot ("1-opened.png");
      break;

    case 2:     /* typing marks the document and enables undo */
      gtk_text_buffer_get_end_iter (buffer (), &end);
      gtk_text_buffer_place_cursor (buffer (), &end);
      type_text ("aggiunta");
      CHECK (gtk_text_buffer_get_modified (buffer ()));
      CHECK (title_starts_with ("*sample.txt"));
      CHECK (win_action_enabled ("undo"));
      snapshot ("2-typed.png");
      break;

    case 3:     /* undo brings back the saved text: no longer modified */
      win_action ("undo");
      CHECK (!gtk_text_buffer_get_modified (buffer ()));
      CHECK (title_starts_with ("sample.txt"));
      CHECK (win_action_enabled ("redo"));
      gtk_text_buffer_get_bounds (buffer (), &start, &end);
      {
        gchar *text = gtk_text_buffer_get_text (buffer (), &start, &end, TRUE);

        CHECK (g_str_equal (text, SAMPLE));
        g_free (text);
      }
      break;

    case 4:     /* search: the bar opens, the match is selected */
      gtk_text_buffer_get_start_iter (buffer (), &start);
      gtk_text_buffer_place_cursor (buffer (), &start);
      win_action ("find");
      entry = find_descendant (window (), GTK_TYPE_SEARCH_ENTRY);
      CHECK (entry != NULL);
      gtk_entry_set_text (GTK_ENTRY (entry), "LEGGERO");
      break;

    case 5:
      CHECK (gtk_text_buffer_get_selection_bounds (buffer (), &start, &end));
      CHECK (gtk_text_iter_get_line (&start) == 3);
      win_action ("find-next");
      gtk_text_buffer_get_selection_bounds (buffer (), &start, &end);
      CHECK (gtk_text_iter_get_line (&start) == 11);
      /* Moving the highlight around must not count as an edit. */
      CHECK (!gtk_text_buffer_get_modified (buffer ()));
      snapshot ("3-search.png");
      break;

    case 6:     /* the "Visualizza" toggles */
      app_toggle ("dark-theme", TRUE);
      app_toggle ("wrap", TRUE);
      snapshot ("4-dark-wrap.png");
      break;

    case 7:
      app_toggle ("line-numbers", FALSE);
      app_toggle ("highlight-line", FALSE);
      g_action_group_activate_action (G_ACTION_GROUP (app), "zoom-in", NULL);
      g_action_group_activate_action (G_ACTION_GROUP (app), "zoom-in", NULL);
      snapshot ("5-plain-zoomed.png");
      break;

    case 8:
      CHECK (!gtk_text_buffer_get_modified (buffer ()));
      break;

    default:
      /* Nothing is modified, so quitting does not stop to ask. */
      g_action_group_activate_action (G_ACTION_GROUP (app), "quit", NULL);
      return G_SOURCE_REMOVE;
    }
  return G_SOURCE_CONTINUE;
}

static void
on_startup_done (GApplication *application, gpointer user_data)
{
  g_timeout_add (500, next_step, NULL);
}

int
main (int argc, char **argv)
{
  gchar *dir;
  gchar *app_argv[3];

  if (argc != 2)
    {
      g_printerr ("usage: %s OUTPUT_DIR\n", argv[0]);
      return 2;
    }
  out_dir = argv[1];

  dir = g_dir_make_tmp ("manzolo-notepad-XXXXXX", NULL);
  sample_path = g_build_filename (dir, "sample.txt", NULL);
  g_file_set_contents (sample_path, SAMPLE, -1, NULL);

  app = notepad_app_new (G_APPLICATION_NON_UNIQUE);
  g_signal_connect_after (app, "startup", G_CALLBACK (on_startup_done), NULL);
  /* The sample goes in as a file named on the command line would. */
  app_argv[0] = argv[0];
  app_argv[1] = sample_path;
  app_argv[2] = NULL;
  g_application_run (G_APPLICATION (app), 2, app_argv);
  g_object_unref (app);

  g_remove (sample_path);
  g_rmdir (dir);
  g_free (sample_path);
  g_free (dir);

  if (failures > 0)
    g_printerr ("%d check(s) failed\n", failures);
  return failures > 0 ? 1 : 0;
}
