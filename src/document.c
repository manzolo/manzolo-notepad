/* document.c - one open document. See document.h. */
#include "document.h"

#include <string.h>

#include "fileio.h"
#include "settings.h"
#include "syntax.h"

/* The hexadecimal view takes about five characters of text for each byte:
 * beyond this many bytes it shows the beginning only. */
#define HEX_VIEW_MAX_BYTES (8 * 1024 * 1024)

/* Large files: beyond `read_only` bytes a file opens read-only (typing in
 * it stays possible, on request); beyond `windowed` it is not read whole,
 * but `span` bytes at a time, wherever the bar under the tabs says. See
 * document_set_large_limits(). */
static guint64 limit_read_only = 50 * 1024 * 1024;
static guint64 limit_windowed = 200 * 1024 * 1024;
static gsize   window_span = 4 * 1024 * 1024;

/* The bar waits this long after the slider stops before it reads. */
#define SEEK_DELAY_MS 150

#define PAGE_TEXT "text"
#define PAGE_HEX  "hex"

struct _Document {
  DocumentCallbacks callbacks;

  GtkWidget      *box;
  GtkWidget      *info_bar;
  GtkWidget      *info_label;
  GtkWidget      *reload_button;
  GtkWidget      *save_button;
  gboolean        info_gone;    /* the bar says the file is gone */
  GtkWidget      *stack;
  GtkTextView    *hex_view;
  GtkTextTag     *twin_tag;   /* the other side of the selected bytes */
  gsize           hex_shown;  /* how many bytes the dump shows */
  GtkCssProvider *hex_css;
  Editor         *editor;

  GFile  *file;             /* NULL for a document never saved */
  gchar  *encoding;
  gchar  *line_ending;
  gchar  *etag;             /* the version of the file read or written */
  gchar  *dismissed_etag;   /* a later version the user chose to ignore */
  gboolean gone_dismissed;  /* the file vanished and the user said ignore */
  gboolean not_on_disk;     /* named, but the file did not exist yet */
  GBytes *binary;           /* the bytes of a binary file, else NULL */
  gboolean hex;

  /* A large file. */
  gboolean   read_only;     /* not to be typed in, unless asked */
  gboolean   windowed;      /* only a part of it is read */
  gboolean   long_lines;    /* a line too long to show unwrapped (LONG_LINE) */
  guint64    total;         /* its size, when windowed */
  const gchar *window_encoding; /* when windowed: static, NULL if binary */
  guint64    window_start;  /* the bytes shown: [start, end) */
  guint64    window_end;
  GtkWidget *large_bar;
  GtkWidget *large_label;
  GtkWidget *large_scale;
  GtkWidget *edit_anyway;
  guint      seek_timer;
  gboolean   seeking;       /* the slider is moved by us */
};

/* Beyond this many characters on a line, GTK 3 takes seconds for each
 * arrow key in a text that does not wrap (14 s for one of 27,000, measured
 * 2026-12-21), and the line is too wide to scroll along: the window turns
 * Word Wrap on when it opens such a file (document_has_long_lines()). */
#define LONG_LINE 2000

static void
set_long_lines (Document *d, const gchar *text)
{
  d->long_lines = fileio_longest_line (text) > LONG_LINE;
}

gboolean
document_has_long_lines (Document *d)
{
  return d->long_lines;
}

static void
update_syntax (Document *d)
{
  gchar *name = d->file != NULL ? g_file_get_basename (d->file) : NULL;

  syntax_configure (editor_get_buffer (d->editor), name,
                     d->windowed || !document_is_modified (d) ? d->total : 0,
                     d->binary != NULL && !d->windowed,
                     settings_get ()->syntax_highlighting && !d->windowed);
  g_free (name);
}

static void
notify_state (Document *d)
{
  /* Enter types the line ending the file has. */
  if (d->editor != NULL)
    editor_set_newline (d->editor,
                        g_strcmp0 (d->line_ending, FILEIO_EOL_CRLF) == 0
                            ? "\r\n"
                            : "\n");
  if (d->callbacks.state_changed != NULL)
    d->callbacks.state_changed (d, d->callbacks.user_data);
}

static void
notify_activity (Document *d, const gchar *event)
{
  if (d->callbacks.activity != NULL)
    d->callbacks.activity (d, event, d->callbacks.user_data);
}

static void
set_string (gchar **target, const gchar *value)
{
  if (*target == value)
    return;
  g_free (*target);
  *target = g_strdup (value);
}

/* ---- the hexadecimal view ----------------------------------------------- */

static void
fill_hex_view (Document *d)
{
  GtkTextBuffer *buffer = gtk_text_view_get_buffer (d->hex_view);
  GtkTextIter    start;
  const guchar  *data;
  gchar         *encoded = NULL;
  gsize          length = 0;
  gchar         *dump;

  if (d->binary != NULL)
    data = g_bytes_get_data (d->binary, &length);
  else
    {
      gchar  *text = editor_get_text (d->editor);
      GError *error = NULL;

      /* The bytes that saving would write. A text that does not fit the
       * encoding has none: saving would stop too. */
      encoded = fileio_encode (text, d->encoding, &length, &error);
      if (encoded == NULL)
        {
          gchar *note = g_strdup_printf (
              "There are no bytes to show: this text has characters that\n"
              "%s cannot hold (%s).\n",
              d->encoding, error->message);

          gtk_text_buffer_set_text (buffer, note, -1);
          d->hex_shown = 0;
          g_free (note);
          g_clear_error (&error);
          g_free (text);
          return;
        }
      g_free (text);
      data = (const guchar *) encoded;
    }

  d->hex_shown = MIN (length, HEX_VIEW_MAX_BYTES);
  dump = fileio_hexdump (data, d->hex_shown);
  gtk_text_buffer_set_text (buffer, dump, -1);
  g_free (dump);

  if (length > HEX_VIEW_MAX_BYTES)
    {
      GtkTextIter end;
      gchar      *shown = g_format_size (HEX_VIEW_MAX_BYTES);
      gchar      *total = g_format_size (length);
      gchar      *note = g_strdup_printf ("\n… showing the first %s of %s\n",
                                          shown, total);

      gtk_text_buffer_get_end_iter (buffer, &end);
      gtk_text_buffer_insert (buffer, &end, note, -1);
      g_free (note);
      g_free (total);
      g_free (shown);
    }

  gtk_text_buffer_get_start_iter (buffer, &start);
  gtk_text_buffer_place_cursor (buffer, &start);
  g_free (encoded);
}

/* Beyond this many lines of selection the other side is not marked: it
 * would take long, and nobody reads a megabyte of it. */
#define TWIN_MAX_LINES 4096

static void
mark_twin_span (Document *d, GtkTextBuffer *buffer, gint line,
                gint start_column, gint end_column)
{
  GtkTextIter start, end;

  gtk_text_buffer_get_iter_at_line_offset (buffer, &start, line,
                                           start_column);
  gtk_text_buffer_get_iter_at_line_offset (buffer, &end, line, end_column);
  gtk_text_buffer_apply_tag (buffer, d->twin_tag, &start, &end);
}

/* Selecting bytes on one side of the dump marks them on the other: the
 * characters of the hexadecimal digits selected, the digits of the
 * characters selected. Both sides are marked, so it reads the same from
 * either one. */
static void
update_twin (Document *d)
{
  GtkTextBuffer *buffer = gtk_text_view_get_buffer (d->hex_view);
  GtkTextIter    start, end, all_start, all_end;
  gsize          first, last, index;
  gint           line, last_line, hex, text, hex_end, text_end;

  gtk_text_buffer_get_bounds (buffer, &all_start, &all_end);
  gtk_text_buffer_remove_tag (buffer, d->twin_tag, &all_start, &all_end);

  if (d->hex_shown == 0 ||
      !gtk_text_buffer_get_selection_bounds (buffer, &start, &end))
    return;

  /* The last character selected, not the one after it. */
  gtk_text_iter_backward_char (&end);
  first = fileio_hexdump_byte_at (gtk_text_iter_get_line (&start),
                                  gtk_text_iter_get_line_offset (&start));
  last = fileio_hexdump_byte_at (gtk_text_iter_get_line (&end),
                                 gtk_text_iter_get_line_offset (&end));
  last = MIN (last, d->hex_shown - 1);
  if (first > last || (last - first) / 16 > TWIN_MAX_LINES)
    return;

  /* A span on each side for every line, not one for every byte. */
  for (index = first; index <= last; index = (index / 16 + 1) * 16)
    {
      gsize line_last = MIN (last, (index / 16) * 16 + 15);

      fileio_hexdump_locate (index, &line, &hex, &text);
      fileio_hexdump_locate (line_last, &last_line, &hex_end, &text_end);
      mark_twin_span (d, buffer, line, hex, hex_end + 2);
      mark_twin_span (d, buffer, line, text, text_end + 1);
    }
}

static void
on_hex_mark_set (GtkTextBuffer *buffer, GtkTextIter *location,
                 GtkTextMark *mark, gpointer user_data)
{
  if (mark == gtk_text_buffer_get_insert (buffer) ||
      mark == gtk_text_buffer_get_selection_bound (buffer))
    update_twin (user_data);
}

void
document_set_hex_view (Document *d, gboolean hex)
{
  /* A binary file has no other view. */
  hex = hex || d->binary != NULL;

  if (hex)
    fill_hex_view (d);
  else
    gtk_text_buffer_set_text (gtk_text_view_get_buffer (d->hex_view), "", -1);

  d->hex = hex;
  gtk_stack_set_visible_child_name (GTK_STACK (d->stack),
                                    hex ? PAGE_HEX : PAGE_TEXT);
  document_grab_focus (d);
  notify_state (d);
}

gboolean
document_get_hex_view (Document *d)
{
  return d->hex;
}

/* ---- the bar about the file on disk ------------------------------------- */

#define CHANGED_TEXT                                                          \
  "The file was changed by another program. "                                 \
  "Reloading it discards the unsaved changes."
#define GONE_TEXT                                                             \
  "The file is no longer on disk: it was deleted, moved or renamed. "         \
  "Save it to write the text back where it was."

/* The bar says either that the file changed or that it is gone; only the
 * buttons that make sense for that are shown. */
static void
show_info_bar (Document *d, gboolean gone)
{
  gtk_label_set_text (GTK_LABEL (d->info_label),
                      gone ? GONE_TEXT : CHANGED_TEXT);
  gtk_widget_set_visible (d->reload_button, !gone);
  gtk_widget_set_visible (d->save_button, gone);
  d->info_gone = gone;
  gtk_widget_show (d->info_bar);
}

static void
on_info_bar_response (GtkInfoBar *bar, gint response, gpointer user_data)
{
  Document *d = user_data;

  gtk_widget_hide (d->info_bar);
  if (response == GTK_RESPONSE_APPLY)
    {
      /* The window's own Save, of this document: in a comparison the one
       * in front may be the other. */
      if (d->callbacks.save_requested != NULL)
        d->callbacks.save_requested (d, d->callbacks.user_data);
    }
  else if (d->info_gone)
    d->gone_dismissed = TRUE;
  else if (response == GTK_RESPONSE_ACCEPT)
    {
      if (d->callbacks.reload_requested != NULL)
        d->callbacks.reload_requested (d, d->callbacks.user_data);
    }
  else if (d->file != NULL)
    {
      /* Not asked again for this change. Saving will still stop and ask
       * before writing over it. */
      g_free (d->dismissed_etag);
      d->dismissed_etag = fileio_query_etag (d->file);
    }
}

gboolean
document_check_disk (Document *d)
{
  gchar   *current;
  gboolean changed;

  if (d->file == NULL || d->etag == NULL)
    return FALSE;

  /* A file that is gone is not a change to reload, but the user is told:
   * the text is now only here. */
  current = fileio_query_etag (d->file);
  if (current == NULL && !g_file_query_exists (d->file, NULL))
    {
      if (!d->gone_dismissed)
        show_info_bar (d, TRUE);
      return FALSE;
    }
  /* Back on disk (restored, or saved from here): the "gone" bar goes. */
  d->gone_dismissed = FALSE;
  if (d->info_gone)
    {
      d->info_gone = FALSE;
      gtk_widget_hide (d->info_bar);
    }
  changed = current != NULL && !g_str_equal (current, d->etag);
  if (changed && g_strcmp0 (current, d->dismissed_etag) != 0)
    show_info_bar (d, FALSE);
  g_free (current);
  return changed;
}

/* ---- large files -------------------------------------------------------- */

void
document_set_large_limits (guint64 read_only, guint64 windowed, gsize span)
{
  limit_read_only = read_only;
  limit_windowed = windowed;
  window_span = MAX (span, 64);
}

static void
apply_read_only (Document *d)
{
  gtk_text_view_set_editable (editor_get_view (d->editor),
                              !d->read_only && !d->windowed &&
                                  d->binary == NULL);
}

/* What the bar says, and whether it shows at all. */
static void
update_large_bar (Document *d)
{
  gchar *name = document_get_name (d);
  gchar *size;
  gchar *text = NULL;

  if (d->windowed)
    {
      gchar *from, *to;

      size = g_format_size (d->total);
      from = g_format_size (d->window_start);
      to = g_format_size (d->window_end);
      text = g_strdup_printf (
          "“%s” is large (%s): it is shown a part at a time, read-only. "
          "Now from %s to %s; the slider moves along the file. Search "
          "looks in the part shown.",
          name, size, from, to);
      g_free (to);
      g_free (from);
      d->seeking = TRUE;
      gtk_range_set_range (GTK_RANGE (d->large_scale), 0,
                           MAX (d->total, 1));
      gtk_range_set_value (GTK_RANGE (d->large_scale), d->window_start);
      d->seeking = FALSE;
    }
  else if (d->read_only && d->binary == NULL)
    {
      size = g_format_size (d->total);
      text = g_strdup_printf ("“%s” is large (%s): it is open read-only, "
                              "since typing in it would be slow.",
                              name, size);
    }
  else
    size = NULL;

  if (text != NULL)
    gtk_label_set_text (GTK_LABEL (d->large_label), text);
  gtk_widget_set_visible (d->large_scale, d->windowed);
  gtk_widget_set_visible (d->edit_anyway, !d->windowed);
  gtk_widget_set_visible (d->large_bar, text != NULL);
  g_free (text);
  g_free (size);
  g_free (name);
}

/* Reads bytes [start, start + count) of a file. */
static GBytes *
read_part (GFile *file, guint64 start, gsize count, GError **error)
{
  GFileInputStream *in = g_file_read (file, NULL, error);
  guchar           *data;
  gsize             got = 0;

  if (in == NULL)
    return NULL;
  data = g_malloc (count);
  if (!g_seekable_seek (G_SEEKABLE (in), (goffset) start, G_SEEK_SET, NULL,
                        error) ||
      !g_input_stream_read_all (G_INPUT_STREAM (in), data, count, &got, NULL,
                                error))
    {
      g_free (data);
      g_object_unref (in);
      return NULL;
    }
  g_object_unref (in);
  return g_bytes_new_take (data, got);
}

/* Shows the part of a windowed file that starts near `offset`: from the
 * first whole line after it to the last whole line in the span, so that no
 * line and no character comes cut. Bytes that are not text are shown as a
 * dump. */
static gboolean
show_window (Document *d, guint64 offset, GError **error)
{
  gsize         unit = fileio_unit_size (d->window_encoding);
  gsize         span = window_span - window_span % unit;
  guint64       start = MIN (offset, d->total > span ? d->total - span : 0);
  gboolean      head;
  GBytes       *part;
  const gchar  *data;
  gsize         length, skip = 0, keep;
  gchar        *text = NULL;

  /* Whole units, and one more before: if it is a line break, the part
   * starts on a whole line and nothing is skipped. */
  start -= start % unit;
  head = start > 0;
  if (head)
    start -= unit;
  part = read_part (d->file, start, span + (head ? unit : 0), error);
  if (part == NULL)
    return FALSE;
  data = g_bytes_get_data (part, &length);
  fileio_window_cut (data, length, d->window_encoding, head,
                     start + length < d->total, &skip, &keep);
  if (d->window_encoding != NULL)
    text = fileio_decode_as (data + skip, keep - skip, d->window_encoding,
                             NULL);
  if (text == NULL)
    {
      /* Not text: the dump, its offsets counted from the file's start. */
      skip = 0;
      keep = length;
      text = fileio_hexdump_at ((const guchar *) data, length, start);
      set_string (&d->encoding, "Binary");
    }
  else
    set_string (&d->encoding, d->window_encoding);
  editor_set_text (d->editor, text);
  set_string (&d->line_ending, fileio_detect_line_ending (text));
  set_long_lines (d, text);
  d->window_start = start + skip;
  d->window_end = start + keep;
  update_syntax (d);
  g_free (text);
  g_bytes_unref (part);
  update_large_bar (d);
  notify_state (d);
  return TRUE;
}

void
document_seek (Document *d, guint64 offset)
{
  GError *error = NULL;

  if (!d->windowed)
    return;
  if (!show_window (d, offset, &error))
    {
      gtk_label_set_text (GTK_LABEL (d->large_label), error->message);
      g_error_free (error);
    }
}

gboolean
document_get_window (Document *d, guint64 *start, guint64 *end,
                     guint64 *total)
{
  if (start != NULL)
    *start = d->window_start;
  if (end != NULL)
    *end = d->window_end;
  if (total != NULL)
    *total = d->total;
  return d->windowed;
}

static gboolean
seek_now (gpointer user_data)
{
  Document *d = user_data;

  d->seek_timer = 0;
  document_seek (d, (guint64) gtk_range_get_value (
                        GTK_RANGE (d->large_scale)));
  return G_SOURCE_REMOVE;
}

static void
on_scale_moved (GtkRange *range, gpointer user_data)
{
  Document *d = user_data;

  if (d->seeking)
    return;
  if (d->seek_timer != 0)
    g_source_remove (d->seek_timer);
  d->seek_timer = g_timeout_add (SEEK_DELAY_MS, seek_now, d);
}

static gchar *
format_offset (GtkScale *scale, gdouble value, gpointer user_data)
{
  return g_format_size ((guint64) value);
}

static void
on_large_bar_response (GtkInfoBar *bar, gint response, gpointer user_data)
{
  Document *d = user_data;

  if (response != GTK_RESPONSE_ACCEPT)
    return;
  d->read_only = FALSE;
  apply_read_only (d);
  update_large_bar (d);
  notify_state (d);
}

static void
build_large_bar (Document *d)
{
  GtkWidget *area;

  d->large_bar = gtk_info_bar_new ();
  d->edit_anyway = gtk_info_bar_add_button (GTK_INFO_BAR (d->large_bar),
                                            "_Edit Anyway",
                                            GTK_RESPONSE_ACCEPT);
  gtk_info_bar_set_message_type (GTK_INFO_BAR (d->large_bar),
                                 GTK_MESSAGE_INFO);
  area = gtk_info_bar_get_content_area (GTK_INFO_BAR (d->large_bar));
  gtk_orientable_set_orientation (GTK_ORIENTABLE (area),
                                  GTK_ORIENTATION_VERTICAL);
  d->large_label = gtk_label_new (NULL);
  gtk_label_set_line_wrap (GTK_LABEL (d->large_label), TRUE);
  gtk_label_set_xalign (GTK_LABEL (d->large_label), 0.0);
  d->large_scale = gtk_scale_new_with_range (GTK_ORIENTATION_HORIZONTAL, 0, 1,
                                             1);
  gtk_scale_set_value_pos (GTK_SCALE (d->large_scale), GTK_POS_LEFT);
  g_signal_connect (d->large_scale, "format-value",
                    G_CALLBACK (format_offset), NULL);
  g_signal_connect (d->large_scale, "value-changed",
                    G_CALLBACK (on_scale_moved), d);
  gtk_container_add (GTK_CONTAINER (area), d->large_label);
  gtk_container_add (GTK_CONTAINER (area), d->large_scale);
  gtk_widget_show (d->large_label);
  gtk_widget_show (d->large_scale);
  gtk_widget_set_no_show_all (d->large_bar, TRUE);
  g_signal_connect (d->large_bar, "response",
                    G_CALLBACK (on_large_bar_response), d);
  g_object_ref (d->large_bar);
  /* Held too: the window may destroy the bar's children before us. */
  g_object_ref (d->large_scale);
}

/* The size of a file, or 0 if it cannot be known. */
static guint64
file_size (GFile *file)
{
  GFileInfo *info = g_file_query_info (file, G_FILE_ATTRIBUTE_STANDARD_SIZE,
                                       G_FILE_QUERY_INFO_NONE, NULL, NULL);
  guint64    size = 0;

  if (info != NULL)
    {
      size = (guint64) g_file_info_get_size (info);
      g_object_unref (info);
    }
  return size;
}

/* ---- the file ----------------------------------------------------------- */

static void
forget_disk_state (Document *d, gchar *etag)
{
  g_free (d->etag);
  d->etag = etag;
  g_clear_pointer (&d->dismissed_etag, g_free);
  d->gone_dismissed = FALSE;
  d->info_gone = FALSE;
  gtk_widget_hide (d->info_bar);
}

gboolean
document_load (Document *d, GFile *file, GError **error)
{
  gchar  *data = NULL;
  gsize   length = 0;
  gchar  *etag = NULL;
  gchar  *text, *encoding = NULL;
  GError *decode_error = NULL;

  guint64 size = file_size (file);

  if (size > limit_windowed)
    {
      /* Not read whole: a part at a time, in the encoding of its start. */
      GBytes      *first = read_part (file, 0, window_span, error);
      GFile       *old_file;
      gboolean     old_windowed = d->windowed;
      guint64      old_total = d->total;
      const gchar *old_encoding = d->window_encoding;

      if (first == NULL)
        return FALSE;
      {
        gsize        first_length;
        const gchar *first_data = g_bytes_get_data (first, &first_length);

        d->window_encoding = fileio_window_encoding (first_data,
                                                     first_length);
      }
      g_bytes_unref (first);
      old_file = d->file != NULL ? g_object_ref (d->file) : NULL;
      g_set_object (&d->file, file);
      d->windowed = TRUE;
      d->total = size;
      if (!show_window (d, 0, error))
        {
          /* As it was: the document keeps its file. */
          g_set_object (&d->file, old_file);
          g_clear_object (&old_file);
          d->windowed = old_windowed;
          d->total = old_total;
          d->window_encoding = old_encoding;
          return FALSE;
        }
      g_clear_object (&old_file);
      g_clear_pointer (&d->binary, g_bytes_unref);
      d->read_only = TRUE;
      apply_read_only (d);
      d->not_on_disk = FALSE;
      forget_disk_state (d, fileio_query_etag (file));
      document_set_hex_view (d, FALSE);
      return TRUE;
    }

  if (!g_file_load_contents (file, NULL, &data, &length, &etag, error))
    return FALSE;

  d->windowed = FALSE;
  d->total = length;
  d->read_only = length > limit_read_only;
  apply_read_only (d);
  update_large_bar (d);
  g_clear_pointer (&d->binary, g_bytes_unref);
  text = fileio_decode (data, length, &encoding, &decode_error);
  if (text != NULL)
    {
      editor_set_text (d->editor, text);
      set_string (&d->line_ending, fileio_detect_line_ending (text));
      set_long_lines (d, text);
      set_string (&d->encoding, encoding);
      g_free (text);
      g_free (encoding);
      g_free (data);
    }
  else
    {
      /* Not text: its bytes, in the hexadecimal view. */
      g_clear_error (&decode_error);
      d->binary = g_bytes_new_take (data, length);
      editor_set_text (d->editor, "");
      set_string (&d->line_ending, "");
      set_string (&d->encoding, "Binary");
    }

  g_set_object (&d->file, file);
  d->not_on_disk = FALSE;
  forget_disk_state (d, etag);
  apply_read_only (d);
  update_large_bar (d);
  update_syntax (d);
  document_set_hex_view (d, FALSE);     /* which also tells the window */
  return TRUE;
}

void
document_start_new_file (Document *d, GFile *file)
{
  g_clear_pointer (&d->binary, g_bytes_unref);
  d->windowed = d->read_only = FALSE;
  apply_read_only (d);
  update_large_bar (d);
  editor_set_text (d->editor, "");
  set_string (&d->line_ending, settings_get ()->new_line_ending);
  set_string (&d->encoding, settings_get ()->new_encoding);
  g_set_object (&d->file, file);
  d->not_on_disk = TRUE;
  d->total = 0;
  update_syntax (d);
  forget_disk_state (d, NULL);
  document_set_hex_view (d, FALSE);
}

void
document_restore_text (Document *d, const gchar *text, const gchar *etag,
                       const gchar *encoding, const gchar *line_ending)
{
  gchar *loaded = editor_get_text (d->editor);

  /* An edit, so undo goes back to what the file has. The same text (the
   * file is back on disk) is none. */
  if (!g_str_equal (loaded, text))
    editor_replace_text (d->editor, text);
  g_free (loaded);
  if (encoding != NULL)
    set_string (&d->encoding, encoding);
  if (line_ending != NULL)
    set_string (&d->line_ending, line_ending);

  if (etag != NULL && d->file != NULL && !d->not_on_disk &&
      g_strcmp0 (etag, d->etag) != 0)
    {
      g_clear_pointer (&d->etag, g_free);
      if (*etag == '\0')
        d->not_on_disk = TRUE;          /* made by another program since */
      else
        d->etag = g_strdup (etag);
      show_info_bar (d, FALSE);
    }
  update_syntax (d);
  notify_state (d);
}

const gchar *
document_get_etag (Document *d)
{
  return d->not_on_disk ? "" : d->etag;
}

gboolean
document_save (Document *d, GFile *file, gboolean check_disk, GError **error)
{
  gboolean same_file = d->file != NULL && g_file_equal (file, d->file);
  gchar   *text, *etag = NULL;

  if (d->binary != NULL)
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
                           "A binary file can only be viewed");
      return FALSE;
    }
  if (d->windowed)
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
                           "Only a part of this file is open: it cannot be "
                           "saved from here");
      return FALSE;
    }

  /* The file was not there when the document was started: if it is there
   * now, another program made it, and it is not ours to write over. */
  if (check_disk && same_file && d->not_on_disk &&
      g_file_query_exists (file, NULL))
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_WRONG_ETAG,
                           "The file was created by another program");
      return FALSE;
    }

  text = editor_get_text (d->editor);
  if (!fileio_save (file, text, d->encoding,
                    check_disk && same_file ? d->etag : NULL, &etag, error))
    {
      g_free (text);
      return FALSE;
    }

  set_string (&d->line_ending, fileio_detect_line_ending (text));
  d->total = file_size (file);
  g_free (text);

  g_set_object (&d->file, file);
  d->not_on_disk = FALSE;
  forget_disk_state (d, etag);
  editor_mark_saved (d->editor);
  update_syntax (d);
  notify_activity (d, "Saved");
  if (d->hex)
    fill_hex_view (d);
  notify_state (d);
  return TRUE;
}

GFile *
document_get_file (Document *d)
{
  return d->file;
}

const gchar *
document_get_encoding (Document *d)
{
  return d->encoding;
}

void
document_set_encoding (Document *d, const gchar *encoding)
{
  if (g_strcmp0 (d->encoding, encoding) == 0)
    return;
  set_string (&d->encoding, encoding);
  notify_activity (d, "Encoding changed");
  notify_state (d);
}

const gchar *
document_get_line_ending (Document *d)
{
  return d->line_ending;
}

gchar *
document_get_name (Document *d)
{
  return d->file != NULL ? g_file_get_basename (d->file)
                         : g_strdup ("Untitled");
}

gchar *
document_get_path (Document *d)
{
  return d->file != NULL ? g_file_get_parse_name (d->file)
                         : g_strdup ("New document");
}

gboolean
document_is_modified (Document *d)
{
  return gtk_text_buffer_get_modified (editor_get_buffer (d->editor));
}

gboolean
document_holds_only_copy (Document *d)
{
  if (document_is_modified (d))
    return TRUE;
  return d->file != NULL && !d->not_on_disk && !d->windowed &&
         d->binary == NULL && !g_file_query_exists (d->file, NULL);
}

gboolean
document_is_binary (Document *d)
{
  return d->binary != NULL;
}

gboolean
document_is_read_only (Document *d)
{
  return d->binary != NULL || d->read_only || d->windowed;
}

gboolean
document_is_windowed (Document *d)
{
  return d->windowed;
}

gboolean
document_is_pristine (Document *d)
{
  GtkTextBuffer *buffer = editor_get_buffer (d->editor);

  return d->file == NULL && d->binary == NULL &&
         !gtk_text_buffer_get_modified (buffer) &&
         gtk_text_buffer_get_char_count (buffer) == 0;
}

/* ---- views -------------------------------------------------------------- */

void
document_convert_line_endings (Document *d, const gchar *line_ending)
{
  gchar *text, *converted;

  if (d->binary != NULL)
    return;

  text = editor_get_text (d->editor);
  converted = fileio_convert_line_endings (text, line_ending);
  if (!g_str_equal (text, converted))
    {
      editor_replace_text (d->editor, converted);
      notify_activity (d, "Line endings changed");
    }
  set_string (&d->line_ending, fileio_detect_line_ending (converted));
  g_free (converted);
  g_free (text);

  if (d->hex)
    fill_hex_view (d);
  notify_state (d);
}

void
document_update_line_ending (Document *d)
{
  gchar *text;

  if (d->binary != NULL)
    return;
  text = editor_get_text (d->editor);
  /* A text with no line break yet keeps the ending it was given (a new
   * file's, from the preferences). */
  if (strpbrk (text, "\r\n") != NULL)
    set_string (&d->line_ending, fileio_detect_line_ending (text));
  g_free (text);
  notify_state (d);
}

void
document_apply_settings (Document *d)
{
  Settings *settings = settings_get ();
  gchar    *css;

  /* First the colours: the CSS below is made with them. */
  editor_set_palette (settings_page (settings));
  editor_refresh_colors (d->editor);
  css = editor_view_css (settings->font_family, settings->font_size);

  editor_set_wrap (d->editor, settings->wrap);
  editor_set_line_numbers (d->editor, settings->line_numbers);
  editor_set_highlight_line (d->editor, settings->highlight_line);
  editor_set_show_line_endings (d->editor, settings->line_endings);
  editor_set_font (d->editor, settings->font_family, settings->font_size);
  editor_set_tabs (d->editor, settings->tab_width, settings->tab_spaces);
  update_syntax (d);

  gtk_css_provider_load_from_data (d->hex_css, css, -1, NULL);
  g_free (css);
}

void
document_grab_focus (Document *d)
{
  if (d->hex)
    gtk_widget_grab_focus (GTK_WIDGET (d->hex_view));
  else
    editor_grab_focus (d->editor);
}

/* ---- construction ------------------------------------------------------- */

static void
on_modified_changed (GtkTextBuffer *buffer, gpointer user_data)
{
  notify_state (user_data);
}

static void
on_buffer_changed (GtkTextBuffer *buffer, gpointer user_data)
{
  Document *d = user_data;

  if (d->callbacks.cursor_moved != NULL)
    d->callbacks.cursor_moved (d, d->callbacks.user_data);
}

static void
on_mark_set (GtkTextBuffer *buffer, GtkTextIter *location, GtkTextMark *mark,
             gpointer user_data)
{
  /* GTK moves the other end of a selection with the cursor, never alone. */
  if (mark == gtk_text_buffer_get_insert (buffer))
    on_buffer_changed (buffer, user_data);
}

static void
on_selection_changed (gpointer user_data)
{
  on_buffer_changed (NULL, user_data);
}

GtkWidget *
document_get_widget (Document *d)
{
  return d->box;
}

Editor *
document_get_editor (Document *d)
{
  return d->editor;
}

Document *
document_new (const DocumentCallbacks *callbacks)
{
  Document      *d = g_new0 (Document, 1);
  GtkTextBuffer *buffer;
  GtkWidget     *label, *scroller;

  if (callbacks != NULL)
    d->callbacks = *callbacks;
  d->encoding = g_strdup (settings_get ()->new_encoding);
  d->line_ending = g_strdup (settings_get ()->new_line_ending);
  d->editor = editor_new ();

  /* The bar that appears when the file changes on disk. */
  d->info_bar = gtk_info_bar_new ();
  d->reload_button = gtk_info_bar_add_button (GTK_INFO_BAR (d->info_bar),
                                              "_Reload", GTK_RESPONSE_ACCEPT);
  d->save_button = gtk_info_bar_add_button (GTK_INFO_BAR (d->info_bar),
                                            "_Save", GTK_RESPONSE_APPLY);
  gtk_info_bar_add_button (GTK_INFO_BAR (d->info_bar), "_Ignore",
                           GTK_RESPONSE_REJECT);
  gtk_info_bar_set_message_type (GTK_INFO_BAR (d->info_bar),
                                 GTK_MESSAGE_WARNING);
  label = gtk_label_new (CHANGED_TEXT);
  d->info_label = label;
  gtk_label_set_line_wrap (GTK_LABEL (label), TRUE);
  gtk_label_set_xalign (GTK_LABEL (label), 0.0);
  gtk_container_add (
      GTK_CONTAINER (gtk_info_bar_get_content_area (GTK_INFO_BAR (d->info_bar))),
      label);
  gtk_widget_show (label);
  gtk_widget_set_no_show_all (d->info_bar, TRUE);

  /* The hexadecimal view: a plain text view that cannot be typed in. */
  d->hex_view = GTK_TEXT_VIEW (gtk_text_view_new ());
  g_object_ref_sink (d->hex_view);
  gtk_text_view_set_editable (d->hex_view, FALSE);
  d->twin_tag = gtk_text_buffer_create_tag (
      gtk_text_view_get_buffer (d->hex_view), "twin",
      "background", "#f8e45c", "foreground", "#1e1e1e", NULL);
  g_signal_connect (gtk_text_view_get_buffer (d->hex_view), "mark-set",
                    G_CALLBACK (on_hex_mark_set), d);
  gtk_text_view_set_left_margin (d->hex_view, EDITOR_MARGIN_SIDE);
  gtk_text_view_set_right_margin (d->hex_view, EDITOR_MARGIN_SIDE);
  gtk_text_view_set_top_margin (d->hex_view, EDITOR_MARGIN_TOP);
  gtk_text_view_set_bottom_margin (d->hex_view, EDITOR_MARGIN_TOP);
  d->hex_css = gtk_css_provider_new ();
  gtk_style_context_add_provider (
      gtk_widget_get_style_context (GTK_WIDGET (d->hex_view)),
      GTK_STYLE_PROVIDER (d->hex_css),
      GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
  scroller = gtk_scrolled_window_new (NULL, NULL);
  /* The same sunken frame as the text's (editor.c). */
  gtk_scrolled_window_set_shadow_type (GTK_SCROLLED_WINDOW (scroller),
                                       GTK_SHADOW_IN);
  gtk_container_add (GTK_CONTAINER (scroller), GTK_WIDGET (d->hex_view));

  d->stack = gtk_stack_new ();
  gtk_stack_add_named (GTK_STACK (d->stack), editor_get_widget (d->editor),
                       PAGE_TEXT);
  gtk_stack_add_named (GTK_STACK (d->stack), scroller, PAGE_HEX);

  d->box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  g_object_ref_sink (d->box);
  gtk_box_pack_start (GTK_BOX (d->box), d->info_bar, FALSE, FALSE, 0);
  build_large_bar (d);
  gtk_box_pack_start (GTK_BOX (d->box), d->large_bar, FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (d->box), d->stack, TRUE, TRUE, 0);
  gtk_widget_show_all (d->box);

  buffer = editor_get_buffer (d->editor);
  g_signal_connect (buffer, "modified-changed",
                    G_CALLBACK (on_modified_changed), d);
  g_signal_connect (buffer, "changed", G_CALLBACK (on_buffer_changed), d);
  g_signal_connect (buffer, "mark-set", G_CALLBACK (on_mark_set), d);
  editor_on_selection_changed (d->editor, on_selection_changed, d);
  g_signal_connect (d->info_bar, "response",
                    G_CALLBACK (on_info_bar_response), d);
  g_object_ref (d->info_bar);

  document_apply_settings (d);
  return d;
}

void
document_free (Document *d)
{
  if (d == NULL)
    return;

  g_signal_handlers_disconnect_by_data (editor_get_buffer (d->editor), d);
  g_signal_handlers_disconnect_by_data (d->info_bar, d);
  g_object_unref (d->info_bar);
  if (d->seek_timer != 0)
    g_source_remove (d->seek_timer);
  g_signal_handlers_disconnect_by_data (d->large_bar, d);
  g_signal_handlers_disconnect_by_data (d->large_scale, d);
  g_object_unref (d->large_scale);
  g_object_unref (d->large_bar);
  g_signal_handlers_disconnect_by_data (
      gtk_text_view_get_buffer (d->hex_view), d);
  g_object_unref (d->hex_view);
  g_object_unref (d->hex_css);
  g_object_unref (d->box);
  editor_free (d->editor);

  g_clear_object (&d->file);
  g_clear_pointer (&d->binary, g_bytes_unref);
  g_free (d->encoding);
  g_free (d->line_ending);
  g_free (d->etag);
  g_free (d->dismissed_etag);
  g_free (d);
}
