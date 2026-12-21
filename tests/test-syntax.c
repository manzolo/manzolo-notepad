/* test-syntax.c - bounded UTF-8 work, without a display or a text view. */
#include "syntax.h"
#include "undo.h"

#include <string.h>

static void
test_limits (void)
{
  gchar *line = g_strnfill (SYNTAX_MAX_LINE + 1, 'a');
  gchar *large = g_strnfill (SYNTAX_MAX_BYTES + 1, '\n');
  GString *unicode = g_string_new (NULL);
  guint i;

  g_assert_false (syntax_too_long ("", 0, 0, 0));
  g_assert_false (syntax_too_long (line, SYNTAX_MAX_LINE, 0, 0));
  g_assert_true (syntax_too_long (line, SYNTAX_MAX_LINE + 1, 0, 0));
  g_assert_false (syntax_too_long (large, SYNTAX_MAX_BYTES, 0, 0));
  g_assert_true (syntax_too_long (large, SYNTAX_MAX_BYTES + 1, 0, 0));
  for (i = 0; i < SYNTAX_MAX_LINE; i++)
    g_string_append (unicode, "é");
  g_assert_false (syntax_too_long (unicode->str, unicode->len, 0, 0));
  g_string_append (unicode, "界");
  g_assert_true (syntax_too_long (unicode->str, unicode->len, 0, 0));
  g_string_free (unicode, TRUE);
  g_free (large);
  g_free (line);
}

static void
test_insert_and_join (void)
{
  g_assert_false (syntax_too_long ("x", 1, 2047, 2048));
  g_assert_true (syntax_too_long ("xx", 2, 2047, 2048));
  g_assert_true (syntax_too_long ("x\ny", 3, 4096, 0));
  g_assert_true (syntax_too_long ("x\ny", 3, 0, 4096));
  g_assert_false (syntax_too_long ("\n", 1, 4096, 4096));
  g_assert_false (syntax_too_long ("\r\n", 2, 4096, 4096));
  g_assert_false (syntax_too_long ("\r", 1, 4096, 4096));
  g_assert_false (syntax_too_long ("", 0, 2048, 2048));
  g_assert_true (syntax_too_long ("", 0, 2048, 2049));
}

static void
test_buffer (void)
{
  GtkTextBuffer *buffer = syntax_buffer_new ();
  GtkSourceBuffer *source = GTK_SOURCE_BUFFER (buffer);
  UndoStack *undo = undo_stack_new (buffer);
  GtkTextIter start, end;
  gchar *line = g_strnfill (SYNTAX_MAX_LINE, 'x');
  gchar *large = g_strnfill (SYNTAX_MAX_BYTES + 1, '\n');

  gtk_text_buffer_set_text (buffer, "int value = 42;\n", -1);
  undo_stack_clear (undo);
  undo_stack_mark_saved (undo);
  gtk_text_buffer_set_modified (buffer, FALSE);
  syntax_configure (buffer, "test.c", 0, FALSE, TRUE);
  g_assert_cmpstr (syntax_label (buffer), ==, "C");
  g_assert_true (gtk_source_buffer_get_highlight_syntax (source));
  g_assert_false (gtk_text_buffer_get_modified (buffer));
  g_assert_false (undo_stack_can_undo (undo));
  g_assert_false (gtk_source_buffer_can_undo (source));
  g_assert_false (gtk_source_buffer_get_highlight_matching_brackets (source));
  g_assert_cmpint (gtk_source_buffer_get_max_undo_levels (source), ==, 0);
  syntax_configure (buffer, "test.c", 0, FALSE, FALSE);
  g_assert_cmpstr (syntax_label (buffer), ==, "C");
  g_assert_null (gtk_source_buffer_get_language (source));
  syntax_configure (buffer, "test.json", 0, FALSE, TRUE);
  g_assert_cmpstr (syntax_label (buffer), ==, "JSON");
  g_assert_true (gtk_source_buffer_get_highlight_syntax (source));

  gtk_text_buffer_insert_at_cursor (buffer, large, -1);
  g_assert_false (gtk_source_buffer_get_highlight_syntax (source));
  g_assert_null (gtk_source_buffer_get_language (source));
  g_assert_cmpstr (syntax_label (buffer), ==, "JSON (no colours: too long)");
  g_assert_true (undo_stack_undo (undo));
  syntax_configure (buffer, "test.c", 0, FALSE, TRUE);
  g_assert_true (gtk_source_buffer_get_highlight_syntax (source));
  g_assert_false (gtk_text_buffer_get_modified (buffer));

  gtk_text_buffer_set_text (buffer, line, -1);
  syntax_configure (buffer, "test.c", 0, FALSE, TRUE);
  g_assert_true (gtk_source_buffer_get_highlight_syntax (source));
  gtk_text_buffer_insert_at_cursor (buffer, "é", -1);
  g_assert_false (gtk_source_buffer_get_highlight_syntax (source));
  g_assert_null (gtk_source_buffer_get_language (source));

  line[3000] = '\0';
  gtk_text_buffer_set_text (buffer, line, -1);
  gtk_text_buffer_insert_at_cursor (buffer, "\n", -1);
  gtk_text_buffer_insert_at_cursor (buffer, line, -1);
  syntax_configure (buffer, "test.c", 0, FALSE, TRUE);
  g_assert_true (gtk_source_buffer_get_highlight_syntax (source));
  gtk_text_buffer_get_iter_at_offset (buffer, &start, 3000);
  gtk_text_buffer_get_iter_at_offset (buffer, &end, 3001);
  gtk_text_buffer_delete (buffer, &start, &end);
  g_assert_false (gtk_source_buffer_get_highlight_syntax (source));
  g_assert_null (gtk_source_buffer_get_language (source));

  gtk_text_buffer_set_text (buffer, "", -1);
  syntax_configure (buffer, "test.json", SYNTAX_MAX_BYTES + 1, FALSE, TRUE);
  g_assert_cmpstr (syntax_label (buffer), ==, "JSON (no colours: too long)");
  g_assert_null (gtk_source_buffer_get_language (source));
  syntax_configure (buffer, "test.json", 0, TRUE, TRUE);
  g_assert_cmpstr (syntax_label (buffer), ==, "Plain text");
  g_assert_null (gtk_source_buffer_get_language (source));

  undo_stack_free (undo);
  g_object_unref (buffer);
  g_free (line);
  g_free (large);
}

static void
test_languages (void)
{
  static const gchar *const names[][2] = {
    { "sample.json", "json" }, { "sample.c", "c" },
    { "sample.cpp", "cpp" }, { "sample.php", "php" },
    { "sample.html", "html" }, { "sample.xml", "xml" },
    { "sample.js", "js" }, { "sample.css", "css" },
    { "sample.py", "python" }, { "sample.sh", "sh" },
    { "sample.md", "markdown" }, { "meson.build", "meson" },
    { "Makefile", "makefile" }, { "sample.ini", "ini" }
  };
  GtkSourceLanguageManager *manager = gtk_source_language_manager_get_default ();
  guint i;

  for (i = 0; i < G_N_ELEMENTS (names); i++)
    {
      gchar *type = g_content_type_guess (names[i][0], NULL, 0, NULL);
      GtkSourceLanguage *language = syntax_guess_language (names[i][0], type);

      g_test_message ("Language for %s (%s)", names[i][0], type);
      g_assert_nonnull (language);
      g_assert_cmpstr (gtk_source_language_get_id (language), ==, names[i][1]);
      g_free (type);
    }
  /* With no content type, as on Windows ("*"): GtkSourceView's globs
   * miss these, our fallback finds them. */
  g_assert_cmpstr (gtk_source_language_get_id (
      syntax_guess_language ("MAKEFILE", NULL)), ==, "makefile");
  g_assert_cmpstr (gtk_source_language_get_id (
      syntax_guess_language ("/src/GNUmakefile", "*")), ==, "makefile");
  g_assert_null (gtk_source_language_manager_guess_language (
      manager, "notes.txt", "text/plain"));
  g_assert_nonnull (gtk_source_language_manager_guess_language (
      manager, NULL, "application/json"));
  g_assert_nonnull (gtk_source_style_scheme_manager_get_scheme (
      gtk_source_style_scheme_manager_get_default (), "classic"));
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/syntax/limits", test_limits);
  g_test_add_func ("/syntax/insert-and-join", test_insert_and_join);
  g_test_add_func ("/syntax/buffer", test_buffer);
  g_test_add_func ("/syntax/languages", test_languages);
  return g_test_run ();
}
