/* main.c - manzolo-notepad, a minimal and lightweight text editor.
 *
 * One process serves every window: starting the program again while it runs
 * only asks the first one for a new window, which is what keeps it light.
 */
#include "app.h"

int
main (int argc, char **argv)
{
  GtkApplication *app = notepad_app_new (0);
  int             status = g_application_run (G_APPLICATION (app), argc, argv);

  g_object_unref (app);
  return status;
}
