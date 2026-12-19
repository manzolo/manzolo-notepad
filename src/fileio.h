/* fileio.h - reading and writing text files, with their encoding. */
#ifndef MANZOLO_NOTEPAD_FILEIO_H
#define MANZOLO_NOTEPAD_FILEIO_H

#include <gio/gio.h>

#define FILEIO_UTF8     "UTF-8"
#define FILEIO_UTF8_BOM "UTF-8 BOM"
#define FILEIO_UTF16    "UTF-16"

/* Turns the bytes of a file into UTF-8 text. The encoding is guessed: UTF-8
 * (with or without a byte order mark), UTF-16 with a byte order mark, then
 * WINDOWS-1252 and ISO-8859-15. `*encoding` receives the name of the one
 * that was used. Returns NULL and sets `error` (G_IO_ERROR_INVALID_DATA)
 * for binary data. Free the results with g_free(). */
gchar *fileio_decode (const gchar  *data,
                      gsize         length,
                      gchar       **encoding,
                      GError      **error);

/* The opposite: UTF-8 text into the bytes of `encoding`. Fails with
 * G_CONVERT_ERROR_ILLEGAL_SEQUENCE when the text has characters that the
 * encoding cannot represent. */
gchar *fileio_encode (const gchar  *text,
                      const gchar  *encoding,
                      gsize        *length,
                      GError      **error);

gboolean fileio_load (GFile   *file,
                      gchar  **text,
                      gchar  **encoding,
                      GError **error);

gboolean fileio_save (GFile        *file,
                      const gchar  *text,
                      const gchar  *encoding,
                      GError      **error);

#endif
