/* gui-snapshot.c - the real window, driven through its actions, with a
 * picture saved at the steps worth looking at. Run it with
 * tests/gui-snapshot.sh, which gives it a display nobody sees.
 *
 * It is a smoke test of what the unit tests cannot reach: the menu bar, the
 * line numbers, the search bar, the tabs, the marks at the end of the
 * lines, the hexadecimal view, and what happens when another program
 * changes a file that is open. The dialogs are answered by timers, with a
 * click on one of their buttons, as a person would.
 */
#include <glib/gstdio.h>
#include <gtk/gtk.h>
#include <math.h>
#include <string.h>
#include <utime.h>

#include "app.h"
#include "changes.h"
#include "compare.h"
#include "search.h"
#include "document.h"
#include "positions.h"
#include "editor.h"
#include "fileio.h"
#include "session.h"
#include "settings.h"
#include "shortcuts.h"
#include "window.h"
#include "syntax.h"
#include "terminal.h"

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

static const gchar WINDOWS[] = "prima riga\r\nseconda riga\r\nterza\r\n";
static const gchar WINDOWS_AS_UNIX[] = "prima riga\nseconda riga\nterza\n";
static const gchar CHANGED[] = "Riscritto da un altro programma.\n";
static const gchar OTHER[] = "Un altro programma, di nuovo.\n";
static const gchar BINARY[] = "\x7f" "ELF\x00\x01\x02 non è testo";

static GtkApplication *app;
static const gchar    *out_dir;
static gchar          *sample_path, *windows_path, *binary_path, *new_path;
static gchar          *medium_path, *large_path, *wide_path;
static gchar          *utf16_path, *long_path, *grow_path;
static gchar          *json_path, *c_path;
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

/* ---- finding things in the window --------------------------------------- */

typedef gboolean (*WidgetTest) (GtkWidget *widget, gconstpointer data);

typedef struct {
  WidgetTest    test;
  gconstpointer data;
  GtkWidget    *found;
} Search;

static void
search_widget (GtkWidget *widget, gpointer user_data)
{
  Search *search = user_data;

  if (search->found != NULL)
    return;
  if (search->test (widget, search->data))
    search->found = widget;
  else if (GTK_IS_CONTAINER (widget))
    /* forall, not foreach: the buttons of a dialog are internal children. */
    gtk_container_forall (GTK_CONTAINER (widget), search_widget, search);
}

static GtkWidget *
find_widget (GtkWidget *root, WidgetTest test, gconstpointer data)
{
  Search search = { test, data, NULL };

  search_widget (root, &search);
  return search.found;
}

static gboolean
is_named (GtkWidget *widget, gconstpointer name)
{
  return g_str_equal (gtk_widget_get_name (widget), name);
}

static gboolean
is_of_type (GtkWidget *widget, gconstpointer type)
{
  return G_TYPE_CHECK_INSTANCE_TYPE (widget, GPOINTER_TO_SIZE (type));
}

static gboolean
is_button_labelled (GtkWidget *widget, gconstpointer label)
{
  return GTK_IS_BUTTON (widget) &&
         g_strcmp0 (gtk_button_get_label (GTK_BUTTON (widget)), label) == 0;
}

static gboolean
is_label_saying (GtkWidget *widget, gconstpointer text)
{
  return GTK_IS_LABEL (widget) && gtk_widget_get_mapped (widget) &&
         g_strcmp0 (gtk_label_get_text (GTK_LABEL (widget)), text) == 0;
}

static gboolean
is_entry_with_placeholder (GtkWidget *widget, gconstpointer text)
{
  return GTK_IS_ENTRY (widget) &&
         g_strcmp0 (gtk_entry_get_placeholder_text (GTK_ENTRY (widget)),
                    text) == 0;
}

static GtkWidget *
find_descendant (GtkWidget *root, GType type)
{
  return find_widget (root, is_of_type, GSIZE_TO_POINTER (type));
}

static GtkWidget *
window (void)
{
  return GTK_WIDGET (gtk_application_get_active_window (app));
}

static GtkNotebook *
notebook (void)
{
  return GTK_NOTEBOOK (find_descendant (window (), GTK_TYPE_NOTEBOOK));
}

/* The tab in front. */
static GtkWidget *
page (void)
{
  return gtk_notebook_get_nth_page (
      notebook (), gtk_notebook_get_current_page (notebook ()));
}

/* What the tab in front shows of unsaved changes: its name stands out,
 * and its × is a dot (`dot`), or neither. */
static gboolean
tab_shows_modified (gboolean modified, const gchar *child)
{
  GtkWidget *tab = gtk_notebook_get_tab_label (notebook (), page ());
  GtkWidget *name = find_descendant (tab, GTK_TYPE_LABEL);
  GtkWidget *close = find_descendant (tab, GTK_TYPE_STACK);

  return name != NULL && close != NULL &&
         gtk_style_context_has_class (gtk_widget_get_style_context (name),
                                      "notepad-modified") == modified &&
         g_strcmp0 (gtk_stack_get_visible_child_name (GTK_STACK (close)),
                    child) == 0;
}

/* The pointer onto the × of the tab in front, or off it. */
static void
cross_tab_close (gboolean enter)
{
  GtkWidget *tab = gtk_notebook_get_tab_label (notebook (), page ());
  GtkWidget *button = find_descendant (tab, GTK_TYPE_BUTTON);
  GdkEvent  *event = gdk_event_new (enter ? GDK_ENTER_NOTIFY
                                          : GDK_LEAVE_NOTIFY);
  gboolean   handled = FALSE;

  event->crossing.window = g_object_ref (gtk_widget_get_window (window ()));
  event->crossing.send_event = TRUE;
  event->crossing.mode = GDK_CROSSING_NORMAL;
  event->crossing.detail = GDK_NOTIFY_ANCESTOR;
  /* Straight to the button: with one tab the row of tabs is hidden and
   * the button not on screen. */
  g_signal_emit_by_name (button, enter ? "enter-notify-event"
                                       : "leave-notify-event",
                         event, &handled);
  gdk_event_free (event);
}

/* The text of the tab in front: its editor comes before its hexadecimal
 * view. */
static GtkTextBuffer *
buffer (void)
{
  return gtk_text_view_get_buffer (
      GTK_TEXT_VIEW (find_descendant (page (), GTK_TYPE_TEXT_VIEW)));
}

static gchar *
buffer_text (GtkTextBuffer *text_buffer)
{
  GtkTextIter start, end;

  gtk_text_buffer_get_bounds (text_buffer, &start, &end);
  return gtk_text_buffer_get_text (text_buffer, &start, &end, TRUE);
}

static gboolean
text_is (const gchar *expected)
{
  gchar   *text = buffer_text (buffer ());
  gboolean same = g_str_equal (text, expected);

  g_free (text);
  return same;
}

/* What the tab in front is showing, text or hexadecimal. */
static gchar *
shown_text (void)
{
  GtkWidget *stack = find_descendant (page (), GTK_TYPE_STACK);
  GtkWidget *view = find_descendant (
      gtk_stack_get_visible_child (GTK_STACK (stack)), GTK_TYPE_TEXT_VIEW);

  return buffer_text (gtk_text_view_get_buffer (GTK_TEXT_VIEW (view)));
}

static gboolean
shown_text_starts_with (const gchar *prefix)
{
  gchar   *text = shown_text ();
  gboolean yes = g_str_has_prefix (text, prefix);

  g_free (text);
  return yes;
}

static GtkTextBuffer *
shown_buffer (void)
{
  GtkWidget *stack = find_descendant (page (), GTK_TYPE_STACK);
  GtkWidget *view = find_descendant (
      gtk_stack_get_visible_child (GTK_STACK (stack)), GTK_TYPE_TEXT_VIEW);

  return gtk_text_view_get_buffer (GTK_TEXT_VIEW (view));
}

static GtkWidget *
shown_view (void)
{
  GtkWidget *stack = find_descendant (page (), GTK_TYPE_STACK);

  return find_descendant (gtk_stack_get_visible_child (GTK_STACK (stack)),
                          GTK_TYPE_TEXT_VIEW);
}

/* The first byte of a file, or -1. */
static gint
first_byte_of (const gchar *path)
{
  gchar *contents = NULL;
  gsize  length = 0;
  gint   byte = -1;

  if (g_file_get_contents (path, &contents, &length, NULL) && length > 0)
    byte = (guchar) contents[0];
  g_free (contents);
  return byte;
}

/* Selects, in what the tab shows, from (line, column) to (line, column). */
static void
select_in_shown (gint line, gint column, gint end_line, gint end_column)
{
  GtkTextBuffer *b = shown_buffer ();
  GtkTextIter    start, end;

  gtk_text_buffer_get_iter_at_line_offset (b, &start, line, column);
  gtk_text_buffer_get_iter_at_line_offset (b, &end, end_line, end_column);
  gtk_text_buffer_select_range (b, &start, &end);
}

/* Is the character at (line, column) marked as the other side of the
 * selection? */
static gboolean
shown_has_twin (gint line, gint column)
{
  GtkTextBuffer *b = shown_buffer ();
  GtkTextTag    *twin = gtk_text_tag_table_lookup (
      gtk_text_buffer_get_tag_table (b), "twin");
  GtkTextIter    iter;

  gtk_text_buffer_get_iter_at_line_offset (b, &iter, line, column);
  return twin != NULL && gtk_text_iter_has_tag (&iter, twin);
}

/* Draws `widget` as a frame would. GTK may not have sized its window yet
 * (a slow machine: "alloc_needed" in gtk_widget_draw); it is sized first. */
static void
draw_settled (GtkWidget *widget, cairo_t *cr)
{
  GtkWidget *top = gtk_widget_get_toplevel (widget);

  if (GTK_IS_CONTAINER (top))
    gtk_container_check_resize (GTK_CONTAINER (top));
  gtk_widget_draw (widget, cr);
}

/* The window, sized: its size is read before it is drawn. */
static GtkWidget *
settled_window (void)
{
  GtkWidget *win = window ();

  gtk_container_check_resize (GTK_CONTAINER (win));
  return win;
}

/* The colour, as 0xRRGGBB, of the pixel (x, y) of `widget` as drawn; a
 * negative x or y counts from the right or the bottom. */
static guint32
pixel_of (GtkWidget *widget, gint x, gint y)
{
  gint             width = gtk_widget_get_allocated_width (widget);
  gint             height = gtk_widget_get_allocated_height (widget);
  cairo_surface_t *surface =
      cairo_image_surface_create (CAIRO_FORMAT_RGB24, width, height);
  cairo_t         *cr = cairo_create (surface);
  guint32          pixel;

  draw_settled (widget, cr);
  cairo_surface_flush (surface);
  if (x < 0)
    x += width;
  if (y < 0)
    y += height;
  pixel = *(guint32 *) (cairo_image_surface_get_data (surface) +
                        y * cairo_image_surface_get_stride (surface) +
                        x * 4) & 0xffffff;
  cairo_destroy (cr);
  cairo_surface_destroy (surface);
  return pixel;
}

/* An empty spot of the page, near its bottom right corner. */
static gboolean
page_has_its_colour (void)
{
  return pixel_of (find_descendant (page (), GTK_TYPE_TEXT_VIEW), -10, -10) ==
         editor_palette ()->page;
}

/* The contrast of two colours as WCAG measures it, 1 to 21. */
static gdouble
luminance (guint32 color)
{
  gdouble channel[3];
  gint    i;

  for (i = 0; i < 3; i++)
    {
      gdouble c = ((color >> (16 - 8 * i)) & 0xff) / 255.0;

      channel[i] = c <= 0.03928 ? c / 12.92 : pow ((c + 0.055) / 1.055, 2.4);
    }
  return 0.2126 * channel[0] + 0.7152 * channel[1] + 0.0722 * channel[2];
}

static gdouble
contrast (guint32 a, guint32 b)
{
  gdouble la = luminance (a), lb = luminance (b);

  return (MAX (la, lb) + 0.05) / (MIN (la, lb) + 0.05);
}

/* The menu bar, which follows the theme. Taken from the whole window: the
 * bar alone has no background of its own. */
static gboolean
window_is_white_at_top (void)
{
  GtkWidget *bar = find_descendant (window (), GTK_TYPE_MENU_BAR);
  gint       x, y;

  gtk_widget_translate_coordinates (bar, window (),
                                    gtk_widget_get_allocated_width (bar) - 10,
                                    5, &x, &y);
  return (pixel_of (window (), x, y) & 0xff) > 0x80;
}

/* Is `accel` one of the shortcuts of `action`? Both written as GTK
 * writes them back. */
static gboolean
has_accel (const gchar *action, const gchar *accel)
{
  gchar  **accels = gtk_application_get_accels_for_action (app, action);
  gboolean found = FALSE;
  guint    key, wanted_key;
  GdkModifierType mods, wanted_mods;
  gchar  **a;

  gtk_accelerator_parse (accel, &wanted_key, &wanted_mods);
  for (a = accels; *a != NULL && !found; a++)
    {
      gtk_accelerator_parse (*a, &key, &mods);
      found = key == wanted_key && mods == wanted_mods;
    }
  g_strfreev (accels);
  return found;
}

/* The bar that says the file changed on disk. */
static GtkWidget *
info_bar (void)
{
  return find_descendant (page (), GTK_TYPE_INFO_BAR);
}

static gboolean
is_label_ending (GtkWidget *widget, gconstpointer text)
{
  return GTK_IS_LABEL (widget) &&
         g_str_has_suffix (gtk_label_get_text (GTK_LABEL (widget)), text);
}

/* Does a label of the window end with `text` (the status bar, mostly)? */
static gboolean
window_says_at_end (const gchar *text)
{
  return find_widget (window (), is_label_ending, text) != NULL;
}

static gboolean
has_tooltip (GtkWidget *widget, gconstpointer text)
{
  gchar   *tip = gtk_widget_get_tooltip_text (widget);
  gboolean same = g_strcmp0 (tip, text) == 0;

  g_free (tip);
  return same;
}

/* Is the widget with this name seen? */
static gboolean
shown_named (const gchar *name)
{
  GtkWidget *widget = find_widget (window (), is_named, name);

  return widget != NULL && gtk_widget_get_mapped (widget);
}

/* Is `text` written somewhere in the window (the status bar, mostly)? */
static gboolean
window_says (const gchar *text)
{
  return find_widget (window (), is_label_saying, text) != NULL;
}

static gboolean
title_starts_with (const gchar *prefix)
{
  return g_str_has_prefix (gtk_window_get_title (GTK_WINDOW (window ())),
                           prefix);
}

static gboolean
file_contains (const gchar *path, const gchar *expected)
{
  gchar   *contents = NULL;
  gboolean same = g_file_get_contents (path, &contents, NULL, NULL) &&
                  g_str_equal (contents, expected);

  g_free (contents);
  return same;
}

/* ---- pictures ----------------------------------------------------------- */

static const gchar *pending_snapshot;

/* The picture is taken at the beginning of the next step, when the window
 * has had the time to lay itself out and draw. */
/* The text of the shown document, kept until the next call. */
static const gchar *
buffer_text_static (void)
{
  static gchar *text;

  g_free (text);
  text = buffer_text (buffer ());
  return text;
}

/* Events as the window system would send them to the text view: at the
 * place of a line and a column of the text. */
static void
point_of (GtkWidget *view, gint line, gint col, gdouble *x, gdouble *y)
{
  GtkTextIter  iter;
  GdkRectangle where;
  gint         wx, wy;

  gtk_text_buffer_get_iter_at_line_offset (
      gtk_text_view_get_buffer (GTK_TEXT_VIEW (view)), &iter, line, col);
  gtk_text_view_get_iter_location (GTK_TEXT_VIEW (view), &iter, &where);
  gtk_text_view_buffer_to_window_coords (GTK_TEXT_VIEW (view),
                                         GTK_TEXT_WINDOW_TEXT, where.x,
                                         where.y + where.height / 2, &wx, &wy);
  *x = wx;
  *y = wy;
}

static GdkEvent *
new_event (GdkEventType type, GtkWidget *view)
{
  GdkEvent *event = gdk_event_new (type);
  GdkSeat  *seat = gdk_display_get_default_seat (gtk_widget_get_display (view));

  event->any.window = g_object_ref (
      GTK_IS_TEXT_VIEW (view)
          ? gtk_text_view_get_window (GTK_TEXT_VIEW (view),
                                      GTK_TEXT_WINDOW_TEXT)
          : gtk_widget_get_window (view));
  event->any.send_event = TRUE;
  gdk_event_set_device (event, type == GDK_KEY_PRESS
                                   ? gdk_seat_get_keyboard (seat)
                                   : gdk_seat_get_pointer (seat));
  return event;
}

static void
send_scroll (GtkWidget *view, GdkScrollDirection direction, gdouble delta_y,
             GdkModifierType state)
{
  GdkEvent *event = gdk_event_new (GDK_SCROLL);
  GdkSeat  *seat = gdk_display_get_default_seat (gdk_display_get_default ());

  event->any.window = g_object_ref (gtk_text_view_get_window (
      GTK_TEXT_VIEW (view), GTK_TEXT_WINDOW_TEXT));
  event->any.send_event = TRUE;
  gdk_event_set_device (event, gdk_seat_get_pointer (seat));
  event->scroll.direction = direction;
  event->scroll.delta_y = delta_y;
  event->scroll.state = state;
  gtk_widget_event (view, event);
  gdk_event_free (event);
}

static void
collect_color_buttons (GtkWidget *widget, GList **out)
{
  if (GTK_IS_COLOR_BUTTON (widget))
    *out = g_list_append (*out, widget);
  if (GTK_IS_CONTAINER (widget))
    {
      GList *children = gtk_container_get_children (GTK_CONTAINER (widget));
      GList *l;

      for (l = children; l != NULL; l = l->next)
        collect_color_buttons (l->data, out);
      g_list_free (children);
    }
}

static guint32
rgba_hex (const GdkRGBA *rgba)
{
  return (guint32) (rgba->red * 255 + 0.5) << 16 |
         (guint32) (rgba->green * 255 + 0.5) << 8 |
         (guint32) (rgba->blue * 255 + 0.5);
}

static gboolean
default_is_ours (const gchar *type)
{
  GAppInfo *info = g_app_info_get_default_for_type (type, FALSE);
  gboolean  ours = info != NULL &&
                  g_strcmp0 (g_app_info_get_id (info),
                             "it.manzolo.Notepad.desktop") == 0;

  if (info != NULL)
    g_object_unref (info);
  return ours;
}

/* The message dialog whose first line starts so, if one is open. */
static GtkWidget *
message_saying (const gchar *start)
{
  GList     *tops = gtk_window_list_toplevels (), *l;
  GtkWidget *found = NULL;

  for (l = tops; l != NULL; l = l->next)
    {
      gchar *text = NULL;

      if (!GTK_IS_MESSAGE_DIALOG (l->data) || !gtk_widget_get_visible (l->data))
        continue;
      g_object_get (l->data, "text", &text, NULL);
      if (text != NULL && g_str_has_prefix (text, start))
        found = l->data;
      g_free (text);
    }
  g_list_free (tops);
  return found;
}

static GtkWidget *
find_toplevel (GType type)
{
  GList     *tops = gtk_window_list_toplevels (), *l;
  GtkWidget *found = NULL;

  for (l = tops; l != NULL; l = l->next)
    if (G_TYPE_CHECK_INSTANCE_TYPE (l->data, type) &&
        gtk_widget_get_visible (l->data))
      found = l->data;
  g_list_free (tops);
  return found;
}

/* The family the view draws its text with, after its style is applied. */
static const gchar *
view_font_family (GtkWidget *view)
{
  while (gtk_events_pending ())
    gtk_main_iteration ();
  return pango_font_description_get_family (pango_context_get_font_description (
      gtk_widget_get_pango_context (view)));
}

/* The text of the tab in front; valid until the next call. */
static const gchar *
text (void)
{
  static gchar *last;

  g_free (last);
  last = buffer_text (buffer ());
  return last;
}

static GtkWidget *
large_bar (void)
{
  GtkWidget *scale = find_descendant (page (), GTK_TYPE_SCALE);

  return scale != NULL ? gtk_widget_get_ancestor (scale, GTK_TYPE_INFO_BAR)
                       : NULL;
}

static GtkWidget *
large_scale (void)
{
  return find_descendant (page (), GTK_TYPE_SCALE);
}

static gboolean
large_bar_says (const gchar *words)
{
  GtkWidget *bar = large_bar ();
  GtkWidget *label;

  if (bar == NULL || !gtk_widget_get_visible (bar))
    return FALSE;
  label = find_descendant (bar, GTK_TYPE_LABEL);
  return label != NULL &&
         strstr (gtk_label_get_text (GTK_LABEL (label)), words) != NULL;
}

#define SEEK_WAIT_MS 400

static gboolean
stop_waiting (gpointer loop)
{
  g_main_loop_quit (loop);
  return G_SOURCE_REMOVE;
}

static void
wait_ms (guint ms)
{
  GMainLoop *loop = g_main_loop_new (NULL, FALSE);

  g_timeout_add (ms, stop_waiting, loop);
  g_main_loop_run (loop);
  g_main_loop_unref (loop);
}

static void win_action (const gchar *name);

static Editor *
editor (void)
{
  return document_get_editor (notepad_window_get_current_document (window ()));
}

/* Whether the tab in front holds that file. */
static gboolean
tab_shows (const gchar *path)
{
  GFile *file = document_get_file (
      notepad_window_get_current_document (window ()));
  gchar *its = file != NULL ? g_file_get_path (file) : NULL;
  gboolean same = g_strcmp0 (its, path) == 0;

  g_free (its);
  return same;
}

static gboolean
close_tab_of (const gchar *path)
{
  gint i, n = gtk_notebook_get_n_pages (notebook ());

  for (i = 0; i < n; i++)
    {
      gtk_notebook_set_current_page (notebook (), i);
      if (tab_shows (path))
        {
          win_action ("close-tab");
          return TRUE;
        }
    }
  return FALSE;
}

static gboolean
cursor_in_sight (void)
{
  GtkTextView *view = GTK_TEXT_VIEW (find_descendant (page (),
                                                      GTK_TYPE_TEXT_VIEW));
  GtkTextIter  iter;
  GdkRectangle where, seen;

  gtk_text_buffer_get_iter_at_mark (buffer (), &iter,
                                    gtk_text_buffer_get_insert (buffer ()));
  gtk_text_view_get_iter_location (view, &iter, &where);
  gtk_text_view_get_visible_rect (view, &seen);
  return where.y >= seen.y && where.y + where.height <= seen.y + seen.height &&
         where.x >= seen.x && where.x <= seen.x + seen.width &&
         seen.y > 0 && seen.x == 0;
}

static gboolean tab_menu_seen;

/* The right button on the label of a tab. With `close_menu` the menu it
 * opened is closed again. */
static void
send_tab_button (GtkWidget *label, guint button)
{
  GdkEvent  *event = gdk_event_new (GDK_BUTTON_PRESS);
  GdkSeat   *seat = gdk_display_get_default_seat (gdk_display_get_default ());

  event->any.window = g_object_ref (gtk_widget_get_window (label));
  event->any.send_event = TRUE;
  gdk_event_set_device (event, gdk_seat_get_pointer (seat));
  event->button.button = button;
  gtk_widget_event (label, event);
  gdk_event_free (event);
}

/* The window of the strip of the tabs: the notebook's own, over them. */
static GdkWindow *
strip_window (void)
{
  GdkWindow *strip = NULL;
  GList     *windows, *l;

  windows = gdk_window_get_children (
      gtk_widget_get_window (GTK_WIDGET (notebook ())));
  for (l = windows; l != NULL; l = l->next)
    {
      gpointer owner = NULL;

      gdk_window_get_user_data (l->data, &owner);
      if (owner == (gpointer) notebook ())
        strip = l->data;
    }
  g_list_free (windows);
  return strip;
}

/* A click on the strip as the mouse sends it: pressed and released, and
 * for a double one pressed again, told to be the second, and released.
 * Given to the notebook itself: a menu just closed may still hold the
 * events of the window. */
static void
click_strip (GdkWindow *strip, gint x, gint y, gboolean twice)
{
  static const GdkEventType once[] = { GDK_BUTTON_PRESS, GDK_BUTTON_RELEASE };
  static const GdkEventType two[] = { GDK_BUTTON_PRESS, GDK_BUTTON_RELEASE,
                                      GDK_BUTTON_PRESS, GDK_2BUTTON_PRESS,
                                      GDK_BUTTON_RELEASE };
  const GdkEventType *types = twice ? two : once;
  GdkSeat            *seat = gdk_display_get_default_seat (
      gdk_window_get_display (strip));
  guint               i, n = twice ? G_N_ELEMENTS (two) : G_N_ELEMENTS (once);

  for (i = 0; i < n; i++)
    {
      GdkEvent *event = gdk_event_new (types[i]);

      event->button.window = g_object_ref (strip);
      event->button.send_event = TRUE;
      event->button.time = (guint32) (g_get_monotonic_time () / 1000);
      event->button.x = x;
      event->button.y = y;
      event->button.button = GDK_BUTTON_PRIMARY;
      event->button.state = types[i] == GDK_BUTTON_RELEASE
                                ? GDK_BUTTON1_MASK : 0;
      gdk_event_set_device (event, gdk_seat_get_pointer (seat));
      gtk_widget_event (GTK_WIDGET (notebook ()), event);
      gdk_event_free (event);
    }
  wait_ms (100);
}

static void
send_tab_click (GtkWidget *label, gboolean close_menu)
{
  GtkWidget *popover;

  send_tab_button (label, GDK_BUTTON_SECONDARY);

  popover = find_descendant (window (), GTK_TYPE_POPOVER);
  tab_menu_seen = popover != NULL;
  if (popover != NULL && close_menu)
    gtk_popover_popdown (GTK_POPOVER (popover));
}

static gchar *opened_folder;

static gboolean
record_folder (const gchar *uri, GError **error)
{
  g_free (opened_folder);
  opened_folder = g_strdup (uri);
  return TRUE;
}

static void
send_button (GtkWidget *view, GdkEventType type, gint line, gint col,
             GdkModifierType state)
{
  GdkEvent *event = new_event (type, view);

  point_of (view, line, col, &event->button.x, &event->button.y);
  event->button.button = GDK_BUTTON_PRIMARY;
  event->button.state = state;
  event->button.time = GDK_CURRENT_TIME;
  gtk_widget_event (view, event);
  gdk_event_free (event);
}

static void
send_motion (GtkWidget *view, gint line, gint col, GdkModifierType state)
{
  GdkEvent *event = new_event (GDK_MOTION_NOTIFY, view);

  point_of (view, line, col, &event->motion.x, &event->motion.y);
  event->motion.state = state;
  gtk_widget_event (view, event);
  gdk_event_free (event);
}

/* The point of a line and a column in the coordinates of the whole view
 * (line numbers included), as pixel_of() takes them. The column is
 * measured on `col_line`, which must be long enough. */
static void
widget_point_of (GtkWidget *view, gint line, gint col_line, gint col,
                 gint *x, gint *y)
{
  GtkTextBuffer *b = gtk_text_view_get_buffer (GTK_TEXT_VIEW (view));
  GtkTextIter    iter;
  GdkRectangle   at_col, at_line;

  gtk_text_buffer_get_iter_at_line_offset (b, &iter, col_line, col);
  gtk_text_view_get_iter_location (GTK_TEXT_VIEW (view), &iter, &at_col);
  gtk_text_buffer_get_iter_at_line (b, &iter, line);
  gtk_text_view_get_iter_location (GTK_TEXT_VIEW (view), &iter, &at_line);
  gtk_text_view_buffer_to_window_coords (GTK_TEXT_VIEW (view),
                                         GTK_TEXT_WINDOW_WIDGET,
                                         at_col.x + 3,
                                         at_line.y + at_line.height / 2,
                                         x, y);
}

/* Is anything drawn in the cell of a character (a space, a tab)? Its
 * pixels are looked at one by one, on a light page. */
static gboolean
cell_has_ink (GtkWidget *view, gint line, gint col)
{
  GtkTextBuffer   *b = gtk_text_view_get_buffer (GTK_TEXT_VIEW (view));
  GtkTextIter      iter;
  GdkRectangle     cell;
  gint             x0, y0, x, y, width, height;
  cairo_surface_t *surface;
  cairo_t         *cr;
  gboolean         ink = FALSE;

  /* Let a change just made reach the screen first. */
  while (gtk_events_pending ())
    gtk_main_iteration ();
  gtk_text_buffer_get_iter_at_line_offset (b, &iter, line, col);
  gtk_text_view_get_iter_location (GTK_TEXT_VIEW (view), &iter, &cell);
  gtk_text_view_buffer_to_window_coords (GTK_TEXT_VIEW (view),
                                         GTK_TEXT_WINDOW_WIDGET, cell.x,
                                         cell.y, &x0, &y0);
  width = gtk_widget_get_allocated_width (view);
  height = gtk_widget_get_allocated_height (view);
  surface = cairo_image_surface_create (CAIRO_FORMAT_RGB24, width, height);
  cr = cairo_create (surface);
  draw_settled (view, cr);
  cairo_surface_flush (surface);
  for (y = MAX (0, y0); y < MIN (height, y0 + cell.height) && !ink; y++)
    for (x = MAX (0, x0 + 1); x < MIN (width, x0 + cell.width - 1); x++)
      {
        guint32 pixel = *(guint32 *) (cairo_image_surface_get_data (surface) +
                                      y * cairo_image_surface_get_stride (
                                              surface) +
                                      x * 4);

        if ((pixel & 0xff) < 0xc0)
          {
            ink = TRUE;
            break;
          }
      }
  cairo_destroy (cr);
  cairo_surface_destroy (surface);
  return ink;
}

/* Is the cursor drawn in the colour of the text, so that it shows on the
 * page whatever the theme? It is put on an empty line (the third), where
 * nothing else is drawn. */
static gboolean
caret_shows (void)
{
  GtkWidget       *view = find_descendant (page (), GTK_TYPE_TEXT_VIEW);
  GtkTextIter      iter;
  GdkRectangle     strong;
  gint             x0, y0, x, y, width, height;
  cairo_surface_t *surface;
  cairo_t         *cr;
  gboolean         shows = FALSE;

  gtk_widget_grab_focus (view);
  gtk_text_buffer_get_iter_at_line (buffer (), &iter, 2);
  gtk_text_buffer_place_cursor (buffer (), &iter);
  while (gtk_events_pending ())
    gtk_main_iteration ();
  gtk_text_view_get_cursor_locations (GTK_TEXT_VIEW (view), &iter, &strong,
                                      NULL);
  gtk_text_view_buffer_to_window_coords (GTK_TEXT_VIEW (view),
                                         GTK_TEXT_WINDOW_WIDGET, strong.x,
                                         strong.y, &x0, &y0);
  width = gtk_widget_get_allocated_width (view);
  height = gtk_widget_get_allocated_height (view);
  surface = cairo_image_surface_create (CAIRO_FORMAT_RGB24, width, height);
  cr = cairo_create (surface);
  draw_settled (view, cr);
  cairo_surface_flush (surface);
  for (y = MAX (0, y0 + 2); y < MIN (height, y0 + strong.height - 2) && !shows;
       y++)
    for (x = MAX (0, x0 - 2); x < MIN (width, x0 + 3); x++)
      if ((*(guint32 *) (cairo_image_surface_get_data (surface) +
                         y * cairo_image_surface_get_stride (surface) +
                         x * 4) & 0xffffff) == editor_palette ()->text)
        {
          shows = TRUE;
          break;
        }
  cairo_destroy (cr);
  cairo_surface_destroy (surface);
  return shows;
}

/* A key pressed in the window, before any widget of it sees it. */
static void
send_window_key (guint keyval)
{
  GdkEvent *event = gdk_event_new (GDK_KEY_PRESS);
  GdkSeat  *seat = gdk_display_get_default_seat (gdk_display_get_default ());

  event->any.window = g_object_ref (gtk_widget_get_window (window ()));
  event->any.send_event = TRUE;
  gdk_event_set_device (event, gdk_seat_get_keyboard (seat));
  event->key.keyval = keyval;
  gtk_widget_event (window (), event);
  gdk_event_free (event);
}

static gboolean
is_toggle_labelled (GtkWidget *widget, gconstpointer label)
{
  return GTK_IS_TOGGLE_BUTTON (widget) &&
         g_strcmp0 (gtk_button_get_label (GTK_BUTTON (widget)), label) == 0;
}

static gboolean
search_bar_open_now (void)
{
  return gtk_search_bar_get_search_mode (
      GTK_SEARCH_BAR (find_descendant (window (), GTK_TYPE_SEARCH_BAR)));
}

static void
send_key (GtkWidget *view, guint keyval, GdkModifierType state)
{
  GdkEvent *event = new_event (GDK_KEY_PRESS, view);

  g_object_unref (event->any.window);
  event->any.window = g_object_ref (gtk_widget_get_window (view));
  event->key.keyval = keyval;
  event->key.state = state;
  {
    /* The key as the keyboard has it: GTK matches shortcuts by it. */
    GdkKeymapKey *keys;
    gint          n;

    if (gdk_keymap_get_entries_for_keyval (
            gdk_keymap_get_for_display (gtk_widget_get_display (view)),
            keyval, &keys, &n))
      {
        event->key.hardware_keycode = keys[0].keycode;
        event->key.group = keys[0].group;
        g_free (keys);
      }
  }
  /* As the window system marks Shift, Ctrl, Alt and the like. */
  event->key.is_modifier = (keyval >= GDK_KEY_Shift_L &&
                            keyval <= GDK_KEY_Hyper_R) ||
                           keyval == GDK_KEY_ISO_Level3_Shift;
  gtk_widget_event (view, event);
  gdk_event_free (event);
}

static void
snapshot (const gchar *name)
{
  pending_snapshot = name;
}

static void
take_snapshot (const gchar *name)
{
  GtkWidget       *win = settled_window ();
  gint             width = gtk_widget_get_allocated_width (win);
  gint             height = gtk_widget_get_allocated_height (win);
  cairo_surface_t *surface =
      cairo_image_surface_create (CAIRO_FORMAT_RGB24, width, height);
  cairo_t         *cr = cairo_create (surface);
  gchar           *path = g_build_filename (out_dir, name, NULL);

  draw_settled (win, cr);
  CHECK (cairo_surface_write_to_png (surface, path) == CAIRO_STATUS_SUCCESS);
  g_print ("%s  (%s)\n", path, gtk_window_get_title (GTK_WINDOW (win)));

  g_free (path);
  cairo_destroy (cr);
  cairo_surface_destroy (surface);
}

/* The colour the window has under `name` now. */
static guint32
window_colour (const gchar *name)
{
  GdkRGBA c = { 0 };

  CHECK (gtk_style_context_lookup_color (
      gtk_widget_get_style_context (window ()), name, &c));
  return (guint32) (c.red * 255 + 0.5) << 16 |
         (guint32) (c.green * 255 + 0.5) << 8 | (guint32) (c.blue * 255 + 0.5);
}

/* The first icon of the toolbar was painted with `colour`. */
static gboolean
icons_wear (guint32 colour)
{
  GtkToolItem *item = gtk_toolbar_get_nth_item (
      GTK_TOOLBAR (find_descendant (window (), GTK_TYPE_TOOLBAR)), 0);
  const gchar *painted = g_object_get_data (
      G_OBJECT (gtk_tool_button_get_icon_widget (GTK_TOOL_BUTTON (item))),
      "notepad-painted");
  gchar       *hex = palette_format (colour);
  gboolean     found = painted != NULL && strstr (painted, hex) != NULL;

  g_free (hex);
  return found;
}

/* View > Colors: the window and the page change at once, and it is kept. */
static void
check_looks (void)
{
  guint32  theirs = window_colour ("theme_selected_bg_color");
  gboolean dark = settings_get ()->dark_theme;
  gchar   *path = settings_default_path ();
  guint    i;

  for (i = 0; i <= n_looks; i++)
    {
      const Look *look = &looks[i % n_looks];
      gchar      *name = g_strdup_printf ("35-look-%s.png", look->id);
      gchar      *ini = NULL, *line = g_strdup_printf ("look=%s\n", look->id);

      g_action_group_activate_action (G_ACTION_GROUP (app), "look",
                                      g_variant_new_string (look->id));
      g_action_group_change_action_state (
          G_ACTION_GROUP (app), "dark-theme",
          g_variant_new_boolean (i == n_looks ? dark
                                              : g_str_equal (look->id, "sage")));
      wait_ms (200);
      CHECK (page_has_its_colour ());
      CHECK (editor_palette ()->page ==
             look_palette (look, settings_get ()->dark_theme).page);
      /* on a dark window the icons have a lighter shade of it */
      if (look->accent != 0 && !g_str_equal (look->id, "sage"))
        CHECK (icons_wear (look->accent));
      /* the theme's own is another in its light version */
      if (i != 0)
        CHECK (window_colour ("theme_selected_bg_color") ==
               (look->accent != 0 ? look->accent : theirs));
      CHECK (g_file_get_contents (path, &ini, NULL, NULL) &&
             strstr (ini, line) != NULL);
      take_snapshot (name);
      g_free (ini);
      g_free (line);
      g_free (name);
    }
  g_free (path);
}

/* Another window of the program than the one of the documents. */
static void
snapshot_of (GtkWidget *win, const gchar *name)
{
  gint             width, height;
  cairo_surface_t *surface;
  cairo_t         *cr;
  gchar           *path = g_build_filename (out_dir, name, NULL);

  wait_ms (300);      /* what just changed takes its place */
  width = gtk_widget_get_allocated_width (win);
  height = gtk_widget_get_allocated_height (win);
  surface = cairo_image_surface_create (CAIRO_FORMAT_RGB24, width, height);
  cr = cairo_create (surface);
  /* Settled first: the status bar counts the text a moment after a change,
   * and that moment may be this one. */
  draw_settled (win, cr);
  CHECK (cairo_surface_write_to_png (surface, path) == CAIRO_STATUS_SUCCESS);
  g_free (path);
  cairo_destroy (cr);
  cairo_surface_destroy (surface);
}

/* ---- acting as the user ------------------------------------------------- */

static void
win_action (const gchar *name)
{
  g_action_group_activate_action (G_ACTION_GROUP (window ()), name, NULL);
}

static void
win_toggle (const gchar *name, gboolean value)
{
  g_action_group_change_action_state (G_ACTION_GROUP (window ()), name,
                                      g_variant_new_boolean (value));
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

/* Microseconds to draw the editor three times, as frames would. */
static gint64
draw_time (void)
{
  GtkWidget       *view = GTK_WIDGET (editor_get_view (editor ()));
  cairo_surface_t *surface;
  cairo_t         *cr;
  gint64           start;
  gint             frame;

  while (gtk_events_pending ())
    gtk_main_iteration ();
  surface = cairo_image_surface_create (CAIRO_FORMAT_RGB24,
                                        gtk_widget_get_allocated_width (view),
                                        gtk_widget_get_allocated_height (view));
  cr = cairo_create (surface);
  draw_settled (view, cr);         /* the first one lays out */
  start = g_get_monotonic_time ();
  for (frame = 0; frame < 3; frame++)
    draw_settled (view, cr);
  start = g_get_monotonic_time () - start;
  cairo_destroy (cr);
  cairo_surface_destroy (surface);
  return start;
}

/* The paths File > Open Recent offers, in order, joined by "|"; "" if
 * none. */
static gchar *
recent_in_menu (void)
{
  GMenuModel *bar = gtk_application_get_menubar (app);
  GMenuModel *file = g_menu_model_get_item_link (bar, 0, G_MENU_LINK_SUBMENU);
  GMenuModel *first = g_menu_model_get_item_link (file, 0,
                                                  G_MENU_LINK_SECTION);
  GString    *paths = g_string_new (NULL);
  gint        i, k;

  for (i = 0; i < g_menu_model_get_n_items (first); i++)
    {
      GMenuModel *recent = g_menu_model_get_item_link (first, i,
                                                       G_MENU_LINK_SUBMENU);
      GMenuModel *items;

      if (recent == NULL)
        continue;
      items = g_menu_model_get_item_link (recent, 0, G_MENU_LINK_SECTION);
      for (k = 0; k < g_menu_model_get_n_items (items); k++)
        {
          GVariant *target = g_menu_model_get_item_attribute_value (
              items, k, G_MENU_ATTRIBUTE_TARGET, G_VARIANT_TYPE_STRING);

          if (target == NULL)
            continue;                   /* "No Recent Files" */
          if (paths->len > 0)
            g_string_append_c (paths, '|');
          g_string_append (paths, g_variant_get_string (target, NULL));
          g_variant_unref (target);
        }
      g_object_unref (items);
      g_object_unref (recent);
    }
  g_object_unref (first);
  g_object_unref (file);
  return g_string_free (paths, FALSE);
}

/* The error shown by the window, read and closed by a timer (its dialog
 * runs a loop of its own). */
static gchar *error_seen;

static gboolean
read_error_and_close (gpointer user_data)
{
  GtkWidget *dialog = find_toplevel (GTK_TYPE_MESSAGE_DIALOG);

  g_clear_pointer (&error_seen, g_free);
  if (dialog == NULL)
    return G_SOURCE_CONTINUE;           /* not up yet */
  g_object_get (dialog, "secondary-text", &error_seen, NULL);
  gtk_dialog_response (GTK_DIALOG (dialog), GTK_RESPONSE_CLOSE);
  return G_SOURCE_REMOVE;
}

/* A mouse button event, put in GDK's queue as the window system would. */
static void
put_button (GdkWindow *window, GdkEventType type, gint x, gint y)
{
  GdkEvent *event = gdk_event_new (type);
  GdkSeat  *seat = gdk_display_get_default_seat (
      gdk_window_get_display (window));

  event->button.window = g_object_ref (window);
  event->button.time = (guint32) (g_get_monotonic_time () / 1000);
  event->button.x = x;
  event->button.y = y;
  event->button.button = 1;
  event->button.state = type == GDK_BUTTON_RELEASE ? GDK_BUTTON1_MASK : 0;
  gdk_event_set_device (event, gdk_seat_get_pointer (seat));
  gdk_event_put (event);
  gdk_event_free (event);
}

/* The editor as it is drawn now, in a picture to compare. */
static cairo_surface_t *
draw_view (void)
{
  GtkWidget       *view = GTK_WIDGET (editor_get_view (editor ()));
  cairo_surface_t *surface;
  cairo_t         *cr;

  while (gtk_events_pending ())
    gtk_main_iteration ();
  surface = cairo_image_surface_create (CAIRO_FORMAT_RGB24,
                                        gtk_widget_get_allocated_width (view),
                                        gtk_widget_get_allocated_height (view));
  cr = cairo_create (surface);
  draw_settled (view, cr);
  cairo_destroy (cr);
  cairo_surface_flush (surface);
  return surface;
}

static gboolean
same_picture (cairo_surface_t *a, cairo_surface_t *b)
{
  return cairo_image_surface_get_height (a) ==
             cairo_image_surface_get_height (b) &&
         cairo_image_surface_get_stride (a) ==
             cairo_image_surface_get_stride (b) &&
         memcmp (cairo_image_surface_get_data (a),
                 cairo_image_surface_get_data (b),
                 (gsize) cairo_image_surface_get_stride (a) *
                     cairo_image_surface_get_height (a)) == 0;
}

static void
type_text (const gchar *text)
{
  gtk_text_buffer_begin_user_action (buffer ());
  gtk_text_buffer_insert_at_cursor (buffer (), text, -1);
  gtk_text_buffer_end_user_action (buffer ());
}

static void
open_file (const gchar *path)
{
  GFile *file = g_file_new_for_path (path);

  CHECK (notepad_window_open_file (window (), file));
  g_object_unref (file);
}

/* Another program writes the file. The time of the change is pushed
 * forward, each time further: it is what tells one version from another,
 * and two writes in the same instant would look alike where the clock of
 * the file system is coarse. */
static void
write_as_another_program (const gchar *path, const gchar *text)
{
  static time_t  ahead = 0;
  struct utimbuf times;

  ahead += 10;
  CHECK (g_file_set_contents (path, text, -1, NULL));
  times.actime = times.modtime = time (NULL) + ahead;
  CHECK (g_utime (path, &times) == 0);
}

static gchar *dialog_question;

/* Clicks the button `label` of the dialog that is open. */
static gboolean
click (gpointer label)
{
  GList     *toplevels = gtk_window_list_toplevels ();
  GtkWidget *dialog = NULL, *button;
  GList     *l;

  for (l = toplevels; l != NULL; l = l->next)
    if (GTK_IS_DIALOG (l->data) && gtk_widget_get_visible (l->data))
      dialog = l->data;
  g_list_free (toplevels);

  g_clear_pointer (&dialog_question, g_free);
  button = dialog != NULL ? find_widget (dialog, is_button_labelled, label)
                          : NULL;
  if (button == NULL)
    {
      g_printerr ("FAILED (step %u): no dialog with a button \"%s\"\n", step,
                  (const gchar *) label);
      failures++;
      /* Do not leave the action waiting for an answer forever. */
      if (dialog != NULL)
        gtk_dialog_response (GTK_DIALOG (dialog), GTK_RESPONSE_CANCEL);
      return G_SOURCE_REMOVE;
    }
  if (GTK_IS_MESSAGE_DIALOG (dialog))
    g_object_get (dialog, "text", &dialog_question, NULL);
  gtk_button_clicked (GTK_BUTTON (button));
  return G_SOURCE_REMOVE;
}

/* A dialog blocks the action that opens it: the click must be on its way
 * before. */
static void
click_later (const gchar *label)
{
  g_timeout_add (150, click, (gpointer) label);
}

static gboolean
question_was_about (const gchar *words)
{
  return dialog_question != NULL && strstr (dialog_question, words) != NULL;
}

/* ---- Open Selection, Run Selection -------------------------------------- */

static gchar **ran;

static gboolean
record_command (gchar **argv, GError **error)
{
  g_strfreev (ran);
  ran = g_strdupv (argv);
  return TRUE;
}

/* The first item of the menu GTK would show on the text. */
static gchar *
first_popup_item (void)
{
  GtkWidget *view = find_descendant (page (), GTK_TYPE_TEXT_VIEW);
  GtkWidget *menu = gtk_menu_new ();
  GList     *items;
  gchar     *label;

  g_object_ref_sink (menu);
  gtk_menu_shell_append (GTK_MENU_SHELL (menu),
                         gtk_menu_item_new_with_label ("GTK's"));
  g_signal_emit_by_name (view, "populate-popup", menu);
  items = gtk_container_get_children (GTK_CONTAINER (menu));
  label = g_strdup (gtk_menu_item_get_label (items->data));
  g_list_free (items);
  gtk_widget_destroy (menu);
  g_object_unref (menu);
  return label;
}

static void
check_launch (void)
{
  gint   tabs = notepad_window_get_n_documents (window ());
  gchar *text = g_strdup_printf ("see https://example.org/a, now\n"
                                 "%s:3:2\necho \"$HOME\"\nwords\n",
                                 large_path);
  gchar *item;

  CHECK (has_accel ("win.open-selection", "<Primary><Shift>o"));
  CHECK (has_accel ("win.run-selection", "<Primary><Shift>r"));
  notepad_window_set_folder_opener (record_folder);
  notepad_window_set_command_runner (record_command);
  win_action ("new");
  gtk_text_buffer_set_text (buffer (), text, -1);
  g_free (text);

  select_in_shown (0, 8, 0, 8);         /* no selection: the word */
  item = first_popup_item ();
  CHECK (g_strcmp0 (item, "Open https://example.org/a") == 0);
  g_free (item);
  wait_ms (450);                        /* the status bar offers it too */
  CHECK (shown_named ("open-button"));
  CHECK (window_says ("Open https://example.org/a"));
  CHECK (!shown_named ("run-button"));
  take_snapshot ("60-open-button.png");
  gtk_button_clicked (GTK_BUTTON (find_widget (window (), is_named,
                                               "open-button")));
  CHECK (g_strcmp0 (opened_folder, "https://example.org/a") == 0);

  select_in_shown (3, 0, 3, 5);         /* words lead nowhere */
  item = first_popup_item ();
  CHECK (g_strcmp0 (item, "Run Selection in Terminal…") == 0);
  wait_ms (450);
  CHECK (!shown_named ("open-button"));
  CHECK (shown_named ("run-button"));
  g_free (item);
  click_later ("_Close");
  win_action ("open-selection");
  CHECK (question_was_about ("nothing to open"));

  /* The button is lit only with something selected; the keys always. */
  select_in_shown (2, 3, 2, 3);
  CHECK (!win_action_enabled ("run-selected"));
  CHECK (win_action_enabled ("run-selection"));
  select_in_shown (0, 4, 0, 25);        /* an address is not a command */
  CHECK (!win_action_enabled ("run-selected"));
  click_later ("_Close");
  win_action ("run-selection");
  CHECK (question_was_about ("nothing to run"));
  CHECK (ran == NULL);
  select_in_shown (2, 0, 2, 12);        /* asked first, then run */
  CHECK (win_action_enabled ("run-selected"));
  take_snapshot ("57-run-button.png");
  click_later ("_Cancel");
  win_action ("run-outside");
  CHECK (question_was_about ("Run this with"));
  CHECK (ran == NULL);
  click_later ("_Run");
  win_action ("run-outside");
  /* The script puts a terminal on the PATH, for where there is none. */
  CHECK (ran != NULL &&
         g_strcmp0 (ran[g_strv_length (ran) - 1], "echo \"$HOME\"") == 0);

  select_in_shown (1, 1, 1, 1);         /* a file, at its line */
  win_action ("open-selection");
  CHECK (notepad_window_get_n_documents (window ()) == tabs + 2);
  {
    gint line, column;

    editor_get_cursor (editor (), &line, &column);
    CHECK (line == 3 && column == 2);
  }
  close_tab_of (large_path);
  gtk_text_buffer_set_text (buffer (), "", -1);
  gtk_text_buffer_set_modified (buffer (), FALSE);
  win_action ("close-tab");
  CHECK (notepad_window_get_n_documents (window ()) == tabs);
  notepad_window_set_folder_opener (NULL);
  notepad_window_set_command_runner (NULL);
  g_clear_pointer (&ran, g_strfreev);
}

#ifdef G_OS_UNIX
/* The terminal at the bottom. Its shell is the one of gui-snapshot.sh: no
 * start-up files, no history. */
static gboolean
wait_for_file (const gchar *path)
{
  gint i;

  for (i = 0; i < 50 && !g_file_test (path, G_FILE_TEST_EXISTS); i++)
    wait_ms (100);
  return g_file_test (path, G_FILE_TEST_EXISTS);
}

static gboolean
terminal_focused (void)
{
  GtkWidget *focus = gtk_window_get_focus (GTK_WINDOW (window ()));

  return focus != NULL && is_named (focus, "terminal");
}

/* Two presses of F4: the focus back in the terminal, the shell the same. */
static void
terminal_focus_again (void)
{
  win_action ("terminal");
  win_action ("terminal");
  CHECK (terminal_focused ());
}

static void
check_terminal (void)
{
  gint   tabs = notepad_window_get_n_documents (window ());
  gchar *dir = g_dir_make_tmp ("notepad-terminal-XXXXXX", NULL);
  gchar *one = g_build_filename (dir, "one", NULL);
  gchar *two = g_build_filename (dir, "two", NULL);
  gchar *text = g_strdup_printf ("touch %s\ntouch %s\nsleep 60\n"
                                 "ls \342\200\256x\n", one, two);

  CHECK (has_accel ("win.terminal", "F4"));
  if (!terminal_available ())
    {
      g_print ("no VTE here: the terminal is not tried\n");
      click_later ("_Close");
      win_action ("terminal");
      CHECK (question_was_about ("terminal is not available"));
      CHECK (!shown_named ("terminal"));
      goto done;
    }
  notepad_window_set_command_runner (record_command);
  win_action ("new");
  gtk_text_buffer_set_text (buffer (), text, -1);

  /* Two lines at the prompt of a shell just started: written, not run. */
  select_in_shown (0, 0, 1, 6 + (gint) strlen (two));
  win_action ("run-selected");
  wait_ms (1500);
  CHECK (shown_named ("terminal"));
  CHECK (terminal_focused ());
  CHECK (ran == NULL);
  CHECK (!g_file_test (one, G_FILE_TEST_EXISTS));
  CHECK (!g_file_test (two, G_FILE_TEST_EXISTS));
  take_snapshot ("61-terminal.png");
  send_key (window (), GDK_KEY_Return, 0);
  CHECK (wait_for_file (one));
  CHECK (wait_for_file (two));

  /* Ctrl+W is the shell's, not the tab's. */
  send_key (window (), GDK_KEY_w, GDK_CONTROL_MASK);
  CHECK (notepad_window_get_n_documents (window ()) == tabs + 1);

  /* What would not be seen at the prompt is asked about, outside. */
  select_in_shown (3, 0, 3, 5);
  click_later ("_Cancel");
  win_action ("run-selection");
  CHECK (question_was_about ("Run this with"));

  /* F4 from the terminal gives the window back to the text, and again. */
  win_action ("terminal");
  CHECK (!shown_named ("terminal"));
  CHECK (!terminal_focused ());
  win_action ("terminal");
  CHECK (terminal_focused ());
  send_key (window (), GDK_KEY_F4, 0);
  CHECK (!shown_named ("terminal"));
  /* The button in its corner does the same. */
  win_action ("terminal");
  CHECK (shown_named ("terminal-close"));
  gtk_button_clicked (GTK_BUTTON (find_widget (window (), is_named,
                                               "terminal-close")));
  CHECK (!shown_named ("terminal"));
  CHECK (!terminal_focused ());

  /* While a command runs nothing is written to it, and closing asks. */
  select_in_shown (2, 0, 2, 8);
  win_action ("run-selection");
  wait_ms (300);
  send_key (window (), GDK_KEY_Return, 0);
  wait_ms (500);
  win_action ("run-selection");
  CHECK (window_says ("The terminal is busy with another command"));
  g_clear_pointer (&dialog_question, g_free);
  click_later ("_Cancel");
  CHECK (!notepad_window_try_close (window ()));
  CHECK (question_was_about ("still running"));
  send_key (window (), GDK_KEY_c, GDK_CONTROL_MASK);
  wait_ms (500);

  /* A document of another folder brings the shell there, seen at the
   * prompt; then the shell stays where the user takes it. */
  {
    gchar *other = g_build_filename (dir, "it's other", NULL);
    gchar *file = g_build_filename (other, "run.txt", NULL);
    gchar *here = g_build_filename (other, "here", NULL);
    gchar *up = g_build_filename (dir, "up", NULL);
    gint   i;

    g_mkdir (other, 0700);
    g_file_set_contents (file, "touch here\ncd ..\ntouch up\n", -1, NULL);
    open_file (file);
    /* Written and thrown away: the next one must say "cd" again. */
    for (i = 0; i < 2; i++)
      {
        select_in_shown (0, 0, 0, 10);
        win_action ("run-selection");
        wait_ms (400);
        CHECK (!g_file_test (here, G_FILE_TEST_EXISTS));
        if (i == 0)
          send_key (window (), GDK_KEY_c, GDK_CONTROL_MASK);
        wait_ms (300);
      }
    take_snapshot ("62-terminal-folder.png");
    send_key (window (), GDK_KEY_Return, 0);
    CHECK (wait_for_file (here));
    select_in_shown (1, 0, 1, 5);
    win_action ("run-selection");
    wait_ms (300);
    send_key (window (), GDK_KEY_Return, 0);
    wait_ms (300);
    select_in_shown (2, 0, 2, 8);
    win_action ("run-selection");
    wait_ms (300);
    send_key (window (), GDK_KEY_Return, 0);
    CHECK (wait_for_file (up));
    close_tab_of (file);
    g_remove (up);
    g_remove (here);
    g_remove (file);
    g_rmdir (other);
    g_free (up);
    g_free (here);
    g_free (file);
    g_free (other);
  }
  terminal_focus_again ();

  /* The end of the shell closes it; the next one is new. */
  send_key (window (), GDK_KEY_d, GDK_CONTROL_MASK);
  wait_ms (700);
  CHECK (!shown_named ("terminal"));
  CHECK (!terminal_focused ());
  win_action ("terminal");
  wait_ms (700);
  CHECK (shown_named ("terminal"));
  win_action ("terminal");

  gtk_text_buffer_set_text (buffer (), "", -1);
  gtk_text_buffer_set_modified (buffer (), FALSE);
  win_action ("close-tab");
  notepad_window_set_command_runner (NULL);
  g_clear_pointer (&ran, g_strfreev);

done:
  g_remove (one);
  g_remove (two);
  g_rmdir (dir);
  g_free (text);
  g_free (two);
  g_free (one);
  g_free (dir);
}
#endif

/* Show Changes wears the colours of the page. */
static void
check_changes_on_the_page (void)
{
  GtkWidget *win = gtk_window_new (GTK_WINDOW_TOPLEVEL);
  GtkWidget *shown = changes_view_new ("one\ntwo\nthree\n",
                                       "one\n2\nthree\n", NULL);

  gtk_window_set_default_size (GTK_WINDOW (win), 420, 220);
  gtk_container_add (GTK_CONTAINER (win), shown);
  gtk_widget_show_all (win);
  wait_ms (300);
  CHECK (pixel_of (find_descendant (win, GTK_TYPE_TEXT_VIEW), -10, -10) ==
         editor_palette ()->page);
  snapshot_of (win, "41b-changes-dark.png");
  gtk_widget_destroy (win);
}

/* ---- find, go, save all ------------------------------------------------- */

static gboolean
says_count (GtkWidget *widget, gconstpointer text)
{
  return GTK_IS_LABEL (widget) && gtk_widget_get_mapped (widget) &&
         g_str_has_prefix (gtk_label_get_text (GTK_LABEL (widget)), text);
}

/* The second of the two "leggero" is selected; the bar says which it is. */
static void
check_search_options (void)
{
  GtkWidget *entry = find_descendant (window (), GTK_TYPE_SEARCH_ENTRY);
  GtkWidget *match_case = find_widget (window (), is_named, "match-case");
  GtkWidget *whole_word = find_widget (window (), is_named, "whole-word");
  gchar     *sought = g_strdup (gtk_entry_get_text (GTK_ENTRY (entry)));
  gint       width = gtk_widget_get_allocated_width (entry);

  CHECK (match_case != NULL && whole_word != NULL);
  CHECK (width > 220);
  if (width <= 220)
    g_printerr ("search box: %d pixels wide\n", width);
  CHECK (window_says ("2 of 2"));
  win_action ("find-next");
  CHECK (window_says ("1 of 2  ·  from the top"));
  win_action ("find-previous");
  CHECK (window_says ("2 of 2  ·  from the end"));
  CHECK (gtk_widget_get_allocated_width (entry) == width);
  /* "LEGGERO" was typed: none with those capitals. */
  gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (match_case), TRUE);
  CHECK (window_says ("Not found"));
  gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (match_case), FALSE);
  CHECK (find_widget (window (), says_count, "2 of 2") != NULL);
  gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (whole_word), TRUE);
  gtk_entry_set_text (GTK_ENTRY (entry), "legger");
  wait_ms (400);
  CHECK (window_says ("Not found"));
  gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (whole_word), FALSE);
  CHECK (find_widget (window (), says_count, "2 of 2") != NULL);
  gtk_entry_set_text (GTK_ENTRY (entry), sought);
  wait_ms (400);
  CHECK (window_says ("2 of 2"));
  g_free (sought);
}

static void
check_go_to_line (void)
{
  GtkWidget *entry;
  gint       line, column;

  CHECK (has_accel ("win.go-to-line", "<Primary>i"));
  win_action ("go-to-line");
  wait_ms (300);
  entry = gtk_window_get_focus (GTK_WINDOW (window ()));
  CHECK (entry != NULL && g_str_equal (gtk_widget_get_name (entry),
                                       "go-to-line"));
  if (entry == NULL || !GTK_IS_ENTRY (entry))
    return;
  gtk_entry_set_text (GTK_ENTRY (entry), "nowhere");
  gtk_widget_activate (entry);
  CHECK (gtk_style_context_has_class (gtk_widget_get_style_context (entry),
                                      "error"));
  gtk_entry_set_text (GTK_ENTRY (entry), "4:3");
  CHECK (!gtk_style_context_has_class (gtk_widget_get_style_context (entry),
                                       "error"));
  take_snapshot ("56-go-to-line.png");
  gtk_widget_activate (entry);
  editor_get_cursor (editor (), &line, &column);
  CHECK (line == 4 && column == 3);
  wait_ms (300);
  CHECK (gtk_window_get_focus (GTK_WINDOW (window ())) ==
         GTK_WIDGET (editor_get_view (editor ())));
  /* Beyond the end: the last line. */
  win_action ("go-to-line");
  gtk_entry_set_text (GTK_ENTRY (entry), "100000");
  gtk_widget_activate (entry);
  editor_get_cursor (editor (), &line, &column);
  CHECK (line == gtk_text_buffer_get_line_count (buffer ()));
  wait_ms (300);
}

/* Two files changed and one not, in a window of their own; and another
 * encoding, from the button of the status bar. */
static void
check_save_all (void)
{
  static const gchar *const names[] = { "all-a.txt", "all-b.txt",
                                        "all-c.txt" };
  GtkWidget    *again = notepad_window_new (app);
  GActionGroup *actions = G_ACTION_GROUP (again);
  Document     *d[3];
  gchar        *path[3], *raw;
  gsize         length;
  gint          i;

  gtk_widget_show (again);
  for (i = 0; i < 3; i++)
    {
      GFile *file;

      path[i] = g_build_filename (g_get_tmp_dir (), names[i], NULL);
      write_as_another_program (path[i], "old\n");
      file = g_file_new_for_path (path[i]);
      CHECK (notepad_window_open_file (again, file));
      g_object_unref (file);
      d[i] = notepad_window_get_current_document (again);
    }
  CHECK (!g_action_group_get_action_enabled (actions, "save-all"));
  gtk_text_buffer_set_text (editor_get_buffer (document_get_editor (d[0])),
                            "new a\n", -1);
  gtk_text_buffer_set_text (editor_get_buffer (document_get_editor (d[1])),
                            "new b\n", -1);
  CHECK (g_action_group_get_action_enabled (actions, "save-all"));
  g_action_group_activate_action (actions, "save-all", NULL);
  CHECK (file_contains (path[0], "new a\n"));
  CHECK (file_contains (path[1], "new b\n"));
  CHECK (file_contains (path[2], "old\n"));
  CHECK (notepad_window_get_current_document (again) == d[2]);
  CHECK (!g_action_group_get_action_enabled (actions, "save-all"));

  g_action_group_change_action_state (actions, "encoding",
                                      g_variant_new_string ("UTF-16LE"));
  CHECK (document_is_modified (d[2]));
  CHECK (find_widget (again, is_label_saying, "UTF-16LE") != NULL);
  g_action_group_activate_action (actions, "save-all", NULL);
  CHECK (g_file_get_contents (path[2], &raw, &length, NULL) && length == 10 &&
         memcmp (raw, "\xff\xfeo\0l\0d\0\n\0", 10) == 0);
  g_free (raw);
  gtk_widget_destroy (again);
  for (i = 0; i < 3; i++)
    {
      g_unlink (path[i]);
      g_free (path[i]);
    }
}

/* ---- nothing typed is lost ---------------------------------------------- */

static Document *
front_of (GtkWidget *a_window)
{
  return notepad_window_get_current_document (a_window);
}

static gchar *
text_of (Document *d)
{
  return editor_get_text (document_get_editor (d));
}

static gboolean
bar_shown (Document *d)
{
  return gtk_widget_get_visible (find_descendant (document_get_widget (d),
                                                  GTK_TYPE_INFO_BAR));
}

/* A window on a session of one tab: `text` not saved, made from `etag` of
 * the file `path`. */
static GtkWidget *
restored_window (const gchar *path, const gchar *text, const gchar *etag,
                 gint expected)
{
  gchar      *dir = session_default_dir ();
  Session    *session = session_new ();
  SessionTab *tab = session_add (session, path, text, 0);
  GtkWidget  *again = notepad_window_new (app);

  tab->etag = g_strdup (etag);
  tab->encoding = g_strdup ("UTF-8 BOM");
  tab->line_ending = g_strdup ("CRLF");
  CHECK (session_save (session, dir, NULL));
  session_free (session);
  g_free (dir);
  CHECK (notepad_window_restore_session (again) == expected);
  return again;
}

static gboolean
type_a_letter (gpointer user_data)
{
  GtkTextBuffer *b = user_data;
  GtkTextIter    end;

  gtk_text_buffer_get_end_iter (b, &end);
  gtk_text_buffer_insert (b, &end, "x", 1);
  return G_SOURCE_CONTINUE;
}

static void
check_nothing_is_lost (void)
{
  gchar     *path = g_build_filename (g_get_tmp_dir (), "notepad-kept.txt",
                                      NULL);
  gchar     *dir = session_default_dir (), *etag, *t, *raw;
  GFile     *file = g_file_new_for_path (path);
  GError    *error = NULL;
  GtkWidget *again;
  Document  *d;
  Session   *session;

  /* The file did not change: no bar, saved without a question; encoding and
   * line ends are those of the text kept. */
  write_as_another_program (path, "on disk\n");
  etag = fileio_query_etag (file);
  again = restored_window (path, "mine\r\n", etag, 1);
  d = front_of (again);
  CHECK (!bar_shown (d) && document_is_modified (d));
  CHECK (g_strcmp0 (document_get_encoding (d), "UTF-8 BOM") == 0);
  CHECK (g_strcmp0 (document_get_line_ending (d), "CRLF") == 0);
  CHECK (document_save (d, file, TRUE, NULL));
  CHECK (g_file_get_contents (path, &raw, NULL, NULL) &&
         g_str_equal (raw, "\xEF\xBB\xBFmine\r\n"));
  g_free (raw);
  gtk_widget_destroy (again);

  /* It changed meanwhile: the bar says so, and saving stops. */
  write_as_another_program (path, "of another program\n");
  again = restored_window (path, "mine\n", etag, 1);
  d = front_of (again);
  t = text_of (d);
  CHECK (g_str_equal (t, "mine\n") && bar_shown (d));
  g_free (t);
  CHECK (!document_save (d, file, TRUE, &error));
  CHECK (g_error_matches (error, G_IO_ERROR, G_IO_ERROR_WRONG_ETAG));
  g_clear_error (&error);
  gtk_widget_destroy (again);
  /* The same when there was no file, and now there is. */
  again = restored_window (path, "mine\n", "", 1);
  CHECK (bar_shown (front_of (again)));
  CHECK (!document_save (front_of (again), file, TRUE, &error));
  g_clear_error (&error);
  gtk_widget_destroy (again);
  g_free (etag);

  /* It is not text any more, or cannot be read: the text kept comes back
   * without a name. */
  CHECK (g_file_set_contents (path, "a\0b", 3, NULL));
  again = restored_window (path, "mine\n", NULL, 1);
  CHECK (notepad_window_get_n_documents (again) == 2);
  d = front_of (again);
  t = text_of (d);
  CHECK (g_str_equal (t, "mine\n") && document_get_file (d) == NULL);
  g_free (t);
  gtk_widget_destroy (again);
  CHECK (g_file_set_contents (path, "secret", -1, NULL));
  CHECK (g_chmod (path, 0) == 0);
  again = restored_window (path, "mine\n", NULL, 1);
  d = front_of (again);
  t = text_of (d);
  CHECK (g_str_equal (t, "mine\n") && document_get_file (d) == NULL);
  g_free (t);
  gtk_widget_destroy (again);
  CHECK (g_chmod (path, 0600) == 0);

  /* A file read and never changed, gone from disk: its text is only here.
   * Kept with the session, and closing asks. */
  write_as_another_program (path, "only copy\n");
  again = notepad_window_new (app);
  CHECK (notepad_window_open_file (again, file));
  d = front_of (again);
  CHECK (!document_holds_only_copy (d));
  CHECK (g_unlink (path) == 0);
  CHECK (!document_is_modified (d) && document_holds_only_copy (d));
  notepad_session_save_now (app);
  session = session_load (dir);
  {
    gboolean found = FALSE;
    guint    i;

    for (i = 0; i < session->tabs->len; i++)
      found = found || g_strcmp0 (((SessionTab *) g_ptr_array_index (
                                      session->tabs, i))->text,
                                  "only copy\n") == 0;
    CHECK (found);
  }
  session_free (session);
  click_later ("_Cancel");
  CHECK (!notepad_window_try_close (again));
  CHECK (question_was_about ("no longer on disk"));

  /* The session cannot be written: quitting says so, and can be stopped. */
  CHECK (g_chmod (dir, 0500) == 0);
  click_later ("_Cancel");
  CHECK (!notepad_session_save_to_quit (app));
  CHECK (question_was_about ("could not be kept"));
  click_later ("Close _without Saving");
  CHECK (notepad_session_save_to_quit (app));
  CHECK (g_chmod (dir, 0700) == 0);
  CHECK (notepad_session_save_to_quit (app));

  /* Typing without ever stopping is written all the same. */
  {
    guint typing = g_timeout_add (
        200, type_a_letter, editor_get_buffer (document_get_editor (d)));
    gboolean found = FALSE;
    guint    i;

    wait_ms (6500);
    g_source_remove (typing);
    session = session_load (dir);
    for (i = 0; i < session->tabs->len; i++)
      {
        const gchar *kept = ((SessionTab *) g_ptr_array_index (session->tabs,
                                                               i))->text;

        found = found || (kept != NULL &&
                          g_str_has_prefix (kept, "only copy\nxxx"));
      }
    CHECK (found);
    session_free (session);
  }
  gtk_widget_destroy (again);
  notepad_session_save_now (app);
  g_free (dir);
  g_object_unref (file);
  g_free (path);
}

/* What cannot be done while the text is hidden, or cannot be written. */
static void
check_hex_leaves_the_text (void)
{
  Document  *d = document_new (NULL);
  SearchBar *bar = search_bar_new (document_get_editor (d));
  GtkWidget *hex;
  gchar     *shown;
  GtkTextIter a, b;
  GtkTextBuffer *dump;

  editor_set_text (document_get_editor (d), "one €😀");
  document_set_encoding (d, "WINDOWS-1252");
  document_set_hex_view (d, TRUE);
  hex = gtk_stack_get_visible_child (GTK_STACK (
      find_descendant (document_get_widget (d), GTK_TYPE_STACK)));
  dump = gtk_text_view_get_buffer (
      GTK_TEXT_VIEW (find_descendant (hex, GTK_TYPE_TEXT_VIEW)));
  gtk_text_buffer_get_bounds (dump, &a, &b);
  shown = gtk_text_buffer_get_text (dump, &a, &b, TRUE);
  CHECK (strstr (shown, "WINDOWS-1252 cannot hold") != NULL);
  g_free (shown);
  gtk_text_buffer_select_range (dump, &a, &b);
  document_set_encoding (d, "UTF-8");
  document_set_hex_view (d, TRUE);
  gtk_text_buffer_get_bounds (dump, &a, &b);
  shown = gtk_text_buffer_get_text (dump, &a, &b, TRUE);
  CHECK (g_str_has_prefix (shown, "00000000  6f 6e 65"));
  g_free (shown);
  search_bar_free (bar);
  document_free (d);
}

/* ---- the steps ---------------------------------------------------------- */

/* One step every half second, so that the window has drawn the one before. */
static gchar *desktop_icons;   /* the icon theme the program found */

static gchar *
icon_theme_name (void)
{
  gchar *name = NULL;

  g_object_get (gtk_settings_get_default (), "gtk-icon-theme-name", &name,
                NULL);
  return name;
}

static gboolean
icon_theme_is (const gchar *expected)
{
  gchar   *name = icon_theme_name ();
  gboolean same = g_strcmp0 (name, expected) == 0;

  g_free (name);
  return same;
}

/* An icon theme with no icons of its own, where the program looks. */
static void
fake_icon_theme (const gchar *name)
{
  gchar *dir = g_build_filename (g_get_user_data_dir (), "icons", name, NULL);
  gchar *index = g_build_filename (dir, "index.theme", NULL);

  g_mkdir_with_parents (dir, 0700);
  CHECK (g_file_set_contents (index,
                              "[Icon Theme]\nName=Test\nInherits=Adwaita\n"
                              "Directories=\n", -1, NULL));
  g_free (index);
  g_free (dir);
}

/* The desktop tells the window it is now (or no longer) full screen. */
static void
window_state_says (GdkWindowState state)
{
  GdkEvent *event = gdk_event_new (GDK_WINDOW_STATE);

  event->window_state.window =
      g_object_ref (gtk_widget_get_window (window ()));
  event->window_state.changed_mask = GDK_WINDOW_STATE_FULLSCREEN;
  event->window_state.new_window_state = state;
  gtk_widget_event (window (), event);
  gdk_event_free (event);
}

/* The state of a check item of the window: ticked or not. */
static gboolean
win_state (const gchar *name)
{
  GVariant *state = g_action_group_get_action_state (
      G_ACTION_GROUP (window ()), name);
  gboolean  on = state != NULL && g_variant_get_boolean (state);

  if (state != NULL)
    g_variant_unref (state);
  return on;
}

/* How many points of the drawings of the toolbar are as light as white
 * lines: next to none if the lines took the colour of the paper. */
static gint
toolbar_light_points (void)
{
  GtkWidget *toolbar = find_descendant (window (), GTK_TYPE_TOOLBAR);
  gint       i, x, y, light = 0;

  for (i = 0; i < gtk_toolbar_get_n_items (GTK_TOOLBAR (toolbar)); i++)
    {
      GtkToolItem     *item = gtk_toolbar_get_nth_item (GTK_TOOLBAR (toolbar), i);
      cairo_surface_t *surface = NULL, *copy;
      cairo_t         *cr;

      if (!GTK_IS_TOOL_BUTTON (item))
        continue;
      g_object_get (gtk_tool_button_get_icon_widget (GTK_TOOL_BUTTON (item)),
                    "surface", &surface, NULL);
      if (surface == NULL)
        continue;
      copy = cairo_image_surface_create (CAIRO_FORMAT_RGB24, 24, 24);
      cr = cairo_create (copy);
      cairo_set_source_surface (cr, surface, 0, 0);
      cairo_paint (cr);
      cairo_destroy (cr);
      cairo_surface_flush (copy);
      for (y = 0; y < 24; y++)
        for (x = 0; x < 24; x++)
          {
            guint32 c = ((guint32 *) (cairo_image_surface_get_data (copy) +
                y * cairo_image_surface_get_stride (copy)))[x];
            gint    red = (c >> 16) & 255, green = (c >> 8) & 255,
                    blue = c & 255;

            /* grey, not the colour of what the command does */
            if (red > 140 && ABS (red - green) < 12 && ABS (green - blue) < 12)
              light++;
          }
      cairo_surface_destroy (copy);
      cairo_surface_destroy (surface);
    }
  return light;
}

/* The colours of Yaru dark in a window without the focus: white text, a
 * little transparent, on a dark paper. The lines must still be seen. */
static gboolean
toolbar_seen_in_white (void)
{
  GtkCssProvider *css = gtk_css_provider_new ();
  gint            light;

  gtk_css_provider_load_from_data (
      css,
      "@define-color theme_base_color #272727;"
      "toolbar image { color: rgba(255,255,255,0.65); transition: none; }",
      -1, NULL);
  gtk_style_context_add_provider_for_screen (
      gdk_screen_get_default (), GTK_STYLE_PROVIDER (css),
      GTK_STYLE_PROVIDER_PRIORITY_USER + 10);
  wait_ms (300);
  light = toolbar_light_points ();
  gtk_style_context_remove_provider_for_screen (gdk_screen_get_default (),
                                                GTK_STYLE_PROVIDER (css));
  g_object_unref (css);
  wait_ms (300);
  if (light < 200)
    g_printerr ("light points in the toolbar: %d\n", light);
  return light >= 200;
}

/* Every button of the toolbar shows one of the program's own drawings,
 * painted: none is left empty. The ones not painted go to stderr. */
static gboolean
toolbar_icons_found (void)
{
  GtkWidget *toolbar = find_descendant (window (), GTK_TYPE_TOOLBAR);
  gboolean   all = TRUE;
  gint       i, n, buttons = 0;

  if (toolbar == NULL)
    return FALSE;
  n = gtk_toolbar_get_n_items (GTK_TOOLBAR (toolbar));
  for (i = 0; i < n; i++)
    {
      GtkToolItem *item = gtk_toolbar_get_nth_item (GTK_TOOLBAR (toolbar), i);
      GtkWidget   *widget;

      if (!GTK_IS_TOOL_BUTTON (item))
        continue;
      buttons++;
      widget = gtk_tool_button_get_icon_widget (GTK_TOOL_BUTTON (item));
      if (widget == NULL || !GTK_IS_IMAGE (widget) ||
          gtk_image_get_storage_type (GTK_IMAGE (widget)) !=
              GTK_IMAGE_SURFACE)
        {
          g_printerr ("no drawing for the button \"%s\"\n",
                      widget != NULL ? gtk_widget_get_name (widget) : "?");
          all = FALSE;
        }
    }
  return all && buttons == 12;
}

/* ---- the Preferences window ------------------------------------------- */

/* Does any item of this menu, or of the menus inside it, run `action`? */
static gboolean
menu_runs (GMenuModel *menu, const gchar *action)
{
  gint i;

  for (i = 0; i < g_menu_model_get_n_items (menu); i++)
    {
      gchar          *name = NULL;
      GMenuLinkIter  *links;
      const gchar    *link;
      GMenuModel     *inside;
      gboolean        found = FALSE;

      if (g_menu_model_get_item_attribute (menu, i, G_MENU_ATTRIBUTE_ACTION,
                                           "s", &name))
        found = g_strcmp0 (name, action) == 0;
      g_free (name);
      links = g_menu_model_iterate_item_links (menu, i);
      while (!found && g_menu_link_iter_get_next (links, &link, &inside))
        {
          found = menu_runs (inside, action);
          g_object_unref (inside);
        }
      g_object_unref (links);
      if (found)
        return TRUE;
    }
  return FALSE;
}

static gboolean
app_state (const gchar *name)
{
  GVariant *state = g_action_group_get_action_state (G_ACTION_GROUP (app),
                                                     name);
  gboolean  on = state != NULL && g_variant_get_boolean (state);

  if (state != NULL)
    g_variant_unref (state);
  return on;
}

/* The light page in the dark window: the window stays dark, the page and
 * the caret on it are the light ones; without the dark theme there is
 * nothing to choose. Called with the dark theme on. */
static void
check_light_page (void)
{
  GActionGroup *actions = G_ACTION_GROUP (app);

  CHECK (menu_runs (gtk_application_get_menubar (app), "app.light-page"));
  CHECK (g_action_group_get_action_enabled (actions, "light-page"));
  app_toggle ("light-page", TRUE);
  wait_ms (150);
  CHECK (settings_get ()->light_page);
  CHECK (!palette_is_dark (editor_palette ()));
  CHECK (editor_palette ()->page == settings_get ()->colors.page);
  CHECK (page_has_its_colour ());
  CHECK (caret_shows ());
  CHECK (!window_is_white_at_top ());
  snapshot_of (GTK_WIDGET (window ()), "58-light-page-dark-window.png");
  app_toggle ("dark-theme", FALSE);
  CHECK (!g_action_group_get_action_enabled (actions, "light-page"));
  app_toggle ("dark-theme", TRUE);
  CHECK (g_action_group_get_action_enabled (actions, "light-page"));
  CHECK (!palette_is_dark (editor_palette ()));
  app_toggle ("light-page", FALSE);
  wait_ms (100);
  CHECK (palette_is_dark (editor_palette ()));
}

/* The look is chosen in Preferences, not in the View menu: the boxes
 * follow the program's own state both ways, the buttons open the font and
 * colour windows. */
static void
test_preferences_look (void)
{
  static const gchar *const moved[] = {
    "app.dark-theme", "app.manzolo-icons", "app.font", "app.colors",
    "app.highlight-line",
  };
  GMenuModel *bar = gtk_application_get_menubar (app);
  Settings   *s = settings_get ();
  GtkWidget  *dialog, *dark, *icons, *line, *font, *colors, *opened;
  gchar      *font_now;
  guint       i;

  for (i = 0; i < G_N_ELEMENTS (moved); i++)
    {
      CHECK (!menu_runs (bar, moved[i]));
      if (menu_runs (bar, moved[i]))
        g_printerr ("still in the menus: %s\n", moved[i]);
    }
  CHECK (menu_runs (bar, "app.preferences"));
  CHECK (menu_runs (bar, "app.line-endings"));     /* stays in View */

  g_action_group_activate_action (G_ACTION_GROUP (app), "preferences", NULL);
  dialog = find_toplevel (GTK_TYPE_DIALOG);
  CHECK (dialog != NULL);
  if (dialog == NULL)
    return;
  CHECK (g_list_find (gtk_application_get_windows (app), dialog) == NULL);
  {
    gint least, natural;

    /* Wrapped explanations once made it taller than needed. */
    gtk_widget_get_preferred_height (dialog, &least, &natural);
    CHECK (natural < 700);
    if (natural >= 700)
      g_printerr ("preferences: %d pixels tall\n", natural);
  }
  dark = find_widget (dialog, is_toggle_labelled, "_Dark theme");
  icons = find_widget (dialog, is_toggle_labelled, "_Manzolo icons");
  line = find_widget (dialog, is_toggle_labelled,
                      "_Highlight the current line");
  CHECK (dark != NULL && icons != NULL && line != NULL);
  /* Every choice of the View menu is here, and does the same. */
  {
    static const struct { const gchar *label, *action; } shown[] = {
      { "_Toolbar", "toolbar" }, { "Activity _log", "activity-log" },
      { "_Word wrap", "wrap" }, { "Line _numbers", "line-numbers" },
      { "_Highlight the current line", "highlight-line" },
      { "_Syntax highlighting", "syntax-highlighting" },
      { "_Invisible characters", "line-endings" },
    };

    for (i = 0; i < G_N_ELEMENTS (shown); i++)
      {
        GtkWidget *box = find_widget (dialog, is_toggle_labelled,
                                      shown[i].label);
        gboolean   was = app_state (shown[i].action);

        CHECK (box != NULL);
        if (box == NULL)
          continue;
        CHECK (gtk_toggle_button_get_active (GTK_TOGGLE_BUTTON (box)) == was);
        gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (box), !was);
        CHECK (app_state (shown[i].action) == !was);
        app_toggle (shown[i].action, was);
        CHECK (gtk_toggle_button_get_active (GTK_TOGGLE_BUTTON (box)) == was);
      }
  }
  /* The light page is offered with the dark theme only. */
  {
    GtkWidget *light = find_widget (dialog, is_toggle_labelled,
                                    "Light _page with the dark theme");
    gboolean   was = s->dark_theme;

    CHECK (light != NULL);
    app_toggle ("dark-theme", TRUE);
    CHECK (light != NULL && gtk_widget_get_sensitive (light));
    app_toggle ("dark-theme", FALSE);
    CHECK (light != NULL && !gtk_widget_get_sensitive (light));
    app_toggle ("dark-theme", was);
  }
  font_now = s->font_family[0] != '\0'
                 ? g_strdup_printf ("%s %d", s->font_family, s->font_size)
                 : g_strdup_printf ("Desktop monospace %d", s->font_size);
  font = find_widget (dialog, is_button_labelled, font_now);
  colors = find_widget (dialog, is_button_labelled, "Page, text, selection…");
  CHECK (font != NULL && colors != NULL);
  {
    /* The look is here too, and the two follow each other. */
    GtkWidget *look = find_widget (dialog, is_named, "look");
    gchar     *was = g_strdup (s->look);

    /* A picture of every tab of it. */
    {
      GtkWidget *pages = find_descendant (dialog, GTK_TYPE_NOTEBOOK);
      gint       n;

      CHECK (pages != NULL &&
             gtk_notebook_get_n_pages (GTK_NOTEBOOK (pages)) == 4);
      for (n = 3; pages != NULL && n >= 0; n--)
        {
          gchar *name = g_strdup_printf ("57-preferences-%d.png", n + 1);

          gtk_notebook_set_current_page (GTK_NOTEBOOK (pages), n);
          wait_ms (50);
          snapshot_of (dialog, name);
          g_free (name);
        }
    }
    CHECK (look != NULL);
    gtk_combo_box_set_active_id (GTK_COMBO_BOX (look), "ocean");
    CHECK (g_str_equal (s->look, "ocean"));
    g_action_group_activate_action (G_ACTION_GROUP (app), "look",
                                    g_variant_new_string (was));
    CHECK (g_strcmp0 (gtk_combo_box_get_active_id (GTK_COMBO_BOX (look)),
                      was) == 0);
    g_free (was);
  }
  if (dark != NULL && icons != NULL && line != NULL)
    {
      gboolean was_dark = s->dark_theme, was_line = s->highlight_line;

      /* A click turns the setting on, and keeps it. */
      gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (dark), !was_dark);
      CHECK (s->dark_theme == !was_dark && app_state ("dark-theme") == !was_dark);
      gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (dark), was_dark);
      CHECK (s->dark_theme == was_dark);
      /* Changed elsewhere, the box follows. */
      app_toggle ("highlight-line", !was_line);
      wait_ms (50);
      CHECK (gtk_toggle_button_get_active (GTK_TOGGLE_BUTTON (line)) ==
             !was_line);
      app_toggle ("highlight-line", was_line);
      wait_ms (50);
      CHECK (gtk_toggle_button_get_active (GTK_TOGGLE_BUTTON (line)) ==
             was_line);
      /* Offered only where the Manzolo theme is installed. */
      CHECK (gtk_widget_get_sensitive (icons) ==
             g_action_group_get_action_enabled (G_ACTION_GROUP (app),
                                                "manzolo-icons"));
    }
  if (font != NULL)
    {
      gtk_button_clicked (GTK_BUTTON (font));
      opened = find_toplevel (GTK_TYPE_FONT_CHOOSER_DIALOG);
      CHECK (opened != NULL);
      if (opened != NULL)
        gtk_dialog_response (GTK_DIALOG (opened), GTK_RESPONSE_CANCEL);
    }
  if (colors != NULL)
    {
      GList *tops, *l;

      gtk_button_clicked (GTK_BUTTON (colors));
      opened = NULL;
      tops = gtk_window_list_toplevels ();
      for (l = tops; l != NULL; l = l->next)
        if (GTK_IS_DIALOG (l->data) && gtk_widget_get_visible (l->data) &&
            g_strcmp0 (gtk_window_get_title (l->data), "Colors") == 0)
          opened = l->data;
      g_list_free (tops);
      CHECK (opened != NULL);
      if (opened != NULL)
        gtk_dialog_response (GTK_DIALOG (opened), GTK_RESPONSE_CLOSE);
    }
  gtk_dialog_response (GTK_DIALOG (dialog), GTK_RESPONSE_CLOSE);
  g_free (font_now);
}

/* The text view of the tab in front. */
static GtkWidget *
front_view (void)
{
  return find_descendant (page (), GTK_TYPE_TEXT_VIEW);
}

/* Where the first tab stop of the front view is, in widths of a space. */
static gint
tab_stop_in_spaces (void)
{
  GtkWidget     *view = front_view ();
  PangoTabArray *tabs = gtk_text_view_get_tabs (GTK_TEXT_VIEW (view));
  PangoLayout   *layout = gtk_widget_create_pango_layout (view, " ");
  gint           space = 1, at = 0;

  pango_layout_get_pixel_size (layout, &space, NULL);
  g_object_unref (layout);
  if (tabs == NULL)
    return -1;
  pango_tab_array_get_tab (tabs, 0, NULL, &at);
  pango_tab_array_free (tabs);
  return space > 0 ? at / space : -1;
}

static gchar *
front_text (void)
{
  GtkTextIter start, end;

  gtk_text_buffer_get_bounds (buffer (), &start, &end);
  return gtk_text_buffer_get_text (buffer (), &start, &end, TRUE);
}

static gboolean
front_text_is (const gchar *expected)
{
  gchar   *text = front_text ();
  gboolean same = g_strcmp0 (text, expected) == 0;

  if (!same)
    g_printerr ("text: \"%s\", expected \"%s\"\n", text, expected);
  g_free (text);
  return same;
}

/* Open Preferences, pass its window to `change`, close it. */
static void
with_preferences (void (*change) (GtkWidget *dialog, gconstpointer data),
                  gconstpointer data)
{
  GtkWidget *dialog;

  g_action_group_activate_action (G_ACTION_GROUP (app), "preferences", NULL);
  dialog = find_toplevel (GTK_TYPE_DIALOG);
  CHECK (dialog != NULL);
  if (dialog == NULL)
    return;
  change (dialog, data);
  gtk_dialog_response (GTK_DIALOG (dialog), GTK_RESPONSE_CLOSE);
}

static void
set_tab_width (GtkWidget *dialog, gconstpointer width)
{
  GtkWidget *spin = find_widget (dialog, is_named, "tab-width");

  CHECK (spin != NULL);
  if (spin != NULL)
    gtk_spin_button_set_value (GTK_SPIN_BUTTON (spin),
                               GPOINTER_TO_INT (width));
}

static void
set_tab_spaces (GtkWidget *dialog, gconstpointer on)
{
  GtkWidget *check = find_widget (dialog, is_toggle_labelled,
                                  "Tab inserts _spaces");

  CHECK (check != NULL);
  if (check != NULL)
    gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (check),
                                  GPOINTER_TO_INT (on));
}

/* "encoding|ending" */
static void
set_new_files (GtkWidget *dialog, gconstpointer both)
{
  gchar    **parts = g_strsplit (both, "|", 2);
  GtkWidget *encoding = find_widget (dialog, is_named, "new-encoding");
  GtkWidget *ending = find_widget (dialog, is_named, "new-line-ending");

  CHECK (encoding != NULL && ending != NULL);
  if (encoding != NULL && ending != NULL)
    {
      CHECK (gtk_combo_box_set_active_id (GTK_COMBO_BOX (encoding), parts[0]));
      CHECK (gtk_combo_box_set_active_id (GTK_COMBO_BOX (ending), parts[1]));
    }
  g_strfreev (parts);
}

static void
set_remember (GtkWidget *dialog, gconstpointer on)
{
  GtkWidget *check = find_widget (dialog, is_toggle_labelled,
                                  "Re_member searches");

  CHECK (check != NULL);
  if (check != NULL)
    gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (check),
                                  GPOINTER_TO_INT (on));
}

/* A new tab, typed in, then closed without saving. */
static void
close_front_unsaved (void)
{
  gtk_text_buffer_set_modified (buffer (), FALSE);
  win_action ("close-tab");
}

static gboolean
history_is (gboolean replacements, const gchar *expected)
{
  GPtrArray *items = search_history_get (replacements);
  GString   *text = g_string_new (NULL);
  gboolean   same;
  guint      i;

  for (i = 0; i < items->len; i++)
    g_string_append_printf (text, "%s%s", i > 0 ? "|" : "",
                            (const gchar *) g_ptr_array_index (items, i));
  same = g_str_equal (text->str, expected);
  if (!same)
    g_printerr ("history: \"%s\", expected \"%s\"\n", text->str, expected);
  g_string_free (text, TRUE);
  return same;
}

static GtkWidget *
search_box (void)
{
  return find_descendant (window (), GTK_TYPE_SEARCH_ENTRY);
}

/* From character `from` to `to`, the cursor at `to`. */
static void
select_from_to (gint from, gint to)
{
  GtkTextIter a, b;

  gtk_text_buffer_get_iter_at_offset (buffer (), &a, from);
  gtk_text_buffer_get_iter_at_offset (buffer (), &b, to);
  gtk_text_buffer_select_range (buffer (), &b, &a);
}

static gboolean
selected_is (const gchar *expected)
{
  GtkTextIter a, b;
  gchar      *text;
  gboolean    same;

  gtk_text_buffer_get_selection_bounds (buffer (), &a, &b);
  text = gtk_text_buffer_get_text (buffer (), &a, &b, TRUE);
  same = g_str_equal (text, expected);
  if (!same)
    g_printerr ("selected: \"%s\", expected \"%s\"\n", text, expected);
  g_free (text);
  return same;
}

/* Tab and Shift+Tab on a block. */
static void
test_block_indent (void)
{
  GtkTextIter start, cursor;

  win_action ("new");
  type_text ("one\n\n  two\nthree\n");

  /* From inside "one" to inside "two": both whole lines, not the empty one,
   * and not "three". The block stays selected: another Tab, another step. */
  select_from_to (1, 8);
  send_key (front_view (), GDK_KEY_Tab, 0);
  CHECK (front_text_is ("\tone\n\n\t  two\nthree\n"));
  CHECK (selected_is ("\tone\n\n\t  t"));
  send_key (front_view (), GDK_KEY_Tab, 0);
  CHECK (front_text_is ("\t\tone\n\n\t\t  two\nthree\n"));
  win_action ("undo");                           /* one step each */
  CHECK (front_text_is ("\tone\n\n\t  two\nthree\n"));
  win_action ("undo");
  CHECK (front_text_is ("one\n\n  two\nthree\n"));
  win_action ("redo");
  CHECK (front_text_is ("\tone\n\n\t  two\nthree\n"));

  /* Back, as the keyboard says it; and once more, what is left of it. */
  select_from_to (0, 13);
  send_key (front_view (), GDK_KEY_ISO_Left_Tab, GDK_SHIFT_MASK);
  CHECK (front_text_is ("one\n\n  two\nthree\n"));
  send_key (front_view (), GDK_KEY_ISO_Left_Tab, GDK_SHIFT_MASK);
  CHECK (front_text_is ("one\n\ntwo\nthree\n"));
  send_key (front_view (), GDK_KEY_ISO_Left_Tab, GDK_SHIFT_MASK);
  CHECK (front_text_is ("one\n\ntwo\nthree\n"));

  /* Selected upwards: the cursor stays at the top. Up to the start of
   * "two", which is left out. */
  select_from_to (5, 0);
  send_key (front_view (), GDK_KEY_Tab, 0);
  CHECK (front_text_is ("\tone\n\ntwo\nthree\n"));
  gtk_text_buffer_get_start_iter (buffer (), &start);
  gtk_text_buffer_get_iter_at_mark (buffer (), &cursor,
                                    gtk_text_buffer_get_insert (buffer ()));
  CHECK (gtk_text_iter_equal (&start, &cursor));

  /* Part of a line is replaced, as before. */
  select_from_to (7, 9);
  send_key (front_view (), GDK_KEY_Tab, 0);
  CHECK (front_text_is ("\tone\n\nt\t\nthree\n"));
  win_action ("undo");

  /* With spaces: a step is as wide as the tab. Shift+Tab with nothing
   * selected: the line of the cursor. */
  with_preferences (set_tab_width, GINT_TO_POINTER (4));
  with_preferences (set_tab_spaces, GINT_TO_POINTER (TRUE));
  select_from_to (6, 9);                         /* the whole of "two" */
  send_key (front_view (), GDK_KEY_Tab, 0);
  CHECK (front_text_is ("\tone\n\n    two\nthree\n"));
  select_from_to (12, 12);
  send_key (front_view (), GDK_KEY_ISO_Left_Tab, GDK_SHIFT_MASK);
  CHECK (front_text_is ("\tone\n\ntwo\nthree\n"));
  with_preferences (set_tab_spaces, GINT_TO_POINTER (FALSE));
  with_preferences (set_tab_width, GINT_TO_POINTER (8));
  close_front_unsaved ();
}

/* Tab width and spaces, the encoding and line ending of new files, Enter
 * in a Windows file, the searches remembered. */
static void
test_editing_preferences (void)
{
  gchar *searches = g_build_filename (g_get_user_data_dir (),
                                      "manzolo-notepad", "searches.ini",
                                      NULL);
  gchar *kept = NULL;

  win_action ("new");
  CHECK (tab_stop_in_spaces () == 8);             /* GTK's own, by default */
  with_preferences (set_tab_width, GINT_TO_POINTER (4));
  CHECK (settings_get ()->tab_width == 4);
  CHECK (tab_stop_in_spaces () == 4);

  /* Tab: a tab, then, with the choice on, spaces to the next stop. */
  type_text ("ab");
  send_key (front_view (), GDK_KEY_Tab, 0);
  CHECK (front_text_is ("ab\t"));
  with_preferences (set_tab_spaces, GINT_TO_POINTER (TRUE));
  CHECK (settings_get ()->tab_spaces);
  send_key (front_view (), GDK_KEY_Tab, 0);
  CHECK (front_text_is ("ab\t    "));
  type_text ("c");
  send_key (front_view (), GDK_KEY_Tab, 0);
  CHECK (front_text_is ("ab\t    c   "));
  win_action ("undo");                           /* one step */
  CHECK (front_text_is ("ab\t    c"));
  with_preferences (set_tab_spaces, GINT_TO_POINTER (FALSE));
  with_preferences (set_tab_width, GINT_TO_POINTER (8));
  CHECK (tab_stop_in_spaces () == 8);
  close_front_unsaved ();

  /* New files as chosen; Enter in them writes CRLF, so the file does not
   * become one of mixed endings. */
  with_preferences (set_new_files, "WINDOWS-1252|CRLF");
  CHECK (g_str_equal (settings_get ()->new_encoding, "WINDOWS-1252"));
  CHECK (g_str_equal (settings_get ()->new_line_ending, "CRLF"));
  win_action ("new");
  {
    Document *d = notepad_window_get_current_document (window ());

    CHECK (g_strcmp0 (document_get_encoding (d), "WINDOWS-1252") == 0);
    CHECK (g_strcmp0 (document_get_line_ending (d), "CRLF") == 0);
    type_text ("x");
    send_key (front_view (), GDK_KEY_Return, 0);
    type_text ("y");
    CHECK (front_text_is ("x\r\ny"));
    win_action ("undo");
    win_action ("undo");
    win_action ("undo");
    CHECK (g_strcmp0 (document_get_line_ending (d), "CRLF") == 0);
  }
  close_front_unsaved ();
  with_preferences (set_new_files, "UTF-8|LF");
  win_action ("new");
  CHECK (g_strcmp0 (document_get_line_ending (
                        notepad_window_get_current_document (window ())),
                    "LF") == 0);
  type_text ("x");
  send_key (front_view (), GDK_KEY_Return, 0);
  CHECK (front_text_is ("x\n"));
  close_front_unsaved ();

  /* Searches: kept as they are looked for, most recent first; Up and Down
   * go through them and back to what was typed. */
  win_action ("find");
  CHECK (search_box () != NULL);
  if (search_box () != NULL)
    {
      GtkWidget *box = search_box ();

      /* From an empty list: earlier steps searched too. */
      g_ptr_array_set_size (search_history_get (FALSE), 0);
      gtk_entry_set_text (GTK_ENTRY (box), "alpha");
      g_signal_emit_by_name (box, "activate");
      gtk_entry_set_text (GTK_ENTRY (box), "beta");
      g_signal_emit_by_name (box, "activate");
      gtk_entry_set_text (GTK_ENTRY (box), "alpha");
      g_signal_emit_by_name (box, "activate");
      CHECK (history_is (FALSE, "alpha|beta"));
      gtk_entry_set_text (GTK_ENTRY (box), "gam");
      send_key (box, GDK_KEY_Up, 0);
      CHECK (g_strcmp0 (gtk_entry_get_text (GTK_ENTRY (box)), "alpha") == 0);
      send_key (box, GDK_KEY_Up, 0);
      CHECK (g_strcmp0 (gtk_entry_get_text (GTK_ENTRY (box)), "beta") == 0);
      send_key (box, GDK_KEY_Up, 0);              /* the oldest: stays */
      CHECK (g_strcmp0 (gtk_entry_get_text (GTK_ENTRY (box)), "beta") == 0);
      send_key (box, GDK_KEY_Down, 0);
      send_key (box, GDK_KEY_Down, 0);
      CHECK (g_strcmp0 (gtk_entry_get_text (GTK_ENTRY (box)), "gam") == 0);
      /* Closing the bar keeps what was typed. */
      win_action ("find");
      gtk_entry_set_text (GTK_ENTRY (box), "delta");
      gtk_search_bar_set_search_mode (
          GTK_SEARCH_BAR (gtk_widget_get_ancestor (box, GTK_TYPE_SEARCH_BAR)),
          FALSE);
      CHECK (history_is (FALSE, "delta|alpha|beta"));
    }
  /* On disk while remembered, owner only; gone when not. */
  CHECK (g_file_get_contents (searches, &kept, NULL, NULL));
  CHECK (kept != NULL && strstr (kept, "delta;alpha;beta;") != NULL);
  g_free (kept);
  with_preferences (set_remember, GINT_TO_POINTER (FALSE));
  CHECK (!g_file_test (searches, G_FILE_TEST_EXISTS));
  CHECK (history_is (FALSE, "delta|alpha|beta"));  /* still, for this run */
  with_preferences (set_remember, GINT_TO_POINTER (TRUE));
  CHECK (g_file_test (searches, G_FILE_TEST_EXISTS));
  g_free (searches);
}

/* Edit > Preferences, one choice set, the dialog closed. */
static void
set_preference (const gchar *label, gboolean on)
{
  GtkWidget *dialog, *check;

  g_action_group_activate_action (G_ACTION_GROUP (app), "preferences", NULL);
  dialog = find_toplevel (GTK_TYPE_DIALOG);
  CHECK (dialog != NULL);
  if (dialog == NULL)
    return;
  check = find_widget (dialog, is_toggle_labelled, label);
  CHECK (check != NULL);
  if (check != NULL)
    gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (check), on);
  gtk_dialog_response (GTK_DIALOG (dialog), GTK_RESPONSE_CLOSE);
}

/* Where the cursor is in the text of a tab, in characters. */
static gint
cursor_offset_of (GtkWidget *tab)
{
  GtkTextBuffer *text = gtk_text_view_get_buffer (
      GTK_TEXT_VIEW (find_descendant (tab, GTK_TYPE_TEXT_VIEW)));
  GtkTextIter    at;

  gtk_text_buffer_get_iter_at_mark (text, &at,
                                    gtk_text_buffer_get_insert (text));
  return gtk_text_iter_get_offset (&at);
}

static gchar *changes_seen;   /* what the last Show Changes showed */
static gboolean changes_pictured;

/* In the Show Changes dialog: what it shows, then a button. */
static gboolean
look_and_click (gpointer label)
{
  GtkWidget *dialog = find_toplevel (GTK_TYPE_DIALOG);
  GtkWidget *view = dialog != NULL
                        ? g_object_get_data (G_OBJECT (dialog),
                                             "notepad-changes-view")
                        : NULL;

  g_clear_pointer (&changes_seen, g_free);
  if (view != NULL)
    changes_seen = changes_view_get_text (view);
  /* The first time, a picture of it. */
  if (dialog != NULL && !changes_pictured)
    {
      gint             width = gtk_widget_get_allocated_width (dialog);
      gint             height = gtk_widget_get_allocated_height (dialog);
      cairo_surface_t *surface =
          cairo_image_surface_create (CAIRO_FORMAT_RGB24, width, height);
      cairo_t         *cr = cairo_create (surface);
      gchar           *path = g_build_filename (out_dir, "41-changes.png",
                                                NULL);

      draw_settled (dialog, cr);
      CHECK (cairo_surface_write_to_png (surface, path) ==
             CAIRO_STATUS_SUCCESS);
      g_print ("%s  (%s)\n", path, gtk_window_get_title (GTK_WINDOW (dialog)));
      g_free (path);
      cairo_destroy (cr);
      cairo_surface_destroy (surface);
      changes_pictured = TRUE;
    }
  return click (label);
}

/* Does the text in front start with `prefix`? */
static gboolean
text_is_prefix (const gchar *prefix)
{
  gchar   *text = buffer_text (buffer ());
  gboolean yes = g_str_has_prefix (text, prefix);

  g_free (text);
  return yes;
}

static GtkWidget *
activity_widget (const gchar *name)
{
  return find_widget (window (), is_named, name);
}

static gchar *
activity_text (void)
{
  return buffer_text (gtk_text_view_get_buffer (
      GTK_TEXT_VIEW (activity_widget ("activity-view"))));
}

static void
check_activity_off (void)
{
  CHECK (!gtk_widget_get_mapped (activity_widget ("activity-revealer")));
  CHECK (!gtk_widget_get_visible (activity_widget ("activity-revealer")));
  CHECK (!gtk_widget_get_mapped (activity_widget ("activity-view")));
  CHECK (!gtk_widget_get_mapped (activity_widget ("activity-button")));
  CHECK (!gtk_widget_get_mapped (activity_widget ("activity-message")));
}

/* Check real tags, not just the highlighting property. */
static gboolean
syntax_has_colour (GtkTextBuffer *b, gint offset)
{
  GtkTextIter start, end;
  GSList *tags, *l;
  gboolean coloured = FALSE;

  gtk_text_buffer_get_bounds (b, &start, &end);
  gtk_source_buffer_ensure_highlight (GTK_SOURCE_BUFFER (b), &start, &end);
  gtk_text_buffer_get_iter_at_offset (b, &start, offset);
  tags = gtk_text_iter_get_tags (&start);
  for (l = tags; l != NULL; l = l->next)
    {
      gboolean foreground;

      g_object_get (l->data, "foreground-set", &foreground, NULL);
      coloured |= foreground;
    }
  g_slist_free (tags);
  return coloured;
}

static void
check_tags (GtkTextBuffer *buffer, gint offset, gboolean coloured,
            GtkTextTag *top)
{
  GtkTextIter start, end;
  GSList *tags, *l;
  GtkTextTag *foreground = NULL;

  gtk_text_buffer_get_bounds (buffer, &start, &end);
  gtk_source_buffer_ensure_highlight (GTK_SOURCE_BUFFER (buffer), &start, &end);
  gtk_text_buffer_get_iter_at_offset (buffer, &start, offset);
  tags = gtk_text_iter_get_tags (&start);
  for (l = tags; l != NULL; l = l->next)
    {
      gboolean set;

      g_object_get (l->data, "foreground-set", &set, NULL);
      if (set)
        foreground = l->data;
    }
  CHECK ((foreground != NULL) == coloured);
  if (top != NULL)
    CHECK (foreground == top);
  g_slist_free (tags);
}

static void
check_syntax (const gchar *language, gint coloured_offset, gboolean enabled)
{
  GtkSourceBuffer *b = GTK_SOURCE_BUFFER (buffer ());
  GtkSourceView *view = GTK_SOURCE_VIEW (editor_get_view (editor ()));

  CHECK (g_str_equal (syntax_label (buffer ()), language));
  CHECK (window_says (language));
  CHECK (gtk_source_buffer_get_highlight_syntax (b) == enabled);
  CHECK (syntax_has_colour (buffer (), coloured_offset) == enabled);
  CHECK (gtk_source_buffer_get_max_undo_levels (b) == 0);
  CHECK (!gtk_source_buffer_can_undo (b));
  CHECK (gtk_source_buffer_get_highlight_matching_brackets (b));
  CHECK (!gtk_source_view_get_show_line_numbers (view));
  CHECK (!gtk_source_view_get_highlight_current_line (view));
  CHECK (gtk_text_view_get_border_window_size (GTK_TEXT_VIEW (view),
                                               GTK_TEXT_WINDOW_LEFT) > 0);
  CHECK (!gtk_text_buffer_get_modified (buffer ()));
  CHECK (!editor_can_undo (editor ()));
  CHECK (page_has_its_colour ());
  CHECK (pixel_of (GTK_WIDGET (view), 3, -10) == editor_palette ()->gutter);
}

/* Loads, edits, Save As and reload use the same path as the real tabs. */
static void
test_syntax_changes (void)
{
  Document *d = document_new (NULL);
  Editor *e = document_get_editor (d);
  GtkTextBuffer *b = editor_get_buffer (e);
  GtkSourceBuffer *source = GTK_SOURCE_BUFFER (b);
  GtkTextIter start, end;
  gchar *dir = g_dir_make_tmp ("notepad-syntax-XXXXXX", NULL);
  gchar *path = g_build_filename (dir, "renamed.c", NULL);
  GFile *file = g_file_new_for_path (path);
  GFile *json = g_file_new_for_path (json_path);
  gchar *long_line = g_strnfill (SYNTAX_MAX_LINE + 1, 'a');
  gchar *large = g_strnfill (SYNTAX_MAX_BYTES + 1, '\n');
  GError *error = NULL;

  CHECK (document_load (d, json, &error));
  CHECK (error == NULL);
  CHECK (g_str_equal (syntax_label (b), "JSON"));
  editor_replace_text (e, "int main (void) { return 0; }\n");
  CHECK (document_save (d, file, FALSE, &error));
  CHECK (error == NULL);
  CHECK (g_str_equal (syntax_label (b), "C"));
  CHECK (syntax_has_colour (b, 0));
  check_tags (b, 4, FALSE, NULL); /* plain identifier keeps the palette */
  editor_column_select (e, 0, 0, 0, 3);
  check_tags (b, 0, TRUE,
      gtk_text_tag_table_lookup (gtk_text_buffer_get_tag_table (b), "column"));
  editor_set_column_mode (e, FALSE);
  CHECK (!document_is_modified (d));
  gtk_text_buffer_insert_at_cursor (b, "x", -1);
  g_signal_emit_by_name (editor_get_view (e), "undo");
  CHECK (!document_is_modified (d));
  g_signal_emit_by_name (editor_get_view (e), "redo");
  CHECK (document_is_modified (d));
  editor_undo (e);

  /* Large paste disables parsing before the source buffer sees it. */
  gtk_text_buffer_insert_at_cursor (b, large, -1);
  CHECK (!gtk_source_buffer_get_highlight_syntax (source));
  CHECK (gtk_source_buffer_get_language (source) == NULL);
  CHECK (g_str_equal (syntax_label (b), "C (no colours: too long)"));
  editor_undo (e);
  document_apply_settings (d);
  CHECK (gtk_source_buffer_get_highlight_syntax (source));

  CHECK (g_file_set_contents (path, long_line, -1, &error));
  CHECK (document_load (d, file, &error));
  CHECK (!gtk_source_buffer_get_highlight_syntax (source));
  CHECK (gtk_source_buffer_get_language (source) == NULL);
  CHECK (g_str_equal (syntax_label (b), "C (no colours: too long)"));
  CHECK (g_file_set_contents (path, large, -1, &error));
  CHECK (document_load (d, file, &error));
  CHECK (!gtk_source_buffer_get_highlight_syntax (source));
  CHECK (gtk_source_buffer_get_language (source) == NULL);

  CHECK (g_file_set_contents (path, "int value = 42;\n", -1, &error));
  CHECK (document_load (d, file, &error));
  CHECK (syntax_has_colour (b, 0));
  CHECK (!editor_can_undo (e));
  /* Removing a newline can join two safe lines into an unsafe one. */
  long_line[3000] = '\0';
  {
    gchar *two_lines = g_strconcat (long_line, "\n", long_line, NULL);

    editor_set_text (e, two_lines);
    document_apply_settings (d);
    CHECK (gtk_source_buffer_get_highlight_syntax (source));
    gtk_text_buffer_get_iter_at_offset (b, &start, 3000);
    gtk_text_buffer_get_iter_at_offset (b, &end, 3001);
    gtk_text_buffer_delete (b, &start, &end);
    CHECK (!gtk_source_buffer_get_highlight_syntax (source));
    CHECK (gtk_source_buffer_get_language (source) == NULL);
    g_free (two_lines);
  }
  CHECK (error == NULL);
  g_clear_error (&error);
  document_free (d);
  g_object_unref (file);
  g_object_unref (json);
  g_remove (path);
  g_rmdir (dir);
  g_free (path);
  g_free (dir);
  g_free (long_line);
  g_free (large);
}

/* What a person does in the window that asks for new keys. */
static gint keys_step;

static gboolean
press_new_keys (gpointer user_data)
{
  GtkWidget *dialog = NULL, *set;
  GList     *tops = gtk_window_list_toplevels (), *l;

  for (l = tops; l != NULL; l = l->next)
    if (g_strcmp0 (gtk_window_get_title (l->data), "Change Shortcut") == 0)
      dialog = l->data;
  g_list_free (tops);
  if (dialog == NULL)
    return G_SOURCE_REMOVE;
  set = gtk_dialog_get_widget_for_response (GTK_DIALOG (dialog),
                                            GTK_RESPONSE_OK);
  switch (++keys_step)
    {
    case 1:
      send_key (dialog, GDK_KEY_k, 0);
      CHECK (!gtk_widget_get_sensitive (set));
      return G_SOURCE_CONTINUE;
    case 2:
      send_key (dialog, GDK_KEY_s, GDK_CONTROL_MASK);
      CHECK (gtk_widget_get_sensitive (set));
      CHECK (find_widget (dialog, is_label_saying,
                          "Now it is “Save”, which will be left without it."));
      snapshot_of (dialog, "31a-new-keys.png");
      return G_SOURCE_CONTINUE;
    default:
      gtk_dialog_response (GTK_DIALOG (dialog), GTK_RESPONSE_OK);
      return G_SOURCE_REMOVE;
    }
}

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
    case 1:     /* a file just opened: one document, no tab bar */
      /* The program comes with the light page also in a dark window: the
       * steps below are about the dark page, and ask for it. */
      CHECK (settings_get ()->light_page);
      app_toggle ("light-page", FALSE);
      CHECK (!settings_get ()->activity_log);
      check_activity_off ();
      CHECK (toolbar_icons_found ());
      CHECK (toolbar_seen_in_white ());
      /* The desktop's icons; Manzolo is not installed here, so it is not
       * offered, and asking for it changes nothing. */
      {
        gchar *icons = icon_theme_name ();

        CHECK (!g_action_group_get_action_enabled (G_ACTION_GROUP (app),
                                                   "manzolo-icons"));
        app_toggle ("manzolo-icons", TRUE);
        CHECK (icon_theme_is (icons));
        app_toggle ("manzolo-icons", FALSE);
        g_free (icons);
        desktop_icons = icon_theme_name ();
        /* Installed now: a choice from the next change of look (27). */
        fake_icon_theme ("Manzolo");
        fake_icon_theme ("Manzolo-Dark");
      }
      CHECK (!gtk_text_buffer_get_modified (buffer ()));
      CHECK (title_starts_with ("sample.txt"));
      CHECK (!win_action_enabled ("undo"));
      CHECK (notepad_window_get_n_documents (window ()) == 1);
      CHECK (!gtk_notebook_get_show_tabs (notebook ()));
      CHECK (window_says ("LF"));
      CHECK (window_says ("UTF-8"));
      /* The position says how much text there is, under the pointer only. */
      {
        gchar *summary = g_strdup_printf (
            "13 lines  ·  64 words  ·  %ld characters\n"
            "Click to go to a line",
            g_utf8_strlen (SAMPLE, -1));

        CHECK (find_widget (window (), has_tooltip, summary) != NULL);
        CHECK (!window_says ("64 words"));
        CHECK (!shown_named ("open-button"));
        g_free (summary);
      }
      /* The rest is there only when it has something to say: typing that
       * writes over, and a character that is not plain to see. */
      {
        GtkWidget   *over = find_widget (window (), is_named,
                                         "overwrite-button");
        GtkWidget   *at = find_widget (window (), is_named, "at-cursor");
        GtkTextView *view = GTK_TEXT_VIEW (
            find_descendant (page (), GTK_TYPE_TEXT_VIEW));
        GtkTextIter  iter;

        CHECK (over != NULL && !gtk_widget_get_visible (over));
        CHECK (at != NULL && !gtk_widget_get_visible (at));
        CHECK (find_widget (window (), is_named, "caps-lock") != NULL);
        CHECK (find_widget (window (), is_named, "num-lock") != NULL);
        /* On "è": the character and its code point. */
        gtk_text_buffer_get_iter_at_offset (
            buffer (), &iter,
            (gint) g_utf8_pointer_to_offset (SAMPLE, strstr (SAMPLE, "è")));
        gtk_text_buffer_place_cursor (buffer (), &iter);
        CHECK (gtk_widget_get_visible (at));
        CHECK (window_says ("è  U+00E8"));
        /* Writing over: said, and a click goes back to inserting. */
        gtk_text_view_set_overwrite (view, TRUE);
        gtk_text_buffer_get_start_iter (buffer (), &iter);
        gtk_text_buffer_place_cursor (buffer (), &iter);
        CHECK (!gtk_widget_get_visible (at));
        CHECK (gtk_widget_get_visible (over));
        gtk_button_clicked (GTK_BUTTON (over));
        CHECK (!gtk_text_view_get_overwrite (view));
        CHECK (!gtk_widget_get_visible (over));
      }
      snapshot ("01-opened.png");
      break;

    case 2:     /* typing marks the document and enables undo */
      /* Light, though the desktop's theme is dark (see main). */
      CHECK (window_is_white_at_top ());
      /* The page: soft, not white; numbers on a grey of their own; the
       * text and the selected text easy to read. */
      {
        const Palette *p = editor_palette ();
        GtkWidget           *view = find_descendant (page (),
                                                     GTK_TYPE_TEXT_VIEW);

        CHECK (page_has_its_colour ());
        CHECK (p->page != 0xffffff);
        CHECK (pixel_of (view, 3, -10) == p->gutter);
        CHECK (p->gutter != p->page && p->current_line != p->page);
        CHECK (contrast (p->page, p->text) >= 7.0);
        CHECK (contrast (p->selection, p->selection_text) >= 7.0);
        CHECK (contrast (p->column, p->column_text) >= 7.0);
        CHECK (contrast (p->gutter, p->gutter_text) >= 4.0);
      }
      gtk_text_buffer_get_end_iter (buffer (), &end);
      gtk_text_buffer_place_cursor (buffer (), &end);
      type_text ("aggiunta");
      CHECK (gtk_text_buffer_get_modified (buffer ()));
      CHECK (title_starts_with ("*sample.txt"));
      CHECK (win_action_enabled ("undo"));
      /* The tab says so too: a dot for its ×, a × again under the
       * pointer. */
      CHECK (tab_shows_modified (TRUE, "dot"));
      cross_tab_close (TRUE);
      CHECK (tab_shows_modified (TRUE, "close"));
      cross_tab_close (FALSE);
      CHECK (tab_shows_modified (TRUE, "dot"));
      snapshot ("01b-modified-tab.png");
      break;

    case 3:     /* undo brings back the saved text: no longer modified */
      win_action ("undo");
      CHECK (!gtk_text_buffer_get_modified (buffer ()));
      CHECK (title_starts_with ("sample.txt"));
      CHECK (tab_shows_modified (FALSE, "close"));
      CHECK (win_action_enabled ("redo"));
      CHECK (text_is (SAMPLE));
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
      check_search_options ();
      /* Moving the highlight around must not count as an edit. */
      CHECK (!gtk_text_buffer_get_modified (buffer ()));
      snapshot ("02-search.png");
      break;

    case 6:     /* Ctrl+H: the row to replace, then everything at once */
      {
        GtkWidget *bar = find_descendant (window (), GTK_TYPE_TOOLBAR);

        /* The bar of icons is there, and its Replace runs the action. */
        CHECK (bar != NULL && gtk_widget_get_mapped (bar));
        CHECK (gtk_toolbar_get_n_items (GTK_TOOLBAR (bar)) == 17);
        CHECK (g_strcmp0 (gtk_actionable_get_action_name (GTK_ACTIONABLE (
                   gtk_toolbar_get_nth_item (GTK_TOOLBAR (bar), 12))),
                   "win.replace") == 0);
      }
      CHECK (has_accel ("win.replace", "<Primary>h"));
      CHECK (has_accel ("win.hex-view", "<Shift><Primary>h"));
      CHECK (!has_accel ("win.hex-view", "<Primary>h"));
      win_action ("replace");
      {
        GtkWidget *entry = find_descendant (window (), GTK_TYPE_SEARCH_ENTRY);
        GtkWidget *replace_all = find_widget (window (), is_button_labelled,
                                              "Replace _All");
        GtkWidget *replace = find_widget (window (), is_button_labelled,
                                          "_Replace");

        CHECK (replace_all != NULL && gtk_widget_get_mapped (replace_all));
        CHECK (replace != NULL);
        /* The two rows line up: the boxes one above the other and as wide
         * as each other, and so the two things beside each of them. */
        {
          GtkWidget    *with = find_widget (window (),
                                            is_entry_with_placeholder,
                                            "Replace with");
          GtkWidget    *options = gtk_widget_get_parent (
              find_widget (window (), is_named, "match-case"));
          GtkAllocation find_at, with_at, options_at, replace_at, all_at;
          GtkAllocation arrows_at = { 0, 0, 0, 0 };
          GList        *cells, *l;

          wait_ms (200);
          CHECK (with != NULL && gtk_widget_get_mapped (with));
          gtk_widget_get_allocation (entry, &find_at);
          gtk_widget_get_allocation (with, &with_at);
          gtk_widget_get_allocation (options, &options_at);
          gtk_widget_get_allocation (replace, &replace_at);
          gtk_widget_get_allocation (replace_all, &all_at);
          /* The arrows: what is on the row of the find box, right after
           * the options. */
          cells = gtk_container_get_children (
              GTK_CONTAINER (gtk_widget_get_parent (entry)));
          for (l = cells; l != NULL; l = l->next)
            {
              GtkAllocation at;

              gtk_widget_get_allocation (l->data, &at);
              if (at.y == options_at.y && at.x > options_at.x &&
                  (arrows_at.width == 0 || at.x < arrows_at.x))
                arrows_at = at;
            }
          g_list_free (cells);
          CHECK (find_at.x == with_at.x && find_at.width == with_at.width);
          CHECK (with_at.y > find_at.y);
          CHECK (options_at.x == replace_at.x &&
                 options_at.width == replace_at.width);
          CHECK (arrows_at.x == all_at.x && arrows_at.width == all_at.width);
          CHECK (replace_at.x > with_at.x + with_at.width);
          CHECK (all_at.x > replace_at.x + replace_at.width);
        }
        gtk_entry_set_text (GTK_ENTRY (entry), "testo");
        gtk_entry_set_text (GTK_ENTRY (gtk_window_get_focus (
                                GTK_WINDOW (window ()))), "TESTO");
        gtk_button_clicked (GTK_BUTTON (replace_all));
        CHECK (window_says ("Replaced 5 matches"));
        {
          gchar *text = buffer_text (buffer ());

          CHECK (strstr (text, "testo") == NULL);
          CHECK (strstr (text, "trova il TESTO\n") != NULL);
          g_free (text);
        }
        snapshot ("02b-replace.png");
      }
      break;

    case 7:     /* back in the text, undone in one step; Ctrl+F hides the
                 * row again */
      gtk_widget_grab_focus (find_descendant (page (), GTK_TYPE_TEXT_VIEW));
      win_action ("undo");
      CHECK (text_is (SAMPLE));
      CHECK (!gtk_text_buffer_get_modified (buffer ()));
      win_action ("find");
      CHECK (!gtk_widget_get_mapped (find_widget (window (), is_button_labelled,
                                                  "Replace _All")));
      CHECK (!gtk_widget_get_mapped (find_widget (window (), is_button_labelled,
                                                  "_Replace")));
      CHECK (!gtk_widget_get_mapped (find_widget (window (),
                                                  is_entry_with_placeholder,
                                                  "Replace with")));
      gtk_search_bar_set_search_mode (
          GTK_SEARCH_BAR (find_descendant (window (), GTK_TYPE_SEARCH_BAR)),
          FALSE);
      break;

    case 8:     /* Alt+drag: a column selection, copied as a block */
      {
        GtkWidget *view = find_descendant (page (), GTK_TYPE_TEXT_VIEW);
        Editor    *e = g_object_get_data (G_OBJECT (view), "manzolo-editor");
        gchar     *text;

        gtk_widget_grab_focus (view);
        send_button (view, GDK_BUTTON_PRESS, 0, 0, GDK_MOD1_MASK);
        send_motion (view, 1, 7, GDK_MOD1_MASK | GDK_BUTTON1_MASK);
        send_button (view, GDK_BUTTON_RELEASE, 1, 7,
                     GDK_MOD1_MASK | GDK_BUTTON1_MASK);
        CHECK (editor_column_active (e));
        text = editor_column_get_text (e);
        CHECK (g_strcmp0 (text, "Manzolo\n=======") == 0);
        g_free (text);
        /* The ordinary selection is not what is copied. */
        win_action ("copy");
        text = gtk_clipboard_wait_for_text (
            gtk_widget_get_clipboard (view, GDK_SELECTION_CLIPBOARD));
        CHECK (g_strcmp0 (text, "Manzolo\n=======") == 0);
        g_free (text);
        snapshot ("02c-column.png");
      }
      break;

    case 9:     /* typing goes on every line, Backspace too; undo; Esc ends it */
      {
        GtkWidget *view = find_descendant (page (), GTK_TYPE_TEXT_VIEW);
        Editor    *e = g_object_get_data (G_OBJECT (view), "manzolo-editor");

        /* Shift first, as for any capital letter: the block stays. */
        send_key (view, GDK_KEY_Shift_L, 0);
        send_key (view, GDK_KEY_X, GDK_SHIFT_MASK);
        send_key (view, GDK_KEY_Y, GDK_SHIFT_MASK);
        CHECK (g_str_has_prefix (buffer_text_static (), "XY Notepad\nXY========\n"));
        send_key (view, GDK_KEY_BackSpace, 0);
        CHECK (g_str_has_prefix (buffer_text_static (), "X Notepad\nX========\n"));
        CHECK (editor_column_active (e));
        /* Paste a block: one line each. */
        editor_column_paste (e, "1\n2\n");
        CHECK (g_str_has_prefix (buffer_text_static (), "X1 Notepad\nX2========\n"));
        send_key (view, GDK_KEY_Escape, 0);
        CHECK (!editor_column_active (e));
        win_action ("undo");
        win_action ("undo");
        win_action ("undo");
        win_action ("undo");
        CHECK (text_is (SAMPLE));
        /* Alt+Shift+arrows, from the keyboard. */
        {
          GtkTextIter top;

          gtk_text_buffer_get_start_iter (buffer (), &top);
          gtk_text_buffer_place_cursor (buffer (), &top);
        }
        send_key (view, GDK_KEY_Down, GDK_MOD1_MASK | GDK_SHIFT_MASK);
        send_key (view, GDK_KEY_Right, GDK_MOD1_MASK | GDK_SHIFT_MASK);
        CHECK (editor_column_active (e));
        send_key (view, GDK_KEY_Delete, 0);
        CHECK (g_str_has_prefix (buffer_text_static (), "anzolo Notepad\n==============\n"));
        win_action ("undo");
        CHECK (text_is (SAMPLE));
        CHECK (!gtk_text_buffer_get_modified (buffer ()));
        /* A click without Alt is an ordinary click: it ends the column
         * selection and does not start one. */
        send_key (view, GDK_KEY_Down, GDK_MOD1_MASK | GDK_SHIFT_MASK);
        CHECK (editor_column_active (e));
        send_button (view, GDK_BUTTON_PRESS, 3, 2, 0);
        send_button (view, GDK_BUTTON_RELEASE, 3, 2, 0);
        CHECK (!editor_column_active (e));
      }
      break;

    case 10:    /* column mode: a plain drag selects columns, and the block
                 * shows past the end of short lines */
      {
        GtkWidget *view = find_descendant (page (), GTK_TYPE_TEXT_VIEW);
        Editor    *e = g_object_get_data (G_OBJECT (view), "manzolo-editor");
        gchar     *text;
        gint       x, y;

        g_action_group_change_action_state (G_ACTION_GROUP (window ()),
                                            "column-mode",
                                            g_variant_new_boolean (TRUE));
        send_button (view, GDK_BUTTON_PRESS, 1, 2, 0);
        send_motion (view, 3, 5, GDK_BUTTON1_MASK);
        send_button (view, GDK_BUTTON_RELEASE, 3, 5, GDK_BUTTON1_MASK);
        CHECK (editor_column_active (e));
        text = editor_column_get_text (e);
        CHECK (g_strcmp0 (text, "===\n\n ed") == 0);
        g_free (text);
        /* The empty line counts as a line of the block. */
        CHECK (window_says_at_end ("·  6 selected, 3 lines"));
        /* Line 2 is empty: the block is drawn there all the same. */
        widget_point_of (view, 2, 1, 3, &x, &y);
        CHECK (pixel_of (view, x, y) == editor_palette ()->column);
        widget_point_of (view, 2, 1, 7, &x, &y);
        CHECK (pixel_of (view, x, y) != editor_palette ()->column);
        snapshot ("02d-column-mode.png");
        /* Shift+Down grows it, as Alt+Shift+Down does. */
        send_key (view, GDK_KEY_Down, GDK_SHIFT_MASK);
        text = editor_column_get_text (e);
        CHECK (g_strcmp0 (text, "===\n\n ed\n") == 0);
        g_free (text);
        CHECK (window_says_at_end ("·  6 selected, 4 lines"));
      }
      break;

    case 11:    /* column mode off: a plain drag is a plain drag again */
      {
        GtkWidget *view = find_descendant (page (), GTK_TYPE_TEXT_VIEW);
        Editor    *e = g_object_get_data (G_OBJECT (view), "manzolo-editor");

        g_action_group_change_action_state (G_ACTION_GROUP (window ()),
                                            "column-mode",
                                            g_variant_new_boolean (FALSE));
        CHECK (!editor_column_active (e));
        CHECK (!window_says_at_end ("lines"));
        send_button (view, GDK_BUTTON_PRESS, 1, 2, 0);
        send_motion (view, 3, 5, GDK_BUTTON1_MASK);
        send_button (view, GDK_BUTTON_RELEASE, 3, 5, GDK_BUTTON1_MASK);
        CHECK (!editor_column_active (e));
        /* "=============\n\nUn ed": 13 + 1 + 1 + 5 characters. */
        CHECK (window_says_at_end ("·  20 selected, 3 lines"));
      }
      break;

    case 12:    /* a line break selected: Ctrl+H takes it as ↵, and replaces
                 * it; Esc closes the bar from its box and from the text */
      {
        GtkWidget  *view = find_descendant (page (), GTK_TYPE_TEXT_VIEW);
        Editor     *e = g_object_get_data (G_OBJECT (view), "manzolo-editor");
        GtkWidget  *entry, *replace_entry;
        GtkTextIter start, end;

        gtk_text_buffer_get_iter_at_line_offset (buffer (), &start, 0, 8);
        gtk_text_buffer_get_iter_at_line_offset (buffer (), &end, 1, 3);
        gtk_text_buffer_select_range (buffer (), &start, &end);
        CHECK (window_says_at_end ("·  11 selected, 2 lines"));
        win_action ("replace");
        entry = find_descendant (window (), GTK_TYPE_SEARCH_ENTRY);
        CHECK (g_strcmp0 (gtk_entry_get_text (GTK_ENTRY (entry)),
                          "Notepad↵===") == 0);
        /* The focus is in the box to replace with: "X", then a tab by
         * Ctrl+Shift+Enter. */
        replace_entry = gtk_window_get_focus (GTK_WINDOW (window ()));
        gtk_entry_set_text (GTK_ENTRY (replace_entry), "X");
        gtk_editable_set_position (GTK_EDITABLE (replace_entry), -1);
        send_key (replace_entry, GDK_KEY_Return,
                  GDK_CONTROL_MASK | GDK_SHIFT_MASK);
        CHECK (g_strcmp0 (gtk_entry_get_text (GTK_ENTRY (replace_entry)),
                          "X⇥") == 0);
        gtk_button_clicked (GTK_BUTTON (find_widget (window (),
                                                     is_button_labelled,
                                                     "Replace _All")));
        CHECK (g_str_has_prefix (buffer_text_static (),
                                 "Manzolo X\t============\n\n"));
        snapshot ("02e-replace-line-break.png");

        send_window_key (GDK_KEY_Escape);
        CHECK (!search_bar_open_now ());
        win_action ("undo");
        CHECK (text_is (SAMPLE));
        CHECK (!gtk_text_buffer_get_modified (buffer ()));

        /* Esc in the text closes it too, but a column selection there
         * takes the first Esc. */
        win_action ("find");
        gtk_widget_grab_focus (view);
        editor_column_select (e, 0, 0, 1, 2);
        send_window_key (GDK_KEY_Escape);
        CHECK (!editor_column_active (e));
        CHECK (search_bar_open_now ());
        send_window_key (GDK_KEY_Escape);
        CHECK (!search_bar_open_now ());
      }
      break;

    case 13:    /* the session: kept, and opened again in a new window */
      {
        GtkWidget  *main_window = window ();
        GtkWidget  *again, *view;
        gchar      *dir = session_default_dir ();
        Session    *session;
        GtkNotebook *tabs;
        GtkTextBuffer *kept;
        GtkTextIter  s0, e0;
        gchar       *text;

        /* A file changed and not saved, and a document never saved. */
        gtk_text_buffer_get_start_iter (buffer (), &s0);
        gtk_text_buffer_insert (buffer (), &s0, "Changed: ", -1);
        win_action ("new");
        gtk_text_buffer_insert_at_cursor (buffer (), "kept\tacross restarts\n",
                                          -1);
        /* The file in front, though it is not the last tab. */
        gtk_notebook_set_current_page (notebook (), 0);
        notepad_session_save_now (app);
        session = session_load (dir);
        CHECK (session->tabs->len == 2);
        CHECK (session->current == 0);
        CHECK (g_str_has_suffix (
            ((SessionTab *) g_ptr_array_index (session->tabs, 0))->path,
            "sample.txt"));
        CHECK (g_str_has_prefix (
            ((SessionTab *) g_ptr_array_index (session->tabs, 0))->text,
            "Changed: Manzolo Notepad\n"));
        CHECK (g_strcmp0 (((SessionTab *) g_ptr_array_index (session->tabs,
                                                             1))->text,
                          "kept\tacross restarts\n") == 0);
        session_free (session);
        g_free (dir);

        again = notepad_window_new (app);
        CHECK (notepad_window_restore_session (again) == 2);
        CHECK (notepad_window_get_n_documents (again) == 2);
        tabs = GTK_NOTEBOOK (find_descendant (again, GTK_TYPE_NOTEBOOK));
        CHECK (gtk_notebook_get_current_page (tabs) == 0);
        view = find_descendant (gtk_notebook_get_nth_page (tabs, 1),
                                GTK_TYPE_TEXT_VIEW);
        kept = gtk_text_view_get_buffer (GTK_TEXT_VIEW (view));
        gtk_text_buffer_get_bounds (kept, &s0, &e0);
        text = gtk_text_buffer_get_text (kept, &s0, &e0, TRUE);
        CHECK (g_strcmp0 (text, "kept\tacross restarts\n") == 0);
        g_free (text);
        /* Still a document to save: kept is not saved. */
        CHECK (gtk_text_buffer_get_modified (kept));
        /* The file opens with its changes, still to be saved; undo goes
         * back to what the file has. */
        view = find_descendant (gtk_notebook_get_nth_page (tabs, 0),
                                GTK_TYPE_TEXT_VIEW);
        kept = gtk_text_view_get_buffer (GTK_TEXT_VIEW (view));
        CHECK (gtk_text_buffer_get_modified (kept));
        gtk_text_buffer_get_bounds (kept, &s0, &e0);
        text = gtk_text_buffer_get_text (kept, &s0, &e0, TRUE);
        CHECK (g_str_has_prefix (text, "Changed: Manzolo"));
        g_free (text);
        /* The cursor where it was: after what was typed in the new tab. */
        CHECK (cursor_offset_of (gtk_notebook_get_nth_page (tabs, 1)) ==
               (gint) g_utf8_strlen ("kept\tacross restarts\n", -1));
        gtk_widget_destroy (again);

        /* Preferences, "Reopen files where they were left" off: the tabs
         * of the session come back at their start. */
        settings_get ()->reopen_where_left = FALSE;
        again = notepad_window_new (app);
        CHECK (notepad_window_restore_session (again) == 2);
        tabs = GTK_NOTEBOOK (find_descendant (again, GTK_TYPE_NOTEBOOK));
        CHECK (cursor_offset_of (gtk_notebook_get_nth_page (tabs, 1)) == 0);
        gtk_widget_destroy (again);
        settings_get ()->reopen_where_left = TRUE;
        gtk_window_present (GTK_WINDOW (main_window));

        /* Closing the tab is the user's choice: it asks, and the session
         * forgets the tab. */
        gtk_notebook_set_current_page (notebook (), 1);
        click_later ("_Don't Save");
        win_action ("close-tab");
        CHECK (notepad_window_get_n_documents (window ()) == 1);
        win_action ("undo");
        CHECK (text_is (SAMPLE));
        CHECK (!gtk_text_buffer_get_modified (buffer ()));
        notepad_session_save_now (app);
        dir = session_default_dir ();
        session = session_load (dir);
        CHECK (session->tabs->len == 1);
        /* As on disk again: only its name is kept, not its text. */
        CHECK (((SessionTab *) g_ptr_array_index (session->tabs, 0))->text
               == NULL);
        session_free (session);

        /* An empty new tab is nothing to keep. */
        win_action ("new");
        notepad_session_save_now (app);
        session = session_load (dir);
        CHECK (session->tabs->len == 1);
        session_free (session);
        win_action ("close-tab");
        CHECK (notepad_window_get_n_documents (window ()) == 1);
        g_free (dir);
      }
      break;

    case 14:     /* a second file opens in a tab; this one is from Windows */
      check_go_to_line ();
      check_save_all ();
      check_nothing_is_lost ();
      check_hex_leaves_the_text ();
      app_toggle ("line-endings", TRUE);
      open_file (windows_path);
      CHECK (notepad_window_get_n_documents (window ()) == 2);
      CHECK (gtk_notebook_get_show_tabs (notebook ()));
      CHECK (title_starts_with ("windows.txt"));
      CHECK (text_is (WINDOWS));
      CHECK (window_says ("CRLF"));
      snapshot ("03-tabs-line-endings.png");
      {
        GtkWidget  *view = find_descendant (page (), GTK_TYPE_TEXT_VIEW);
        GtkTextIter at;

        /* The space of "seconda riga" shows as a dot, and only then. */
        CHECK (cell_has_ink (view, 1, 7));
        app_toggle ("line-endings", FALSE);
        CHECK (!cell_has_ink (view, 1, 7));
        app_toggle ("line-endings", TRUE);
        /* A tab shows too. */
        gtk_text_buffer_get_iter_at_line (buffer (), &at, 2);
        gtk_text_buffer_insert (buffer (), &at, "\t", -1);
        CHECK (cell_has_ink (view, 2, 0));
        win_action ("undo");
        CHECK (text_is (WINDOWS));
      }
      break;

    case 15:     /* its line endings converted, as an edit that can be undone */
      win_action ("convert-lf");
      CHECK (text_is (WINDOWS_AS_UNIX));
      CHECK (gtk_text_buffer_get_modified (buffer ()));
      CHECK (window_says ("LF"));
      win_action ("undo");
      CHECK (text_is (WINDOWS));
      CHECK (!gtk_text_buffer_get_modified (buffer ()));
      CHECK (window_says ("CRLF"));
      break;

    case 16:     /* the hexadecimal view: the bytes, written over one by one */
      win_toggle ("hex-view", TRUE);
      CHECK (shown_text_starts_with (
          "00000000  70 72 69 6d 61 20 72 69  67 61 0d 0a 73 65 63 6f  "
          "|prima riga..seco|\n"));
      CHECK (!win_action_enabled ("cut"));
      CHECK (!win_action_enabled ("paste"));
      CHECK (!win_action_enabled ("find"));
      CHECK (win_action_enabled ("copy"));
      CHECK (window_says ("Hexadecimal"));
      /* Two digits on a byte write it: "p" (70) becomes "P" (50), in the
       * dump and in the text, and the cursor is on the next byte. The
       * first digit alone writes nothing. */
      select_in_shown (0, 10, 0, 10);
      CHECK (window_says ("Offset 0  ·  0x70  ·  112"));
      CHECK (!win_action_enabled ("undo"));
      send_key (shown_view (), GDK_KEY_5, 0);
      CHECK (shown_text_starts_with ("00000000  50 72 "));
      CHECK (text_is (WINDOWS));
      send_key (shown_view (), GDK_KEY_0, 0);
      CHECK (shown_text_starts_with (
          "00000000  50 72 69 6d 61 20 72 69  67 61 0d 0a 73 65 63 6f  "
          "|Prima riga..seco|\n"));
      CHECK (g_str_has_prefix (buffer_text_static (), "Prima riga\r\n"));
      CHECK (gtk_text_buffer_get_modified (buffer ()));
      CHECK (window_says ("Offset 1  ·  0x72  ·  114"));
      CHECK (win_action_enabled ("undo"));
      /* A first digit left there is forgotten when the cursor goes. */
      send_key (shown_view (), GDK_KEY_4, 0);
      CHECK (shown_text_starts_with ("00000000  50 42 "));
      select_in_shown (0, 13, 0, 13);
      CHECK (shown_text_starts_with ("00000000  50 72 "));
      /* On the right a character writes its byte. */
      select_in_shown (0, 62, 0, 62);
      send_key (shown_view (), GDK_KEY_R, GDK_SHIFT_MASK);
      CHECK (shown_text_starts_with ("00000000  50 52 69 "));
      CHECK (g_str_has_prefix (buffer_text_static (), "PRima riga\r\n"));
      /* A byte that would make the text no longer UTF-8 is not written,
       * and the window says so. */
      select_in_shown (0, 16, 0, 16);
      send_key (shown_view (), GDK_KEY_f, 0);
      send_key (shown_view (), GDK_KEY_f, 0);
      CHECK (shown_text_starts_with ("00000000  50 52 69 "));
      CHECK (g_str_has_prefix (buffer_text_static (), "PRima riga\r\n"));
      CHECK (window_says ("Not written: with this byte the text would no "
                          "longer be UTF-8"));
      /* Nothing is added or removed: Backspace, Delete, a paste. */
      send_key (shown_view (), GDK_KEY_BackSpace, 0);
      send_key (shown_view (), GDK_KEY_Delete, 0);
      gtk_text_buffer_insert_at_cursor (shown_buffer (), "zz", -1);
      CHECK (shown_text_starts_with ("00000000  50 52 69 6d 61 20 72 69  "));
      /* Undo and redo, a byte at a time. */
      win_action ("undo");
      CHECK (shown_text_starts_with ("00000000  50 72 69 "));
      CHECK (win_action_enabled ("redo"));
      win_action ("redo");
      CHECK (shown_text_starts_with ("00000000  50 52 69 "));
      win_action ("undo");
      win_action ("undo");
      CHECK (!win_action_enabled ("undo"));
      CHECK (shown_text_starts_with (
          "00000000  70 72 69 6d 61 20 72 69  67 61 0d 0a 73 65 63 6f  "
          "|prima riga..seco|\n"));
      CHECK (text_is (WINDOWS));
      /* Undone, the text is the file again: nothing to save. */
      CHECK (!gtk_text_buffer_get_modified (buffer ()));
      /* Saving keeps the steps: a byte written and saved can be undone,
       * and then the text differs from the file. */
      select_in_shown (0, 10, 0, 10);
      send_key (shown_view (), GDK_KEY_5, 0);
      send_key (shown_view (), GDK_KEY_0, 0);
      win_action ("save");
      CHECK (first_byte_of (windows_path) == 0x50);
      CHECK (!gtk_text_buffer_get_modified (buffer ()));
      CHECK (shown_text_starts_with ("00000000  50 72 69 "));
      CHECK (win_action_enabled ("undo"));
      win_action ("undo");
      CHECK (gtk_text_buffer_get_modified (buffer ()));
      CHECK (win_action_enabled ("redo"));
      win_action ("save");
      CHECK (file_contains (windows_path, WINDOWS));
      CHECK (!gtk_text_buffer_get_modified (buffer ()));
      /* The text changes behind the dump (a formatter that ends late): the
       * dump follows, and a byte written after does not bring the old
       * text back. */
      {
        GtkTextIter at;

        gtk_text_buffer_get_start_iter (buffer (), &at);
        gtk_text_buffer_begin_user_action (buffer ());
        gtk_text_buffer_insert (buffer (), &at, "XY", -1);
        gtk_text_buffer_end_user_action (buffer ());
        CHECK (shown_text_starts_with ("00000000  58 59 70 72 69 "));
        select_in_shown (0, 10, 0, 10);
        send_key (shown_view (), GDK_KEY_7, 0);
        send_key (shown_view (), GDK_KEY_8, 0);
        CHECK (shown_text_starts_with ("00000000  78 59 70 72 69 "));
        CHECK (g_str_has_prefix (buffer_text_static (), "xYprima riga\r\n"));
        win_action ("undo");
        CHECK (g_str_has_prefix (buffer_text_static (), "XYprima riga\r\n"));
        win_action ("undo");
        CHECK (text_is (WINDOWS));
        CHECK (shown_text_starts_with ("00000000  70 72 69 6d "));
        CHECK (!gtk_text_buffer_get_modified (buffer ()));
      }
      /* A replace bar open from before must not change the hidden text. */
      CHECK (!gtk_widget_get_sensitive (
          find_widget (window (), is_button_labelled, "Replace _All")));
      /* "riga" selected among the characters: bytes 6 to 9. Their digits
       * are marked, and only theirs. */
      select_in_shown (0, 67, 0, 71);
      CHECK (!shown_has_twin (0, 25));        /* byte 5 */
      CHECK (shown_has_twin (0, 28));         /* byte 6 */
      CHECK (shown_has_twin (0, 39));         /* byte 9, after the gap */
      CHECK (!shown_has_twin (0, 41));        /* byte 10 */
      /* And the other way round: the digits of "0d 0a", their characters. */
      select_in_shown (0, 41, 0, 46);
      CHECK (!shown_has_twin (0, 70));
      CHECK (shown_has_twin (0, 71));
      CHECK (shown_has_twin (0, 72));
      CHECK (!shown_has_twin (0, 73));
      snapshot ("04-hex-view.png");
      break;

    case 17:     /* back to the text; a file already open is not opened twice */
      win_toggle ("hex-view", FALSE);
      CHECK (shown_text_starts_with ("prima riga\r\n"));
      /* The bytes written over were steps of the text's own history, and
       * were undone there: the text is the file, with nothing to undo. */
      CHECK (!win_action_enabled ("undo"));
      CHECK (text_is (WINDOWS));
      CHECK (!gtk_text_buffer_get_modified (buffer ()));
      CHECK (win_action_enabled ("redo"));
      CHECK (win_action_enabled ("cut"));
      open_file (sample_path);
      CHECK (notepad_window_get_n_documents (window ()) == 2);
      CHECK (title_starts_with ("sample.txt"));
      break;

    case 18:    /* another program changes the file: the window notices */
      CHECK (!gtk_widget_get_visible (info_bar ()));
      write_as_another_program (sample_path, CHANGED);
      notepad_window_check_disk (window ());
      CHECK (gtk_widget_get_visible (info_bar ()));
      CHECK (text_is (SAMPLE));     /* nothing is reloaded without asking */
      snapshot ("05-changed-on-disk.png");
      break;

    case 19:    /* "Ricarica" in the bar */
      gtk_info_bar_response (GTK_INFO_BAR (info_bar ()), GTK_RESPONSE_ACCEPT);
      CHECK (text_is (CHANGED));
      CHECK (!gtk_text_buffer_get_modified (buffer ()));
      CHECK (!gtk_widget_get_visible (info_bar ()));
      break;

    case 20:    /* saving over a file changed meanwhile: asked, and refused */
      type_text ("Modifica mia. ");
      write_as_another_program (sample_path, OTHER);
      click_later ("_Cancel");
      win_action ("save");
      CHECK (question_was_about ("was changed by another program"));
      CHECK (file_contains (sample_path, OTHER));
      CHECK (gtk_text_buffer_get_modified (buffer ()));
      break;

    case 21:    /* the same, and this time the user wants their own text */
      click_later ("_Overwrite");
      win_action ("save");
      CHECK (question_was_about ("was changed by another program"));
      {
        gchar *text = buffer_text (buffer ());

        CHECK (strstr (text, "Modifica mia. ") != NULL);
        CHECK (file_contains (sample_path, text));
        g_free (text);
      }
      CHECK (!gtk_text_buffer_get_modified (buffer ()));
      CHECK (!gtk_widget_get_visible (info_bar ()));

      /* The file is deleted under the editor: the bar says so and offers
       * to save. */
      CHECK (g_remove (sample_path) == 0);
      notepad_window_check_disk (window ());
      CHECK (gtk_widget_get_visible (info_bar ()));
      CHECK (window_says_at_end ("where it was."));
      snapshot ("05b-gone-from-disk.png");
      break;

    case 22:    /* "Ignore" is not asked again, until the file is back */
      {
        gchar *text = buffer_text (buffer ());

        gtk_info_bar_response (GTK_INFO_BAR (info_bar ()),
                               GTK_RESPONSE_REJECT);
        notepad_window_check_disk (window ());
        CHECK (!gtk_widget_get_visible (info_bar ()));
        win_action ("save");                      /* back on disk */
        CHECK (file_contains (sample_path, text));
        notepad_window_check_disk (window ());
        CHECK (!gtk_widget_get_visible (info_bar ()));
        CHECK (g_remove (sample_path) == 0);      /* gone again: asked again */
        notepad_window_check_disk (window ());
        CHECK (gtk_widget_get_visible (info_bar ()));
        gtk_info_bar_response (GTK_INFO_BAR (info_bar ()),
                               GTK_RESPONSE_APPLY);   /* "Save" in the bar */
        CHECK (file_contains (sample_path, text));
        CHECK (!gtk_widget_get_visible (info_bar ()));
        notepad_window_check_disk (window ());
        CHECK (!gtk_widget_get_visible (info_bar ()));
        g_free (text);
      }
      break;

    case 23:    /* once more, and the user takes the other program's text */
      type_text ("Ancora io. ");
      write_as_another_program (sample_path, OTHER);
      click_later ("_Reload from Disk");
      win_action ("save");
      CHECK (file_contains (sample_path, OTHER));
      CHECK (text_is (OTHER));
      CHECK (!gtk_text_buffer_get_modified (buffer ()));
      break;

    case 24:    /* a save with nothing in the way asks nothing */
      type_text ("In pace. ");
      win_action ("save");
      CHECK (!gtk_text_buffer_get_modified (buffer ()));
      {
        gchar *text = buffer_text (buffer ());

        CHECK (file_contains (sample_path, text));
        g_free (text);
      }
      break;

    case 25:    /* a file that did not exist, and now does: not ours */
      open_file (new_path);
      CHECK (notepad_window_get_n_documents (window ()) == 3);
      CHECK (title_starts_with ("nuovo.txt"));
      type_text ("Il mio file nuovo.");
      write_as_another_program (new_path, OTHER);
      click_later ("_Cancel");
      win_action ("save");
      CHECK (question_was_about ("was changed by another program"));
      CHECK (file_contains (new_path, OTHER));
      CHECK (gtk_text_buffer_get_modified (buffer ()));
      click_later ("_Don't Save");
      win_action ("close-tab");
      CHECK (notepad_window_get_n_documents (window ()) == 2);
      break;

    case 26:    /* a binary file: hexadecimal only, its bytes written over */
      open_file (binary_path);
      CHECK (notepad_window_get_n_documents (window ()) == 3);
      CHECK (shown_text_starts_with ("00000000  7f 45 4c 46 00 01 02 20  "));
      CHECK (win_action_enabled ("save"));
      CHECK (win_action_enabled ("save-as"));
      CHECK (!win_action_enabled ("hex-view"));
      CHECK (window_says ("Binary"));
      CHECK (window_says ("Hexadecimal"));
      {
        gchar *size = g_strdup_printf ("%u bytes", (guint) sizeof BINARY - 1);

        CHECK (find_widget (window (), has_tooltip, size) != NULL);
        g_free (size);
      }
      CHECK (title_starts_with ("program.bin"));
      /* A byte written is a change to save: the file has it after, and
       * every other byte as it was. */
      select_in_shown (0, 10, 0, 10);
      send_key (shown_view (), GDK_KEY_4, 0);
      send_key (shown_view (), GDK_KEY_1, 0);
      CHECK (shown_text_starts_with ("00000000  41 45 4c 46 00 01 02 20  "));
      CHECK (title_starts_with ("*program.bin"));
      CHECK (first_byte_of (binary_path) == 0x7f);
      /* Closing asks, as for a text. */
      click_later ("_Cancel");
      win_action ("close-tab");
      CHECK (question_was_about ("Save the changes"));
      CHECK (notepad_window_get_n_documents (window ()) == 3);
      win_action ("save");
      CHECK (title_starts_with ("program.bin"));
      CHECK (first_byte_of (binary_path) == 0x41);
      {
        gchar *contents = NULL;
        gsize  length = 0;

        CHECK (g_file_get_contents (binary_path, &contents, &length, NULL) &&
               length == sizeof BINARY - 1 &&
               memcmp (contents + 1, BINARY + 1, length - 1) == 0);
        g_free (contents);
      }
      /* Undone, it differs from the file again; saved, the file is back. */
      win_action ("undo");
      CHECK (title_starts_with ("*program.bin"));
      win_action ("save");
      CHECK (title_starts_with ("program.bin"));
      CHECK (first_byte_of (binary_path) == 0x7f);
      snapshot ("06-binary.png");
      break;

    case 27:    /* closing tabs: at once if saved, after a question if not */
      win_action ("close-tab");
      CHECK (notepad_window_get_n_documents (window ()) == 2);
      type_text ("da buttare");
      click_later ("_Cancel");
      win_action ("close-tab");
      CHECK (question_was_about ("Save the changes"));
      CHECK (notepad_window_get_n_documents (window ()) == 2);
      click_later ("_Don't Save");
      win_action ("close-tab");
      CHECK (notepad_window_get_n_documents (window ()) == 1);
      CHECK (!gtk_notebook_get_show_tabs (notebook ()));
      break;

    case 28:    /* the "View" toggles */
      /* F11; the check in the menu says what the window is (Broadway
       * has no full screen: the desktop's word is played here). */
      CHECK (has_accel ("win.fullscreen", "F11"));
      CHECK (!win_state ("fullscreen"));
      window_state_says (GDK_WINDOW_STATE_FULLSCREEN);
      CHECK (win_state ("fullscreen"));
      window_state_says (0);
      CHECK (!win_state ("fullscreen"));
      app_toggle ("dark-theme", TRUE);
      /* Manzolo installed: offered, the dark set with the dark theme, the
       * light one without, and back to the desktop's when unticked. */
      CHECK (g_action_group_get_action_enabled (G_ACTION_GROUP (app),
                                                "manzolo-icons"));
      CHECK (icon_theme_is (desktop_icons));        /* not by itself */
      app_toggle ("manzolo-icons", TRUE);
      CHECK (icon_theme_is ("Manzolo-Dark"));
      app_toggle ("dark-theme", FALSE);
      CHECK (icon_theme_is ("Manzolo"));
      app_toggle ("manzolo-icons", FALSE);
      CHECK (icon_theme_is (desktop_icons));
      app_toggle ("dark-theme", TRUE);
      app_toggle ("wrap", TRUE);
      snapshot ("07-dark-wrap.png");
      break;

    case 29:    /* dark menus and bars, and a dark page with them */
      CHECK (page_has_its_colour ());
      CHECK (!window_is_white_at_top ());
      CHECK (palette_is_dark (editor_palette ()));
      check_changes_on_the_page ();
      /* With a light cursor on it, a dark one on the light page. */
      CHECK (caret_shows ());
      app_toggle ("dark-theme", FALSE);
      wait_ms (100);
      CHECK (!palette_is_dark (editor_palette ()));
      CHECK (caret_shows ());
      app_toggle ("dark-theme", TRUE);
      wait_ms (100);
      app_toggle ("line-numbers", FALSE);
      app_toggle ("highlight-line", FALSE);
      app_toggle ("line-endings", FALSE);
      g_action_group_activate_action (G_ACTION_GROUP (app), "zoom-in", NULL);
      g_action_group_activate_action (G_ACTION_GROUP (app), "zoom-in", NULL);
      snapshot ("08-plain-zoomed.png");
      break;

    case 30:
      CHECK (!gtk_text_buffer_get_modified (buffer ()));
      break;

    case 31:    /* English, GTK's own words too; the page of shortcuts */
      {
        GList     *tops, *l;
        GtkWidget *page_of_keys = NULL;

        CHECK (g_strcmp0 (g_getenv ("LANGUAGE"), "en") == 0);
        /* Italian on an Italian system without it. */
        CHECK (g_strcmp0 (g_dgettext ("gtk30", "_Cancel"), "_Cancel") == 0);
        /* F1, through the window as the key comes: what the shortcuts say. */
        gtk_widget_grab_focus (find_descendant (page (), GTK_TYPE_TEXT_VIEW));
        {
          gboolean wrap = app_state ("wrap");

          shortcuts_set ("app.wrap", "F1");
          send_window_key (GDK_KEY_F1);
          CHECK (app_state ("wrap") == !wrap);
          app_toggle ("wrap", wrap);
          shortcuts_reset ("app.wrap");
          send_window_key (GDK_KEY_F1);         /* nothing has it */
          CHECK (app_state ("wrap") == wrap);
          shortcuts_reset ("app.shortcuts");
        }
        send_window_key (GDK_KEY_F1);
        tops = gtk_window_list_toplevels ();
        for (l = tops; l != NULL; l = l->next)
          if (g_strcmp0 (gtk_window_get_title (l->data),
                         "Keyboard Shortcuts") == 0)
            page_of_keys = l->data;
        g_list_free (tops);
        CHECK (page_of_keys != NULL);
        if (page_of_keys != NULL)
          {
            GtkWidget *search = find_descendant (page_of_keys,
                                                 GTK_TYPE_SEARCH_ENTRY);
            GtkWidget *list = find_descendant (page_of_keys, GTK_TYPE_LIST_BOX);
            gchar     *kept = g_build_filename (g_get_user_config_dir (),
                                                "manzolo-notepad",
                                                "shortcuts.ini", NULL);
            gchar     *text = NULL;

            /* From the menus; and what has no menu. */
            CHECK (find_widget (page_of_keys, is_label_saying, "Replace"));
            CHECK (find_widget (page_of_keys, is_label_saying, "mouse wheel"));
            CHECK (find_widget (page_of_keys, is_label_saying,
                                "Reopen the Closed Tab"));
            /* One without keys can be given some. */
            CHECK (find_widget (page_of_keys, is_label_saying,
                                "Column Selection"));
            wait_ms (400);
            snapshot_of (page_of_keys, "31-shortcuts.png");
            /* Searched by its keys: one row left. */
            gtk_entry_set_text (GTK_ENTRY (search), "ctrl+h");
            wait_ms (400);
            {
              GList *rows = gtk_container_get_children (GTK_CONTAINER (list));
              GList *r;
              gint   shown = 0;

              for (r = rows; r != NULL; r = r->next)
                shown += gtk_widget_get_child_visible (r->data);
              g_list_free (rows);
              CHECK (shown == 1);
            }
            gtk_entry_set_text (GTK_ENTRY (search), "");
            wait_ms (300);

            /* The first row (New Tab) chosen: a letter alone is refused,
             * Ctrl+S is taken from Save, and Enter confirms. */
            keys_step = 0;
            g_timeout_add (300, press_new_keys, NULL);
            g_signal_emit_by_name (list, "row-activated",
                                   gtk_list_box_get_row_at_index (
                                       GTK_LIST_BOX (list), 0));
            CHECK (keys_step == 3);
            CHECK (has_accel ("win.new", "<Primary>s"));
            CHECK (!has_accel ("win.new", "<Primary>n"));
            CHECK (!has_accel ("win.save", "<Primary>s"));
            CHECK (g_file_get_contents (kept, &text, NULL, NULL));
            CHECK (text != NULL && strstr (text, "win.new=<Primary>s;") &&
                   strstr (text, "win.save=\n") && !strstr (text, "win.open"));
            g_free (text);
            wait_ms (300);
            snapshot_of (page_of_keys, "31b-shortcuts-changed.png");
            /* Read again, as at the next start. */
            shortcuts_init (app, kept);
            CHECK (has_accel ("win.new", "<Primary>s"));
            CHECK (!has_accel ("win.save", "<Primary>s"));
            /* A damaged line counts for nothing. */
            CHECK (g_file_set_contents (kept, "[shortcuts]\nwin.open=xx;\n"
                                        "win.find=F7;\n", -1, NULL));
            shortcuts_init (app, kept);
            CHECK (has_accel ("win.open", "<Primary>o"));
            CHECK (has_accel ("win.find", "F7"));
            /* A key chosen by hand for one command, which a later version
             * gives to another from birth: it stays where it was put. */
            CHECK (g_file_set_contents (
                kept, "[shortcuts]\nwin.compare=<Primary><Shift>h;\n", -1,
                NULL));
            shortcuts_init (app, kept);
            CHECK (has_accel ("win.compare", "<Shift><Primary>h"));
            CHECK (!has_accel ("win.hex-view", "<Shift><Primary>h"));
            CHECK (has_accel ("win.replace", "<Primary>h"));
            CHECK (g_file_set_contents (kept, "[shortcuts]\nwin.find=F7;\n",
                                        -1, NULL));
            shortcuts_init (app, kept);
            CHECK (has_accel ("win.hex-view", "<Shift><Primary>h"));
            /* Save back to its keys takes them from who has them now. */
            shortcuts_set ("win.new", "<Primary>s");
            shortcuts_reset ("win.save");
            CHECK (has_accel ("win.save", "<Primary>s"));
            CHECK (!has_accel ("win.new", "<Primary>s"));
            shortcuts_reset_all ();
            CHECK (has_accel ("win.new", "<Primary>n"));
            CHECK (has_accel ("win.save", "<Primary>s"));
            CHECK (has_accel ("win.close-tab", "<Primary>F4"));
            CHECK (shortcuts_refusal (GDK_KEY_a, GDK_SHIFT_MASK) != NULL);
            CHECK (shortcuts_refusal (GDK_KEY_Left, GDK_CONTROL_MASK) != NULL);
            CHECK (shortcuts_refusal (GDK_KEY_k, GDK_CONTROL_MASK) == NULL);
            CHECK (shortcuts_refusal (GDK_KEY_F6, 0) == NULL);
            text = shortcuts_describe ("Save", "win.save");
            CHECK (g_strcmp0 (text, "Save (Ctrl+S)") == 0);
            g_free (text);
            g_free (kept);
            gtk_widget_destroy (page_of_keys);
          }
      }
      break;

    case 32:    /* Ctrl+wheel zooms; a touchpad's small steps add up */
      {
        GtkWidget *view = find_descendant (page (), GTK_TYPE_TEXT_VIEW);
        gint       size = settings_get ()->font_size;

        send_scroll (view, GDK_SCROLL_UP, 0, GDK_CONTROL_MASK);
        CHECK (settings_get ()->font_size == size + 1);
        send_scroll (view, GDK_SCROLL_SMOOTH, 0.5, GDK_CONTROL_MASK);
        CHECK (settings_get ()->font_size == size + 1);
        send_scroll (view, GDK_SCROLL_SMOOTH, 0.5, GDK_CONTROL_MASK);
        CHECK (settings_get ()->font_size == size);
        /* Without Ctrl the wheel scrolls, and the size stays. */
        send_scroll (view, GDK_SCROLL_UP, 0, 0);
        CHECK (settings_get ()->font_size == size);
      }
      break;

    case 33:    /* the menu of a tab */
      {
        GtkClipboard *clipboard = gtk_clipboard_get (GDK_SELECTION_CLIPBOARD);
        gchar        *text;
        GtkWidget    *first;

        notepad_window_set_folder_opener (record_folder);
        CHECK (notepad_window_get_n_documents (window ()) == 1);
        win_action ("copy-name");
        text = gtk_clipboard_wait_for_text (clipboard);
        CHECK (g_strcmp0 (text, "sample.txt") == 0);
        g_free (text);
        win_action ("copy-path");
        text = gtk_clipboard_wait_for_text (clipboard);
        CHECK (text != NULL && g_path_is_absolute (text) &&
               g_str_has_suffix (text, "/sample.txt"));
        g_free (text);
        win_action ("open-folder");
        CHECK (opened_folder != NULL && g_str_has_prefix (opened_folder,
                                                          "file:///") &&
               !g_str_has_suffix (opened_folder, "sample.txt"));
        CHECK (!win_action_enabled ("close-others"));
        CHECK (!win_action_enabled ("close-right"));

        /* Three tabs; the right button on the first brings it to the
         * front. */
        win_action ("new");
        win_action ("new");
        CHECK (!win_action_enabled ("copy-path"));
        first = gtk_notebook_get_tab_label (notebook (),
                                            gtk_notebook_get_nth_page (
                                                notebook (), 0));
        send_tab_click (first, TRUE);
        CHECK (tab_menu_seen);
        CHECK (gtk_notebook_get_current_page (notebook ()) == 0);
        CHECK (win_action_enabled ("copy-path"));
        CHECK (win_action_enabled ("close-right"));

        /* A double click on the strip, past the last tab, starts a new
         * one; a single click there, and a double one on a tab, do not.
         * Past the last is to the left where the writing goes that way. */
        {
          gint          pages = gtk_notebook_get_n_pages (notebook ());
          gint          front = gtk_notebook_get_current_page (notebook ());
          GtkWidget    *last = gtk_notebook_get_tab_label (
              notebook (), gtk_notebook_get_nth_page (notebook (), pages - 1));
          GdkWindow    *strip = strip_window ();
          GtkAllocation at;
          gint          sx, sy, lx, ly, x, y;

          CHECK (strip != NULL);
          if (strip != NULL)
            {
              wait_ms (300);            /* the new tabs have their place */
              gtk_widget_get_allocation (last, &at);
              CHECK (at.width > 1);
              gdk_window_get_origin (strip, &sx, &sy);
              gdk_window_get_origin (gtk_widget_get_window (last), &lx, &ly);
              x = lx + at.x + at.width - sx;
              y = ly + at.y + at.height / 2 - sy;
              /* There is room past the last tab, and the click is in it. */
              CHECK (x + 60 < gdk_window_get_width (strip));
              CHECK (y >= 0 && y < gdk_window_get_height (strip));
              click_strip (strip, x + 60, y, FALSE);
              CHECK (gtk_notebook_get_n_pages (notebook ()) == pages);
              click_strip (strip, x - at.width / 2, y, TRUE);
              CHECK (gtk_notebook_get_n_pages (notebook ()) == pages);
              click_strip (strip, x + 60, y, TRUE);
              CHECK (gtk_notebook_get_n_pages (notebook ()) == pages + 1);
              CHECK (gtk_notebook_get_current_page (notebook ()) == pages);
              win_action ("close-tab");
              CHECK (gtk_notebook_get_n_pages (notebook ()) == pages);

              /* From right to left: the tabs start from the right, the
               * room is to their left, and the same place as before is
               * now among them. */
              gtk_widget_set_direction (GTK_WIDGET (notebook ()),
                                        GTK_TEXT_DIR_RTL);
              wait_ms (200);
              gtk_widget_get_allocation (last, &at);
              gdk_window_get_origin (gtk_widget_get_window (last), &lx, &ly);
              x = lx + at.x - sx;
              CHECK (x - 60 > 0);
              click_strip (strip, gdk_window_get_width (strip) - 30, y, TRUE);
              CHECK (gtk_notebook_get_n_pages (notebook ()) == pages);
              click_strip (strip, x - 60, y, TRUE);
              CHECK (gtk_notebook_get_n_pages (notebook ()) == pages + 1);
              win_action ("close-tab");
              gtk_widget_set_direction (GTK_WIDGET (notebook ()),
                                        GTK_TEXT_DIR_LTR);
              wait_ms (200);
              CHECK (gtk_notebook_get_n_pages (notebook ()) == pages);
              gtk_notebook_set_current_page (notebook (), front);
            }
        }

        /* The middle button on a tab closes that one, not the one in
         * front; a new tab with no text goes without asking. */
        {
          gint       pages = gtk_notebook_get_n_pages (notebook ());
          GtkWidget *last = gtk_notebook_get_nth_page (notebook (), pages - 1);

          send_tab_button (gtk_notebook_get_tab_label (notebook (), last),
                           GDK_BUTTON_MIDDLE);
          CHECK (gtk_notebook_get_n_pages (notebook ()) == pages - 1);
          CHECK (gtk_notebook_page_num (notebook (), last) == -1);
          CHECK (gtk_notebook_get_current_page (notebook ()) == 0);
          win_action ("new");                   /* three again */

          /* Ctrl+F4, as Ctrl+W, closes the tab in front. */
          CHECK (has_accel ("win.close-tab", "<Primary>F4"));
          CHECK (has_accel ("win.close-tab", "<Primary>w"));
          last = gtk_notebook_get_nth_page (
              notebook (), gtk_notebook_get_current_page (notebook ()));
          send_key (window (), GDK_KEY_F4, GDK_CONTROL_MASK);
          CHECK (gtk_notebook_get_n_pages (notebook ()) == pages - 1);
          CHECK (gtk_notebook_page_num (notebook (), last) == -1);
          win_action ("new");
          gtk_notebook_set_current_page (notebook (), 0);
        }

        /* "Close" from the menu of a tab: the tab goes, the menu too. */
        win_action ("new");
        send_tab_click (gtk_notebook_get_tab_label (
                            notebook (), gtk_notebook_get_nth_page (
                                             notebook (), 3)),
                        FALSE);
        win_action ("close-tab");
        while (gtk_events_pending ())
          gtk_main_iteration ();
        CHECK (notepad_window_get_n_documents (window ()) == 3);

        /* The middle one: the one to its right goes. */
        gtk_notebook_set_current_page (notebook (), 1);
        win_action ("close-right");
        CHECK (notepad_window_get_n_documents (window ()) == 2);
        CHECK (gtk_notebook_get_current_page (notebook ()) == 1);
        /* The first: all the others go. */
        win_action ("new");
        gtk_notebook_set_current_page (notebook (), 0);
        win_action ("close-others");
        CHECK (notepad_window_get_n_documents (window ()) == 1);
        CHECK (title_starts_with ("sample.txt"));
        notepad_window_set_folder_opener (NULL);
      }
      break;

    case 34:    /* View > Colors: picked, seen at once, kept; and back */
      {
        GtkWidget *dialog = NULL, *page_button = NULL, *column_button = NULL;
        GList     *tops, *l, *buttons;
        GdkRGBA    rgba = { 0x20 / 255.0, 0x30 / 255.0, 0x40 / 255.0, 1 };
        gchar     *path = settings_default_path ();
        gchar     *ini = NULL;

        g_action_group_activate_action (G_ACTION_GROUP (app), "colors", NULL);
        tops = gtk_window_list_toplevels ();
        for (l = tops; l != NULL; l = l->next)
          if (g_strcmp0 (gtk_window_get_title (l->data), "Colors") == 0)
            dialog = l->data;
        g_list_free (tops);
        CHECK (dialog != NULL);
        if (dialog == NULL)
          break;
        buttons = NULL;
        collect_color_buttons (dialog, &buttons);
        CHECK (g_list_length (buttons) == palette_n_entries);
        for (l = buttons; l != NULL; l = l->next)
          {
            const PaletteEntry *entry = g_object_get_data (l->data,
                                                           "palette-entry");
            GdkRGBA             shown;

            /* Each button shows the colour it stands for. */
            gtk_color_chooser_get_rgba (l->data, &shown);
            CHECK (rgba_hex (&shown) ==
                   palette_get (settings_page (settings_get ()), entry));
            if (g_strcmp0 (entry->key, "page") == 0)
              page_button = l->data;
            if (g_strcmp0 (entry->key, "column") == 0)
              column_button = l->data;
          }
        CHECK (page_button != NULL && column_button != NULL);
        if (column_button != NULL)
          {
            GdkRGBA     green = { 0, 0.5, 0, 1 };
            GtkTextTag *tag = gtk_text_tag_table_lookup (
                gtk_text_buffer_get_tag_table (buffer ()), "column");
            GdkRGBA    *background = NULL;

            gtk_color_chooser_set_rgba (GTK_COLOR_CHOOSER (column_button),
                                        &green);
            g_signal_emit_by_name (column_button, "color-set");
            CHECK (tag != NULL);
            if (tag != NULL)
              g_object_get (tag, "background-rgba", &background, NULL);
            CHECK (background != NULL && rgba_hex (background) == 0x008000);
            if (background != NULL)
              gdk_rgba_free (background);
          }

        gtk_color_chooser_set_rgba (GTK_COLOR_CHOOSER (page_button), &rgba);
        g_signal_emit_by_name (page_button, "color-set");
        CHECK (pixel_of (find_descendant (page (), GTK_TYPE_TEXT_VIEW), -10,
                         -10) == 0x203040);
        CHECK (g_file_get_contents (path, &ini, NULL, NULL) &&
               strstr (ini, "page=#203040") != NULL);
        g_free (ini);

        gtk_dialog_response (GTK_DIALOG (dialog), 1);  /* Restore Defaults */
        CHECK (page_has_its_colour ());
        CHECK (settings_page (settings_get ())->page ==
               look_palette (&looks[0], settings_get ()->dark_theme).page);
        CHECK (settings_page (settings_get ())->column ==
               look_palette (&looks[0], settings_get ()->dark_theme).column);
        {
          GdkRGBA shown;

          gtk_color_chooser_get_rgba (GTK_COLOR_CHOOSER (page_button),
                                      &shown);
          CHECK (rgba_hex (&shown) ==
                 settings_page (settings_get ())->page);
        }
        CHECK (g_file_get_contents (path, &ini, NULL, NULL) &&
               strstr (ini, "page=#fbf8f0") != NULL);
        g_free (ini);
        g_list_free (buttons);
        g_free (path);
        gtk_dialog_response (GTK_DIALOG (dialog), GTK_RESPONSE_CLOSE);
      }
      break;

    case 36:    /* View > Font: monospaced fonts only; and back to the default */
      {
        GtkWidget        *view = find_descendant (page (), GTK_TYPE_TEXT_VIEW);
        PangoFontFamily **families;
        gint              n, i, kept = 0, left = 0;
        const gchar      *other = NULL;
        GtkWidget        *dialog;
        gchar            *css;

        pango_context_list_families (gtk_widget_get_pango_context (view),
                                     &families, &n);
        for (i = 0; i < n; i++)
          {
            gboolean mono = pango_font_family_is_monospace (families[i]);

            CHECK (notepad_font_filter (families[i], NULL, NULL) == mono);
            if (mono)
              {
                kept++;
                if (other == NULL &&
                    g_ascii_strcasecmp (pango_font_family_get_name (
                                            families[i]), "Monospace") != 0)
                  other = pango_font_family_get_name (families[i]);
              }
            else
              left++;
          }
        CHECK (kept > 0 && left > 0);
        CHECK (other != NULL);

        g_action_group_activate_action (G_ACTION_GROUP (app), "font", NULL);
        dialog = find_toplevel (GTK_TYPE_FONT_CHOOSER_DIALOG);
        /* No faces to choose: they would not be applied. */
        CHECK (dialog != NULL &&
               gtk_font_chooser_get_level (GTK_FONT_CHOOSER (dialog)) ==
                   (GTK_FONT_CHOOSER_LEVEL_FAMILY |
                    GTK_FONT_CHOOSER_LEVEL_SIZE));
        CHECK (dialog != NULL);
        if (dialog != NULL && other != NULL)
          {
            gchar *font = g_strdup_printf ("%s 15", other);

            gtk_font_chooser_set_font (GTK_FONT_CHOOSER (dialog), font);
            g_free (font);
            gtk_dialog_response (GTK_DIALOG (dialog), GTK_RESPONSE_OK);
            CHECK (g_strcmp0 (settings_get ()->font_family, other) == 0);
            CHECK (settings_get ()->font_size == 15);
            /* The one chosen first, monospace behind it in case. */
            CHECK (g_str_has_prefix (view_font_family (view), other) &&
                   g_str_has_suffix (view_font_family (view), ",monospace"));
          }
        g_free (families);

        g_action_group_activate_action (G_ACTION_GROUP (app), "font", NULL);
        dialog = find_toplevel (GTK_TYPE_FONT_CHOOSER_DIALOG);
        CHECK (dialog != NULL);
        if (dialog != NULL)
          gtk_dialog_response (GTK_DIALOG (dialog), 1);  /* Default */
        CHECK (settings_get ()->font_family[0] == '\0');
        CHECK (settings_get ()->font_size == SETTINGS_FONT_SIZE_DEFAULT);
        CHECK (g_ascii_strcasecmp (view_font_family (view), "monospace") == 0);
        CHECK (find_toplevel (GTK_TYPE_FONT_CHOOSER_DIALOG) == NULL);

        /* A name that would break out of the CSS is not used. */
        css = editor_view_css ("Mono\"; } * { color: red", 11);
        CHECK (strstr (css, "font-family: monospace;") != NULL);
        CHECK (strstr (css, "red") == NULL);
        g_free (css);
      }
      break;

    case 37:    /* a large file opens read-only; on request, it is typed in */
      {
        Document *d;
        gchar    *before;

        document_set_large_limits (1000, 4000, 1000);
        open_file (medium_path);
        d = notepad_window_get_current_document (window ());
        CHECK (document_is_read_only (d) && !document_is_windowed (d));
        CHECK (large_bar_says ("open read-only"));
        CHECK (!win_action_enabled ("save"));
        CHECK (!win_action_enabled ("paste"));
        CHECK (!win_action_enabled ("replace"));
        CHECK (win_action_enabled ("save-as"));
        before = g_strdup (text ());
        send_key (find_descendant (page (), GTK_TYPE_TEXT_VIEW), GDK_KEY_x, 0);
        editor_column_select (document_get_editor (d), 0, 0, 2, 3);
        CHECK (editor_column_active (document_get_editor (d)));
        editor_column_paste (document_get_editor (d), "zz");
        send_key (find_descendant (page (), GTK_TYPE_TEXT_VIEW), GDK_KEY_Escape,
                  0);
        CHECK (!editor_column_active (document_get_editor (d)));
        {
          GtkTextIter start;

          gtk_text_buffer_get_start_iter (buffer (), &start);
          gtk_text_buffer_place_cursor (buffer (), &start);
        }
        CHECK (g_strcmp0 (text (), before) == 0);
        g_free (before);

        gtk_info_bar_response (GTK_INFO_BAR (large_bar ()),
                               GTK_RESPONSE_ACCEPT);   /* Edit Anyway */
        CHECK (!document_is_read_only (d));
        CHECK (!gtk_widget_get_visible (large_bar ()));
        CHECK (win_action_enabled ("save"));
        send_key (find_descendant (page (), GTK_TYPE_TEXT_VIEW), GDK_KEY_x, 0);
        CHECK (g_str_has_prefix (text (), "xline 0000"));
        /* Undone: the session at the end keeps one text, the test's own. */
        win_action ("undo");
        CHECK (!document_is_modified (d));
      }
      break;

    case 38:    /* a larger one: a part at a time, on whole lines */
      {
        Document *d;
        guint64   start, end, total;
        const gchar *shown;
        GError   *error = NULL;

        open_file (large_path);
        d = notepad_window_get_current_document (window ());
        CHECK (document_get_window (d, &start, &end, &total));
        CHECK (start == 0 && end <= 1000 && end % 10 == 0 && total == 10000);
        CHECK (g_str_has_prefix (text (), "line 0000\n"));
        CHECK (large_bar_says ("a part at a time"));
        CHECK (!win_action_enabled ("save-as"));
        CHECK (!win_action_enabled ("hex-view"));
        CHECK (!document_save (d, document_get_file (d), FALSE, &error));
        g_clear_error (&error);

        /* On a line's start, that line first; inside one, the next. */
        document_seek (d, 5000);
        document_get_window (d, &start, &end, NULL);
        CHECK (start == 5000 && g_str_has_prefix (text (), "line 0500\n"));
        document_seek (d, 5004);
        document_get_window (d, &start, &end, NULL);
        CHECK (start == 5010 && g_str_has_prefix (text (), "line 0501\n"));
        shown = text ();
        CHECK (g_str_has_suffix (shown, "\n") &&
               strlen (shown) == end - start);
        /* The end: up to the last line. */
        document_seek (d, total);
        document_get_window (d, &start, &end, NULL);
        CHECK (end == total && g_str_has_suffix (text (), "line 0999\n"));

        /* The slider, as a hand would move it: read when it stops. */
        gtk_range_set_value (GTK_RANGE (large_scale ()), 2000);
        wait_ms (SEEK_WAIT_MS);
        document_get_window (d, &start, NULL, NULL);
        CHECK (start == 2000 && g_str_has_prefix (text (), "line 0200\n"));
        document_set_large_limits (50 * 1024 * 1024, 200 * 1024 * 1024,
                                   4 * 1024 * 1024);
      }
      break;

    case 39:    /* read a part at a time: any encoding, a long line, failures */
      {
        Document  *d;
        guint64    start, end, total;
        GtkWidget *replace_all;
        gchar     *before;
        GError    *error = NULL;

        document_set_large_limits (1000, 4000, 1000);

        /* Byte 1, inside the first line: the next line, as anywhere else. */
        open_file (large_path);
        d = notepad_window_get_current_document (window ());
        document_seek (d, 1);
        document_get_window (d, &start, NULL, NULL);
        CHECK (start == 10 && g_str_has_prefix (text (), "line 0001\n"));

        /* A reading that fails leaves the document as it was: its file. */
        g_chmod (large_path, 0);
        {
          GFile *file = g_file_new_for_path (large_path);

          CHECK (!document_load (d, file, &error));
          g_clear_error (&error);
          g_object_unref (file);
        }
        g_chmod (large_path, 0644);
        CHECK (document_get_file (d) != NULL && tab_shows (large_path) &&
               document_is_windowed (d));

        /* The replace row, open in another tab, does not change it. */
        open_file (sample_path);
        win_action ("replace");
        gtk_entry_set_text (
            GTK_ENTRY (find_descendant (window (), GTK_TYPE_SEARCH_ENTRY)),
            "line");
        replace_all = find_widget (window (), is_button_labelled,
                                   "Replace _All");
        CHECK (replace_all != NULL && gtk_widget_get_sensitive (replace_all));
        open_file (large_path);
        before = g_strdup (text ());
        CHECK (!gtk_widget_get_sensitive (replace_all));
        gtk_button_clicked (GTK_BUTTON (replace_all));  /* as a key would */
        gtk_widget_activate (find_widget (window (), is_entry_with_placeholder,
                                          "Replace with"));
        CHECK (g_strcmp0 (text (), before) == 0 && !document_is_modified (d));
        g_free (before);
        open_file (sample_path);
        CHECK (gtk_widget_get_sensitive (replace_all));
        /* A file opened read-only, then "Edit Anyway": the row works. */
        close_tab_of (medium_path);           /* open since step 37 */
        open_file (medium_path);
        CHECK (!gtk_widget_get_sensitive (replace_all));
        gtk_info_bar_response (GTK_INFO_BAR (large_bar ()),
                               GTK_RESPONSE_ACCEPT);
        CHECK (gtk_widget_get_sensitive (replace_all));
        close_tab_of (medium_path);
        open_file (sample_path);
        send_window_key (GDK_KEY_Escape);

        /* UTF-16: every part read as UTF-16, on whole lines of two bytes
         * a character; lines of 20 bytes after the 2 of the mark. */
        open_file (utf16_path);
        d = notepad_window_get_current_document (window ());
        CHECK (g_strcmp0 (document_get_encoding (d), "UTF-16LE") == 0 &&
               g_str_has_prefix (text (), "line 0000\n"));
        document_seek (d, 10001);
        document_get_window (d, &start, &end, &total);
        CHECK (g_strcmp0 (document_get_encoding (d), "UTF-16LE") == 0);
        CHECK (start == 10002 && g_str_has_prefix (text (), "line 0500\n") &&
               g_str_has_suffix (text (), "\n") && end % 2 == 0);
        document_seek (d, total);
        document_get_window (d, &start, &end, NULL);
        CHECK (end == total && g_str_has_suffix (text (), "line 0999\n"));

        /* One line of accented letters, with no break but the last: cut
         * between letters, never inside one, and the end not empty. */
        open_file (long_path);
        d = notepad_window_get_current_document (window ());
        {
          guint64 offset;

          for (offset = 1001; offset <= 1004; offset++)
            {
              document_seek (d, offset);
              CHECK (g_strcmp0 (document_get_encoding (d), "UTF-8") == 0);
              CHECK (strlen (text ()) >= 990 &&
                     g_str_has_prefix (text (), "\xc3\xa9") &&
                     strstr (text (), "\xc3\x83") == NULL);
            }
        }
        document_get_window (d, NULL, NULL, &total);
        document_seek (d, total);
        document_get_window (d, &start, &end, NULL);
        CHECK (end == total && strlen (text ()) >= 990 &&
               g_str_has_suffix (text (), "\xc3\xa9\n"));

        /* A file left with changes, then grown too large to be read whole:
         * the changes come back in a tab of their own. */
        {
          Session *session = session_new ();
          gchar   *session_dir = session_default_dir ();
          gchar   *big;
          gint     pages = gtk_notebook_get_n_pages (notebook ());

          g_file_set_contents (grow_path, "small\n", -1, NULL);
          session_add (session, grow_path, "my changes\n", 3);
          CHECK (session_save (session, session_dir, NULL));
          session_free (session);
          g_free (session_dir);
          big = g_strnfill (5000, 'x');
          g_file_set_contents (grow_path, big, -1, NULL);
          g_free (big);

          CHECK (notepad_window_restore_session (window ()) == 1);
          CHECK (gtk_notebook_get_n_pages (notebook ()) == pages + 2);
          d = notepad_window_get_current_document (window ());
          CHECK (g_strcmp0 (text (), "my changes\n") == 0 &&
                 document_get_file (d) == NULL && document_is_modified (d));
          /* Gone without a question: the session at the end keeps one
           * text, the test's own. */
          gtk_text_buffer_set_modified (buffer (), FALSE);
          win_action ("close-tab");
          CHECK (tab_shows (grow_path) &&
                 document_is_windowed (
                     notepad_window_get_current_document (window ())));
          close_tab_of (grow_path);
          close_tab_of (utf16_path);
          close_tab_of (long_path);
          close_tab_of (large_path);
        }
        document_set_large_limits (50 * 1024 * 1024, 200 * 1024 * 1024,
                                   4 * 1024 * 1024);
      }
      break;

    case 41:    /* a file opened again: the cursor where it was left */
      {
        gint line, column;

        open_file (windows_path);
        editor_set_cursor (editor (), 2, 3);
        win_action ("close-tab");
        CHECK (!tab_shows (windows_path));
        open_file (windows_path);
        editor_get_cursor (editor (), &line, &column);
        CHECK (line == 2 && column == 3);
        /* A column past the end of its line: the end of that line. */
        editor_set_cursor (editor (), 2, 99);
        editor_get_cursor (editor (), &line, &column);
        CHECK (line == 2 && column == 13);

        /* Beyond the text (the file got shorter): its last line. */
        win_action ("close-tab");
        positions_remember (NULL, windows_path, 999, 40);
        open_file (windows_path);
        editor_get_cursor (editor (), &line, &column);
        CHECK (line == 4 && column == 1);

        /* Edit > Preferences: "Reopen files where they were left" off,
         * kept in the settings file; the file opens at its start. */
        CHECK (settings_get ()->reopen_where_left);
        set_preference ("_Reopen files where they were left", FALSE);
        CHECK (!settings_get ()->reopen_where_left);
        {
          gchar *ini = settings_default_path ();

          gchar *text = NULL;

          CHECK (g_file_get_contents (ini, &text, NULL, NULL) &&
                 strstr (text, "reopen-where-left=false") != NULL);
          g_free (text);
          g_free (ini);
        }
        win_action ("close-tab");
        open_file (windows_path);
        editor_get_cursor (editor (), &line, &column);
        CHECK (line == 1 && column == 1);
        /* Where it is left is still kept, for when the choice is on
         * again: then it opens there. */
        editor_set_cursor (editor (), 3, 2);
        win_action ("close-tab");
        set_preference ("_Reopen files where they were left", TRUE);
        open_file (windows_path);
        editor_get_cursor (editor (), &line, &column);
        CHECK (line == 3 && column == 2);

        /* Far down a file of long lines: there, in sight, the page not
         * moved sideways. */
        {
          gboolean wrap = settings_get ()->wrap;
          gint     pass;

          /* With the lines wrapped (their heights guessed wrong at first)
           * and without (the page could move sideways). */
          for (pass = 0; pass < 2; pass++)
            {
              g_action_group_change_action_state (
                  G_ACTION_GROUP (app), "wrap",
                  g_variant_new_boolean (pass == 0));
              close_tab_of (wide_path);
              positions_remember (NULL, wide_path, 180, 3);
              open_file (wide_path);
              wait_ms (1000);
              editor_get_cursor (editor (), &line, &column);
              CHECK (line == 180 && column == 3);
              CHECK (cursor_in_sight ());
            }
          /* A column selection with the lines wrapped: they stop wrapping
           * while it lasts, the text under the pointer stays there, and
           * they wrap again after the click that ends it. */
          {
            GtkWidget   *view;
            GtkTextIter  iter;
            GdkRectangle where;
            gint         before_y, after_y, x, y, col;

            g_action_group_change_action_state (G_ACTION_GROUP (app), "wrap",
                                                g_variant_new_boolean (TRUE));
            wait_ms (500);
            CHECK (cursor_in_sight ());     /* wrapping moves nothing */
            view = GTK_WIDGET (editor_get_view (editor ()));
            CHECK (gtk_text_view_get_wrap_mode (GTK_TEXT_VIEW (view)) !=
                   GTK_WRAP_NONE);
            gtk_text_buffer_get_iter_at_line_offset (buffer (), &iter, 179, 0);
            col = 150;      /* on the second row of the wrapped line */
            gtk_text_iter_set_line_offset (&iter, col);
            gtk_text_view_get_iter_location (GTK_TEXT_VIEW (view), &iter,
                                             &where);
            gtk_text_view_buffer_to_window_coords (
                GTK_TEXT_VIEW (view), GTK_TEXT_WINDOW_WIDGET, where.x, where.y,
                &x, &before_y);
            send_button (view, GDK_BUTTON_PRESS, 179, col, GDK_MOD1_MASK);
            wait_ms (500);
            CHECK (gtk_text_view_get_wrap_mode (GTK_TEXT_VIEW (view)) ==
                   GTK_WRAP_NONE);
            CHECK (settings_get ()->wrap);
            gtk_text_view_get_iter_location (GTK_TEXT_VIEW (view), &iter,
                                             &where);
            gtk_text_view_buffer_to_window_coords (
                GTK_TEXT_VIEW (view), GTK_TEXT_WINDOW_WIDGET, where.x, where.y,
                &y, &after_y);
            if (ABS (after_y - before_y) > 3 || ABS (x - y) > 3)
              g_printerr ("place %d,%d -> %d,%d\n", x, before_y, y, after_y);
            CHECK (ABS (after_y - before_y) <= 3 && ABS (x - y) <= 3);
            send_motion (view, 181, col + 3, GDK_MOD1_MASK | GDK_BUTTON1_MASK);
            send_button (view, GDK_BUTTON_RELEASE, 181, col + 3,
                         GDK_MOD1_MASK | GDK_BUTTON1_MASK);
            CHECK (window_says_at_end ("·  9 selected, 3 lines"));
            take_snapshot ("39b-column-unwrapped.png");
            wait_ms (300);
            send_button (view, GDK_BUTTON_PRESS, 180, col, 0);
            CHECK (!editor_column_active (editor ()));
            send_button (view, GDK_BUTTON_RELEASE, 180, col, 0);
            wait_ms (500);
            CHECK (gtk_text_view_get_wrap_mode (GTK_TEXT_VIEW (view)) !=
                   GTK_WRAP_NONE);
            editor_get_cursor (editor (), &line, &column);
            CHECK (line == 181 && column == col + 1);
            CHECK (cursor_in_sight ());
            /* The same with the button of the toolbar. */
            g_action_group_change_action_state (G_ACTION_GROUP (window ()),
                                                "column-mode",
                                                g_variant_new_boolean (TRUE));
            CHECK (gtk_text_view_get_wrap_mode (GTK_TEXT_VIEW (view)) ==
                   GTK_WRAP_NONE);
            g_action_group_change_action_state (G_ACTION_GROUP (window ()),
                                                "column-mode",
                                                g_variant_new_boolean (FALSE));
            wait_ms (300);
            CHECK (gtk_text_view_get_wrap_mode (GTK_TEXT_VIEW (view)) !=
                   GTK_WRAP_NONE);
          }
          g_action_group_change_action_state (G_ACTION_GROUP (app), "wrap",
                                              g_variant_new_boolean (wrap));
        }

        /* Where the windows file is left when the window closes (the last
         * step types there): main() looks for it once the program is over. */
        close_tab_of (windows_path);
        open_file (windows_path);
        editor_set_cursor (editor (), 2, 5);
      }
      break;

    case 40:    /* View > Compare With…: two files, scrolling together */
      {
        gchar     *dir = g_path_get_dirname (sample_path);
        gchar     *a = g_build_filename (dir, "first.txt", NULL);
        gchar     *b = g_build_filename (dir, "second.txt", NULL);
        GString   *lines = g_string_new (NULL);
        GFile     *file;
        Compare   *c;
        Document  *left, *right;
        GtkWidget *anchor, *label;
        gint       n, k, tabs;

        for (k = 0; k < 300; k++)
          g_string_append_printf (lines, "first %03d\n", k);
        g_file_set_contents (a, lines->str, -1, NULL);
        g_string_truncate (lines, 0);
        for (k = 0; k < 300; k++)
          g_string_append_printf (lines, "second %03d\n", k);
        g_file_set_contents (b, lines->str, -1, NULL);
        g_string_free (lines, TRUE);

        open_file (a);
        n = notepad_window_get_n_documents (window ());
        tabs = gtk_notebook_get_n_pages (notebook ());
        CHECK (win_action_enabled ("compare"));
        file = g_file_new_for_path (b);
        CHECK (notepad_window_compare_with (window (), file));
        g_object_unref (file);
        /* One document more, in the same tab: the tabs are as many. */
        CHECK (notepad_window_get_n_documents (window ()) == n + 1);
        CHECK (gtk_notebook_get_n_pages (notebook ()) == tabs);
        c = g_object_get_data (G_OBJECT (page ()), "notepad-compare");
        CHECK (c != NULL);
        if (c == NULL)
          break;
        left = compare_get_left (c);
        right = compare_get_right (c);
        CHECK (tab_shows (a));                 /* the left one in use */
        CHECK (!win_action_enabled ("compare"));
        label = find_widget (gtk_notebook_get_tab_label (notebook (), page ()),
                             is_label_saying, "first.txt ⇆ second.txt");
        CHECK (label != NULL);
        wait_ms (100);
        /* Whole on its tab, not cut: there is room for it. */
        if (label != NULL)
          CHECK (!pango_layout_is_ellipsized (
              gtk_label_get_layout (GTK_LABEL (label))));
        wait_ms (600);

        /* Down on the left: the right one follows, line for line. */
        {
          GtkTextView   *lv = editor_get_view (document_get_editor (left));
          GtkTextView   *rv = editor_get_view (document_get_editor (right));
          GtkAdjustment *ladj = gtk_scrollable_get_vadjustment (
              GTK_SCROLLABLE (lv));
          GtkAdjustment *radj = gtk_scrollable_get_vadjustment (
              GTK_SCROLLABLE (rv));
          GtkTextIter    there;
          gint           y, h;

          gtk_text_buffer_get_iter_at_line (gtk_text_view_get_buffer (lv),
                                            &there, 149);
          gtk_text_view_get_line_yrange (lv, &there, &y, &h);
          gtk_adjustment_set_value (ladj, y);
          CHECK (compare_top_line (left) == 150);
          CHECK (compare_top_line (right) == 150);

          /* Up on the right: the left one follows. */
          gtk_text_buffer_get_iter_at_line (gtk_text_view_get_buffer (rv),
                                            &there, 39);
          gtk_text_view_get_line_yrange (rv, &there, &y, &h);
          gtk_adjustment_set_value (radj, y);
          CHECK (compare_top_line (right) == 40);
          CHECK (compare_top_line (left) == 40);

          /* The anchor off: each on its own. */
          anchor = find_widget (page (), is_toggle_labelled,
                                "_Scroll together");
          CHECK (anchor != NULL && gtk_widget_get_mapped (anchor));
          if (anchor != NULL)
            gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (anchor), FALSE);
          gtk_text_buffer_get_iter_at_line (gtk_text_view_get_buffer (lv),
                                            &there, 249);
          gtk_text_view_get_line_yrange (lv, &there, &y, &h);
          gtk_adjustment_set_value (ladj, y);
          CHECK (compare_top_line (left) == 250);
          CHECK (compare_top_line (right) == 40);
          /* On again: the right one catches up. */
          if (anchor != NULL)
            gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (anchor), TRUE);
          CHECK (compare_top_line (right) == 250);
          wait_ms (300);
          take_snapshot ("39-compare.png");

          /* The hexadecimal view of a side is that side. */
          document_set_hex_view (right, TRUE);
          gtk_widget_grab_focus (GTK_WIDGET (lv));
          wait_ms (100);
          CHECK (compare_get_active (c) == left);
          document_grab_focus (right);
          wait_ms (100);
          CHECK (compare_get_active (c) == right);
          document_set_hex_view (right, FALSE);
          gtk_widget_grab_focus (GTK_WIDGET (lv));
          wait_ms (100);
          CHECK (compare_get_active (c) == left);

          /* Into the right one: it is now the one the window works on. */
          gtk_widget_grab_focus (GTK_WIDGET (rv));
          wait_ms (100);
          CHECK (tab_shows (b));
          CHECK (title_starts_with ("second.txt"));
          gtk_text_buffer_insert_at_cursor (gtk_text_view_get_buffer (rv),
                                            "x", -1);
          CHECK (find_widget (gtk_notebook_get_tab_label (notebook (), page ()),
                              is_label_saying,
                              "first.txt ⇆ *second.txt") != NULL);
          /* Either side changed: the tab of the two says so. */
          CHECK (tab_shows_modified (TRUE, "dot"));
          gtk_text_buffer_set_modified (gtk_text_view_get_buffer (rv), FALSE);
          CHECK (tab_shows_modified (FALSE, "close"));
        }

        /* Close Tab closes the side in use; the other stays, alone. */
        win_action ("close-tab");
        CHECK (notepad_window_get_n_documents (window ()) == n);
        CHECK (gtk_notebook_get_n_pages (notebook ()) == tabs);
        CHECK (g_object_get_data (G_OBJECT (page ()), "notepad-compare")
               == NULL);
        CHECK (tab_shows (a));
        CHECK (win_action_enabled ("compare"));

        /* Again, then Stop Comparing: a tab each, the left one first. */
        file = g_file_new_for_path (b);
        CHECK (notepad_window_compare_with (window (), file));
        g_object_unref (file);
        {
          GtkWidget *stop = find_widget (page (), is_button_labelled,
                                         "S_top Comparing");
          gint       at = gtk_notebook_get_current_page (notebook ());

          CHECK (stop != NULL);
          if (stop != NULL)
            gtk_button_clicked (GTK_BUTTON (stop));
          CHECK (gtk_notebook_get_n_pages (notebook ()) == tabs + 1);
          CHECK (notepad_window_get_n_documents (window ()) == n + 1);
          CHECK (gtk_notebook_get_current_page (notebook ()) == at);
          CHECK (tab_shows (a));
          gtk_notebook_set_current_page (notebook (), at + 1);
          CHECK (tab_shows (b));
        }

        /* A file already in a tab: that tab joins, no second copy. */
        close_tab_of (a);
        open_file (a);
        file = g_file_new_for_path (b);
        CHECK (notepad_window_compare_with (window (), file));
        g_object_unref (file);
        CHECK (notepad_window_get_n_documents (window ()) == n + 1);
        CHECK (gtk_notebook_get_n_pages (notebook ()) == tabs);

        /* The tab's close button: both go. */
        {
          GtkWidget *close = find_widget (
              gtk_notebook_get_tab_label (notebook (), page ()), is_of_type,
              GSIZE_TO_POINTER (GTK_TYPE_BUTTON));

          CHECK (close != NULL);
          if (close != NULL)
            gtk_button_clicked (GTK_BUTTON (close));
          CHECK (notepad_window_get_n_documents (window ()) == n - 1);
          CHECK (gtk_notebook_get_n_pages (notebook ()) == tabs - 1);
        }
        g_free (a);
        g_free (b);
        g_free (dir);
      }
      break;

    case 42:    /* File > Show Changes: the changes not saved, then decided */
      {
        gchar       *dir = g_path_get_dirname (sample_path);
        gchar       *path = g_build_filename (dir, "changes.txt", NULL);
        GString     *lines = g_string_new (NULL);
        GtkTextIter  start, end;
        gint         k;

        for (k = 1; k <= 20; k++)
          g_string_append_printf (lines, "line %02d\n", k);
        g_file_set_contents (path, lines->str, -1, NULL);
        open_file (path);
        CHECK (!win_action_enabled ("show-changes"));   /* nothing yet */

        /* Line 10 changed, a line added at the end. */
        gtk_text_buffer_get_iter_at_line (buffer (), &start, 9);
        end = start;
        gtk_text_iter_forward_to_line_end (&end);
        gtk_text_buffer_delete (buffer (), &start, &end);
        gtk_text_buffer_insert (buffer (), &start, "line 10 changed", -1);
        gtk_text_buffer_get_end_iter (buffer (), &end);
        gtk_text_buffer_insert (buffer (), &end, "added\n", -1);
        CHECK (win_action_enabled ("show-changes"));
        CHECK (has_accel ("win.show-changes", "<Primary><Shift>d"));

        /* Looked at, and closed: what it showed, and nothing changed. */
        g_timeout_add (300, look_and_click, (gpointer) "_Close");
        win_action ("show-changes");
        CHECK (changes_seen != NULL);
        if (changes_seen != NULL)
          {
            CHECK (strstr (changes_seen, "   10       − line 10\n") != NULL);
            CHECK (strstr (changes_seen,
                           "         10 + line 10 changed\n") != NULL);
            CHECK (strstr (changes_seen, "         21 + added\n") != NULL);
            /* Lines 1 to 6 folded, 7 to 9 shown before the change. */
            CHECK (strstr (changes_seen, "⋯ 6 unchanged lines") != NULL);
            CHECK (strstr (changes_seen, "    7     7   line 07\n") != NULL);
            CHECK (strstr (changes_seen, "line 06") == NULL);
          }
        CHECK (gtk_text_buffer_get_modified (buffer ()));
        CHECK (file_contains (path, lines->str));

        /* Saved from there. */
        g_timeout_add (300, look_and_click, (gpointer) "_Save");
        win_action ("show-changes");
        CHECK (!gtk_text_buffer_get_modified (buffer ()));
        {
          gchar *now = NULL;

          CHECK (g_file_get_contents (path, &now, NULL, NULL) &&
                 strstr (now, "line 10 changed\n") != NULL &&
                 g_str_has_suffix (now, "added\n"));
          g_free (now);
        }
        CHECK (!win_action_enabled ("show-changes"));

        /* Another change, discarded: the text is the file's again. */
        gtk_text_buffer_get_start_iter (buffer (), &start);
        gtk_text_buffer_insert (buffer (), &start, "throw away\n", -1);
        g_timeout_add (300, look_and_click, (gpointer) "_Discard Changes");
        win_action ("show-changes");
        CHECK (changes_seen != NULL &&
               strstr (changes_seen, "+ throw away\n") != NULL);
        CHECK (!gtk_text_buffer_get_modified (buffer ()));
        CHECK (!text_is_prefix ("throw away"));

        /* Closing the tab with changes: Show Changes in the question,
         * Discard Changes there, and the tab goes, the file untouched. */
        gtk_text_buffer_get_start_iter (buffer (), &start);
        gtk_text_buffer_insert (buffer (), &start, "not this either\n", -1);
        click_later ("Show C_hanges…");
        g_timeout_add (600, look_and_click, (gpointer) "_Discard Changes");
        win_action ("close-tab");
        CHECK (changes_seen != NULL &&
               strstr (changes_seen, "+ not this either\n") != NULL);
        CHECK (!tab_shows (path));
        {
          gchar *now = NULL;

          CHECK (g_file_get_contents (path, &now, NULL, NULL) &&
                 !g_str_has_prefix (now, "not this either"));
          g_free (now);
        }
        g_string_free (lines, TRUE);
        g_free (path);
        g_free (dir);
      }
      break;

    case 35:    /* File > Make Default Text Editor: asked first, then done */
      {
        GtkWidget *dialog;

        CHECK (!default_is_ours ("text/plain"));
        g_action_group_activate_action (G_ACTION_GROUP (app), "make-default",
                                        NULL);
        dialog = message_saying ("Make Manzolo Notepad the default");
        CHECK (dialog != NULL);
        if (dialog != NULL)
          gtk_dialog_response (GTK_DIALOG (dialog), GTK_RESPONSE_CANCEL);
        CHECK (!default_is_ours ("text/plain"));     /* "Cancel" changes none */

        g_action_group_activate_action (G_ACTION_GROUP (app), "make-default",
                                        NULL);
        dialog = message_saying ("Make Manzolo Notepad the default");
        CHECK (dialog != NULL);
        if (dialog != NULL)
          gtk_dialog_response (GTK_DIALOG (dialog), GTK_RESPONSE_ACCEPT);
        CHECK (default_is_ours ("text/plain"));
        CHECK (default_is_ours ("text/x-python"));
        CHECK (default_is_ours ("application/json"));
        CHECK (default_is_ours ("text/markdown"));
        dialog = message_saying ("Manzolo Notepad is the default");
        CHECK (dialog != NULL);
        if (dialog != NULL)
          gtk_dialog_response (GTK_DIALOG (dialog), GTK_RESPONSE_CLOSE);
      }
      break;

    case 43:    /* Raised tabs and inset fields in both themes. */
      app_toggle ("dark-theme", FALSE);
      app_toggle ("line-endings", FALSE);
      app_toggle ("line-numbers", TRUE);
      app_toggle ("toolbar", TRUE);
      app_toggle ("wrap", FALSE);
      g_file_set_contents (sample_path, SAMPLE, -1, NULL);
      open_file (sample_path);
      win_action ("reload");
      open_file (windows_path);
      open_file (sample_path);
      check_activity_off ();
      snapshot ("50-look-light.png");
      break;

    case 44:
      CHECK (page_has_its_colour ());
      app_toggle ("dark-theme", TRUE);
      snapshot ("51-look-dark.png");
      break;

    case 45:    /* Enabling the feature exposes only its status button. */
      CHECK (page_has_its_colour ());
      check_light_page ();
      check_looks ();
      app_toggle ("activity-log", TRUE);
      CHECK (gtk_widget_get_visible (activity_widget ("activity-button")));
      CHECK (!gtk_revealer_get_reveal_child (
          GTK_REVEALER (activity_widget ("activity-revealer"))));
      {
        Settings loaded;
        gchar *path = settings_default_path ();

        settings_set_defaults (&loaded);
        settings_load_from (&loaded, path);
        CHECK (loaded.activity_log);
        g_free (path);
      }
      gtk_toggle_button_set_active (
          GTK_TOGGLE_BUTTON (activity_widget ("activity-button")), TRUE);
      break;

    case 46:    /* The real Save, then a reload of an external change. */
      CHECK (gtk_widget_get_mapped (activity_widget ("activity-view")));
      type_text ("Saved from the activity test.\n");
      win_action ("save");
      write_as_another_program (sample_path, SAMPLE);
      notepad_window_check_disk (window ());
      gtk_info_bar_response (GTK_INFO_BAR (info_bar ()), GTK_RESPONSE_ACCEPT);
      {
        gchar *text = activity_text ();
        gchar *saved = g_strrstr (text, "Saved sample.txt");
        gchar *reloaded = g_strrstr (text,
                                     "Reloaded sample.txt (changed on disk)");

        CHECK (saved != NULL && reloaded != NULL && saved < reloaded);
        CHECK (strstr (text, "Session restored") != NULL);
        CHECK (strstr (text, "Discarded changes to") != NULL);
        CHECK (strstr (text, "Closed tab") != NULL);
        CHECK (g_str_has_suffix (gtk_label_get_text (GTK_LABEL (
            activity_widget ("activity-message"))),
            "Reloaded sample.txt (changed on disk)"));
        g_free (text);
      }
      app_toggle ("dark-theme", FALSE);
      snapshot ("52-activity-log.png");
      break;

    case 47:    /* Cancelling a save must not claim it succeeded. */
      {
        GtkTextView *view = GTK_TEXT_VIEW (activity_widget ("activity-view"));
        GtkTextIter end;
        GdkRectangle visible, last;

        gtk_text_buffer_get_end_iter (gtk_text_view_get_buffer (view), &end);
        gtk_text_view_get_visible_rect (view, &visible);
        gtk_text_view_get_iter_location (view, &end, &last);
        CHECK (last.y >= visible.y &&
               last.y + last.height <= visible.y + visible.height);
      }
      {
        gchar *before = activity_text ();
        gchar *after;

        type_text ("Unsaved change. ");
        write_as_another_program (sample_path, OTHER);
        click_later ("_Cancel");
        win_action ("save");
        after = activity_text ();
        CHECK (g_str_equal (before, after));
        g_free (after);
        g_free (before);
        click_later ("_Reload");
        win_action ("reload");
      }
      /* Disabling while the strip is open removes every log widget. */
      app_toggle ("activity-log", FALSE);
      check_activity_off ();
      app_toggle ("activity-log", TRUE);
      CHECK (!gtk_revealer_get_reveal_child (
          GTK_REVEALER (activity_widget ("activity-revealer"))));
      gtk_toggle_button_set_active (
          GTK_TOGGLE_BUTTON (activity_widget ("activity-button")), TRUE);
      break;

    case 48:
      {
        gchar *text = activity_text ();

        CHECK (strstr (text, "Saved sample.txt") != NULL);
        g_free (text);
      }
      gtk_toggle_button_set_active (
          GTK_TOGGLE_BUTTON (activity_widget ("activity-button")), FALSE);
      break;

    case 49:
      CHECK (!gtk_widget_get_mapped (activity_widget ("activity-view")));
      /* A transient message expires even with the strip closed. */
      win_action ("save");
      break;

    case 50:
    case 51:
    case 52:
    case 53:
    case 54:
    case 55:
    case 56:
    case 57:
      break;

    case 58:
      CHECK (!gtk_widget_get_mapped (activity_widget ("activity-message")));
      test_preferences_look ();
      test_editing_preferences ();
  test_block_indent ();
      app_toggle ("activity-log", FALSE);
      check_activity_off ();

      /* A line too long to show unwrapped (a JSON of one line): that file
       * wraps with wrapping off; one with short lines does not. */
      {
        gchar   *folder = g_path_get_dirname (sample_path);
        gchar   *path = g_build_filename (folder, "one-line.json", NULL);
        GString *json = g_string_new ("{");
        gint     i;

        for (i = 0; i < 3000; i++)
          g_string_append_printf (json, i % 2 ? "\"k%d\":%d," : "\"k%d\": %d,",
                                  i, i);     /* some spaces, to mark */
        g_string_append (json, "\"end\":0}");
        CHECK (g_file_set_contents (path, json->str, json->len, NULL));
        CHECK (!settings_get ()->wrap);
        open_file (path);
        /* Word Wrap is turned on, and the View menu shows it... */
        CHECK (settings_get ()->wrap);
        CHECK (g_variant_get_boolean (g_action_group_get_action_state (
            G_ACTION_GROUP (app), "wrap")));
        CHECK (gtk_text_view_get_wrap_mode (editor_get_view (editor ())) !=
               GTK_WRAP_NONE);
        /* ...where it is turned off again, and the user's choice holds. */
        g_action_group_change_action_state (G_ACTION_GROUP (app), "wrap",
                                            g_variant_new_boolean (FALSE));
        CHECK (gtk_text_view_get_wrap_mode (editor_get_view (editor ())) ==
               GTK_WRAP_NONE);
        /* Unwrapped, left and right still move one character at once (GTK's
         * visual way took 14 s a step on such a line, and froze the window)... */
        {
          GtkTextBuffer *b = buffer ();
          GtkTextIter    at;
          gint64         start;

          gtk_text_buffer_get_iter_at_offset (b, &at, 10000);
          gtk_text_buffer_place_cursor (b, &at);
          start = g_get_monotonic_time ();
          g_signal_emit_by_name (editor_get_view (editor ()), "move-cursor",
                                 GTK_MOVEMENT_VISUAL_POSITIONS, 3, FALSE);
          g_signal_emit_by_name (editor_get_view (editor ()), "move-cursor",
                                 GTK_MOVEMENT_VISUAL_POSITIONS, -1, FALSE);
          CHECK (g_get_monotonic_time () - start < 1000 * 1000);
          gtk_text_buffer_get_iter_at_mark (b, &at,
                                            gtk_text_buffer_get_insert (b));
          CHECK (gtk_text_iter_get_offset (&at) == 10002);
        }
        /* ...and the end-of-line marks cost a frame what the screen shows, not
         * the whole line (they walked all of it: 180 ms a frame against 12). */
        {
          gint64 plain, marked;

          app_toggle ("line-endings", FALSE);
          plain = draw_time ();
          app_toggle ("line-endings", TRUE);
          marked = draw_time ();
          app_toggle ("line-endings", FALSE);
          if (!(marked < 3 * plain + 30 * 1000))
            g_printerr ("drawing: %" G_GINT64_FORMAT " us plain, %"
                        G_GINT64_FORMAT " us with marks\n", plain, marked);
          CHECK (marked < 3 * plain + 30 * 1000);
        }
        open_file (sample_path);
        CHECK (!settings_get ()->wrap);
        close_tab_of (path);
        /* A double click on a key of a JSON of one line without spaces
         * selects it at once: GtkSourceView's own way of selecting looks for
         * the next space each time, 2.5 s a click there. */
        {
          gchar       *tight = g_build_filename (folder, "tight.json", NULL);
          GString     *keys = g_string_new ("{");
          GtkTextView *view;
          GdkWindow   *text;
          GtkTextIter  at, start, end;
          GdkRectangle cell;
          gint         x, y;
          gint64       begin;
          gchar       *word;

          for (i = 0; i < 3000; i++)
            g_string_append_printf (keys, "\"k%d\":%d,", i, i);
          g_string_append (keys, "\"end\":0}");
          CHECK (g_file_set_contents (tight, keys->str, keys->len, NULL));
          app_toggle ("wrap", TRUE);
          open_file (tight);
          view = editor_get_view (editor ());
          text = gtk_text_view_get_window (view, GTK_TEXT_WINDOW_TEXT);
          gtk_text_buffer_get_iter_at_offset (buffer (), &at, 100);
          while (gtk_text_iter_get_char (&at) != 'k')
            gtk_text_iter_forward_char (&at);
          gtk_text_iter_forward_char (&at);          /* inside "k12" */
          gtk_text_buffer_place_cursor (buffer (), &at);
          gtk_text_view_scroll_to_iter (view, &at, 0.0, TRUE, 0.0, 0.5);
          while (gtk_events_pending ())
            gtk_main_iteration ();
          gtk_text_view_get_iter_location (view, &at, &cell);
          gtk_text_view_buffer_to_window_coords (view, GTK_TEXT_WINDOW_TEXT,
                                                 cell.x + 2,
                                                 cell.y + cell.height / 2,
                                                 &x, &y);
          begin = g_get_monotonic_time ();
          put_button (text, GDK_BUTTON_PRESS, x, y);
          put_button (text, GDK_BUTTON_RELEASE, x, y);
          put_button (text, GDK_BUTTON_PRESS, x, y);
          put_button (text, GDK_2BUTTON_PRESS, x, y);
          put_button (text, GDK_BUTTON_RELEASE, x, y);
          while (gtk_events_pending ())
            gtk_main_iteration ();
          begin = g_get_monotonic_time () - begin;
          if (begin >= 300 * 1000)
            g_printerr ("double click: %" G_GINT64_FORMAT " us\n", begin);
          CHECK (begin < 300 * 1000);
          CHECK (gtk_text_buffer_get_selection_bounds (buffer (), &start,
                                                       &end));
          word = gtk_text_iter_get_text (&start, &end);
          CHECK (word[0] == 'k' && g_ascii_isdigit (word[1]));
          g_free (word);
          /* Ctrl+arrows go by words as GtkTextView does, and fast on the
           * line (GtkSourceView's own way took 116 ms a step on such). */
          {
            GtkTextBuffer *b = buffer ();
            GtkTextIter    at, expected;
            gint64         start;
            gint           moves;

            gtk_text_buffer_get_iter_at_offset (b, &at, 10000);
            gtk_text_buffer_place_cursor (b, &at);
            expected = at;
            gtk_text_iter_forward_word_end (&expected);
            g_signal_emit_by_name (editor_get_view (editor ()), "move-cursor",
                                   GTK_MOVEMENT_WORDS, 1, FALSE);
            gtk_text_buffer_get_iter_at_mark (b, &at,
                                              gtk_text_buffer_get_insert (b));
            CHECK (gtk_text_iter_equal (&at, &expected));
            start = g_get_monotonic_time ();
            for (moves = 0; moves < 10; moves++)
              g_signal_emit_by_name (editor_get_view (editor ()), "move-cursor",
                                     GTK_MOVEMENT_WORDS, 1, FALSE);
            CHECK (g_get_monotonic_time () - start < 400 * 1000);
          }
          app_toggle ("wrap", FALSE);
          while (gtk_events_pending ())   /* relaid out before it closes */
            gtk_main_iteration ();
          close_tab_of (tight);
          g_string_free (keys, TRUE);
          g_free (tight);
        }
        /* Tools > Format Document: a JSON laid out with the editor's indent
         * (a tab), undone in one step; a broken one told, and left alone;
         * another language through its formatter, found in PATH. */
        {
          gchar       *messy = g_build_filename (folder, "messy.json", NULL);
          gchar       *script = g_build_filename (folder, "script.sh", NULL);
          gchar       *bin = g_build_filename (folder, "bin", NULL);
          gchar       *fake = g_build_filename (bin, "shfmt", NULL);
          gchar       *old_path = g_strdup (g_getenv ("PATH"));
          gchar       *text, *new_path;
          GMenuModel  *bar = gtk_application_get_menubar (app);
          gint64       until;
          const gchar *json = "{\"a\":[1,2],\"b\":{\"c\":true}}";

          CHECK (menu_runs (bar, "win.format"));
          {                             /* Tools > Format, a submenu */
            GMenuModel *tools = g_menu_model_get_item_link (
                bar, g_menu_model_get_n_items (bar) - 2, G_MENU_LINK_SUBMENU);
            GMenuModel *first = g_menu_model_get_item_link (
                tools, 0, G_MENU_LINK_SECTION);
            GMenuModel *format = g_menu_model_get_item_link (
                first, 0, G_MENU_LINK_SUBMENU);
            gchar     **keys;

            CHECK (format != NULL && menu_runs (format, "win.format") &&
                   menu_runs (format, "win.compact"));
            keys = gtk_application_get_accels_for_action (app, "win.format");
            CHECK (keys[0] != NULL && g_str_equal (keys[0], "<Primary><Shift>l"));
            g_strfreev (keys);
            g_clear_object (&format);
            g_object_unref (first);
            g_object_unref (tools);
          }
          CHECK (menu_runs (bar, "win.convert-lf"));
          CHECK (menu_runs (bar, "win.convert-crlf"));
          CHECK (g_file_set_contents (messy, json, -1, NULL));
          open_file (messy);
          win_action ("format");
          text = buffer_text (buffer ());
          CHECK (g_str_equal (text, "{\n\t\"a\": [\n\t\t1,\n\t\t2\n\t],\n"
                                    "\t\"b\": {\n\t\t\"c\": true\n\t}\n}"));
          g_free (text);
          win_action ("undo");
          text = buffer_text (buffer ());
          CHECK (g_str_equal (text, json));
          g_free (text);
          win_action ("format");          /* laid out, then compact */
          win_action ("compact");
          text = buffer_text (buffer ());
          CHECK (g_str_equal (text, "{\"a\":[1,2],\"b\":{\"c\":true}}"));
          g_free (text);
          CHECK (menu_runs (bar, "win.compact"));
          win_action ("undo");
          win_action ("undo");
          text = buffer_text (buffer ());
          CHECK (g_str_equal (text, json));
          g_free (text);

          /* One line over the limit: no colours; laid out, they come
           * back; compact again, they go. */
          {
            GString *one = g_string_new ("[");
            gint     k;

            for (k = 0; k < 800; k++)
              g_string_append_printf (one, "%s\"item%d\"", k ? "," : "", k);
            g_string_append (one, "]");
            gtk_text_buffer_set_text (buffer (), one->str, -1);
            win_action ("save");
            win_action ("reload");
            CHECK (strstr (syntax_label (buffer ()), "too long") != NULL);
            win_action ("format");
            CHECK (strstr (syntax_label (buffer ()), "too long") == NULL);
            CHECK (gtk_source_buffer_get_highlight_syntax (
                GTK_SOURCE_BUFFER (buffer ())));
            win_action ("compact");
            CHECK (strstr (syntax_label (buffer ()), "too long") != NULL);
            g_string_free (one, TRUE);
          }

          gtk_text_buffer_set_text (buffer (), "{\"a\":}", -1);
          g_timeout_add (100, read_error_and_close, NULL);
          win_action ("format");
          CHECK (error_seen != NULL &&
                 strstr (error_seen, "line 1, column 6") != NULL);
          text = buffer_text (buffer ());
          CHECK (g_str_equal (text, "{\"a\":}"));
          g_free (text);
          gtk_text_buffer_set_text (buffer (), json, -1);
          win_action ("save");
          close_tab_of (messy);

          g_mkdir_with_parents (bin, 0700);
          CHECK (g_file_set_contents (fake, "#!/bin/sh\ntr a-z A-Z\n", -1,
                                      NULL));
          g_chmod (fake, 0700);
          new_path = g_strconcat (bin, ":", old_path, NULL);
          g_setenv ("PATH", new_path, TRUE);
          CHECK (g_file_set_contents (script, "#!/bin/sh\necho hi\n", -1,
                                      NULL));
          open_file (script);
          win_action ("format");
          until = g_get_monotonic_time () + 10 * G_USEC_PER_SEC;
          do
            {
              g_main_context_iteration (NULL, FALSE);
              text = buffer_text (buffer ());
              if (strstr (text, "ECHO") != NULL ||
                  g_get_monotonic_time () > until)
                break;
              g_free (text);
              g_usleep (10 * 1000);
            }
          while (TRUE);
          CHECK (g_str_equal (text, "#!/BIN/SH\nECHO HI\n"));
          g_free (text);
          CHECK (win_action_enabled ("format"));   /* ready again */
          g_setenv ("PATH", old_path, TRUE);
          win_action ("undo");
          close_tab_of (script);
          g_remove (fake);
          g_rmdir (bin);
          g_free (new_path);
          g_free (old_path);
          g_free (fake);
          g_free (bin);
          g_free (script);
          g_free (messy);
        }
        /* File > Open Recent: a closed tab goes first in it; Ctrl+Shift+T
         * opens it again and takes it out; a file gone is told and taken
         * out; Clear List empties it, and its store. */
        {
          gchar *one = g_build_filename (folder, "recent-one.txt", NULL);
          gchar *two = g_build_filename (folder, "recent-two.txt", NULL);
          gchar *store = g_build_filename (g_get_user_data_dir (),
                                           "manzolo-notepad", "recent.ini",
                                           NULL);
          gchar *expected, *menu;

          CHECK (g_file_set_contents (one, "one\n", -1, NULL));
          CHECK (g_file_set_contents (two, "two\n", -1, NULL));
          g_action_group_activate_action (G_ACTION_GROUP (app),
                                          "clear-recent", NULL);
          open_file (one);
          open_file (two);
          close_tab_of (one);
          close_tab_of (two);
          expected = g_strconcat (two, "|", one, NULL);
          menu = recent_in_menu ();
          CHECK (g_str_equal (menu, expected));
          g_free (menu);
          g_free (expected);
          CHECK (g_file_test (store, G_FILE_TEST_IS_REGULAR));

          win_action ("reopen-closed");
          CHECK (tab_shows (two));
          menu = recent_in_menu ();
          CHECK (g_str_equal (menu, one));
          g_free (menu);
          close_tab_of (two);

          g_remove (one);               /* one, gone: told, taken out */
          g_timeout_add (100, read_error_and_close, NULL);
          g_action_group_activate_action (G_ACTION_GROUP (window ()),
                                          "open-recent",
                                          g_variant_new_string (one));
          CHECK (error_seen != NULL &&
                 strstr (error_seen, "no longer there") != NULL);
          menu = recent_in_menu ();
          CHECK (g_str_equal (menu, two));
          g_free (menu);

          g_action_group_activate_action (G_ACTION_GROUP (app),
                                          "clear-recent", NULL);
          menu = recent_in_menu ();
          CHECK (g_str_equal (menu, ""));
          g_free (menu);
          CHECK (!g_file_test (store, G_FILE_TEST_EXISTS));
          CHECK (!g_action_group_get_action_enabled (G_ACTION_GROUP (app),
                                                     "clear-recent"));
          g_remove (two);
          g_free (store);
          g_free (two);
          g_free (one);
        }
        /* A line under the limit that wraps past the bottom of the screen
         * has its spaces marked on the rows that show (it had none: the
         * marks stopped at the first line ending below the screen). */
        {
          gchar           *wrapped = g_build_filename (folder, "wrapped.txt",
                                                       NULL);
          GString         *words = g_string_new (NULL);
          cairo_surface_t *plain, *marked;

          while (words->len < 1900)          /* tabs: wide on screen */
            g_string_append (words, "word \t");
          CHECK (g_file_set_contents (wrapped, words->str, words->len, NULL));
          app_toggle ("wrap", TRUE);
          open_file (wrapped);
          plain = draw_view ();
          {
            GdkRectangle seen, last;
            GtkTextIter  end;

            gtk_text_buffer_get_end_iter (buffer (), &end);
            gtk_text_view_get_visible_rect (editor_get_view (editor ()),
                                            &seen);
            gtk_text_view_get_iter_location (editor_get_view (editor ()),
                                             &end, &last);
            CHECK (last.y > seen.y + seen.height);   /* it does go below */
          }
          app_toggle ("line-endings", TRUE);
          marked = draw_view ();
          app_toggle ("line-endings", FALSE);
          CHECK (!same_picture (plain, marked));
          cairo_surface_destroy (plain);
          cairo_surface_destroy (marked);
          app_toggle ("wrap", FALSE);
          while (gtk_events_pending ())   /* relaid out before it closes */
            gtk_main_iteration ();
          close_tab_of (wrapped);
          g_string_free (words, TRUE);
          g_free (wrapped);
        }
        g_string_free (json, TRUE);
        g_free (path);
        g_free (folder);
      }
      /* Restore the final cursor fixture used by the shutdown check. */
      open_file (windows_path);
      editor_set_cursor (editor (), 2, 5);
      break;

    case 59:
      CHECK (settings_get ()->syntax_highlighting);
      CHECK (menu_runs (gtk_application_get_menubar (app),
                        "app.syntax-highlighting"));
      app_toggle ("dark-theme", FALSE);
      open_file (json_path);
      break;

    case 60:
      check_syntax ("JSON", 5, TRUE);
      /* Kate by default; another scheme from the preferences reaches the
       * open document at once, and is kept. */
      {
        GtkSourceBuffer *b = GTK_SOURCE_BUFFER (buffer ());
        GtkWidget       *dialog, *scheme;

        CHECK (g_str_equal (gtk_source_style_scheme_get_id (
                                gtk_source_buffer_get_style_scheme (b)),
                            "kate"));
        g_action_group_activate_action (G_ACTION_GROUP (app), "preferences",
                                        NULL);
        dialog = find_toplevel (GTK_TYPE_DIALOG);
        scheme = dialog != NULL ? find_widget (dialog, is_named,
                                               "syntax-scheme")
                                : NULL;
        CHECK (scheme != NULL);
        if (scheme != NULL)
          {
            gtk_combo_box_set_active_id (GTK_COMBO_BOX (scheme), "classic");
            CHECK (g_str_equal (gtk_source_style_scheme_get_id (
                                    gtk_source_buffer_get_style_scheme (b)),
                                "classic"));
            CHECK (g_str_equal (settings_get ()->syntax_scheme, "classic"));
            gtk_combo_box_set_active_id (GTK_COMBO_BOX (scheme), "kate");
            CHECK (g_str_equal (gtk_source_style_scheme_get_id (
                                    gtk_source_buffer_get_style_scheme (b)),
                                "kate"));
          }
        if (dialog != NULL)
          gtk_widget_destroy (dialog);
      }
      editor_set_cursor (editor (), 1, 2);
      snapshot ("53-syntax-json.png");
      break;

    case 61:
      open_file (c_path);
      app_toggle ("dark-theme", TRUE);
      break;

    case 62:
      check_syntax ("C", 0, TRUE);
      CHECK (g_str_equal (gtk_source_style_scheme_get_id (
                              gtk_source_buffer_get_style_scheme (
                                  GTK_SOURCE_BUFFER (buffer ()))),
                          "oblivion"));
      editor_set_cursor (editor (), 5, 2);      /* after the brace */
      snapshot ("54-syntax-c.png");
      break;

    case 63:
      app_toggle ("syntax-highlighting", FALSE);
      break;

    case 64:
      check_syntax ("C", 0, FALSE);
      snapshot ("55-syntax-off.png");
      {
        Settings loaded;
        gchar *path = settings_default_path ();

        settings_set_defaults (&loaded);
        settings_load_from (&loaded, path);
        CHECK (!loaded.syntax_highlighting);
        g_free (path);
      }
      break;

    case 65:
      app_toggle ("syntax-highlighting", TRUE);
      test_syntax_changes ();
      close_tab_of (json_path);
      close_tab_of (c_path);
      check_launch ();
#ifdef G_OS_UNIX
      check_terminal ();
#endif
      open_file (windows_path);
      editor_set_cursor (editor (), 2, 5);
      break;

    default:
      /* Unsaved changes: closing says so first (Preferences, on by
       * default), and kept them all the same (the script looks for
       * them). */
      gtk_text_buffer_insert_at_cursor (buffer (), "typed before quitting",
                                        -1);
      /* Quit, then thought better of: still running, the text there. */
      click_later ("_Cancel");
      g_action_group_activate_action (G_ACTION_GROUP (app), "quit", NULL);
      CHECK (question_was_about ("unsaved changes"));
      CHECK (window () != NULL);
      CHECK (gtk_text_buffer_get_modified (buffer ()));
      /* The close button of the window, then Close: the window goes, its
       * tabs kept (main() and the script look); a shutdown (SIGTERM) is
       * tried by the script, and never asks. */
      g_clear_pointer (&dialog_question, g_free);
      click_later ("_Close");
      gtk_window_close (GTK_WINDOW (window ()));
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
  json_path = g_build_filename (dir, "settings.json", NULL);
  c_path = g_build_filename (dir, "hello.c", NULL);
  g_file_set_contents (json_path,
      "{\n  \"name\": \"Manzolo Notepad\",\n  \"colours\": true,\n"
      "  \"version\": 4,\n  \"items\": [1, 2, 3],\n  \"empty\": null\n}\n", -1, NULL);
  g_file_set_contents (c_path,
      "/* A small C program. */\n#include <stdio.h>\n\n"
      "int main (void)\n{\n  const char *message = \"Hello, colours!\";\n"
      "  puts (message);\n  return 0;\n}\n", -1, NULL);
  sample_path = g_build_filename (dir, "sample.txt", NULL);
  windows_path = g_build_filename (dir, "windows.txt", NULL);
  binary_path = g_build_filename (dir, "program.bin", NULL);
  new_path = g_build_filename (dir, "nuovo.txt", NULL);
  g_file_set_contents (sample_path, SAMPLE, -1, NULL);
  g_file_set_contents (windows_path, WINDOWS, -1, NULL);
  g_file_set_contents (binary_path, BINARY, sizeof BINARY - 1, NULL);
  /* "Large" for the limits the test sets: 1,000 lines of 10 bytes. */
  medium_path = g_build_filename (dir, "medium.txt", NULL);
  large_path = g_build_filename (dir, "large.txt", NULL);
  {
    GString *lines = g_string_new (NULL);
    gint     i;

    for (i = 0; i < 1000; i++)
      g_string_append_printf (lines, "line %04d\n", i);
    g_file_set_contents (large_path, lines->str, lines->len, NULL);
    g_file_set_contents (medium_path, lines->str, 2000, NULL);
    /* Lines wider than the window. */
    g_string_truncate (lines, 0);
    for (i = 0; i < 300; i++)
      {
        g_string_append_printf (lines, "%04d ", i);
        g_string_append (lines, "wide ");
        while (lines->len % 400 != 399)
          g_string_append_c (lines, '.');
        g_string_append_c (lines, '\n');
      }
    wide_path = g_build_filename (dir, "wide.txt", NULL);
    g_file_set_contents (wide_path, lines->str, lines->len, NULL);
    /* The large one again, in UTF-16 little-endian with its mark. */
    g_string_assign (lines, "\xff\xfe");
    for (i = 0; i < 1000; i++)
      {
        gchar *line = g_strdup_printf ("line %04d\n", i);
        gchar *p;

        for (p = line; *p != '\0'; p++)
          {
            g_string_append_c (lines, *p);
            g_string_append_c (lines, '\0');
          }
        g_free (line);
      }
    utf16_path = g_build_filename (dir, "utf16.txt", NULL);
    g_file_set_contents (utf16_path, lines->str, lines->len, NULL);
    /* One line of 3,000 letters of two bytes each. */
    g_string_truncate (lines, 0);
    for (i = 0; i < 3000; i++)
      g_string_append (lines, "\xc3\xa9");
    g_string_append_c (lines, '\n');
    long_path = g_build_filename (dir, "long.txt", NULL);
    g_file_set_contents (long_path, lines->str, lines->len, NULL);
    grow_path = g_build_filename (dir, "grow.txt", NULL);
    g_string_free (lines, TRUE);
  }

  app = notepad_app_new (G_APPLICATION_NON_UNIQUE);
  g_signal_connect_after (app, "startup", G_CALLBACK (on_startup_done), NULL);
  /* The sample goes in as a file named on the command line would. */
  app_argv[0] = argv[0];
  app_argv[1] = sample_path;
  app_argv[2] = NULL;
  /* A desktop with a dark theme, as Andrea's: with the dark theme off in
   * the program, the program is light all the same. */
  gtk_init (NULL, NULL);
  g_object_set (gtk_settings_get_default (), "gtk-theme-name", "Adwaita-dark",
                "gtk-cursor-blink", FALSE, NULL);
  g_application_run (G_APPLICATION (app), 2, app_argv);
  g_object_unref (app);

  if (!question_was_about ("unsaved changes"))
    {
      g_printerr ("FAILED: closing with unsaved changes did not say so\n");
      failures++;
    }

  /* Closing the window kept where the cursor was in each file. */
  {
    gint line = 0, column = 0;

    if (!positions_recall (NULL, windows_path, &line, &column) ||
        line != 2 || column != 5 + (gint) strlen ("typed before quitting"))
      {
        g_printerr ("FAILED: closing the window did not keep the position "
                    "in the file (%d, %d)\n", line, column);
        failures++;
      }
  }

  g_remove (json_path);
  g_remove (c_path);
  g_free (json_path);
  g_free (c_path);
  g_remove (sample_path);
  g_remove (windows_path);
  g_remove (binary_path);
  g_remove (new_path);
  g_remove (medium_path);
  g_remove (large_path);
  g_remove (wide_path);
  g_remove (utf16_path);
  g_remove (long_path);
  g_remove (grow_path);
  g_rmdir (dir);
  g_free (sample_path);
  g_free (windows_path);
  g_free (binary_path);
  g_free (new_path);
  g_free (dir);
  g_free (dialog_question);

  if (failures > 0)
    g_printerr ("%d check(s) failed\n", failures);
  return failures > 0 ? 1 : 0;
}
