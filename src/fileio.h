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

/* Reads a file. `*etag` (may be NULL) receives the mark of the version that
 * was read, to be given back to fileio_save(). */
gboolean fileio_load (GFile   *file,
                      gchar  **text,
                      gchar  **encoding,
                      gchar  **etag,
                      GError **error);

/* Writes a file. With `expected_etag`, the file is written only if it is
 * still the version that was read: if another program changed it in the
 * meantime the call fails with G_IO_ERROR_WRONG_ETAG and the file is left
 * alone. NULL writes regardless. `*new_etag` (may be NULL) receives the mark
 * of the version just written. */
gboolean fileio_save (GFile        *file,
                      const gchar  *text,
                      const gchar  *encoding,
                      const gchar  *expected_etag,
                      gchar       **new_etag,
                      GError      **error);

/* The mark of the version now on disk, or NULL if the file cannot be
 * reached. Free with g_free(). */
gchar *fileio_query_etag (GFile *file);

/* ---- line endings ------------------------------------------------------- */

#define FILEIO_EOL_LF    "LF"
#define FILEIO_EOL_CRLF  "CRLF"
#define FILEIO_EOL_CR    "CR"
#define FILEIO_EOL_MIXED "Mixed"

/* How the lines of a text end: one of the names above. A text with no line
 * break at all counts as LF. */
const gchar *fileio_detect_line_ending (const gchar *text);

/* The text with every line ending turned into `line_ending` (FILEIO_EOL_LF
 * or FILEIO_EOL_CRLF). Free with g_free(). */
gchar *fileio_convert_line_endings (const gchar *text,
                                    const gchar *line_ending);

/* ---- hexadecimal view --------------------------------------------------- */

/* The classic dump, sixteen bytes a line:
 *
 *   00000000  43 69 61 6f 2c 20 6d 6f  6e 64 6f 21 0a           |Ciao, mondo!.|
 *
 * Free with g_free(). */
gchar *fileio_hexdump (const guchar *data, gsize length);

/* The same for bytes that sit at `base` in their file: the offsets on the
 * left count from there. */
gchar *fileio_hexdump_at (const guchar *data, gsize length, guint64 base);

/* Where byte `index` of such a dump is: its line, the column of its first
 * hexadecimal digit and the column of its character on the right. */
void fileio_hexdump_locate (gsize index, gint *line, gint *hex_column,
                            gint *text_column);

/* The byte shown at (line, column) of such a dump, in its hexadecimal
 * digits or in its character: what a selection there stands for. The
 * offset at the start of a line counts as the first byte of the line, what
 * is past the last byte as the last. The caller clamps the result to the
 * length of the data. */
gsize fileio_hexdump_byte_at (gint line, gint column);

#endif
