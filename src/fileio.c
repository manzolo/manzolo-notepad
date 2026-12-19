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
      /* The converter reads the byte order mark and drops it. */
      text = g_convert (data, length, "UTF-8", "UTF-16", NULL, NULL, error);
      if (text != NULL && encoding != NULL)
        *encoding = g_strdup (FILEIO_UTF16);
      return text;
    }

  /* A text buffer cannot hold a NUL, and no text file has one. */
  if (memchr (data, '\0', length) != NULL)
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                           "Il file contiene dati binari, non testo");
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
                       "Codifica del testo non riconosciuta");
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

  /* For UTF-16 the converter writes the byte order mark itself. */
  return g_convert (text, text_len, encoding, "UTF-8", NULL, length, error);
}

gboolean
fileio_load (GFile   *file,
             gchar  **text,
             gchar  **encoding,
             GError **error)
{
  gchar *data = NULL;
  gsize  length = 0;

  if (!g_file_load_contents (file, NULL, &data, &length, NULL, error))
    return FALSE;

  *text = fileio_decode (data, length, encoding, error);
  g_free (data);
  return *text != NULL;
}

gboolean
fileio_save (GFile        *file,
             const gchar  *text,
             const gchar  *encoding,
             GError      **error)
{
  gsize    length = 0;
  gchar   *data = fileio_encode (text, encoding, &length, error);
  gboolean ok;

  if (data == NULL)
    return FALSE;

  /* Written to a temporary file and renamed: a failure half way leaves the
   * old file untouched. Permissions and symbolic links are kept. */
  ok = g_file_replace_contents (file, data, length, NULL, FALSE,
                                G_FILE_CREATE_NONE, NULL, NULL, error);
  g_free (data);
  return ok;
}
