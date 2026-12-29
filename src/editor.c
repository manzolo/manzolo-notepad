/* editor.c - the text area. See editor.h. */
#include "editor.h"

#include <string.h>

#include "column.h"
#include "undo.h"
#include "syntax.h"

#define GUTTER_PADDING 6    /* pixels on each side of the line numbers */

/* Beyond this many characters a line is too long for what asks Pango about
 * the whole paragraph at each step. Visual cursor moves: an arrow key on a
 * JSON of one 27,000-character line, unwrapped, took 14 s and froze the
 * editor (stack in pango_layout_move_cursor_visually, 2026-12-21). The marks
 * of its spaces and tabs: 130 ms a frame, wrapped, for those on screen. */
#define LONG_LINE 2000

struct _Editor {
  void          (*on_selection) (gpointer user_data);
  gpointer        on_selection_data;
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
  gint            tab_width;      /* columns between tab stops */
  gboolean        tab_spaces;     /* Tab types spaces up to the stop */
  gchar          *newline;        /* what Enter types: "\n" or "\r\n" */
  gint            current_line;

  /* The column selection (Alt+drag, Alt+Shift+arrows): from the anchor
   * corner to the moving one. */
  GtkTextTag     *column_tag;
  gboolean        column_active;
  gboolean        column_dragging;
  gboolean        column_editing;   /* our own change: keep the selection */
  gboolean        column_mode;      /* drag and Shift+arrows select columns */
  gboolean        wrap;             /* asked for: off during a column selection */
  gboolean        rewrap_on_release;
  guint           rewrap_idle;
  guint           place_idle;       /* the page back to "wrap-place" */
  gdouble         place_x, place_y; /* where in the window, 0 to 1 */
  guint           scroll_idle;      /* the view to the cursor, once sized */
  gulong          scroll_on_size;
  gint            drawn_width;      /* the size the view was drawn at */
  gint            drawn_height;
  gint            anchor_line, anchor_col;
  gint            moving_line, moving_col;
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

static Palette palette = PALETTE_DEFAULTS;

const Palette *
editor_palette (void)
{
  return &palette;
}

void
editor_set_palette (const Palette *colors)
{
  palette = *colors;
}

static void
set_source_hex (cairo_t *cr, guint32 color)
{
  cairo_set_source_rgb (cr, ((color >> 16) & 0xff) / 255.0,
                        ((color >> 8) & 0xff) / 255.0, (color & 0xff) / 255.0);
}

/* "#rrggbb", in a buffer of 8. */
static const gchar *
hex (guint32 color, gchar *buffer)
{
  g_snprintf (buffer, 8, "#%06x", color & 0xffffff);
  return buffer;
}

/* The colours that are not in the CSS: the tags, and what is drawn. */
static void
apply_tag_colors (Editor *e)
{
  gchar background[8], foreground[8];

  g_object_set (e->line_tag, "paragraph-background",
                hex (palette.current_line, background), NULL);
  g_object_set (e->column_tag, "background", hex (palette.column, background),
                "foreground", hex (palette.column_text, foreground), NULL);
  gtk_widget_queue_draw (GTK_WIDGET (e->view));
}

void
editor_refresh_colors (Editor *e)
{
  apply_tag_colors (e);
}

/* The theme or the font changed: the page keeps its colours. */
/* Tab stops every tab_width spaces of the font in use. */
static void
apply_tabs (Editor *e)
{
  PangoLayout   *layout = gtk_widget_create_pango_layout (GTK_WIDGET (e->view),
                                                          " ");
  PangoTabArray *tabs;
  gint           space = 0;

  pango_layout_get_pixel_size (layout, &space, NULL);
  g_object_unref (layout);
  tabs = pango_tab_array_new_with_positions (1, TRUE, PANGO_TAB_LEFT,
                                             MAX (space, 1) * e->tab_width);
  gtk_text_view_set_tabs (e->view, tabs);
  pango_tab_array_free (tabs);
}

static void
on_style_updated (GtkWidget *widget, gpointer user_data)
{
  Editor *e = user_data;

  apply_tag_colors (e);
  apply_tabs (e);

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
 * "CR" before it for the carriage return of Windows files; and tabs (⇥)
 * and spaces (·). Drawn over the text, only for the lines that are on
 * screen: the text itself is not touched. */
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
      gint         x, y, line_y, line_height;

      /* Stop at the first line that starts below the screen: one wrapped
       * over many rows may end below it and still show its first ones. */
      gtk_text_view_get_line_yrange (e->view, &iter, &line_y, &line_height);
      if (line_y > visible.y + visible.height)
        break;
      if (!gtk_text_iter_ends_line (&end))
        gtk_text_iter_forward_to_line_end (&end);
      gtk_text_view_get_iter_location (e->view, &end, &where);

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
      /* Tabs as an arrow at their start, spaces as a dot in their middle;
       * only on the part of the line that is on screen (a JSON of one
       * 27,000-character line took 180 ms a frame walking all of it), and
       * not on a line too long for it: there only its end is marked. */
      if (gtk_text_iter_get_line_offset (&end) <= LONG_LINE)
        {
          GtkTextIter c, stop;
          gint        top, bottom;

          top = MAX (line_y, visible.y);
          bottom = MIN (line_y + line_height, visible.y + visible.height) - 1;
          gtk_text_view_get_iter_at_location (e->view, &c, visible.x, top);
          gtk_text_view_get_iter_at_location (e->view, &stop,
                                              visible.x + visible.width, bottom);
          if (gtk_text_iter_compare (&c, &iter) < 0)
            c = iter;
          gtk_text_iter_forward_char (&stop);     /* the one cut by the edge */
          if (gtk_text_iter_compare (&stop, &end) > 0)
            stop = end;

          while (gtk_text_iter_compare (&c, &stop) < 0)
            {
              gunichar     here = gtk_text_iter_get_char (&c);
              GdkRectangle cell;
              gint         width;

              if (here == '\t' || here == ' ')
                {
                  gtk_text_view_get_iter_location (e->view, &c, &cell);
                  gtk_text_view_buffer_to_window_coords (
                      e->view, GTK_TEXT_WINDOW_TEXT, cell.x, cell.y, &x, &y);
                  pango_layout_set_text (layout, here == '\t' ? "⇥" : "·", -1);
                  pango_layout_get_pixel_size (layout, &width, NULL);
                  cairo_move_to (cr,
                                 here == '\t' ? x + 1
                                              : x + (cell.width - width) / 2,
                                 y);
                  pango_cairo_show_layout (cr, layout);
                }
              gtk_text_iter_forward_char (&c);
            }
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
  PangoLayout     *layout;
  gchar            number[16];

  if (!e->line_numbers)
    return;
  gutter = gtk_text_view_get_window (e->view, GTK_TEXT_WINDOW_LEFT);
  if (gutter == NULL || !gtk_cairo_should_draw_window (cr, gutter))
    return;

  layout = gtk_widget_create_pango_layout (widget, NULL);
  pango_layout_set_alignment (layout, PANGO_ALIGN_RIGHT);
  pango_layout_set_width (layout, (gdk_window_get_width (gutter) -
                                   GUTTER_PADDING) * PANGO_SCALE);

  cairo_save (cr);
  gtk_cairo_transform_to_window (cr, widget, gutter);

  /* A thin line sets the numbers apart from the page. */
  set_source_hex (cr, palette.gutter_line);
  cairo_rectangle (cr, gdk_window_get_width (gutter) - 1, 0, 1,
                   gdk_window_get_height (gutter));
  cairo_fill (cr);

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
      set_source_hex (cr, line == e->current_line ? palette.text
                                                  : palette.gutter_text);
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

/* ---- the column selection ---------------------------------------------- */

static ColumnRect
column_rect (Editor *e)
{
  return column_rect_from_corners (e->anchor_line, e->anchor_col,
                                   e->moving_line, e->moving_col);
}

static gint
char_width (Editor *e)
{
  PangoLayout *layout = gtk_widget_create_pango_layout (GTK_WIDGET (e->view),
                                                        "M");
  gint         width;

  pango_layout_get_pixel_size (layout, &width, NULL);
  g_object_unref (layout);
  return MAX (width, 1);
}

/* ---- wrapping, and the column selection -------------------------------- */

/* Is there a line too long to be shown unwrapped (LONG_LINE)? */
static gboolean
has_long_line (Editor *e)
{
  GtkTextIter iter;

  gtk_text_buffer_get_start_iter (e->buffer, &iter);
  do
    if (gtk_text_iter_get_chars_in_line (&iter) > LONG_LINE)
      return TRUE;
  while (gtk_text_iter_forward_line (&iter));
  return FALSE;
}

static void
back_to_place (Editor *e)
{
  gtk_text_view_scroll_to_mark (
      e->view, gtk_text_buffer_get_mark (e->buffer, "wrap-place"), 0.0, TRUE,
      e->place_x, e->place_y);
}

static gboolean
place_now (gpointer user_data)
{
  Editor *e = user_data;

  e->place_idle = 0;
  back_to_place (e);
  return G_SOURCE_REMOVE;
}

/* A column is straight only if a line of the text is a line on the screen:
 * while one is selected, or in column mode, the lines do not wrap. `place`
 * (NULL: the cursor, or the top of the page if it is out of sight) stays
 * where it is in the window. */
static void
update_wrap (Editor *e, const GtkTextIter *place)
{
  gboolean     wrapped = gtk_text_view_get_wrap_mode (e->view) != GTK_WRAP_NONE;
  gboolean     wrap = e->wrap;
  GtkTextIter  iter;
  GdkRectangle page, where;
  GtkTextMark *mark;
  gdouble      x = 0, y = 0;

  if (wrap && (e->column_mode || e->column_active) &&
      (!wrapped || !has_long_line (e)))
    wrap = FALSE;
  if (wrap == wrapped)
    return;

  gtk_text_view_get_visible_rect (e->view, &page);
  if (place != NULL)
    iter = *place;
  else
    gtk_text_buffer_get_iter_at_mark (e->buffer, &iter,
                                      gtk_text_buffer_get_insert (e->buffer));
  gtk_text_view_get_iter_location (e->view, &iter, &where);
  if (where.y < page.y || where.y > page.y + page.height)
    {
      gtk_text_view_get_iter_at_location (e->view, &iter, page.x, page.y);
      gtk_text_view_get_iter_location (e->view, &iter, &where);
    }
  if (page.height > where.height)
    y = (gdouble) (where.y - page.y) / (page.height - where.height);
  if (!wrap && page.width > where.width)
    x = (gdouble) (where.x - page.x) / (page.width - where.width);

  gtk_text_view_set_wrap_mode (e->view,
                               wrap ? GTK_WRAP_WORD_CHAR : GTK_WRAP_NONE);
  mark = gtk_text_buffer_get_mark (e->buffer, "wrap-place");
  if (mark == NULL)
    mark = gtk_text_buffer_create_mark (e->buffer, "wrap-place", &iter, TRUE);
  else
    gtk_text_buffer_move_mark (e->buffer, mark, &iter);
  e->place_x = CLAMP (x, 0, 1);
  e->place_y = CLAMP (y, 0, 1);
  /* At once, for the pointer that is dragging; and again when the lines
   * have been measured, their heights being a guess until then. */
  back_to_place (e);
  if (e->place_idle == 0)
    e->place_idle = g_idle_add_full (G_PRIORITY_LOW, place_now, e, NULL);
}

static gboolean
rewrap_now (gpointer user_data)
{
  Editor *e = user_data;

  e->rewrap_idle = 0;
  update_wrap (e, NULL);
  return G_SOURCE_REMOVE;
}

/* The lines wrap again once what ended the selection has done its work: a
 * click must first put the cursor where it was made. */
static void
rewrap_soon (Editor *e)
{
  if (e->rewrap_idle == 0 && !e->rewrap_on_release)
    e->rewrap_idle = g_idle_add (rewrap_now, e);
}

/* The x, in buffer coordinates, of `col` on `line`: past the end of a
 * short line, as many character widths further. */
static gint
column_x (Editor *e, gint line, gint col)
{
  GtkTextIter  iter;
  GdkRectangle where;
  gint         length;

  gtk_text_buffer_get_iter_at_line (e->buffer, &iter, line);
  if (!gtk_text_iter_ends_line (&iter))
    gtk_text_iter_forward_to_line_end (&iter);
  length = gtk_text_iter_get_line_offset (&iter);
  if (col < length)
    gtk_text_buffer_get_iter_at_line_offset (e->buffer, &iter, line, col);
  gtk_text_view_get_iter_location (e->view, &iter, &where);
  return where.x + MAX (0, col - length) * char_width (e);
}

/* The line and column under a point of the view's text window. */
static void
column_at (Editor *e, gdouble window_x, gdouble window_y,
           gint *line, gint *col)
{
  GtkTextIter  iter;
  GdkRectangle end;
  gint         x, y, trailing = 0;

  gtk_text_view_window_to_buffer_coords (e->view, GTK_TEXT_WINDOW_TEXT,
                                         (gint) window_x, (gint) window_y,
                                         &x, &y);
  gtk_text_view_get_line_at_y (e->view, &iter, y, NULL);
  *line = gtk_text_iter_get_line (&iter);
  if (!gtk_text_iter_ends_line (&iter))
    gtk_text_iter_forward_to_line_end (&iter);
  gtk_text_view_get_iter_location (e->view, &iter, &end);
  /* Past the end only on the last row, if the line is still wrapped. */
  if (x >= end.x && y >= end.y)
    {
      gint w = char_width (e);

      *col = gtk_text_iter_get_line_offset (&iter) + (x - end.x + w / 2) / w;
      return;
    }
  gtk_text_view_get_iter_at_position (e->view, &iter, &trailing, x, y);
  *col = gtk_text_iter_get_line_offset (&iter) + trailing;
}

static void
column_show (Editor *e)
{
  GtkTextIter start, end;
  ColumnRect  r = column_rect (e);
  gint        line;

  gtk_text_buffer_get_bounds (e->buffer, &start, &end);
  gtk_text_buffer_remove_tag (e->buffer, e->column_tag, &start, &end);
  if (e->column_active && r.start_col < r.end_col)
    for (line = r.first_line;
         line <= MIN (r.last_line,
                      gtk_text_buffer_get_line_count (e->buffer) - 1);
         line++)
      {
        gtk_text_buffer_get_iter_at_line (e->buffer, &start, line);
        end = start;
        if (!gtk_text_iter_ends_line (&end))
          gtk_text_iter_forward_to_line_end (&end);
        if (gtk_text_iter_get_line_offset (&end) > r.start_col)
          gtk_text_buffer_get_iter_at_line_offset (e->buffer, &start, line,
                                                   r.start_col);
        else
          start = end;
        if (gtk_text_iter_get_line_offset (&end) > r.end_col)
          gtk_text_buffer_get_iter_at_line_offset (e->buffer, &end, line,
                                                   r.end_col);
        gtk_text_buffer_apply_tag (e->buffer, e->column_tag, &start, &end);
      }
  gtk_widget_queue_draw (GTK_WIDGET (e->view));
  if (e->on_selection != NULL)
    e->on_selection (e->on_selection_data);
}

static void
column_clear (Editor *e)
{
  if (!e->column_active)
    return;
  e->column_active = FALSE;
  e->column_dragging = FALSE;
  column_show (e);
  rewrap_soon (e);
}

void
editor_column_select (Editor *e, gint anchor_line, gint anchor_col,
                      gint moving_line, gint moving_col)
{
  GtkTextIter iter;
  gint        lines = gtk_text_buffer_get_line_count (e->buffer);

  e->anchor_line = CLAMP (anchor_line, 0, lines - 1);
  e->moving_line = CLAMP (moving_line, 0, lines - 1);
  e->anchor_col = MAX (0, anchor_col);
  e->moving_col = MAX (0, moving_col);
  e->column_active = TRUE;

  /* The real cursor sits on the moving corner (or the line end before
   * it), so the view follows it and the status bar says where it is. */
  gtk_text_buffer_get_iter_at_line (e->buffer, &iter, e->moving_line);
  if (!gtk_text_iter_ends_line (&iter))
    gtk_text_iter_forward_to_line_end (&iter);
  if (gtk_text_iter_get_line_offset (&iter) > e->moving_col)
    gtk_text_buffer_get_iter_at_line_offset (e->buffer, &iter,
                                             e->moving_line, e->moving_col);
  e->column_editing = TRUE;
  gtk_text_buffer_place_cursor (e->buffer, &iter);
  e->column_editing = FALSE;
  update_wrap (e, &iter);
  column_show (e);
}

void
editor_set_column_mode (Editor *e, gboolean on)
{
  e->column_mode = on;
  if (!on)
    column_clear (e);
  update_wrap (e, NULL);
}

gboolean
editor_column_active (Editor *e)
{
  return e->column_active;
}

/* The block copied last: pasted, it is as many lines as it was, the empty
 * ones too. */
static gchar *copied_block;

gchar *
editor_column_get_text (Editor *e)
{
  ColumnRect r;

  if (!e->column_active)
    return NULL;
  r = column_rect (e);
  return column_get_text (e->buffer, &r);
}

/* After an edit the selection is the column of cursors in `r`. */
static void
column_edited (Editor *e, const ColumnRect *r)
{
  editor_column_select (e, r->first_line, r->start_col, r->last_line,
                        r->end_col);
}

typedef void (*ColumnEdit) (GtkTextBuffer *, ColumnRect *);

static void
column_apply (Editor *e, ColumnEdit edit)
{
  ColumnRect r = column_rect (e);

  if (!gtk_text_view_get_editable (e->view))
    return;
  e->column_editing = TRUE;
  edit (e->buffer, &r);
  e->column_editing = FALSE;
  column_edited (e, &r);
}

static void
column_type (Editor *e, const gchar *text, gboolean paste)
{
  ColumnRect r = column_rect (e);

  if (!gtk_text_view_get_editable (e->view))
    return;
  e->column_editing = TRUE;
  if (paste)
    column_paste (e->buffer, &r, text,
                  g_strcmp0 (text, copied_block) == 0);
  else
    column_insert (e->buffer, &r, text);
  e->column_editing = FALSE;
  column_edited (e, &r);
}

void
editor_column_paste (Editor *e, const gchar *text)
{
  if (e->column_active && text != NULL)
    column_type (e, text, TRUE);
}

void
editor_column_delete (Editor *e)
{
  if (e->column_active)
    column_apply (e, column_delete);
}

/* Any change that is not ours (undo, a normal paste) ends the selection. */
static void
column_on_changed (GtkTextBuffer *buffer, gpointer user_data)
{
  Editor *e = user_data;

  if (!e->column_editing)
    column_clear (e);
}

static gboolean
on_column_button_press (GtkWidget *widget, GdkEventButton *event,
                        gpointer user_data)
{
  Editor *e = user_data;
  gint    line, col;

  if (event->type != GDK_BUTTON_PRESS || event->button != GDK_BUTTON_PRIMARY)
    return FALSE;
  if (!(e->column_mode || (event->state & GDK_MOD1_MASK)) ||
      event->window != gtk_text_view_get_window (e->view,
                                                 GTK_TEXT_WINDOW_TEXT))
    {
      e->rewrap_on_release = e->column_active;
      column_clear (e);
      return FALSE;
    }
  gtk_widget_grab_focus (widget);
  column_at (e, event->x, event->y, &line, &col);
  if ((event->state & GDK_SHIFT_MASK) && e->column_active)
    editor_column_select (e, e->anchor_line, e->anchor_col, line, col);
  else
    editor_column_select (e, line, col, line, col);
  e->column_dragging = TRUE;
  return TRUE;
}

static gboolean
on_column_motion (GtkWidget *widget, GdkEventMotion *event,
                  gpointer user_data)
{
  Editor *e = user_data;
  gint    line, col;

  if (!e->column_dragging)
    return FALSE;
  column_at (e, event->x, event->y, &line, &col);
  if (line != e->moving_line || col != e->moving_col)
    editor_column_select (e, e->anchor_line, e->anchor_col, line, col);
  return TRUE;
}

static gboolean
on_column_button_release (GtkWidget *widget, GdkEventButton *event,
                          gpointer user_data)
{
  Editor *e = user_data;

  if (e->rewrap_on_release)
    {
      e->rewrap_on_release = FALSE;
      rewrap_soon (e);
    }
  if (!e->column_dragging)
    return FALSE;
  e->column_dragging = FALSE;
  return TRUE;
}

/* Enter in a file whose lines end as in Windows: "\r\n", so that the
 * file does not become one of mixed endings. */
static gboolean
on_enter_key_press (GtkWidget *widget, GdkEventKey *event,
                    gpointer user_data)
{
  Editor *e = user_data;

  if ((event->keyval != GDK_KEY_Return && event->keyval != GDK_KEY_KP_Enter) ||
      (event->state & gtk_accelerator_get_default_mod_mask () &
       ~GDK_SHIFT_MASK) != 0 ||
      g_strcmp0 (e->newline, "\n") == 0 ||
      !gtk_text_view_get_editable (e->view) || e->column_active)
    return FALSE;
  gtk_text_buffer_begin_user_action (e->buffer);
  gtk_text_buffer_delete_selection (e->buffer, TRUE, TRUE);
  gtk_text_buffer_insert_interactive_at_cursor (e->buffer, e->newline, -1,
                                                TRUE);
  gtk_text_buffer_end_user_action (e->buffer);
  gtk_text_view_scroll_mark_onscreen (e->view,
                                      gtk_text_buffer_get_insert (e->buffer));
  return TRUE;
}

/* Is a block selected: more than one line, or the whole text of one? */
static gboolean
block_is_selected (Editor *e)
{
  GtkTextIter start, end;

  if (!gtk_text_buffer_get_selection_bounds (e->buffer, &start, &end))
    return FALSE;
  return gtk_text_iter_get_line (&start) != gtk_text_iter_get_line (&end) ||
         (gtk_text_iter_starts_line (&start) && gtk_text_iter_ends_line (&end));
}

/* One step more, or less, of room at the start of the lines selected, or of
 * the line of the cursor. Empty lines stay empty; a selection that ends
 * where a line starts leaves that line out. The block stays selected, for
 * another step, and one undo takes a step back. */
static void
shift_lines (Editor *e, gboolean more)
{
  GtkTextIter  start, end, cursor;
  GtkTextMark *last;
  gchar       *room = e->tab_spaces ? g_strnfill (e->tab_width, ' ')
                                    : g_strdup ("\t");
  gboolean     selected, backwards;
  gint         line, from, to;

  selected = gtk_text_buffer_get_selection_bounds (e->buffer, &start, &end);
  gtk_text_buffer_get_iter_at_mark (e->buffer, &cursor,
                                    gtk_text_buffer_get_insert (e->buffer));
  backwards = gtk_text_iter_equal (&cursor, &start);
  from = gtk_text_iter_get_line (&start);
  to = gtk_text_iter_get_line (&end);
  if (to > from && gtk_text_iter_starts_line (&end))
    to--;
  last = gtk_text_buffer_create_mark (e->buffer, NULL, &end, FALSE);

  gtk_text_buffer_begin_user_action (e->buffer);
  for (line = from; line <= to; line++)
    {
      GtkTextIter at, after;
      gint        n = 0;

      gtk_text_buffer_get_iter_at_line (e->buffer, &at, line);
      if (more)
        {
          if (!gtk_text_iter_ends_line (&at))
            gtk_text_buffer_insert (e->buffer, &at, room, -1);
          continue;
        }
      after = at;
      while (n < e->tab_width && gtk_text_iter_get_char (&after) == ' ')
        {
          gtk_text_iter_forward_char (&after);
          n++;
        }
      /* A tab reaches the stop that the spaces before it did not. */
      if (n < e->tab_width && gtk_text_iter_get_char (&after) == '\t')
        gtk_text_iter_forward_char (&after);
      if (!gtk_text_iter_equal (&at, &after))
        gtk_text_buffer_delete (e->buffer, &at, &after);
    }
  gtk_text_buffer_end_user_action (e->buffer);

  if (selected)
    {
      gtk_text_buffer_get_iter_at_line (e->buffer, &start, from);
      gtk_text_buffer_get_iter_at_mark (e->buffer, &end, last);
      gtk_text_buffer_select_range (e->buffer, backwards ? &start : &end,
                                    backwards ? &end : &start);
    }
  gtk_text_buffer_delete_mark (e->buffer, last);
  gtk_text_view_scroll_mark_onscreen (e->view,
                                      gtk_text_buffer_get_insert (e->buffer));
  g_free (room);
}

/* Tab on a block moves it to the right, Shift+Tab moves it, or the line of
 * the cursor, to the left. Otherwise Tab is GTK's own or, when it types
 * spaces, as many as reach the next stop, over the selection if there is
 * one. */
static gboolean
on_tab_key_press (GtkWidget *widget, GdkEventKey *event, gpointer user_data)
{
  Editor         *e = user_data;
  GdkModifierType mods = event->state & gtk_accelerator_get_default_mod_mask ();
  gboolean        back;
  GtkTextIter     start, end, line_start;
  gchar          *before, *spaces;
  gint            n;

  back = event->keyval == GDK_KEY_ISO_Left_Tab ||
         (event->keyval == GDK_KEY_Tab && mods == GDK_SHIFT_MASK);
  if ((!back && event->keyval != GDK_KEY_Tab) ||
      (mods & ~(back ? GDK_SHIFT_MASK : 0)) != 0 ||
      !gtk_text_view_get_editable (e->view) || e->column_active)
    return FALSE;
  if (back || block_is_selected (e))
    {
      shift_lines (e, !back);
      return TRUE;
    }
  if (!e->tab_spaces)
    return FALSE;
  gtk_text_buffer_get_selection_bounds (e->buffer, &start, &end);
  line_start = start;
  gtk_text_iter_set_line_offset (&line_start, 0);
  before = gtk_text_buffer_get_text (e->buffer, &line_start, &start, TRUE);
  n = column_spaces_to_tab_stop (before, e->tab_width);
  spaces = g_strnfill (n, ' ');
  gtk_text_buffer_begin_user_action (e->buffer);
  gtk_text_buffer_delete_selection (e->buffer, TRUE, TRUE);
  gtk_text_buffer_insert_interactive_at_cursor (e->buffer, spaces, n, TRUE);
  gtk_text_buffer_end_user_action (e->buffer);
  gtk_text_view_scroll_mark_onscreen (e->view,
                                      gtk_text_buffer_get_insert (e->buffer));
  g_free (spaces);
  g_free (before);
  return TRUE;
}

static gboolean
on_column_key_press (GtkWidget *widget, GdkEventKey *event,
                     gpointer user_data)
{
  Editor         *e = user_data;
  GdkModifierType mods = event->state & gtk_accelerator_get_default_mod_mask ();
  gunichar        c;

  /* Alt+Shift+arrows (Shift+arrows in column mode): start the selection,
   * or grow it, from the keyboard. */
  if (mods == (GDK_MOD1_MASK | GDK_SHIFT_MASK) ||
      (e->column_mode && mods == GDK_SHIFT_MASK &&
       (event->keyval == GDK_KEY_Up || event->keyval == GDK_KEY_Down ||
        event->keyval == GDK_KEY_Left || event->keyval == GDK_KEY_Right)))
    {
      gint dl = 0, dc = 0, line, col;

      switch (event->keyval)
        {
        case GDK_KEY_Up: dl = -1; break;
        case GDK_KEY_Down: dl = 1; break;
        case GDK_KEY_Left: dc = -1; break;
        case GDK_KEY_Right: dc = 1; break;
        default: return FALSE;
        }
      if (!e->column_active)
        {
          editor_get_cursor (e, &line, &col);
          line--;
          col--;
          e->anchor_line = e->moving_line = line;
          e->anchor_col = e->moving_col = col;
        }
      editor_column_select (e, e->anchor_line, e->anchor_col,
                            e->moving_line + dl, e->moving_col + dc);
      return TRUE;
    }

  /* Shift, Ctrl, Alt pressed on their own are on their way to a letter or
   * to Ctrl+V: they must not end the selection. */
  if (!e->column_active || event->is_modifier)
    return FALSE;

  switch (event->keyval)
    {
    case GDK_KEY_Escape:
      column_clear (e);
      return TRUE;
    case GDK_KEY_BackSpace:
      column_apply (e, column_backspace);
      return TRUE;
    case GDK_KEY_Delete:
    case GDK_KEY_KP_Delete:
      column_apply (e, column_delete_forward);
      return TRUE;
    default:
      break;
    }

  c = gdk_keyval_to_unicode (event->keyval);
  if (c != 0 && g_unichar_isprint (c) &&
      !(mods & (GDK_CONTROL_MASK | GDK_MOD1_MASK)))
    {
      gchar text[8] = { 0 };

      g_unichar_to_utf8 (c, text);
      column_type (e, text, FALSE);
      return TRUE;
    }

  /* Any other key (an arrow, Enter, Home...) is ordinary editing again. */
  if (!(mods & GDK_CONTROL_MASK))
    column_clear (e);
  return FALSE;
}

/* Copy, cut and paste reach the view as signals, from the keys and from
 * the menu: with a column selection they act on it instead. */
static void
on_column_copy (GtkTextView *view, gpointer user_data)
{
  Editor *e = user_data;
  gchar  *text = editor_column_get_text (e);

  if (text == NULL)
    return;
  gtk_clipboard_set_text (gtk_widget_get_clipboard (GTK_WIDGET (view),
                                                    GDK_SELECTION_CLIPBOARD),
                          text, -1);
  g_free (copied_block);
  copied_block = text;
  g_signal_stop_emission_by_name (view, "copy-clipboard");
}

static void
on_column_cut (GtkTextView *view, gpointer user_data)
{
  Editor *e = user_data;

  if (!e->column_active)
    return;
  on_column_copy (view, e);
  column_apply (e, column_delete);
  g_signal_stop_emission_by_name (view, "cut-clipboard");
}

static void
on_clipboard_text (GtkClipboard *clipboard, const gchar *text,
                   gpointer user_data)
{
  GtkTextView *view = user_data;
  Editor      *e = g_object_get_data (G_OBJECT (view), "manzolo-editor");

  if (e != NULL)
    editor_column_paste (e, text);
  g_object_unref (view);
}

static void
on_column_paste (GtkTextView *view, gpointer user_data)
{
  Editor *e = user_data;

  if (!e->column_active)
    return;
  gtk_clipboard_request_text (
      gtk_widget_get_clipboard (GTK_WIDGET (view), GDK_SELECTION_CLIPBOARD),
      on_clipboard_text, g_object_ref (view));
  g_signal_stop_emission_by_name (view, "paste-clipboard");
}

/* What the tag cannot show: a column of cursors, a thin bar on each line
 * where typing goes; and the part of the block past the end of short
 * lines, where there is no text to colour. */
static void
draw_column_cursors (Editor *e, GtkWidget *widget, cairo_t *cr)
{
  ColumnRect r;
  GdkRGBA    color;
  gint       line;

  if (!e->column_active ||
      !gtk_cairo_should_draw_window (cr, gtk_text_view_get_window (
                                             e->view, GTK_TEXT_WINDOW_TEXT)))
    return;
  r = column_rect (e);

  if (r.start_col != r.end_col)
    {
      cairo_save (cr);
      gtk_cairo_transform_to_window (cr, widget,
                                     gtk_text_view_get_window (
                                         e->view, GTK_TEXT_WINDOW_TEXT));
      set_source_hex (cr, palette.column);
      for (line = r.first_line;
           line <= MIN (r.last_line,
                        gtk_text_buffer_get_line_count (e->buffer) - 1);
           line++)
        {
          GtkTextIter iter;
          gint        y, height, length, from, x1, x2, wy;

          gtk_text_buffer_get_iter_at_line (e->buffer, &iter, line);
          gtk_text_view_get_line_yrange (e->view, &iter, &y, &height);
          if (!gtk_text_iter_ends_line (&iter))
            gtk_text_iter_forward_to_line_end (&iter);
          length = gtk_text_iter_get_line_offset (&iter);
          if (length >= r.end_col)
            continue;
          from = MAX (length, r.start_col);
          gtk_text_view_buffer_to_window_coords (
              e->view, GTK_TEXT_WINDOW_TEXT, column_x (e, line, from), y, &x1,
              &wy);
          gtk_text_view_buffer_to_window_coords (
              e->view, GTK_TEXT_WINDOW_TEXT, column_x (e, line, r.end_col), y,
              &x2, NULL);
          cairo_rectangle (cr, x1, wy, x2 - x1, height);
        }
      cairo_fill (cr);
      cairo_restore (cr);
      return;
    }

  gtk_style_context_get_color (gtk_widget_get_style_context (widget),
                               gtk_widget_get_state_flags (widget), &color);
  cairo_save (cr);
  gtk_cairo_transform_to_window (cr, widget,
                                 gtk_text_view_get_window (
                                     e->view, GTK_TEXT_WINDOW_TEXT));
  gdk_cairo_set_source_rgba (cr, &color);
  for (line = r.first_line;
       line <= MIN (r.last_line,
                    gtk_text_buffer_get_line_count (e->buffer) - 1);
       line++)
    {
      GtkTextIter iter;
      gint        y, height, wx, wy;

      gtk_text_buffer_get_iter_at_line (e->buffer, &iter, line);
      gtk_text_view_get_line_yrange (e->view, &iter, &y, &height);
      gtk_text_view_buffer_to_window_coords (e->view, GTK_TEXT_WINDOW_TEXT,
                                             column_x (e, line, r.start_col),
                                             y, &wx, &wy);
      cairo_rectangle (cr, wx, wy, 1.5, height);
    }
  cairo_fill (cr);
  cairo_restore (cr);
}

/* GTK3 keeps the page drawn in a picture of its own. When the view grows
 * (the search bar closes) and the lines are wider than it, the part it gained
 * may be shown without having been painted: a black band. All of it is drawn
 * again at every new size. */
static void
on_view_resized (GtkWidget *widget, GdkRectangle *allocation,
                 gpointer user_data)
{
  Editor *e = user_data;

  if (allocation->width == e->drawn_width &&
      allocation->height == e->drawn_height)
    return;
  e->drawn_width = allocation->width;
  e->drawn_height = allocation->height;
  gtk_widget_queue_draw (widget);
}

static gboolean
on_view_draw (GtkWidget *widget, cairo_t *cr, gpointer user_data)
{
  draw_column_cursors (user_data, widget, cr);
  draw_line_endings (user_data, widget, cr);
  draw_line_numbers (user_data, widget, cr);
  return FALSE;
}

static void
on_source_undo (GtkSourceView *view, gpointer user_data)
{
  editor_undo (user_data);
  g_signal_stop_emission_by_name (view, "undo");
}

static void
on_source_redo (GtkSourceView *view, gpointer user_data)
{
  editor_redo (user_data);
  g_signal_stop_emission_by_name (view, "redo");
}

/* Words, as GtkTextView moves by them: GtkSourceView's own way reads the
 * whole line at each step, 116 ms a step on a JSON of one 27,000-character
 * line (GtkTextView: under 3 ms). Its own class handler is skipped. */
static gboolean
cursor_line_is_long (GtkTextView *view)
{
  GtkTextBuffer *buffer = gtk_text_view_get_buffer (view);
  GtkTextIter    end;

  gtk_text_buffer_get_iter_at_mark (buffer, &end,
                                    gtk_text_buffer_get_insert (buffer));
  if (!gtk_text_iter_ends_line (&end))
    gtk_text_iter_forward_to_line_end (&end);
  return gtk_text_iter_get_line_offset (&end) > LONG_LINE;
}

static void
on_source_move_cursor (GtkTextView *view, GtkMovementStep step, gint count,
                       gboolean extend, gpointer user_data)
{
  GtkTextViewClass *plain = g_type_class_peek (GTK_TYPE_TEXT_VIEW);

  /* Left and right on a very long line: by characters of the text, which
   * is the same as on screen for any text written left to right. */
  if (step == GTK_MOVEMENT_VISUAL_POSITIONS && cursor_line_is_long (view))
    step = GTK_MOVEMENT_LOGICAL_POSITIONS;
  else if (step != GTK_MOVEMENT_WORDS)
    return;
  plain->move_cursor (view, step, count, extend);
  g_signal_stop_emission_by_name (view, "move-cursor");
}

/* Double and triple clicks select as GtkTextView does: GtkSourceView's own
 * way took over half a second for a word on a JSON of one 27,000-character
 * line (GtkTextView: 20 ms, measured with real clicks, 2026-12-21). */
static gboolean
on_source_extend_selection (GtkTextView *view,
                            GtkTextExtendSelection granularity,
                            const GtkTextIter *location, GtkTextIter *start,
                            GtkTextIter *end, gpointer user_data)
{
  GtkTextViewClass *plain = g_type_class_peek (GTK_TYPE_TEXT_VIEW);
  gboolean          handled;

  handled = plain->extend_selection (view, granularity, location, start, end);
  g_signal_stop_emission_by_name (view, "extend-selection");
  return handled;
}

Editor *
editor_new (void)
{
  Editor *e = g_new0 (Editor, 1);

  e->tab_width = 8;       /* GTK's own, until the settings say */
  e->newline = g_strdup ("\n");

  e->buffer = syntax_buffer_new ();
  e->view = GTK_TEXT_VIEW (gtk_source_view_new_with_buffer (
                            GTK_SOURCE_BUFFER (e->buffer)));
  /* Keep the editor's gutter, current line, tabs and undo behaviour. */
  g_object_set (e->view, "show-line-numbers", FALSE,
                "highlight-current-line", FALSE, "show-line-marks", FALSE,
                "auto-indent", FALSE, "indent-on-tab", FALSE,
                "smart-home-end", GTK_SOURCE_SMART_HOME_END_DISABLED, NULL);
  g_object_ref_sink (e->view);
  e->undo = undo_stack_new (e->buffer);
  g_signal_connect (e->view, "undo", G_CALLBACK (on_source_undo), e);
  g_signal_connect (e->view, "redo", G_CALLBACK (on_source_redo), e);
  g_signal_connect (e->view, "move-cursor",
                    G_CALLBACK (on_source_move_cursor), e);
  g_signal_connect (e->view, "extend-selection",
                    G_CALLBACK (on_source_extend_selection), e);
  e->current_line = -1;

  /* Room around the text, as on a page: not so much that lines get short. */
  gtk_text_view_set_left_margin (e->view, EDITOR_MARGIN_SIDE);
  gtk_text_view_set_right_margin (e->view, EDITOR_MARGIN_SIDE);
  gtk_text_view_set_top_margin (e->view, EDITOR_MARGIN_TOP);
  gtk_text_view_set_bottom_margin (e->view, EDITOR_MARGIN_TOP);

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
  /* A frame, so the page can be drawn sunken into the window (the CSS
   * is in app.c); without one GTK3 draws no border at all. */
  gtk_scrolled_window_set_shadow_type (GTK_SCROLLED_WINDOW (e->scroller),
                                       GTK_SHADOW_IN);
  gtk_container_add (GTK_CONTAINER (e->scroller), GTK_WIDGET (e->view));

  /* The column selection: its colour is the one of the selection (see
   * editor_view_css()). */
  {
    gchar background[8], foreground[8];

    e->column_tag = gtk_text_buffer_create_tag (
        e->buffer, "column", "background", hex (palette.column, background),
        "foreground", hex (palette.column_text, foreground), NULL);
  }
  g_object_set_data (G_OBJECT (e->view), "manzolo-editor", e);
  gtk_widget_add_events (GTK_WIDGET (e->view), GDK_BUTTON_MOTION_MASK);
  g_signal_connect (e->buffer, "changed", G_CALLBACK (column_on_changed), e);
  g_signal_connect (e->view, "button-press-event",
                    G_CALLBACK (on_column_button_press), e);
  g_signal_connect (e->view, "motion-notify-event",
                    G_CALLBACK (on_column_motion), e);
  g_signal_connect (e->view, "button-release-event",
                    G_CALLBACK (on_column_button_release), e);
  g_signal_connect (e->view, "key-press-event",
                    G_CALLBACK (on_column_key_press), e);
  g_signal_connect (e->view, "key-press-event",
                    G_CALLBACK (on_tab_key_press), e);
  g_signal_connect (e->view, "key-press-event",
                    G_CALLBACK (on_enter_key_press), e);
  g_signal_connect (e->view, "copy-clipboard", G_CALLBACK (on_column_copy), e);
  g_signal_connect (e->view, "cut-clipboard", G_CALLBACK (on_column_cut), e);
  g_signal_connect (e->view, "paste-clipboard",
                    G_CALLBACK (on_column_paste), e);

  g_signal_connect (e->buffer, "changed", G_CALLBACK (on_buffer_changed), e);
  g_signal_connect (e->buffer, "mark-set", G_CALLBACK (on_mark_set), e);
  g_signal_connect (e->view, "style-updated",
                    G_CALLBACK (on_style_updated), e);
  /* After the view has drawn itself, so the numbers end up on top. */
  g_signal_connect_after (e->view, "draw", G_CALLBACK (on_view_draw), e);
  g_signal_connect_after (e->view, "size-allocate",
                          G_CALLBACK (on_view_resized), e);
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

  if (e->scroll_idle != 0)
    g_source_remove (e->scroll_idle);
  if (e->rewrap_idle != 0)
    g_source_remove (e->rewrap_idle);
  if (e->place_idle != 0)
    g_source_remove (e->place_idle);
  g_signal_handlers_disconnect_by_data (e->buffer, e);
  g_signal_handlers_disconnect_by_data (e->view, e);
  g_object_set_data (G_OBJECT (e->view), "manzolo-editor", NULL);
  undo_stack_free (e->undo);
  g_object_unref (e->font_css);
  g_object_unref (e->view);
  g_object_unref (e->buffer);
  g_free (e->newline);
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

void
editor_replace_range (Editor *e, gint start, gint end, const gchar *text,
                      gint length)
{
  GtkTextIter from, to;

  gtk_text_buffer_get_iter_at_offset (e->buffer, &from, start);
  gtk_text_buffer_get_iter_at_offset (e->buffer, &to, end);
  gtk_text_buffer_begin_user_action (e->buffer);
  gtk_text_buffer_delete (e->buffer, &from, &to);
  gtk_text_buffer_insert (e->buffer, &from, text, length);
  gtk_text_buffer_end_user_action (e->buffer);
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
  e->wrap = wrap;
  update_wrap (e, NULL);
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

/* "\"DejaVu Sans Mono\", monospace", or "monospace" alone. */
static gchar *
css_font_family (const gchar *family)
{
  const gchar *c;

  if (family == NULL || *family == '\0')
#ifdef G_OS_WIN32
    /* There "monospace" is Courier New: Consolas is the one people know. */
    return g_strdup ("\"Consolas\", monospace");
#else
    return g_strdup ("monospace");
#endif
  for (c = family; *c != '\0'; c++)
    if (!g_ascii_isalnum (*c) && strchr (" -_.", *c) == NULL)
      return g_strdup ("monospace");
  return g_strdup_printf ("\"%s\", monospace", family);
}

gchar *
editor_view_css (const gchar *family, gint points)
{
  gchar *families = css_font_family (family);
  gchar *css;

  /* The theme decides the menus and the bars; the page keeps its own
   * colours (see the palette). */
  css = g_strdup_printf (
      "textview { font-family: %s; font-size: %dpt;"
      "           color: #%06x; caret-color: #%06x; }"
      "textview text { background-color: #%06x; color: #%06x; }"
      "textview border { background-color: #%06x; color: #%06x; }"
      /* The cursor is drawn with the colour of the text node: a dark
       * theme makes it light there, invisible on the light page. */
      "textview text { caret-color: #%06x; }"
      /* Two pixels wide at the usual sizes, not one. */
      "textview { -GtkWidget-cursor-aspect-ratio: 0.1; }"
      "textview text selection, textview text selection:focus {"
      "  background-color: #%06x; color: #%06x; }",
      families, points, palette.text, palette.text, palette.page,
      palette.text, palette.gutter, palette.gutter_text, palette.text,
      palette.selection, palette.selection_text);
  g_free (families);
  return css;
}

void
editor_set_tabs (Editor *e, gint width, gboolean spaces)
{
  e->tab_width = CLAMP (width, 1, 16);
  e->tab_spaces = spaces;
  apply_tabs (e);
}

void
editor_set_newline (Editor *e, const gchar *newline)
{
  if (g_strcmp0 (e->newline, newline) == 0)
    return;
  g_free (e->newline);
  e->newline = g_strdup (newline);
}

gint
editor_get_tab_width (Editor *e)
{
  return e->tab_width;
}

void
editor_set_font (Editor *e, const gchar *family, gint points)
{
  gchar *css = editor_view_css (family, points);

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

gint
editor_get_cursor_offset (Editor *e)
{
  GtkTextIter iter;

  gtk_text_buffer_get_iter_at_mark (e->buffer, &iter,
                                    gtk_text_buffer_get_insert (e->buffer));
  return gtk_text_iter_get_offset (&iter);
}

/* The cursor a third of the way down: done when the view has its size and
 * its lines measured, or it lands where their first guess put them. */
static gboolean scroll_now (gpointer user_data);


static void
on_sized (GtkWidget *view, GdkRectangle *allocation, gpointer user_data)
{
  Editor *e = user_data;

  if (gtk_widget_get_allocated_height (view) <= 1)
    return;
  if (e->scroll_on_size != 0)
    {
      g_signal_handler_disconnect (view, e->scroll_on_size);
      e->scroll_on_size = 0;
    }
  /* A newer position: the one to go to. */
  if (e->scroll_idle != 0)
    g_source_remove (e->scroll_idle);
  e->scroll_idle = g_idle_add_full (G_PRIORITY_LOW, scroll_now, e, NULL);
}

/* The cursor a third of the way down, then, after that frame, the page
 * back to its left edge if the cursor is in sight from there: the
 * alignment moves it sideways too. */
#define SCROLL_PAUSE_MS 40

static gboolean
back_to_left_edge (gpointer user_data)
{
  Editor        *e = user_data;
  GtkAdjustment *across = gtk_scrollable_get_hadjustment (
      GTK_SCROLLABLE (e->view));
  GtkTextIter    iter;
  GdkRectangle   where;

  e->scroll_idle = 0;
  gtk_text_buffer_get_iter_at_mark (e->buffer, &iter,
                                    gtk_text_buffer_get_insert (e->buffer));
  gtk_text_view_get_iter_location (e->view, &iter, &where);
  if (across != NULL &&
      where.x + where.width < gtk_adjustment_get_page_size (across) - 20)
    gtk_adjustment_set_value (across, 0);
  return G_SOURCE_REMOVE;
}

static gboolean
scroll_now (gpointer user_data)
{
  Editor *e = user_data;

  gtk_text_view_scroll_to_mark (e->view,
                                gtk_text_buffer_get_insert (e->buffer), 0.0,
                                TRUE, 0.0, 0.3);
  e->scroll_idle = g_timeout_add (SCROLL_PAUSE_MS, back_to_left_edge, e);
  return G_SOURCE_REMOVE;
}

void
editor_set_cursor (Editor *e, gint line, gint column)
{
  GtkTextIter iter;

  gtk_text_buffer_get_iter_at_line (e->buffer, &iter, MAX (line, 1) - 1);
  while (column > 1 && !gtk_text_iter_ends_line (&iter))
    {
      gtk_text_iter_forward_char (&iter);
      column--;
    }
  editor_set_cursor_offset (e, gtk_text_iter_get_offset (&iter));
}

void
editor_set_cursor_offset (Editor *e, gint offset)
{
  GtkTextIter iter;

  gtk_text_buffer_get_iter_at_offset (e->buffer, &iter, offset);
  gtk_text_buffer_place_cursor (e->buffer, &iter);
  if (gtk_widget_get_allocated_height (GTK_WIDGET (e->view)) > 1)
    on_sized (GTK_WIDGET (e->view), NULL, e);
  else if (e->scroll_on_size == 0)
    /* A tab behind the others gets its size when it comes in front. */
    e->scroll_on_size = g_signal_connect (e->view, "size-allocate",
                                          G_CALLBACK (on_sized), e);
}

void
editor_on_selection_changed (Editor *e, void (*callback) (gpointer),
                             gpointer user_data)
{
  e->on_selection = callback;
  e->on_selection_data = user_data;
}

void
editor_get_selection_size (Editor *e, gint *chars, gint *lines)
{
  GtkTextIter start, end;

  *chars = *lines = 0;
  if (e->column_active)
    {
      gchar       *text = editor_column_get_text (e);
      const gchar *p;

      if (text == NULL)
        return;
      /* Every line of the block counts, the short ones too; the line
       * breaks between them are not characters of the block. */
      *lines = 1;
      for (p = text; *p != '\0'; p = g_utf8_next_char (p))
        if (*p == '\n')
          (*lines)++;
        else
          (*chars)++;
      g_free (text);
      return;
    }
  if (!gtk_text_buffer_get_selection_bounds (e->buffer, &start, &end))
    return;
  *chars = gtk_text_iter_get_offset (&end) - gtk_text_iter_get_offset (&start);
  *lines = gtk_text_iter_get_line (&end) - gtk_text_iter_get_line (&start) + 1;
  /* A selection that ends at the very start of a line does not take it. */
  if (*lines > 1 && gtk_text_iter_starts_line (&end))
    (*lines)--;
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
