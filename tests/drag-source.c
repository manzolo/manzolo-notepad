/* drag-source.c - for tests/drag-drop.sh: a window at the top left whose
 * whole surface can be dragged, carrying the file named by $1 as a URI,
 * the way a file manager offers it. */
#include <gtk/gtk.h>

static gchar *uri;

static void
on_get (GtkWidget *widget, GdkDragContext *context, GtkSelectionData *data,
        guint info, guint time, gpointer user_data)
{
  gchar *uris[] = { uri, NULL };

  gtk_selection_data_set_uris (data, uris);
}

int
main (int argc, char **argv)
{
  GtkWidget *window, *box;

  gtk_init (&argc, &argv);
  if (argc != 2)
    return 2;
  uri = g_filename_to_uri (argv[1], NULL, NULL);
  window = gtk_window_new (GTK_WINDOW_TOPLEVEL);
  box = gtk_event_box_new ();
  gtk_container_add (GTK_CONTAINER (box), gtk_label_new ("drag me"));
  gtk_container_add (GTK_CONTAINER (window), box);
  gtk_window_set_title (GTK_WINDOW (window), "drag-source");
  gtk_window_set_default_size (GTK_WINDOW (window), 200, 200);
  gtk_window_move (GTK_WINDOW (window), 0, 0);
  gtk_drag_source_set (box, GDK_BUTTON1_MASK, NULL, 0, GDK_ACTION_COPY);
  gtk_drag_source_add_uri_targets (box);
  g_signal_connect (box, "drag-data-get", G_CALLBACK (on_get), NULL);
  g_signal_connect (window, "destroy", G_CALLBACK (gtk_main_quit), NULL);
  gtk_widget_show_all (window);
  gtk_main ();
  return 0;
}
