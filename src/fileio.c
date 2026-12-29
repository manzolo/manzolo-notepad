/* fileio.c - reading and writing text files, with their encoding. */
#include "fileio.h"

#include <string.h>

static const gchar utf8_bom[] = "\xEF\xBB\xBF";

/* Tried in this order when a file is not valid UTF-8. WINDOWS-1252 has a few
 * undefined bytes and can fail; ISO-8859-15 accepts anything. */
static const gchar *const legacy_encodings[] = { "WINDOWS-1252", "ISO-8859-15" };

static gboolean
has_utf16_bom (const gchar *data, gsize length)
{
  const guchar *bytes = (const guchar *) data;

  return length >= 2 && ((bytes[0] == 0xFF && bytes[1] == 0xFE) ||
                         (bytes[0] == 0xFE && bytes[1] == 0xFF));
}

gchar *
fileio_decode (const gchar  *data,
               gsize         length,
               gchar       **encoding,
               GError      **error)
{
  gchar *text;
  gsize  i;

  if (has_utf16_bom (data, length))
    {
      const gchar *order = (guchar) data[0] == 0xFF ? FILEIO_UTF16LE
                                                    : FILEIO_UTF16BE;
      gsize        text_length = 0;

      text = g_convert (data + 2, length - 2, "UTF-8", order, NULL,
                        &text_length, error);
      /* A NUL character is valid UTF-16, but a text buffer would stop at
       * it and the rest would be lost at the next save. */
      if (text != NULL && memchr (text, '\0', text_length) != NULL)
        {
          g_free (text);
          g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                               "The file holds binary data, not text");
          return NULL;
        }
      if (text != NULL && encoding != NULL)
        *encoding = g_strdup (order);
      return text;
    }

  /* A text buffer cannot hold a NUL, and no text file has one. */
  if (memchr (data, '\0', length) != NULL)
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                           "The file holds binary data, not text");
      return NULL;
    }

  if (g_utf8_validate (data, length, NULL))
    {
      gboolean bom = length >= 3 && memcmp (data, utf8_bom, 3) == 0;

      if (encoding != NULL)
        *encoding = g_strdup (bom ? FILEIO_UTF8_BOM : FILEIO_UTF8);
      return bom ? g_strndup (data + 3, length - 3) : g_strndup (data, length);
    }

  for (i = 0; i < G_N_ELEMENTS (legacy_encodings); i++)
    {
      text = g_convert (data, length, "UTF-8", legacy_encodings[i],
                        NULL, NULL, NULL);
      if (text != NULL)
        {
          if (encoding != NULL)
            *encoding = g_strdup (legacy_encodings[i]);
          return text;
        }
    }

  g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                       "Unknown text encoding");
  return NULL;
}

/* ---- a large file, a part at a time -------------------------------------- */

static gboolean
is_utf16 (const gchar *encoding)
{
  return g_strcmp0 (encoding, FILEIO_UTF16LE) == 0 ||
         g_strcmp0 (encoding, FILEIO_UTF16BE) == 0;
}

static gboolean
is_utf8 (const gchar *encoding)
{
  return g_strcmp0 (encoding, FILEIO_UTF8) == 0 ||
         g_strcmp0 (encoding, FILEIO_UTF8_BOM) == 0;
}

gsize
fileio_unit_size (const gchar *encoding)
{
  return is_utf16 (encoding) ? 2 : 1;
}

/* The UTF-16 unit at `p`, in the order of `encoding`. */
static guint
utf16_unit (const gchar *data, gsize p, const gchar *encoding)
{
  const guchar *b = (const guchar *) data + p;

  return g_strcmp0 (encoding, FILEIO_UTF16LE) == 0 ? (guint) (b[0] | b[1] << 8)
                                                   : (guint) (b[0] << 8 | b[1]);
}

static gboolean
is_newline_at (const gchar *data, gsize p, const gchar *encoding)
{
  if (is_utf16 (encoding))
    return utf16_unit (data, p, encoding) == '\n';
  return data[p] == '\n';
}

/* The first place at or after `p` where a character starts. */
static gsize
start_of_character (const gchar *data, gsize length, const gchar *encoding,
                    gsize p)
{
  if (is_utf16 (encoding))
    {
      guint unit;

      if (p + 2 > length)
        return length;
      unit = utf16_unit (data, p, encoding);
      return unit >= 0xDC00 && unit <= 0xDFFF ? p + 2 : p;   /* low half */
    }
  if (is_utf8 (encoding))
    {
      gsize n = 0;

      while (p < length && n < 3 && ((guchar) data[p] & 0xC0) == 0x80)
        p++, n++;
    }
  return MIN (p, length);
}

/* The last place, not before `from`, where a character ends. */
static gsize
end_of_character (const gchar *data, gsize from, gsize length,
                  const gchar *encoding)
{
  if (is_utf16 (encoding))
    {
      gsize end = from + (length - from) / 2 * 2;
      guint unit;

      if (end < from + 2)
        return end;
      unit = utf16_unit (data, end - 2, encoding);
      return unit >= 0xD800 && unit <= 0xDBFF ? end - 2 : end;  /* high half */
    }
  if (is_utf8 (encoding))
    {
      gsize  i = length, n = 0;
      guchar lead;

      while (i > from && n < 3 && ((guchar) data[i - 1] & 0xC0) == 0x80)
        i--, n++;
      if (i == from)
        return length;
      lead = (guchar) data[i - 1];
      if (lead >= 0xC0)
        {
          gsize needed = lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : 2;

          if (n + 1 < needed)
            return i - 1;       /* the character is cut: left out */
        }
    }
  return length;
}

const gchar *
fileio_window_encoding (const gchar *data, gsize length)
{
  const guchar *bytes = (const guchar *) data;
  gsize         end;
  gsize         i;

  if (length >= 2 && bytes[0] == 0xFF && bytes[1] == 0xFE)
    return FILEIO_UTF16LE;
  if (length >= 2 && bytes[0] == 0xFE && bytes[1] == 0xFF)
    return FILEIO_UTF16BE;
  if (memchr (data, '\0', length) != NULL)
    return NULL;
  if (length >= 3 && memcmp (data, utf8_bom, 3) == 0)
    return FILEIO_UTF8_BOM;
  end = end_of_character (data, 0, length, FILEIO_UTF8);
  if (g_utf8_validate (data, (gssize) end, NULL))
    return FILEIO_UTF8;
  for (i = 0; i < G_N_ELEMENTS (legacy_encodings); i++)
    {
      gchar *text = g_convert (data, (gssize) length, "UTF-8",
                               legacy_encodings[i], NULL, NULL, NULL);

      if (text != NULL)
        {
          g_free (text);
          return legacy_encodings[i];
        }
    }
  return NULL;
}

void
fileio_window_cut (const gchar *data,
                   gsize        length,
                   const gchar *encoding,
                   gboolean     head,
                   gboolean     tail,
                   gsize       *skip,
                   gsize       *keep)
{
  gsize unit = fileio_unit_size (encoding);
  gsize whole = length - length % unit;       /* whole units only */
  gsize from = 0, to = whole;
  gsize i;

  if (head)
    {
      from = whole;
      for (i = 0; i + unit <= whole; i += unit)
        if (is_newline_at (data, i, encoding))
          {
            from = i + unit;
            break;
          }
    }
  else if (is_utf16 (encoding) && whole >= 2)
    from = 2;                                   /* the byte order mark */
  else if (g_strcmp0 (encoding, FILEIO_UTF8_BOM) == 0 && length >= 3 &&
           memcmp (data, utf8_bom, 3) == 0)
    from = 3;

  if (tail)
    {
      to = from;
      for (i = whole; i >= from + unit; i -= unit)
        if (is_newline_at (data, i - unit, encoding))
          {
            to = i;
            break;
          }
    }

  if (to <= from && (head || tail))
    {
      /* No whole line: one long line, cut between characters. */
      if (head)
        from = start_of_character (data, whole, encoding, MIN (unit, whole));
      to = tail ? end_of_character (data, from, whole, encoding) : whole;
      to = MAX (to, from);
    }
  *skip = from;
  *keep = to;
}

gchar *
fileio_decode_as (const gchar  *data,
                  gsize         length,
                  const gchar  *encoding,
                  GError      **error)
{
  gchar *text;
  gsize  text_length = 0;

  if (encoding == NULL ||
      (!is_utf16 (encoding) && memchr (data, '\0', length) != NULL))
    goto binary;
  if (is_utf8 (encoding))
    {
      if (!g_utf8_validate (data, (gssize) length, NULL))
        goto binary;
      return g_strndup (data, length);
    }
  text = g_convert (data, (gssize) length, "UTF-8", encoding, NULL,
                    &text_length, NULL);
  if (text == NULL)
    goto binary;
  if (memchr (text, '\0', text_length) != NULL)
    {
      g_free (text);
      goto binary;
    }
  return text;

binary:
  g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                       "The file holds binary data, not text");
  return NULL;
}

gchar *
fileio_encode (const gchar  *text,
               const gchar  *encoding,
               gsize        *length,
               GError      **error)
{
  gsize text_len = strlen (text);

  if (encoding == NULL || g_strcmp0 (encoding, FILEIO_UTF8) == 0)
    {
      *length = text_len;
      return g_strdup (text);
    }

  if (g_strcmp0 (encoding, FILEIO_UTF8_BOM) == 0)
    {
      gchar *data = g_malloc (text_len + 4);

      memcpy (data, utf8_bom, 3);
      memcpy (data + 3, text, text_len + 1);
      *length = text_len + 3;
      return data;
    }

  if (is_utf16 (encoding))
    {
      gsize  n = 0;
      gchar *units = g_convert (text, text_len, encoding, "UTF-8", NULL, &n,
                                error);
      gchar *data;

      if (units == NULL)
        return NULL;
      data = g_malloc (n + 2);
      memcpy (data, g_str_equal (encoding, FILEIO_UTF16LE) ? "\xFF\xFE"
                                                           : "\xFE\xFF", 2);
      memcpy (data + 2, units, n);
      g_free (units);
      *length = n + 2;
      return data;
    }

  return g_convert (text, text_len, encoding, "UTF-8", NULL, length, error);
}

gboolean
fileio_load (GFile   *file,
             gchar  **text,
             gchar  **encoding,
             gchar  **etag,
             GError **error)
{
  gchar *data = NULL;
  gsize  length = 0;

  if (!g_file_load_contents (file, NULL, &data, &length, etag, error))
    return FALSE;

  *text = fileio_decode (data, length, encoding, error);
  g_free (data);
  if (*text == NULL && etag != NULL)
    g_clear_pointer (etag, g_free);
  return *text != NULL;
}

gboolean
fileio_save (GFile        *file,
             const gchar  *text,
             const gchar  *encoding,
             const gchar  *expected_etag,
             gchar       **new_etag,
             GError      **error)
{
  gsize    length = 0;
  gchar   *data = fileio_encode (text, encoding, &length, error);
  gboolean ok;

  if (data == NULL)
    return FALSE;

  /* Written to a temporary file and renamed: a failure half way leaves the
   * old file untouched. Permissions and symbolic links are kept. */
  ok = g_file_replace_contents (file, data, length, expected_etag, FALSE,
                                G_FILE_CREATE_NONE, new_etag, NULL, error);
  g_free (data);
  return ok;
}

gboolean
fileio_save_bytes (GFile         *file,
                   gconstpointer  data,
                   gsize          length,
                   const gchar   *expected_etag,
                   gchar        **new_etag,
                   GError       **error)
{
  /* As fileio_save(): a temporary file, renamed. */
  return g_file_replace_contents (file, data, length, expected_etag, FALSE,
                                  G_FILE_CREATE_NONE, new_etag, NULL, error);
}

gchar *
fileio_query_etag (GFile *file)
{
  GFileInfo *info = g_file_query_info (file, G_FILE_ATTRIBUTE_ETAG_VALUE,
                                       G_FILE_QUERY_INFO_NONE, NULL, NULL);
  gchar     *etag;

  if (info == NULL)
    return NULL;
  etag = g_strdup (g_file_info_get_etag (info));
  g_object_unref (info);
  return etag;
}

/* ---- line endings ------------------------------------------------------- */

const gchar *
fileio_detect_line_ending (const gchar *text)
{
  gboolean     lf = FALSE, crlf = FALSE, cr = FALSE;
  const gchar *p;

  for (p = text; *p != '\0'; p++)
    {
      if (*p == '\n')
        lf = TRUE;
      else if (*p == '\r')
        {
          if (p[1] == '\n')
            {
              crlf = TRUE;
              p++;
            }
          else
            cr = TRUE;
        }
    }

  if (lf + crlf + cr > 1)
    return FILEIO_EOL_MIXED;
  return crlf ? FILEIO_EOL_CRLF : cr ? FILEIO_EOL_CR : FILEIO_EOL_LF;
}

gchar *
fileio_convert_line_endings (const gchar *text, const gchar *line_ending)
{
  const gchar *eol = g_strcmp0 (line_ending, FILEIO_EOL_CRLF) == 0 ? "\r\n"
                                                                   : "\n";
  GString     *out = g_string_sized_new (strlen (text) + 16);
  const gchar *p;

  for (p = text; *p != '\0'; p++)
    {
      if (*p == '\r')
        {
          if (p[1] == '\n')
            p++;
          g_string_append (out, eol);
        }
      else if (*p == '\n')
        g_string_append (out, eol);
      else
        g_string_append_c (out, *p);
    }
  return g_string_free (out, FALSE);
}

/* ---- hexadecimal view --------------------------------------------------- */

#define HEX_BYTES_PER_LINE 16
/* Columns of a line of the dump: the offset and two spaces, then the bytes
 * three columns each with one more space in the middle, then two spaces
 * and the bar; the characters start after it. */
#define HEX_FIRST_DIGIT    10
#define HEX_FIRST_CHAR     61

gchar *
fileio_hexdump (const guchar *data, gsize length)
{
  return fileio_hexdump_at (data, length, 0);
}

gchar *
fileio_hexdump_at (const guchar *data, gsize length, guint64 base)
{
  static const gchar digits[] = "0123456789abcdef";
  /* offset + two spaces, three chars a byte, the gap in the middle, two
   * spaces, the text between bars, the line break. */
  GString *out = g_string_sized_new ((length / HEX_BYTES_PER_LINE + 1) * 80);
  gsize    offset, i;

  for (offset = 0; offset < length; offset += HEX_BYTES_PER_LINE)
    {
      gsize count = MIN (HEX_BYTES_PER_LINE, length - offset);

      g_string_append_printf (out, "%08" G_GINT64_MODIFIER "x ",
                              base + offset);
      for (i = 0; i < HEX_BYTES_PER_LINE; i++)
        {
          if (i == HEX_BYTES_PER_LINE / 2)
            g_string_append_c (out, ' ');
          g_string_append_c (out, ' ');
          if (i < count)
            {
              g_string_append_c (out, digits[data[offset + i] >> 4]);
              g_string_append_c (out, digits[data[offset + i] & 0x0f]);
            }
          else
            g_string_append (out, "  ");
        }
      g_string_append (out, "  |");
      for (i = 0; i < count; i++)
        {
          guchar byte = data[offset + i];

          g_string_append_c (out, byte >= 0x20 && byte < 0x7f ? byte : '.');
        }
      g_string_append (out, "|\n");
    }
  return g_string_free (out, FALSE);
}

void
fileio_hexdump_locate (gsize index, gint *line, gint *hex_column,
                       gint *text_column)
{
  gint i = index % HEX_BYTES_PER_LINE;

  *line = index / HEX_BYTES_PER_LINE;
  *hex_column = HEX_FIRST_DIGIT + 3 * i + (i >= HEX_BYTES_PER_LINE / 2);
  *text_column = HEX_FIRST_CHAR + i;
}

gsize
fileio_hexdump_byte_at (gint line, gint column)
{
  gint i;

  if (column >= HEX_FIRST_CHAR)
    i = column - HEX_FIRST_CHAR;
  else if (column >= HEX_FIRST_DIGIT)
    {
      gint x = column - HEX_FIRST_DIGIT;

      /* Past the gap in the middle, everything is one column further. */
      i = x >= 3 * (HEX_BYTES_PER_LINE / 2) + 1 ? (x - 1) / 3 : x / 3;
    }
  else
    i = 0;

  i = CLAMP (i, 0, HEX_BYTES_PER_LINE - 1);
  return (gsize) MAX (line, 0) * HEX_BYTES_PER_LINE + i;
}

gsize
fileio_longest_line (const gchar *text)
{
  gsize longest = 0, length = 0;
  const gchar *p;

  for (p = text; *p != '\0'; p++)
    {
      if (*p == '\n' || *p == '\r')
        length = 0;
      else if (((guchar) *p & 0xc0) != 0x80)    /* a character's first byte */
        {
          length++;           /* not inside MAX(), which reads it twice */
          longest = MAX (longest, length);
        }
    }
  return longest;
}
