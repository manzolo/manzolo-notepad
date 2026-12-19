/* document.c - one open document. See document.h. */
#include "document.h"

#include <string.h>

#include "fileio.h"
#include "settings.h"

/* The hexadecimal view takes about five characters of text for each byte:
 * beyond this many bytes it shows the beginning only. */
#define HEX_VIEW_MAX_BYTES (8 * 1024 * 1024)

#define PAGE_TEXT "text"
#define PAGE_HEX  "hex"

struct _Document {
  DocumentCallbacks callbacks;

  GtkWidget      *box;
  GtkWidget      *info_bar;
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
  gboolean not_on_disk;     /* named, but the file did not exist yet */
  GBytes *binary;           /* the bytes of a binary file, else NULL */
  gboolean hex;
};

static void
notify_state (Document *d)
{
  if (d->callbacks.state_changed != NULL)
    d->callbacks.state_changed (d, d->callbacks.user_data);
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

      /* The bytes that saving would write. If the text does not fit the
       * encoding, the bytes of the text as it is in memory. */
      encoded = fileio_encode (text, d->encoding, &length, &error);
      if (encoded == NULL)
        {
          g_clear_error (&error);
          encoded = text;
          length = strlen (text);
        }
      else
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

static void
on_info_bar_response (GtkInfoBar *bar, gint response, gpointer user_data)
{
  Document *d = user_data;

  gtk_widget_hide (d->info_bar);
  if (response == GTK_RESPONSE_ACCEPT)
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

  /* A file that is gone is not a change to reload. */
  current = fileio_query_etag (d->file);
  changed = current != NULL && !g_str_equal (current, d->etag);
  if (changed && g_strcmp0 (current, d->dismissed_etag) != 0)
    gtk_widget_show (d->info_bar);
  g_free (current);
  return changed;
}

/* ---- the file ----------------------------------------------------------- */

static void
forget_disk_state (Document *d, gchar *etag)
{
  g_free (d->etag);
  d->etag = etag;
  g_clear_pointer (&d->dismissed_etag, g_free);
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

  if (!g_file_load_contents (file, NULL, &data, &length, &etag, error))
    return FALSE;

  g_clear_pointer (&d->binary, g_bytes_unref);
  text = fileio_decode (data, length, &encoding, &decode_error);
  if (text != NULL)
    {
      editor_set_text (d->editor, text);
      set_string (&d->line_ending, fileio_detect_line_ending (text));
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
  document_set_hex_view (d, FALSE);     /* which also tells the window */
  return TRUE;
}

void
document_start_new_file (Document *d, GFile *file)
{
  g_clear_pointer (&d->binary, g_bytes_unref);
  editor_set_text (d->editor, "");
  set_string (&d->line_ending, FILEIO_EOL_LF);
  set_string (&d->encoding, FILEIO_UTF8);
  g_set_object (&d->file, file);
  d->not_on_disk = TRUE;
  forget_disk_state (d, NULL);
  document_set_hex_view (d, FALSE);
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
  g_free (text);

  g_set_object (&d->file, file);
  d->not_on_disk = FALSE;
  forget_disk_state (d, etag);
  editor_mark_saved (d->editor);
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
  set_string (&d->encoding, encoding);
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
document_is_binary (Document *d)
{
  return d->binary != NULL;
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
    editor_replace_text (d->editor, converted);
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
  editor_set_palette (&settings->colors);
  editor_refresh_colors (d->editor);
  css = editor_view_css (settings->font_family, settings->font_size);

  editor_set_wrap (d->editor, settings->wrap);
  editor_set_line_numbers (d->editor, settings->line_numbers);
  editor_set_highlight_line (d->editor, settings->highlight_line);
  editor_set_show_line_endings (d->editor, settings->line_endings);
  editor_set_font (d->editor, settings->font_family, settings->font_size);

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
  d->encoding = g_strdup (FILEIO_UTF8);
  d->line_ending = g_strdup (FILEIO_EOL_LF);
  d->editor = editor_new ();

  /* The bar that appears when the file changes on disk. */
  d->info_bar = gtk_info_bar_new_with_buttons ("_Reload",
                                               GTK_RESPONSE_ACCEPT,
                                               "_Ignore", GTK_RESPONSE_REJECT,
                                               NULL);
  gtk_info_bar_set_message_type (GTK_INFO_BAR (d->info_bar),
                                 GTK_MESSAGE_WARNING);
  label = gtk_label_new ("The file was changed by another program. "
                         "Reloading it discards the unsaved changes.");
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
  gtk_text_view_set_left_margin (d->hex_view, 6);
  gtk_text_view_set_top_margin (d->hex_view, 2);
  d->hex_css = gtk_css_provider_new ();
  gtk_style_context_add_provider (
      gtk_widget_get_style_context (GTK_WIDGET (d->hex_view)),
      GTK_STYLE_PROVIDER (d->hex_css),
      GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
  scroller = gtk_scrolled_window_new (NULL, NULL);
  gtk_container_add (GTK_CONTAINER (scroller), GTK_WIDGET (d->hex_view));

  d->stack = gtk_stack_new ();
  gtk_stack_add_named (GTK_STACK (d->stack), editor_get_widget (d->editor),
                       PAGE_TEXT);
  gtk_stack_add_named (GTK_STACK (d->stack), scroller, PAGE_HEX);

  d->box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  g_object_ref_sink (d->box);
  gtk_box_pack_start (GTK_BOX (d->box), d->info_bar, FALSE, FALSE, 0);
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
