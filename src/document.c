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
  /* Typing in the dump writes over a byte. */
  GByteArray     *hex_bytes;  /* a text in this view: the bytes shown */
  gboolean        hex_applying;   /* a byte written is changing the text */
  /* A binary file has no text, and so no history of its own: this one. A
   * text keeps the bytes written in the history of its editor. */
  GArray         *hex_undo;   /* HexEdit: the bytes written, in order */
  guint           hex_undo_pos;   /* how many of them are not undone */
  gint            hex_saved_pos;  /* where the file is in them; -1: nowhere */
  gssize          hex_pending;    /* the byte with one digit typed; -1 */
  guchar          hex_pending_value;
  gboolean        hex_busy;   /* the dump is being changed by us */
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

typedef struct {
  gsize  index;
  guchar old, new;
} HexEdit;

/* The bytes the dump shows: those of a binary file, or those a text would
 * be saved as. */
static const guchar *
hex_bytes_of (Document *d, gsize *length)
{
  if (d->binary != NULL)
    return g_bytes_get_data (d->binary, length);
  *length = d->hex_bytes != NULL ? d->hex_bytes->len : 0;
  return d->hex_bytes != NULL ? d->hex_bytes->data : NULL;
}

/* Can a byte be written over: all of the bytes are shown, and the document
 * is not one to be looked at only. */
static gboolean
hex_can_edit (Document *d)
{
  gsize length = 0;

  if (!d->hex || d->windowed || d->read_only || d->hex_shown == 0)
    return FALSE;
  hex_bytes_of (d, &length);
  return length == d->hex_shown;
}

/* The view is editable for its cursor to be seen; what GTK would write or
 * delete by itself is stopped (on_hex_insert, on_hex_delete). */
static void
hex_update_editable (Document *d)
{
  gtk_text_view_set_editable (d->hex_view, hex_can_edit (d));
}

static void
hex_reset_history (Document *d)
{
  g_array_set_size (d->hex_undo, 0);
  d->hex_undo_pos = 0;
  d->hex_saved_pos = 0;
  d->hex_pending = -1;
}

static void
hex_set_text (Document *d, const gchar *text)
{
  d->hex_busy = TRUE;
  gtk_text_buffer_set_text (gtk_text_view_get_buffer (d->hex_view), text, -1);
  d->hex_busy = FALSE;
}

static void
fill_hex_view (Document *d)
{
  GtkTextBuffer *buffer = gtk_text_view_get_buffer (d->hex_view);
  GtkTextIter    start;
  const guchar  *data;
  gchar         *encoded = NULL;
  gsize          length = 0;
  gchar         *dump;

  d->hex_pending = -1;
  g_clear_pointer (&d->hex_bytes, g_byte_array_unref);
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

          hex_set_text (d, note);
          d->hex_shown = 0;
          g_free (note);
          g_clear_error (&error);
          g_free (text);
          hex_update_editable (d);
          return;
        }
      g_free (text);
      d->hex_bytes = g_byte_array_new_take ((guint8 *) encoded, length);
      data = d->hex_bytes->data;
    }

  d->hex_shown = MIN (length, HEX_VIEW_MAX_BYTES);
  dump = fileio_hexdump (data, d->hex_shown);
  hex_set_text (d, dump);
  g_free (dump);

  if (length > HEX_VIEW_MAX_BYTES)
    {
      GtkTextIter end;
      gchar      *shown = g_format_size (HEX_VIEW_MAX_BYTES);
      gchar      *total = g_format_size (length);
      gchar      *note = g_strdup_printf ("\n… showing the first %s of %s\n",
                                          shown, total);

      gtk_text_buffer_get_end_iter (buffer, &end);
      d->hex_busy = TRUE;
      gtk_text_buffer_insert (buffer, &end, note, -1);
      d->hex_busy = FALSE;
      g_free (note);
      g_free (total);
      g_free (shown);
    }

  gtk_text_buffer_get_start_iter (buffer, &start);
  gtk_text_buffer_place_cursor (buffer, &start);
  hex_update_editable (d);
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

static gboolean hex_cursor (Document *d, gsize *index, gint *part);
static void     hex_cancel_pending (Document *d);

static void
on_hex_mark_set (GtkTextBuffer *buffer, GtkTextIter *location,
                 GtkTextMark *mark, gpointer user_data)
{
  Document *d = user_data;

  if (mark != gtk_text_buffer_get_insert (buffer) &&
      mark != gtk_text_buffer_get_selection_bound (buffer))
    return;
  update_twin (d);
  if (d->hex_busy)
    return;
  /* The cursor left a byte with one digit typed: it is as it was. */
  if (d->hex_pending >= 0 && mark == gtk_text_buffer_get_insert (buffer))
    {
      gsize index;
      gint  part;

      if (!hex_cursor (d, &index, &part) || part != 1 ||
          index != (gsize) d->hex_pending)
        hex_cancel_pending (d);
    }
  if (d->hex && mark == gtk_text_buffer_get_insert (buffer) &&
      d->callbacks.cursor_moved != NULL)
    d->callbacks.cursor_moved (d, d->callbacks.user_data);
}

/* ---- writing over the bytes ---------------------------------------------- */

static void
hex_place (Document *d, gint line, gint column)
{
  GtkTextBuffer *buffer = gtk_text_view_get_buffer (d->hex_view);
  GtkTextIter    at;

  gtk_text_buffer_get_iter_at_line_offset (buffer, &at, line, column);
  d->hex_busy = TRUE;
  gtk_text_buffer_place_cursor (buffer, &at);
  d->hex_busy = FALSE;
  gtk_text_view_scroll_mark_onscreen (d->hex_view,
                                      gtk_text_buffer_get_insert (buffer));
}

static void
hex_replace (GtkTextBuffer *buffer, gint line, gint column, gint count,
             const gchar *with)
{
  GtkTextIter start, end;

  gtk_text_buffer_get_iter_at_line_offset (buffer, &start, line, column);
  end = start;
  gtk_text_iter_forward_chars (&end, count);
  gtk_text_buffer_delete (buffer, &start, &end);
  gtk_text_buffer_insert (buffer, &start, with, count);
}

/* Writes `value` in the dump where byte `index` is, digits and character;
 * the cursor stays where it was. */
static void
hex_show_byte (Document *d, gsize index, guchar value)
{
  static const gchar digits[] = "0123456789abcdef";
  GtkTextBuffer *buffer = gtk_text_view_get_buffer (d->hex_view);
  GtkTextIter    cursor;
  gint           line, hex, text, cursor_line, cursor_column;
  gchar          two[3] = { digits[value >> 4], digits[value & 0x0f], 0 };
  gchar          one[2] = { value >= 0x20 && value < 0x7f ? value : '.', 0 };

  gtk_text_buffer_get_iter_at_mark (buffer, &cursor,
                                    gtk_text_buffer_get_insert (buffer));
  cursor_line = gtk_text_iter_get_line (&cursor);
  cursor_column = gtk_text_iter_get_line_offset (&cursor);
  fileio_hexdump_locate (index, &line, &hex, &text);
  d->hex_busy = TRUE;
  hex_replace (buffer, line, hex, 2, two);
  hex_replace (buffer, line, text, 1, one);
  d->hex_busy = FALSE;
  hex_place (d, cursor_line, cursor_column);
}

/* The text the bytes of a text document are, in its encoding: NULL when
 * they are not, or when saving it would not give these very bytes back. */
static gchar *
hex_text_of_bytes (Document *d)
{
  const gchar *data = (const gchar *) d->hex_bytes->data;
  gsize        length = d->hex_bytes->len;
  gint         attempt;

  for (attempt = 0; attempt < 2; attempt++)
    {
      gchar *encoding = NULL, *again = NULL;
      gsize  again_length = 0;
      /* As the file's encoding reads them; or as a file just opened would
       * be read, which knows about the byte order marks. */
      gchar *text = attempt == 0
                        ? fileio_decode_as (data, length, d->encoding, NULL)
                        : fileio_decode (data, length, &encoding, NULL);

      g_free (encoding);
      if (text == NULL)
        continue;
      again = fileio_encode (text, d->encoding, &again_length, NULL);
      if (again != NULL && again_length == length &&
          memcmp (again, data, length) == 0)
        {
          g_free (again);
          return text;
        }
      g_free (again);
      g_free (text);
    }
  return NULL;
}

/* Byte `index` becomes `value`, in the document and in the dump. FALSE,
 * and nothing changed, when a text would no longer be one. */
static gboolean
hex_set_byte (Document *d, gsize index, guchar value)
{
  if (d->binary != NULL)
    {
      gsize   length;
      guchar *data = g_bytes_unref_to_data (d->binary, &length);

      data[index] = value;
      d->binary = g_bytes_new_take (data, length);
    }
  else
    {
      guchar old = d->hex_bytes->data[index];
      gchar *text;

      d->hex_bytes->data[index] = value;
      text = hex_text_of_bytes (d);
      if (text == NULL)
        {
          d->hex_bytes->data[index] = old;
          return FALSE;
        }
      /* An edit of the text as any other, in its history: only the
       * characters that differ are replaced, not the whole text. */
      {
        gchar *before = editor_get_text (d->editor);
        gsize  old_length = strlen (before), new_length = strlen (text);
        gsize  head = 0, tail = 0;

        while (head < old_length && head < new_length &&
               before[head] == text[head])
          head++;
        /* Back to where a character starts: the same place in both. */
        while (head > 0 && (text[head] & 0xc0) == 0x80)
          head--;
        while (tail < old_length - head && tail < new_length - head &&
               before[old_length - 1 - tail] == text[new_length - 1 - tail])
          tail++;
        while (tail > 0 && ((before[old_length - tail] & 0xc0) == 0x80 ||
                            (text[new_length - tail] & 0xc0) == 0x80))
          tail--;
        if (old_length != new_length || head + tail < old_length)
          {
            glong start = g_utf8_strlen (before, (gssize) head);
            glong count = g_utf8_strlen (before + head,
                                         (gssize) (old_length - tail - head));

            d->hex_applying = TRUE;
            editor_replace_range (d->editor, (gint) start,
                                  (gint) (start + count), text + head,
                                  (gint) (new_length - tail - head));
            d->hex_applying = FALSE;
          }
        g_free (before);
      }
      set_string (&d->line_ending, fileio_detect_line_ending (text));
      g_free (text);
    }
  hex_show_byte (d, index, value);
  return TRUE;
}

static void
hex_notice (Document *d, const gchar *text)
{
  gtk_widget_error_bell (GTK_WIDGET (d->hex_view));
  if (d->callbacks.notice != NULL)
    d->callbacks.notice (d, text, d->callbacks.user_data);
}

/* The same, as a step that can be undone. */
static gboolean
hex_edit (Document *d, gsize index, guchar value)
{
  gsize         length;
  const guchar *data = hex_bytes_of (d, &length);
  HexEdit       edit = { index, data[index], value };

  if (edit.old == value)
    return TRUE;
  if (!hex_set_byte (d, index, value))
    {
      gchar *text = g_strdup_printf (
          "Not written: with this byte the text would no longer be %s",
          d->encoding);

      hex_notice (d, text);
      g_free (text);
      return FALSE;
    }
  if (d->binary != NULL)
    {
      /* What was undone is gone; and the file with it, if it was there. */
      if (d->hex_saved_pos > (gint) d->hex_undo_pos)
        d->hex_saved_pos = -1;
      g_array_set_size (d->hex_undo, d->hex_undo_pos);
      g_array_append_val (d->hex_undo, edit);
      d->hex_undo_pos++;
    }
  notify_state (d);
  return TRUE;
}

/* A first digit typed and not followed by the second: the byte is shown
 * again as it is. */
static void
hex_cancel_pending (Document *d)
{
  gsize         length, index;
  const guchar *data;

  if (d->hex_pending < 0)
    return;
  index = (gsize) d->hex_pending;
  d->hex_pending = -1;
  data = hex_bytes_of (d, &length);
  if (index < length)
    hex_show_byte (d, index, data[index]);
}

/* The byte the cursor is on, and whether on its digits (0, 1) or on its
 * character (2); FALSE when it is on none. */
static gboolean
hex_cursor (Document *d, gsize *index, gint *part)
{
  GtkTextBuffer *buffer = gtk_text_view_get_buffer (d->hex_view);
  GtkTextIter    at;
  gint           line, column, byte_line, hex, text;

  if (d->hex_shown == 0)
    return FALSE;
  gtk_text_buffer_get_iter_at_mark (buffer, &at,
                                    gtk_text_buffer_get_insert (buffer));
  line = gtk_text_iter_get_line (&at);
  column = gtk_text_iter_get_line_offset (&at);
  if ((gsize) line > (d->hex_shown - 1) / 16)
    return FALSE;
  *index = fileio_hexdump_byte_at (line, column);
  if (*index >= d->hex_shown)
    return FALSE;
  fileio_hexdump_locate (*index, &byte_line, &hex, &text);
  if (byte_line != line)
    return FALSE;
  if (column == hex || column == hex + 1)
    *part = column - hex;
  else if (column == text)
    *part = 2;
  else
    return FALSE;
  return TRUE;
}

/* To byte `index`, on its digits or on its character. */
static void
hex_go_to (Document *d, gsize index, gboolean character)
{
  gint line, hex, text;

  fileio_hexdump_locate (index, &line, &hex, &text);
  hex_place (d, line, character ? text : hex);
}

/* A key in the dump writes over the byte under the cursor: two digits on
 * the left, a character on the right. The length never changes. */
static gboolean
on_hex_key_press (GtkWidget *widget, GdkEventKey *event, gpointer user_data)
{
  Document *d = user_data;
  gunichar  typed;
  gsize     index, length;
  gint      part;

  if (!hex_can_edit (d) ||
      (event->state & (GDK_CONTROL_MASK | GDK_MOD1_MASK | GDK_SUPER_MASK |
                       GDK_META_MASK)) != 0)
    return FALSE;
  typed = gdk_keyval_to_unicode (event->keyval);
  if (typed < 0x20 || typed > 0x7e)
    return FALSE;                 /* arrows, Tab, and what is not ASCII */
  if (!hex_cursor (d, &index, &part))
    return TRUE;                  /* between the bytes: nothing to write */

  if (part == 2)
    {
      hex_cancel_pending (d);
      if (hex_edit (d, index, (guchar) typed) && index + 1 < d->hex_shown)
        hex_go_to (d, index + 1, TRUE);
    }
  else
    {
      gint digit = g_unichar_xdigit_value (typed);

      if (digit < 0)
        return TRUE;
      if (part == 0)
        {
          const guchar *data;

          /* Written with the second digit: half a byte may be no text. */
          hex_cancel_pending (d);
          data = hex_bytes_of (d, &length);
          d->hex_pending_value = (guchar) (digit << 4 | (data[index] & 0x0f));
          d->hex_pending = (gssize) index;
          hex_show_byte (d, index, d->hex_pending_value);
          {
            gint line, hex, text;

            fileio_hexdump_locate (index, &line, &hex, &text);
            hex_place (d, line, hex + 1);
          }
        }
      else
        {
          const guchar *data = hex_bytes_of (d, &length);
          guchar        base = d->hex_pending == (gssize) index
                                   ? d->hex_pending_value
                                   : data[index];
          guchar        value = (guchar) ((base & 0xf0) | digit);

          d->hex_pending = -1;
          if (!hex_edit (d, index, value))
            {
              /* As it is: the first digit was only shown. */
              data = hex_bytes_of (d, &length);
              hex_show_byte (d, index, data[index]);
            }
          else
            {
              /* The same value as before changes nothing, but the first
               * digit may be on show. */
              data = hex_bytes_of (d, &length);
              hex_show_byte (d, index, data[index]);
              if (index + 1 < d->hex_shown)
                hex_go_to (d, index + 1, FALSE);
            }
        }
    }
  if (d->callbacks.cursor_moved != NULL)
    d->callbacks.cursor_moved (d, d->callbacks.user_data);
  return TRUE;
}

/* What GTK would write in the dump by itself (a paste, a drop, an input
 * method) or delete from it (Backspace, Delete, a cut) is stopped: only
 * the bytes change, one over another. */
static void
on_hex_insert (GtkTextBuffer *buffer, GtkTextIter *location, gchar *text,
               gint length, gpointer user_data)
{
  Document *d = user_data;

  if (!d->hex_busy)
    g_signal_stop_emission_by_name (buffer, "insert-text");
}

static void
on_hex_delete (GtkTextBuffer *buffer, GtkTextIter *start, GtkTextIter *end,
               gpointer user_data)
{
  Document *d = user_data;

  if (!d->hex_busy)
    g_signal_stop_emission_by_name (buffer, "delete-range");
}

gboolean
document_hex_is_editable (Document *d)
{
  return hex_can_edit (d);
}

gboolean
document_hex_can_undo (Document *d)
{
  if (!hex_can_edit (d))
    return FALSE;
  return d->binary != NULL ? d->hex_undo_pos > 0
                           : editor_can_undo (d->editor);
}

gboolean
document_hex_can_redo (Document *d)
{
  if (!hex_can_edit (d))
    return FALSE;
  return d->binary != NULL ? d->hex_undo_pos < d->hex_undo->len
                           : editor_can_redo (d->editor);
}

static void
hex_step (Document *d, gboolean redo)
{
  HexEdit edit;

  hex_cancel_pending (d);
  if (redo ? !document_hex_can_redo (d) : !document_hex_can_undo (d))
    return;
  if (d->binary == NULL)
    {
      /* A text: the step of its own history, whatever made it; the dump
       * follows the text (on_text_changed_under_hex). */
      if (redo)
        editor_redo (d->editor);
      else
        editor_undo (d->editor);
      document_update_line_ending (d);
      return;
    }
  edit = g_array_index (d->hex_undo, HexEdit,
                        redo ? d->hex_undo_pos : d->hex_undo_pos - 1);
  if (!hex_set_byte (d, edit.index, redo ? edit.new : edit.old))
    {
      return;       /* a binary file takes any byte: not reached */
    }
  d->hex_undo_pos += redo ? 1 : -1;
  hex_go_to (d, edit.index, FALSE);
  notify_state (d);
  if (d->callbacks.cursor_moved != NULL)
    d->callbacks.cursor_moved (d, d->callbacks.user_data);
}

void
document_hex_undo (Document *d)
{
  hex_step (d, FALSE);
}

void
document_hex_redo (Document *d)
{
  hex_step (d, TRUE);
}

gboolean
document_hex_get_cursor (Document *d, guint64 *offset, guchar *value)
{
  gsize         index, length;
  gint          part;
  const guchar *data;

  if (!d->hex || !hex_cursor (d, &index, &part))
    return FALSE;
  data = hex_bytes_of (d, &length);
  if (data == NULL || index >= length)
    return FALSE;
  *offset = index;
  *value = d->hex_pending == (gssize) index ? d->hex_pending_value
                                            : data[index];
  return TRUE;
}

/* The dump made again from the bytes as they are now, the cursor where it
 * was. */
static void
hex_refill (Document *d)
{
  GtkTextBuffer *dump = gtk_text_view_get_buffer (d->hex_view);
  GtkTextIter    at;
  gint           offset;

  gtk_text_buffer_get_iter_at_mark (dump, &at,
                                    gtk_text_buffer_get_insert (dump));
  offset = gtk_text_iter_get_offset (&at);
  fill_hex_view (d);
  gtk_text_buffer_get_iter_at_offset (dump, &at, offset);
  d->hex_busy = TRUE;
  gtk_text_buffer_place_cursor (dump, &at);
  d->hex_busy = FALSE;
}

/* The text changed while its bytes are on show, and not by a byte written
 * here: an undo, a formatter that ended, a conversion. The dump is made
 * again, or the next byte written would bring the old text back. */
static void
on_text_changed_under_hex (GtkTextBuffer *buffer, gpointer user_data)
{
  Document *d = user_data;

  if (d->hex && d->binary == NULL && !d->hex_applying)
    hex_refill (d);
}

void
document_set_hex_view (Document *d, gboolean hex)
{
  /* A binary file has no other view. */
  hex = hex || d->binary != NULL;

  /* Called when a file is read too: the bytes written over are no more. */
  hex_reset_history (d);
  d->hex = hex;
  if (hex)
    fill_hex_view (d);
  else
    {
      hex_set_text (d, "");
      g_clear_pointer (&d->hex_bytes, g_byte_array_unref);
      hex_update_editable (d);
    }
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
  hex_update_editable (d);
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
      /* Its bytes as they are, with those written over in the dump. */
      gsize         length;
      gconstpointer data = g_bytes_get_data (d->binary, &length);

      hex_cancel_pending (d);
      if (!fileio_save_bytes (file, data, length,
                              check_disk && same_file ? d->etag : NULL,
                              &etag, error))
        return FALSE;
      d->total = length;
      g_set_object (&d->file, file);
      d->not_on_disk = FALSE;
      forget_disk_state (d, etag);
      d->hex_saved_pos = (gint) d->hex_undo_pos;
      update_syntax (d);
      notify_activity (d, "Saved");
      notify_state (d);
      return TRUE;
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
    hex_refill (d);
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

guint64
document_get_size (Document *d)
{
  return d->total;
}

gboolean
document_is_modified (Document *d)
{
  /* A binary file has no text: its bytes were written over in the dump. */
  if (d->binary != NULL)
    return d->hex_saved_pos != (gint) d->hex_undo_pos;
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
  return d->read_only || d->windowed;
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

  /* The hexadecimal view: a plain text view, where a key writes over the
   * byte under the cursor and nothing else changes the text. */
  d->hex_undo = g_array_new (FALSE, FALSE, sizeof (HexEdit));
  d->hex_pending = -1;
  d->hex_view = GTK_TEXT_VIEW (gtk_text_view_new ());
  g_object_ref_sink (d->hex_view);
  gtk_text_view_set_editable (d->hex_view, FALSE);
  gtk_text_view_set_overwrite (d->hex_view, TRUE);
  gtk_text_view_set_accepts_tab (d->hex_view, FALSE);
  g_signal_connect (d->hex_view, "key-press-event",
                    G_CALLBACK (on_hex_key_press), d);
  g_signal_connect (gtk_text_view_get_buffer (d->hex_view), "insert-text",
                    G_CALLBACK (on_hex_insert), d);
  g_signal_connect (gtk_text_view_get_buffer (d->hex_view), "delete-range",
                    G_CALLBACK (on_hex_delete), d);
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
  g_signal_connect (buffer, "changed",
                    G_CALLBACK (on_text_changed_under_hex), d);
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
  g_signal_handlers_disconnect_by_data (d->hex_view, d);
  g_object_unref (d->hex_view);
  g_object_unref (d->hex_css);
  g_clear_pointer (&d->hex_bytes, g_byte_array_unref);
  g_array_unref (d->hex_undo);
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
