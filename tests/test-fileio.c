/* test-fileio.c - encodings and files: known bytes in, expected text out,
 * and the inputs that must be refused. */
#include <glib/gstdio.h>
#include <string.h>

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

  assert_decodes (bytes, 4, "a\xC2\x81" "b\xC3\xA8", "ISO-8859-15");
}

static void
test_utf16 (void)
{
  const gchar little[] = "\xFF\xFE" "h\0i\0\xE8\0";
  const gchar big[] = "\xFE\xFF" "\0h\0i\0\xE8";
  GError     *error = NULL;
  gsize       length = 0;
  gchar      *data, *back, *encoding = NULL;

  assert_decodes (little, 8, "hiè", FILEIO_UTF16);
  assert_decodes (big, 8, "hiè", FILEIO_UTF16);

  /* The byte order written back is the machine's: check the round trip. */
  data = fileio_encode ("hiè", FILEIO_UTF16, &length, &error);
  g_assert_no_error (error);
  g_assert_cmpuint (length, ==, 8);
  back = fileio_decode (data, length, &encoding, &error);
  g_assert_no_error (error);
  g_assert_cmpstr (back, ==, "hiè");
  g_assert_cmpstr (encoding, ==, FILEIO_UTF16);
  g_free (data);
  g_free (back);
  g_free (encoding);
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
  g_assert_false (fileio_load (file, &text, &encoding, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND);
  g_clear_error (&error);

  g_assert_true (fileio_save (file, "città\r\nriga due\n", "WINDOWS-1252",
                              &error));
  g_assert_no_error (error);

  /* On disk: the bytes of the encoding, line endings untouched. */
  g_assert_true (g_file_get_contents (path, &raw, &raw_length, NULL));
  g_assert_cmpmem (raw, raw_length, "citt\xE0\r\nriga due\n", 16);
  g_free (raw);

  g_assert_true (fileio_load (file, &text, &encoding, &error));
  g_assert_no_error (error);
  g_assert_cmpstr (text, ==, "città\r\nriga due\n");
  g_assert_cmpstr (encoding, ==, "WINDOWS-1252");
  g_free (text);
  g_free (encoding);

  /* Saving over a file replaces it whole. */
  g_assert_true (fileio_save (file, "x", FILEIO_UTF8, &error));
  g_assert_true (g_file_get_contents (path, &raw, &raw_length, NULL));
  g_assert_cmpmem (raw, raw_length, "x", 1);
  g_free (raw);

  /* A text that does not fit the encoding leaves the file as it was. */
  g_assert_false (fileio_save (file, "☃", "WINDOWS-1252", &error));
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
  g_test_add_func ("/fileio/unrepresentable-is-refused",
                   test_unrepresentable_is_refused);
  g_test_add_func ("/fileio/save-and-load", test_save_and_load);

  return g_test_run ();
}
