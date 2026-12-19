/* editor.c - the text area. See editor.h. */
#include "editor.h"

#include "undo.h"

#define GUTTER_PADDING 6    /* pixels on each side of the line numbers */

struct _Editor {
  GtkWidget      *scroller;
  GtkTextView    *view;
  GtkTextBuffer  *buffer;
  UndoStack      *undo;
  GtkCssProvider *font_css;
  GtkTextTag     *line_tag;       /* background of the current line */
  gboolean        line_numbers;
  gboolean        highlight_line;
  gboolean        show_line_endings;
  gint            gutter_digits;  /* digits the gutter is sized for */
  gint            current_line;
};

static gint
count_digits (gint n)
{
  gint digits = 1;

  while (n >= 10)
    {
      n /= 10;
      digits++;
    }
  return digits;
}

/* The line numbers live in the left border window of the text view, which
 * must be as wide as the largest number. */
static void
update_gutter (Editor *e, gboolean force)
{
  gint digits, width;

  if (!e->line_numbers)
    {
      if (e->gutter_digits != 0 || force)
        gtk_text_view_set_border_window_size (e->view, GTK_TEXT_WINDOW_LEFT, 0);
      e->gutter_digits = 0;
      return;
    }

  digits = MAX (2, count_digits (gtk_text_buffer_get_line_count (e->buffer)));
  if (digits == e->gutter_digits && !force)
    return;
  e->gutter_digits = digits;

  gchar       *sample = g_strnfill (digits, '9');
  PangoLayout *layout = gtk_widget_create_pango_layout (GTK_WIDGET (e->view),
                                                        sample);
  pango_layout_get_pixel_size (layout, &width, NULL);
  g_object_unref (layout);
  g_free (sample);

  gtk_text_view_set_border_window_size (e->view, GTK_TEXT_WINDOW_LEFT,
                                        width + 2 * GUTTER_PADDING);
}

/* Follows the cursor: moves the highlight to its line and has the gutter
 * redrawn, since the current line number is drawn stronger. */
static void
refresh_current_line (Editor *e, gboolean force)
{
  GtkTextIter iter, start, end;
  gint        line;

  gtk_text_buffer_get_iter_at_mark (e->buffer, &iter,
                                    gtk_text_buffer_get_insert (e->buffer));
  line = gtk_text_iter_get_line (&iter);
  if (line == e->current_line && !force)
    return;
  e->current_line = line;

  if (e->highlight_line)
    {
      gtk_text_buffer_get_bounds (e->buffer, &start, &end);
      gtk_text_buffer_remove_tag (e->buffer, e->line_tag, &start, &end);

      start = iter;
      gtk_text_iter_set_line_offset (&start, 0);
      end = start;
      gtk_text_iter_forward_line (&end);
      gtk_text_buffer_apply_tag (e->buffer, e->line_tag, &start, &end);
    }

  if (e->line_numbers)
    gtk_widget_queue_draw (GTK_WIDGET (e->view));
}

static void
on_buffer_changed (GtkTextBuffer *buffer, gpointer user_data)
{
  Editor *e = user_data;

  update_gutter (e, FALSE);
  refresh_current_line (e, TRUE);
}

static void
on_mark_set (GtkTextBuffer *buffer,
             GtkTextIter   *location,
             GtkTextMark   *mark,
             gpointer       user_data)
{
  if (mark == gtk_text_buffer_get_insert (buffer))
    refresh_current_line (user_data, FALSE);
}

/* The theme or the font changed: the highlight takes a faint shade of the
 * text colour, so it works on light and dark themes alike. */
static void
on_style_updated (GtkWidget *widget, gpointer user_data)
{
  Editor          *e = user_data;
  GtkStyleContext *context = gtk_widget_get_style_context (widget);
  GdkRGBA          color;

  gtk_style_context_get_color (context, GTK_STATE_FLAG_NORMAL, &color);
  color.alpha = 0.08;
  g_object_set (e->line_tag, "paragraph-background-rgba", &color, NULL);

  update_gutter (e, TRUE);
}

static void
on_scrolled (GtkAdjustment *adjustment, gpointer user_data)
{
  Editor *e = user_data;

  if (e->line_numbers)
    gtk_widget_queue_draw (GTK_WIDGET (e->view));
}

/* Marks where each line ends, and how: an arrow for a plain line feed,
 * "CR" before it for the carriage return of Windows files. Drawn over the
 * text, only for the lines that are on screen: the text itself is not
 * touched. */
static void
draw_line_endings (Editor *e, GtkWidget *widget, cairo_t *cr)
{
  GdkWindow       *text_window;
  GdkRectangle     visible;
  GtkTextIter      iter;
  GtkStyleContext *context;
  GdkRGBA          color;
  PangoLayout     *layout;

  if (!e->show_line_endings)
    return;
  text_window = gtk_text_view_get_window (e->view, GTK_TEXT_WINDOW_TEXT);
  if (text_window == NULL || !gtk_cairo_should_draw_window (cr, text_window))
    return;

  context = gtk_widget_get_style_context (widget);
  gtk_style_context_get_color (context, gtk_style_context_get_state (context),
                               &color);
  color.alpha = 0.45;
  layout = gtk_widget_create_pango_layout (widget, NULL);

  cairo_save (cr);
  gtk_cairo_transform_to_window (cr, widget, text_window);
  gdk_cairo_set_source_rgba (cr, &color);

  gtk_text_view_get_visible_rect (e->view, &visible);
  gtk_text_view_get_line_at_y (e->view, &iter, visible.y, NULL);

  do
    {
      GtkTextIter  end = iter;
      GdkRectangle where;
      const gchar *mark = NULL;
      gunichar     ch;
      gint         x, y;

      if (!gtk_text_iter_ends_line (&end))
        gtk_text_iter_forward_to_line_end (&end);
      gtk_text_view_get_iter_location (e->view, &end, &where);
      if (where.y > visible.y + visible.height)
        break;

      /* The last line of the text may end without a line break. */
      ch = gtk_text_iter_get_char (&end);
      if (ch == '\n')
        mark = "↵";
      else if (ch == '\r')
        {
          GtkTextIter next = end;

          gtk_text_iter_forward_char (&next);
          mark = gtk_text_iter_get_char (&next) == '\n' ? "CR↵" : "CR";
        }

      if (mark != NULL)
        {
          gtk_text_view_buffer_to_window_coords (e->view, GTK_TEXT_WINDOW_TEXT,
                                                 where.x, where.y, &x, &y);
          pango_layout_set_text (layout, mark, -1);
          cairo_move_to (cr, x + 2, y);
          pango_cairo_show_layout (cr, layout);
        }
    }
  while (gtk_text_iter_forward_line (&iter));

  cairo_restore (cr);
  g_object_unref (layout);
}

/* Draws the line numbers, only for the lines that are on screen. */
static void
draw_line_numbers (Editor *e, GtkWidget *widget, cairo_t *cr)
{
  GdkWindow       *gutter;
  GdkRectangle     visible;
  GtkTextIter      iter;
  GtkStyleContext *context;
  GdkRGBA          color;
  PangoLayout     *layout;
  gchar            number[16];

  if (!e->line_numbers)
    return;
  gutter = gtk_text_view_get_window (e->view, GTK_TEXT_WINDOW_LEFT);
  if (gutter == NULL || !gtk_cairo_should_draw_window (cr, gutter))
    return;

  context = gtk_widget_get_style_context (widget);
  gtk_style_context_get_color (context, gtk_style_context_get_state (context),
                               &color);

  layout = gtk_widget_create_pango_layout (widget, NULL);
  pango_layout_set_alignment (layout, PANGO_ALIGN_RIGHT);
  pango_layout_set_width (layout, (gdk_window_get_width (gutter) -
                                   GUTTER_PADDING) * PANGO_SCALE);

  cairo_save (cr);
  gtk_cairo_transform_to_window (cr, widget, gutter);

  gtk_text_view_get_visible_rect (e->view, &visible);
  gtk_text_view_get_line_at_y (e->view, &iter, visible.y, NULL);

  for (;;)
    {
      gint y, height, window_y;
      gint line = gtk_text_iter_get_line (&iter);

      gtk_text_view_get_line_yrange (e->view, &iter, &y, &height);
      if (y > visible.y + visible.height)
        break;
      gtk_text_view_buffer_to_window_coords (e->view, GTK_TEXT_WINDOW_LEFT,
                                             0, y, NULL, &window_y);

      g_snprintf (number, sizeof number, "%d", line + 1);
      pango_layout_set_text (layout, number, -1);
      color.alpha = line == e->current_line ? 1.0 : 0.45;
      gdk_cairo_set_source_rgba (cr, &color);
      cairo_move_to (cr, 0, window_y);
      pango_cairo_show_layout (cr, layout);

      /* forward_line() returns FALSE on the last line, but it has still
       * moved if the text ends with an empty line: number that one too. */
      if (!gtk_text_iter_forward_line (&iter) &&
          gtk_text_iter_get_line (&iter) == line)
        break;
    }

  cairo_restore (cr);
  g_object_unref (layout);
}

static gboolean
on_view_draw (GtkWidget *widget, cairo_t *cr, gpointer user_data)
{
  draw_line_endings (user_data, widget, cr);
  draw_line_numbers (user_data, widget, cr);
  return FALSE;
}

Editor *
editor_new (void)
{
  Editor *e = g_new0 (Editor, 1);

  e->buffer = gtk_text_buffer_new (NULL);
  e->view = GTK_TEXT_VIEW (gtk_text_view_new_with_buffer (e->buffer));
  g_object_ref_sink (e->view);
  e->undo = undo_stack_new (e->buffer);
  e->current_line = -1;

  gtk_text_view_set_left_margin (e->view, 6);
  gtk_text_view_set_right_margin (e->view, 6);
  gtk_text_view_set_top_margin (e->view, 2);
  gtk_text_view_set_bottom_margin (e->view, 2);

  /* Created first, so every other tag has a higher priority. */
  e->line_tag = gtk_text_buffer_create_tag (e->buffer, "current-line", NULL);

  e->font_css = gtk_css_provider_new ();
  gtk_style_context_add_provider (
      gtk_widget_get_style_context (GTK_WIDGET (e->view)),
      GTK_STYLE_PROVIDER (e->font_css),
      GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);

  e->scroller = gtk_scrolled_window_new (NULL, NULL);
  gtk_scrolled_window_set_policy (GTK_SCROLLED_WINDOW (e->scroller),
                                  GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
  gtk_container_add (GTK_CONTAINER (e->scroller), GTK_WIDGET (e->view));

  g_signal_connect (e->buffer, "changed", G_CALLBACK (on_buffer_changed), e);
  g_signal_connect (e->buffer, "mark-set", G_CALLBACK (on_mark_set), e);
  g_signal_connect (e->view, "style-updated",
                    G_CALLBACK (on_style_updated), e);
  /* After the view has drawn itself, so the numbers end up on top. */
  g_signal_connect_after (e->view, "draw", G_CALLBACK (on_view_draw), e);
  g_signal_connect (
      gtk_scrolled_window_get_vadjustment (GTK_SCROLLED_WINDOW (e->scroller)),
      "value-changed", G_CALLBACK (on_scrolled), e);

  return e;
}

void
editor_free (Editor *e)
{
  if (e == NULL)
    return;

  g_signal_handlers_disconnect_by_data (e->buffer, e);
  g_signal_handlers_disconnect_by_data (e->view, e);
  undo_stack_free (e->undo);
  g_object_unref (e->font_css);
  g_object_unref (e->view);
  g_object_unref (e->buffer);
  g_free (e);
}

GtkWidget *
editor_get_widget (Editor *e)
{
  return e->scroller;
}

GtkTextView *
editor_get_view (Editor *e)
{
  return e->view;
}

GtkTextBuffer *
editor_get_buffer (Editor *e)
{
  return e->buffer;
}

void
editor_set_text (Editor *e, const gchar *text)
{
  GtkTextIter start;

  undo_stack_freeze (e->undo);
  gtk_text_buffer_set_text (e->buffer, text, -1);
  undo_stack_thaw (e->undo);
  undo_stack_clear (e->undo);
  editor_mark_saved (e);

  gtk_text_buffer_get_start_iter (e->buffer, &start);
  gtk_text_buffer_place_cursor (e->buffer, &start);
  editor_scroll_to_cursor (e);
}

void
editor_replace_text (Editor *e, const gchar *text)
{
  GtkTextIter iter;
  gint        line, column;

  editor_get_cursor (e, &line, &column);

  gtk_text_buffer_begin_user_action (e->buffer);
  gtk_text_buffer_set_text (e->buffer, text, -1);
  gtk_text_buffer_end_user_action (e->buffer);

  /* Back to the line the cursor was on, or the last one. */
  gtk_text_buffer_get_iter_at_line (e->buffer, &iter, line - 1);
  gtk_text_buffer_place_cursor (e->buffer, &iter);
  editor_scroll_to_cursor (e);
}

gchar *
editor_get_text (Editor *e)
{
  GtkTextIter start, end;

  gtk_text_buffer_get_bounds (e->buffer, &start, &end);
  return gtk_text_buffer_get_text (e->buffer, &start, &end, TRUE);
}

gboolean
editor_can_undo (Editor *e)
{
  return undo_stack_can_undo (e->undo);
}

gboolean
editor_can_redo (Editor *e)
{
  return undo_stack_can_redo (e->undo);
}

void
editor_undo (Editor *e)
{
  if (undo_stack_undo (e->undo))
    editor_scroll_to_cursor (e);
}

void
editor_redo (Editor *e)
{
  if (undo_stack_redo (e->undo))
    editor_scroll_to_cursor (e);
}

void
editor_mark_saved (Editor *e)
{
  undo_stack_mark_saved (e->undo);
  gtk_text_buffer_set_modified (e->buffer, FALSE);
}

void
editor_set_wrap (Editor *e, gboolean wrap)
{
  gtk_text_view_set_wrap_mode (e->view,
                               wrap ? GTK_WRAP_WORD_CHAR : GTK_WRAP_NONE);
}

void
editor_set_line_numbers (Editor *e, gboolean show)
{
  if (e->line_numbers == show)
    return;
  e->line_numbers = show;
  update_gutter (e, TRUE);
  gtk_widget_queue_draw (GTK_WIDGET (e->view));
}

void
editor_set_highlight_line (Editor *e, gboolean highlight)
{
  GtkTextIter start, end;

  if (e->highlight_line == highlight)
    return;
  e->highlight_line = highlight;

  gtk_text_buffer_get_bounds (e->buffer, &start, &end);
  gtk_text_buffer_remove_tag (e->buffer, e->line_tag, &start, &end);
  refresh_current_line (e, TRUE);
}

void
editor_set_show_line_endings (Editor *e, gboolean show)
{
  if (e->show_line_endings == show)
    return;
  e->show_line_endings = show;
  gtk_widget_queue_draw (GTK_WIDGET (e->view));
}

gchar *
editor_view_css (gint points)
{
  /* The theme decides the menus and the bars; the page stays white. The
   * line numbers, the current line and the marks at the end of the lines
   * take their shade from the text colour, so they follow. */
  return g_strdup_printf (
      "textview { font-family: monospace; font-size: %dpt;"
      "           color: #1e1e1e; caret-color: #1e1e1e; }"
      "textview text, textview border {"
      "  background-color: #ffffff; color: #1e1e1e; }"
      "textview text selection, textview text selection:focus {"
      "  background-color: #3584e4; color: #ffffff; }",
      points);
}

void
editor_set_font_size (Editor *e, gint points)
{
  gchar *css = editor_view_css (points);

  /* The view answers with "style-updated", which resizes the gutter. */
  gtk_css_provider_load_from_data (e->font_css, css, -1, NULL);
  g_free (css);
}

void
editor_get_cursor (Editor *e, gint *line, gint *column)
{
  GtkTextIter iter;

  gtk_text_buffer_get_iter_at_mark (e->buffer, &iter,
                                    gtk_text_buffer_get_insert (e->buffer));
  *line = gtk_text_iter_get_line (&iter) + 1;
  *column = gtk_text_iter_get_line_offset (&iter) + 1;
}

void
editor_scroll_to_cursor (Editor *e)
{
  gtk_text_view_scroll_to_mark (e->view,
                                gtk_text_buffer_get_insert (e->buffer),
                                0.1, FALSE, 0.0, 0.0);
}

void
editor_grab_focus (Editor *e)
{
  gtk_widget_grab_focus (GTK_WIDGET (e->view));
}
