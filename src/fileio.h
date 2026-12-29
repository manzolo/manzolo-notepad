/* fileio.h - reading and writing text files, with their encoding. */
#ifndef MANZOLO_NOTEPAD_FILEIO_H
#define MANZOLO_NOTEPAD_FILEIO_H

#include <gio/gio.h>

#define FILEIO_UTF8     "UTF-8"
#define FILEIO_UTF8_BOM "UTF-8 BOM"
/* The two orders of UTF-16. */
#define FILEIO_UTF16LE  "UTF-16LE"
#define FILEIO_UTF16BE  "UTF-16BE"

/* Turns the bytes of a file into UTF-8 text. The encoding is guessed: UTF-8
 * (with or without a byte order mark), UTF-16 with a byte order mark (LE or
 * BE), then WINDOWS-1252 and ISO-8859-15. `*encoding` receives the name of the one
 * that was used. Returns NULL and sets `error` (G_IO_ERROR_INVALID_DATA)
 * for binary data. Free the results with g_free(). */
gchar *fileio_decode (const gchar  *data,
                      gsize         length,
                      gchar       **encoding,
                      GError      **error);

/* ---- a large file, a part at a time -------------------------------------- */

/* The encoding of a large file, from its first bytes: FILEIO_UTF16LE or
 * FILEIO_UTF16BE (by the byte order mark), FILEIO_UTF8_BOM, FILEIO_UTF8,
 * WINDOWS-1252 or ISO-8859-15; NULL if they are not text. A character cut
 * at the end of `data` does not count. The string is static. */
const gchar *fileio_window_encoding (const gchar *data, gsize length);

/* The bytes of one character's smallest piece in `encoding`: 2 in UTF-16,
 * otherwise 1. */
gsize fileio_unit_size (const gchar *encoding);

/* Where to cut a part of a file read from the middle, so that it shows
 * whole lines: [*skip, *keep) of `data`. With `head`, the part was read
 * from one unit before the place asked for (fileio_unit_size()), and what
 * comes before the first line break is left out; without, `data` starts
 * the file, and only a byte order mark is left out. With `tail`, the file
 * goes on after `data`, and what follows the last line break is left out.
 * When there is no whole line in `data` (one very long line), it is cut
 * between characters instead, never inside one. */
void fileio_window_cut (const gchar *data,
                        gsize        length,
                        const gchar *encoding,
                        gboolean     head,
                        gboolean     tail,
                        gsize       *skip,
                        gsize       *keep);

/* `data` as UTF-8 text, read in `encoding` (as fileio_window_encoding()
 * gives it). NULL with `error` set when they are not text in it. */
gchar *fileio_decode_as (const gchar  *data,
                         gsize         length,
                         const gchar  *encoding,
                         GError      **error);

/* The opposite: UTF-8 text into the bytes of `encoding`, with the byte
 * order mark in UTF-16. Fails with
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

/* The same for bytes that are not text: written as they are. */
gboolean fileio_save_bytes (GFile         *file,
                            gconstpointer  data,
                            gsize          length,
                            const gchar   *expected_etag,
                            gchar        **new_etag,
                            GError       **error);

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

/* The length, in characters, of the longest line of `text` (UTF-8). */
gsize fileio_longest_line (const gchar *text);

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
