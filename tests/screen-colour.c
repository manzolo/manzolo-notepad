/* screen-colour.c - prints the colours, one #rrggbb per line, of a column
 * of the screen: x, from y1 to y2, every 4 pixels. For redraw.sh. */
#include <gtk/gtk.h>
#include <stdlib.h>

int
main (int argc, char **argv)
{
  GdkPixbuf *shot;
  gint       x, y1, y2, y;

  gtk_init (&argc, &argv);
  if (argc != 4)
    return 2;
  x = atoi (argv[1]);
  y1 = atoi (argv[2]);
  y2 = atoi (argv[3]);
  shot = gdk_pixbuf_get_from_window (gdk_get_default_root_window (), x, y1, 1,
                                     y2 - y1);
  if (shot == NULL)
    return 1;
  for (y = 0; y < y2 - y1; y += 4)
    {
      const guint8 *p = gdk_pixbuf_read_pixels (shot) +
                        y * gdk_pixbuf_get_rowstride (shot);

      g_print ("#%02x%02x%02x\n", p[0], p[1], p[2]);
    }
  g_object_unref (shot);
  return 0;
}
