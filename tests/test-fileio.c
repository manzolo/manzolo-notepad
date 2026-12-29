/* test-fileio.c - encodings and files: known bytes in, expected text out,
 * and the inputs that must be refused. */
#include <glib/gstdio.h>
#include <string.h>
#include <utime.h>

#include "fileio.h"

static void
assert_decodes (const gchar *data, gsize length, const gchar *expected_text,
                const gchar *expected_encoding)
{
  GError *error = NULL;
  gchar  *encoding = NULL;
  gchar  *text = fileio_decode (data, length, &encoding, &error);

  g_assert_no_error (error);
  g_assert_cmpstr (text, ==, expected_text);
  g_assert_cmpstr (encoding, ==, expected_encoding);
  g_free (text);
  g_free (encoding);
}

static void
assert_encodes (const gchar *text, const gchar *encoding,
                const gchar *expected, gsize expected_length)
{
  GError *error = NULL;
  gsize   length = 0;
  gchar  *data = fileio_encode (text, encoding, &length, &error);

  g_assert_no_error (error);
  g_assert_cmpmem (data, length, expected, expected_length);
  g_free (data);
}

static void
test_utf8 (void)
{
  const gchar *text = "perché no? €5 ☃\n";

  assert_decodes (text, strlen (text), text, FILEIO_UTF8);
  assert_encodes (text, FILEIO_UTF8, text, strlen (text));
  assert_decodes ("", 0, "", FILEIO_UTF8);
}

static void
test_utf8_bom (void)
{
  const gchar bytes[] = "\xEF\xBB\xBF" "ciao";

  assert_decodes (bytes, 7, "ciao", FILEIO_UTF8_BOM);
  assert_encodes ("ciao", FILEIO_UTF8_BOM, bytes, 7);
}

static void
test_windows_1252 (void)
{
  /* "caffè" and the euro sign, which Latin-1 does not have. */
  const gchar bytes[] = "caff\xE8 \x80" "5";

  assert_decodes (bytes, 8, "caffè €5", "WINDOWS-1252");
  assert_encodes ("caffè €5", "WINDOWS-1252", bytes, 8);
}

static void
test_iso_8859_15_fallback (void)
{
  /* 0x81 is not a WINDOWS-1252 character; in ISO-8859-15 it is the
   * control character U+0081. */
  const gchar bytes[] = "a\x81" "b\xE8";

#ifdef G_OS_WIN32
  /* Windows' converter takes 0x81 as U+0081 in WINDOWS-1252 too: the same
   * text, found with the first encoding of the list. */
  assert_decodes (bytes, 4, "a\xC2\x81" "b\xC3\xA8", "WINDOWS-1252");
#else
  assert_decodes (bytes, 4, "a\xC2\x81" "b\xC3\xA8", "ISO-8859-15");
#endif
}

static void
test_utf16 (void)
{
  const gchar little[] = "\xFF\xFE" "h\0i\0\xE8\0";
  const gchar big[] = "\xFE\xFF" "\0h\0i\0\xE8";
  GError     *error = NULL;
  gsize       length = 0;
  gchar      *data, *back, *encoding = NULL;

  assert_decodes (little, 8, "hiè", FILEIO_UTF16LE);
  assert_decodes (big, 8, "hiè", FILEIO_UTF16BE);

  /* Written back as they were, byte for byte, whatever the machine. */
  data = fileio_encode ("hiè", FILEIO_UTF16LE, &length, &error);
  g_assert_no_error (error);
  g_assert_cmpmem (data, length, little, 8);
  back = fileio_decode (data, length, &encoding, &error);
  g_assert_no_error (error);
  g_assert_cmpstr (back, ==, "hiè");
  g_free (data);
  g_free (back);
  g_free (encoding);
  data = fileio_encode ("hiè", FILEIO_UTF16BE, &length, &error);
  g_assert_no_error (error);
  g_assert_cmpmem (data, length, big, 8);
  g_free (data);
}

static void
test_binary_is_refused (void)
{
  const gchar bytes[] = "\x7F" "ELF\x02\x01\x01\0\0\0";
  GError     *error = NULL;
  gchar      *encoding = NULL;
  gchar      *text = fileio_decode (bytes, sizeof bytes - 1, &encoding,
                                    &error);

  g_assert_null (text);
  g_assert_null (encoding);
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA);
  g_error_free (error);
}

/* A NUL character is valid UTF-16 and still not text: the editor would
 * show what comes before it and lose the rest at the next save. */
static void
test_utf16_with_nul_is_refused (void)
{
  const gchar bytes[] = "\xFF\xFE" "a\0" "\0\0" "b\0";
  GError     *error = NULL;
  gchar      *encoding = NULL;
  gchar      *text = fileio_decode (bytes, sizeof bytes - 1, &encoding,
                                    &error);

  g_assert_null (text);
  g_assert_null (encoding);
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA);
  g_error_free (error);
}

static void
test_unrepresentable_is_refused (void)
{
  GError *error = NULL;
  gsize   length = 0;
  gchar  *data = fileio_encode ("neve ☃", "WINDOWS-1252", &length, &error);

  g_assert_null (data);
  g_assert_error (error, G_CONVERT_ERROR, G_CONVERT_ERROR_ILLEGAL_SEQUENCE);
  g_error_free (error);
}

static void
test_save_and_load (void)
{
  GError *error = NULL;
  gchar  *dir = g_dir_make_tmp ("manzolo-notepad-XXXXXX", &error);
  gchar  *path, *text = NULL, *encoding = NULL, *raw = NULL;
  gsize   raw_length = 0;
  GFile  *file;

  g_assert_no_error (error);
  path = g_build_filename (dir, "prova.txt", NULL);
  file = g_file_new_for_path (path);

  /* A file that is not there. */
  g_assert_false (fileio_load (file, &text, &encoding, NULL, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND);
  g_clear_error (&error);

  g_assert_true (fileio_save (file, "città\r\nriga due\n", "WINDOWS-1252",
                              NULL, NULL, &error));
  g_assert_no_error (error);

  /* On disk: the bytes of the encoding, line endings untouched. */
  g_assert_true (g_file_get_contents (path, &raw, &raw_length, NULL));
  g_assert_cmpmem (raw, raw_length, "citt\xE0\r\nriga due\n", 16);
  g_free (raw);

  g_assert_true (fileio_load (file, &text, &encoding, NULL, &error));
  g_assert_no_error (error);
  g_assert_cmpstr (text, ==, "città\r\nriga due\n");
  g_assert_cmpstr (encoding, ==, "WINDOWS-1252");
  g_free (text);
  g_free (encoding);

  /* Saving over a file replaces it whole. */
  g_assert_true (fileio_save (file, "x", FILEIO_UTF8, NULL, NULL, &error));
  g_assert_true (g_file_get_contents (path, &raw, &raw_length, NULL));
  g_assert_cmpmem (raw, raw_length, "x", 1);
  g_free (raw);

  /* A text that does not fit the encoding leaves the file as it was. */
  g_assert_false (fileio_save (file, "☃", "WINDOWS-1252", NULL, NULL, &error));
  g_assert_error (error, G_CONVERT_ERROR, G_CONVERT_ERROR_ILLEGAL_SEQUENCE);
  g_clear_error (&error);
  g_assert_true (g_file_get_contents (path, &raw, &raw_length, NULL));
  g_assert_cmpmem (raw, raw_length, "x", 1);
  g_free (raw);

  g_object_unref (file);
  g_remove (path);
  g_rmdir (dir);
  g_free (path);
  g_free (dir);
}

/* Bytes that are not text are written as they are, zeros included, and
 * with the same check on the version on disk. */
static void
test_save_bytes (void)
{
  static const gchar bytes[] = { 0x7f, 'E', 'L', 'F', 0, 1, 2, (gchar) 0xff };
  GError *error = NULL;
  gchar  *dir = g_dir_make_tmp ("manzolo-notepad-XXXXXX", &error);
  gchar  *path, *raw = NULL, *etag = NULL;
  gsize   length = 0;
  struct utimbuf later;
  GFile  *file;

  g_assert_no_error (error);
  path = g_build_filename (dir, "prova.bin", NULL);
  file = g_file_new_for_path (path);

  g_assert_true (fileio_save_bytes (file, bytes, sizeof bytes, NULL, &etag,
                                    &error));
  g_assert_no_error (error);
  g_assert_nonnull (etag);
  g_assert_true (g_file_get_contents (path, &raw, &length, NULL));
  g_assert_cmpmem (raw, length, bytes, sizeof bytes);
  g_free (raw);

  /* Another program writes it, later: ours is refused and theirs stays. */
  g_assert_true (g_file_set_contents (path, "altro", -1, NULL));
  later.actime = later.modtime = time (NULL) + 10;
  g_assert_cmpint (g_utime (path, &later), ==, 0);
  g_assert_false (fileio_save_bytes (file, bytes, sizeof bytes, etag, NULL,
                                     &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_WRONG_ETAG);
  g_clear_error (&error);
  g_assert_true (g_file_get_contents (path, &raw, &length, NULL));
  g_assert_cmpmem (raw, length, "altro", 5);
  g_free (raw);

  g_remove (path);
  g_rmdir (dir);
  g_object_unref (file);
  g_free (etag);
  g_free (path);
  g_free (dir);
}

/* The check that keeps a save from writing over somebody else's changes. */
static void
test_save_checks_the_disk (void)
{
  GError *error = NULL;
  gchar  *dir = g_dir_make_tmp ("manzolo-notepad-XXXXXX", &error);
  gchar  *path, *text = NULL, *encoding = NULL, *raw = NULL;
  gchar  *etag = NULL, *etag2 = NULL, *now;
  struct utimbuf later;
  GFile  *file;

  g_assert_no_error (error);
  path = g_build_filename (dir, "prova.txt", NULL);
  file = g_file_new_for_path (path);

  /* No file, no version. */
  g_assert_null (fileio_query_etag (file));

  g_assert_true (g_file_set_contents (path, "uno\n", -1, NULL));
  g_assert_true (fileio_load (file, &text, &encoding, &etag, &error));
  g_assert_nonnull (etag);
  g_free (text);
  g_free (encoding);

  /* Untouched since: the version on disk is the one that was read, and the
   * save goes through and hands back the new version. */
  now = fileio_query_etag (file);
  g_assert_cmpstr (now, ==, etag);
  g_free (now);
  g_assert_true (fileio_save (file, "due\n", FILEIO_UTF8, etag, &etag2,
                              &error));
  g_assert_no_error (error);
  g_assert_nonnull (etag2);
  now = fileio_query_etag (file);
  g_assert_cmpstr (now, ==, etag2);
  g_free (now);

  /* Another program writes the file, later: the version is the time of
   * the last change, and two writes in the same instant would look alike
   * where the clock of the file system is coarse. */
  g_assert_true (g_file_set_contents (path, "scritto da un altro\n", -1,
                                      NULL));
  later.actime = later.modtime = time (NULL) + 10;
  g_assert_cmpint (g_utime (path, &later), ==, 0);
  now = fileio_query_etag (file);
  g_assert_cmpstr (now, !=, etag2);
  g_free (now);

  /* The save is refused, and the other program's text is still there. */
  g_assert_false (fileio_save (file, "tre\n", FILEIO_UTF8, etag2, NULL,
                               &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_WRONG_ETAG);
  g_clear_error (&error);
  g_assert_true (g_file_get_contents (path, &raw, NULL, NULL));
  g_assert_cmpstr (raw, ==, "scritto da un altro\n");
  g_free (raw);

  /* Without a version to check, the save is what the user decided. */
  g_assert_true (fileio_save (file, "tre\n", FILEIO_UTF8, NULL, NULL,
                              &error));
  g_assert_true (g_file_get_contents (path, &raw, NULL, NULL));
  g_assert_cmpstr (raw, ==, "tre\n");
  g_free (raw);

  g_remove (path);
  g_rmdir (dir);
  g_free (etag);
  g_free (etag2);
  g_free (path);
  g_free (dir);
  g_object_unref (file);
}

static void
test_longest_line (void)
{
  g_assert_cmpuint (fileio_longest_line (""), ==, 0);
  g_assert_cmpuint (fileio_longest_line ("\n\n"), ==, 0);
  g_assert_cmpuint (fileio_longest_line ("abc"), ==, 3);
  g_assert_cmpuint (fileio_longest_line ("ab\nabcde\nx"), ==, 5);
  g_assert_cmpuint (fileio_longest_line ("abcd\r\nab\r\n"), ==, 4);
  g_assert_cmpuint (fileio_longest_line ("abc\rabcdef\r"), ==, 6);
  /* Characters, not bytes: "città" is five, in six bytes. */
  g_assert_cmpuint (fileio_longest_line ("città\nab"), ==, 5);
  g_assert_cmpuint (fileio_longest_line ("€€€"), ==, 3);
}

static void
test_detect_line_ending (void)
{
  g_assert_cmpstr (fileio_detect_line_ending (""), ==, FILEIO_EOL_LF);
  g_assert_cmpstr (fileio_detect_line_ending ("una riga sola"), ==,
                   FILEIO_EOL_LF);
  g_assert_cmpstr (fileio_detect_line_ending ("a\nb\n"), ==, FILEIO_EOL_LF);
  g_assert_cmpstr (fileio_detect_line_ending ("a\r\nb\r\n"), ==,
                   FILEIO_EOL_CRLF);
  g_assert_cmpstr (fileio_detect_line_ending ("a\rb\r"), ==, FILEIO_EOL_CR);
  g_assert_cmpstr (fileio_detect_line_ending ("a\r\nb\n"), ==,
                   FILEIO_EOL_MIXED);
  g_assert_cmpstr (fileio_detect_line_ending ("a\rb\r\n"), ==,
                   FILEIO_EOL_MIXED);
  /* A carriage return at the very end is one on its own. */
  g_assert_cmpstr (fileio_detect_line_ending ("a\r\nb\r"), ==,
                   FILEIO_EOL_MIXED);
}

static void
test_convert_line_endings (void)
{
  const gchar *mixed = "uno\r\ndue\ntre\rquattro";
  gchar       *out;

  out = fileio_convert_line_endings (mixed, FILEIO_EOL_LF);
  g_assert_cmpstr (out, ==, "uno\ndue\ntre\nquattro");
  g_free (out);

  out = fileio_convert_line_endings (mixed, FILEIO_EOL_CRLF);
  g_assert_cmpstr (out, ==, "uno\r\ndue\r\ntre\r\nquattro");
  g_free (out);

  /* Already so: unchanged, and empty lines are not swallowed. */
  out = fileio_convert_line_endings ("a\r\n\r\nb\r\n", FILEIO_EOL_CRLF);
  g_assert_cmpstr (out, ==, "a\r\n\r\nb\r\n");
  g_free (out);

  out = fileio_convert_line_endings ("", FILEIO_EOL_CRLF);
  g_assert_cmpstr (out, ==, "");
  g_free (out);
}

/* The positions of a byte in the dump, and back: checked on the line of
 * test_hexdump(), "00000000  43 69 61 6f 2c 20 6d 6f  6e 64 6f 21 ...". */
static void
test_hexdump_positions (void)
{
  gint line, hex, text;

  fileio_hexdump_locate (0, &line, &hex, &text);
  g_assert_cmpint (line, ==, 0);
  g_assert_cmpint (hex, ==, 10);
  g_assert_cmpint (text, ==, 61);

  /* The last byte before the gap, the first after it. */
  fileio_hexdump_locate (7, &line, &hex, &text);
  g_assert_cmpint (hex, ==, 31);
  g_assert_cmpint (text, ==, 68);
  fileio_hexdump_locate (8, &line, &hex, &text);
  g_assert_cmpint (hex, ==, 35);
  g_assert_cmpint (text, ==, 69);

  fileio_hexdump_locate (16 * 3 + 15, &line, &hex, &text);
  g_assert_cmpint (line, ==, 3);
  g_assert_cmpint (hex, ==, 56);
  g_assert_cmpint (text, ==, 76);

  /* Back: both digits of a byte, and its character, are that byte. */
  g_assert_cmpuint (fileio_hexdump_byte_at (0, 10), ==, 0);
  g_assert_cmpuint (fileio_hexdump_byte_at (0, 11), ==, 0);
  g_assert_cmpuint (fileio_hexdump_byte_at (0, 31), ==, 7);
  g_assert_cmpuint (fileio_hexdump_byte_at (0, 32), ==, 7);
  g_assert_cmpuint (fileio_hexdump_byte_at (0, 35), ==, 8);
  g_assert_cmpuint (fileio_hexdump_byte_at (0, 36), ==, 8);
  g_assert_cmpuint (fileio_hexdump_byte_at (2, 56), ==, 47);
  g_assert_cmpuint (fileio_hexdump_byte_at (2, 61), ==, 32);
  g_assert_cmpuint (fileio_hexdump_byte_at (2, 76), ==, 47);

  /* The offset is the first byte of its line, past the end the last. */
  g_assert_cmpuint (fileio_hexdump_byte_at (1, 3), ==, 16);
  g_assert_cmpuint (fileio_hexdump_byte_at (1, 78), ==, 31);

  /* Every byte of a line found where locate says it is. */
  {
    gsize i;

    for (i = 0; i < 64; i++)
      {
        fileio_hexdump_locate (i, &line, &hex, &text);
        g_assert_cmpuint (fileio_hexdump_byte_at (line, hex), ==, i);
        g_assert_cmpuint (fileio_hexdump_byte_at (line, hex + 1), ==, i);
        g_assert_cmpuint (fileio_hexdump_byte_at (line, text), ==, i);
      }
  }
}

static void
test_hexdump (void)
{
  static const guchar bytes[] = "Ciao, mondo!\n\x00\xff~\x7f"
                                "0123456789abcdefg";
  gchar *out;

  out = fileio_hexdump (bytes, 0);
  g_assert_cmpstr (out, ==, "");
  g_free (out);

  /* A short line is padded, so that the text column stays in its place. */
  out = fileio_hexdump (bytes, 13);
  g_assert_cmpstr (out, ==,
      "00000000  43 69 61 6f 2c 20 6d 6f  6e 64 6f 21 0a           "
      "|Ciao, mondo!.|\n");
  g_free (out);

  /* Sixteen bytes fill a line; the seventeenth starts the next, at 0x10.
   * What cannot be printed is a dot: NUL, 0xff, DEL. */
  out = fileio_hexdump (bytes, 34);
  g_assert_cmpstr (out, ==,
      "00000000  43 69 61 6f 2c 20 6d 6f  6e 64 6f 21 0a 00 ff 7e  "
      "|Ciao, mondo!...~|\n"
      "00000010  7f 30 31 32 33 34 35 36  37 38 39 61 62 63 64 65  "
      "|.0123456789abcde|\n"
      "00000020  66 67                                             "
      "|fg|\n");
  g_free (out);
}

/* ---- a large file, a part at a time ---------------------------------------- */

static void
test_window_encoding (void)
{
  g_assert_cmpstr (fileio_window_encoding ("abc\n", 4), ==, FILEIO_UTF8);
  g_assert_cmpstr (fileio_window_encoding ("\xff\xfe" "a\0", 4), ==,
                   FILEIO_UTF16LE);
  g_assert_cmpstr (fileio_window_encoding ("\xfe\xff\0a", 4), ==,
                   FILEIO_UTF16BE);
  g_assert_cmpstr (fileio_window_encoding ("\xef\xbb\xbf" "a", 4), ==,
                   FILEIO_UTF8_BOM);
  /* A letter cut by the end of the part is still UTF-8. */
  g_assert_cmpstr (fileio_window_encoding ("caf\xc3\xa9 caf\xc3", 10), ==,
                   FILEIO_UTF8);
  g_assert_cmpstr (fileio_window_encoding ("caf\xe9 au lait", 12), ==,
                   "WINDOWS-1252");
  g_assert_null (fileio_window_encoding ("a\0b", 3));
}

typedef struct {
  const gchar *data;
  gsize        length;
  const gchar *encoding;
  gboolean     head, tail;
  gsize        skip, keep;
} Cut;

static void
test_window_cut (void)
{
  static const Cut cuts[] = {
    /* Whole lines: before the first break and after the last, left out. */
    { "X\nline 1\nline 2\npartial", 23, FILEIO_UTF8, TRUE, TRUE, 2, 16 },
    /* The unit before is a break: the part starts on a whole line. */
    { "\nabc\nde", 7, FILEIO_UTF8, TRUE, TRUE, 1, 5 },
    /* At the start of the file, only the mark is left out. */
    { "\xef\xbb\xbf" "ab\ncd", 8, FILEIO_UTF8_BOM, FALSE, TRUE, 3, 6 },
    { "ab\ncd", 5, FILEIO_UTF8, FALSE, TRUE, 0, 3 },
    /* The end of the file: kept to its last byte. */
    { "X\nab\ncd", 7, FILEIO_UTF8, TRUE, FALSE, 2, 7 },
    /* One long line: cut between letters, never inside one. */
    { "\xc3\xa9\xc3\xa9\xc3", 5, FILEIO_UTF8, TRUE, TRUE, 2, 4 },
    { "\xa9\xc3\xa9\xc3\xa9\xc3", 6, FILEIO_UTF8, TRUE, TRUE, 1, 5 },
    { "a\xe2\x82\xac\xe2\x82", 6, FILEIO_UTF8, TRUE, TRUE, 1, 4 },
    /* Its only break ends the file: the line's end, not nothing. */
    { "Zabcdef\n", 8, FILEIO_UTF8, TRUE, FALSE, 1, 8 },
    /* Single bytes: any place is between letters. */
    { "\xe9\xe9\xe9", 3, "WINDOWS-1252", TRUE, TRUE, 1, 3 },
    /* UTF-16: breaks are whole units; the byte 0x0A in U+0A41 is not one. */
    { "a\0\x41\x0a" "b\0\n\0c\0d\0\n\0e\0", 16, FILEIO_UTF16LE, TRUE, TRUE,
      8, 14 },
    { "\0a\x0a\x41\0b\0\n\0c\0d\0\n\0e", 16, FILEIO_UTF16BE, TRUE, TRUE,
      8, 14 },
    { "\xff\xfe" "a\0\n\0b\0", 8, FILEIO_UTF16LE, FALSE, TRUE, 2, 6 },
    /* A long UTF-16 line: not inside a pair of halves (U+1F600). */
    { "x\0\0\xde" "y\0\x3d\xd8", 8, FILEIO_UTF16LE, TRUE, TRUE, 4, 6 },
    /* An odd byte at the end is no unit. */
    { "a\0\n\0b", 5, FILEIO_UTF16LE, TRUE, FALSE, 2, 4 },
  };
  gsize i;

  for (i = 0; i < G_N_ELEMENTS (cuts); i++)
    {
      gsize skip = 99, keep = 99;

      fileio_window_cut (cuts[i].data, cuts[i].length, cuts[i].encoding,
                         cuts[i].head, cuts[i].tail, &skip, &keep);
      if (skip != cuts[i].skip || keep != cuts[i].keep)
        g_error ("cut %" G_GSIZE_FORMAT ": [%" G_GSIZE_FORMAT ", %"
                 G_GSIZE_FORMAT "), expected [%" G_GSIZE_FORMAT ", %"
                 G_GSIZE_FORMAT ")", i, skip, keep, cuts[i].skip,
                 cuts[i].keep);
    }
}

static void
test_decode_as (void)
{
  gchar  *text;
  GError *error = NULL;

  text = fileio_decode_as ("\0a\0\n", 4, FILEIO_UTF16BE, &error);
  g_assert_no_error (error);
  g_assert_cmpstr (text, ==, "a\n");
  g_free (text);
  text = fileio_decode_as ("\x41\x0a", 2, FILEIO_UTF16LE, &error);
  g_assert_cmpstr (text, ==, "\xe0\xa9\x81");           /* U+0A41 */
  g_free (text);
  text = fileio_decode_as ("caf\xe9", 4, "WINDOWS-1252", &error);
  g_assert_cmpstr (text, ==, "caf\xc3\xa9");
  g_free (text);
  text = fileio_decode_as ("caf\xc3\xa9", 5, FILEIO_UTF8, &error);
  g_assert_cmpstr (text, ==, "caf\xc3\xa9");
  g_free (text);

  /* Not text in it: refused, never read in another encoding. */
  g_assert_null (fileio_decode_as ("caf\xe9", 4, FILEIO_UTF8, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA);
  g_clear_error (&error);
  g_assert_null (fileio_decode_as ("a\0", 2, FILEIO_UTF8, NULL));
  g_assert_null (fileio_decode_as ("a\0\0\0", 4, FILEIO_UTF16LE, NULL));
  g_assert_null (fileio_decode_as ("abc", 3, NULL, NULL));
  g_assert_cmpuint (fileio_unit_size (FILEIO_UTF16BE), ==, 2);
  g_assert_cmpuint (fileio_unit_size (FILEIO_UTF8), ==, 1);
  g_assert_cmpuint (fileio_unit_size (NULL), ==, 1);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);

  g_test_add_func ("/fileio/utf8", test_utf8);
  g_test_add_func ("/fileio/utf8-bom", test_utf8_bom);
  g_test_add_func ("/fileio/windows-1252", test_windows_1252);
  g_test_add_func ("/fileio/iso-8859-15-fallback", test_iso_8859_15_fallback);
  g_test_add_func ("/fileio/utf16", test_utf16);
  g_test_add_func ("/fileio/binary-is-refused", test_binary_is_refused);
  g_test_add_func ("/fileio/utf16-with-nul-is-refused",
                   test_utf16_with_nul_is_refused);
  g_test_add_func ("/fileio/unrepresentable-is-refused",
                   test_unrepresentable_is_refused);
  g_test_add_func ("/fileio/save-and-load", test_save_and_load);
  g_test_add_func ("/fileio/save-checks-the-disk", test_save_checks_the_disk);
  g_test_add_func ("/fileio/detect-line-ending", test_detect_line_ending);
  g_test_add_func ("/fileio/convert-line-endings", test_convert_line_endings);
  g_test_add_func ("/fileio/hexdump", test_hexdump);
  g_test_add_func ("/fileio/hexdump-positions", test_hexdump_positions);
  g_test_add_func ("/fileio/window-encoding", test_window_encoding);
  g_test_add_func ("/fileio/window-cut", test_window_cut);
  g_test_add_func ("/fileio/decode-as", test_decode_as);
  g_test_add_func ("/fileio/longest-line", test_longest_line);
  g_test_add_func ("/fileio/save-bytes", test_save_bytes);

  return g_test_run ();
}
