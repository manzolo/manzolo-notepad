/* test-format.c - Format Document: JSON laid out, and the formatter chosen
 * for each language. No display needed. */
#include <string.h>
#include <gio/gio.h>
#include <glib/gstdio.h>
#include "format.h"

static void
check_json (const gchar *in, const gchar *expected)
{
  GError *error = NULL;
  gchar  *out = format_json (in, "  ", &error);

  g_assert_no_error (error);
  g_assert_cmpstr (out, ==, expected);
  g_free (out);
}

/* Compact: no space or line break between values, strings untouched. */
static void
test_json_compact (void)
{
  GError *error = NULL;
  gchar  *out = format_json ("\xEF\xBB\xBF{\r\n  \"a b\" : [ 1 , 2.50e3 ,\n {} , [ ] ],"
                             "\n\t\"c\": { \"d\": \"x  y\\n\" } ,\"e\":null}\n",
                             NULL, &error);

  g_assert_no_error (error);
  g_assert_cmpstr (out, ==,
                   "{\"a b\":[1,2.50e3,{},[]],\"c\":{\"d\":\"x  y\\n\"},"
                   "\"e\":null}\n");
  g_free (out);
  out = format_json ("[ 1 ]", NULL, &error);       /* no final break: none */
  g_assert_cmpstr (out, ==, "[1]");
  g_free (out);
  out = format_json ("{\"a\": }", NULL, &error);  /* refused as laid out */
  g_assert_null (out);
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA);
  g_assert_nonnull (strstr (error->message, "line 1, column 7"));
  g_error_free (error);
}

static void
check_bad (const gchar *in, const gchar *where)
{
  GError *error = NULL;
  gchar  *out = format_json (in, "  ", &error);

  g_assert_null (out);
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA);
  if (strstr (error->message, where) == NULL)
    g_error ("«%s»: «%s» lacks «%s»", in, error->message, where);
  g_error_free (error);
}

static void
test_json (void)
{
  check_json ("{\"a\":1,\"b\":[true,false,null],\"c\":{}}",
              "{\n  \"a\": 1,\n  \"b\": [\n    true,\n    false,\n    null\n"
              "  ],\n  \"c\": {}\n}");
  /* Already laid out another way, with CRLF and a line break at the end. */
  check_json ("{\r\n    \"x\" :  [ ] ,\r\n\t\"y\":\"z\"\r\n}\r\n",
              "{\n  \"x\": [],\n  \"y\": \"z\"\n}\n");
  /* Strings and numbers as written: brackets, escapes, exponents. */
  check_json ("[\"{[,:]}\",\"a\\\"b\\\\\",\"\\u00e8\",-0.5e+10,0,12]",
              "[\n  \"{[,:]}\",\n  \"a\\\"b\\\\\",\n  \"\\u00e8\",\n"
              "  -0.5e+10,\n  0,\n  12\n]");
  check_json ("\"only\"", "\"only\"");
  check_json ("\xEF\xBB\xBF[1]", "[\n  1\n]");
  check_json ("{\"città\":\"più\"}", "{\n  \"città\": \"più\"\n}");
}

static void
test_json_errors (void)
{
  check_bad ("", "line 1, column 1: the text ends");
  check_bad ("{\"a\":1,}", "line 1, column 8: a name in double quotes");
  check_bad ("{\n  \"a\" 1\n}", "line 2, column 7: ':' expected");
  check_bad ("[1 2]", "line 1, column 4: ',' or ']' expected");
  check_bad ("{\"a\":tru}", "column 6: a value expected");
  check_bad ("[01]", "',' or ']' expected");
  check_bad ("[1.]", "a digit expected");
  check_bad ("[\"è\\x\"]", "line 1, column 5: an unknown escape");
  check_bad ("[\"open]", "column 2: a string is not closed");
  check_bad ("[\"a\nb\"]", "a line break or control character");
  check_bad ("{} {}", "line 1, column 4: more text after the end");
  {
    GString *deep = g_string_new (NULL);
    gint     i;

    for (i = 0; i < 600; i++)
      g_string_append_c (deep, '[');
    check_bad (deep->str, "nested too deep");
    g_string_free (deep, TRUE);
  }
}

/* ---- choosing the formatter --------------------------------------------- */

static const gchar *installed[8];

static gchar *
fake_find (const gchar *program)
{
  guint i;

  for (i = 0; installed[i] != NULL; i++)
    if (g_str_equal (installed[i], program))
      return g_strconcat ("/usr/bin/", program, NULL);
  return NULL;
}

static gchar *
joined (FormatCommand *c)
{
  return g_strjoinv (" ", c->argv);
}

static void
test_plan (void)
{
  FormatCommand *c;
  gchar         *missing, *line;

  installed[0] = NULL;
  g_assert_cmpint (format_plan ("json", NULL, 4, TRUE, fake_find, &c,
                                &missing), ==, FORMAT_BUILT_IN);
  g_assert_null (c);
  g_assert_cmpint (format_plan ("php", NULL, 4, TRUE, fake_find, &c,
                                &missing), ==, FORMAT_UNKNOWN);
  /* YAML on purpose: yamlfix, the one packaged, rewrites values too
   * ("80:80" loses its quotes, yes becomes true). */
  g_assert_cmpint (format_plan ("yaml", NULL, 4, TRUE, fake_find, &c,
                                &missing), ==, FORMAT_UNKNOWN);
  g_assert_cmpint (format_plan (NULL, NULL, 4, TRUE, fake_find, &c,
                                &missing), ==, FORMAT_UNKNOWN);

  /* Nothing installed: what to install, both choices when there are two. */
  g_assert_cmpint (format_plan ("c", "/x/a.c", 4, TRUE, fake_find, &c,
                                &missing), ==, FORMAT_MISSING);
  g_assert_cmpstr (missing, ==, "clang-format");
  g_free (missing);
  g_assert_cmpint (format_plan ("html", NULL, 4, TRUE, fake_find, &c,
                                &missing), ==, FORMAT_MISSING);
  g_assert_cmpstr (missing, ==, "node-js-beautify or tidy");
  g_free (missing);
  g_assert_cmpint (format_plan ("css", NULL, 4, TRUE, fake_find, &c,
                                &missing), ==, FORMAT_MISSING);
  g_assert_cmpstr (missing, ==, "node-js-beautify");
  g_free (missing);

  /* C with the editor's indent: four spaces, or tabs. */
  installed[0] = "clang-format";
  installed[1] = NULL;
  g_assert_cmpint (format_plan ("c", "/nowhere/a.c", 4, TRUE, fake_find, &c,
                                &missing), ==, FORMAT_COMMAND);
  line = joined (c);
  g_assert_cmpstr (line, ==, "/usr/bin/clang-format "
                   "--assume-filename=/nowhere/a.c --style={BasedOnStyle: "
                   "LLVM, IndentWidth: 4, TabWidth: 4, UseTab: Never}");
  g_assert_cmpstr (c->program, ==, "clang-format");
  g_free (line);
  format_command_free (c);
  g_assert_cmpint (format_plan ("cpphdr", NULL, 8, FALSE, fake_find, &c,
                                &missing), ==, FORMAT_COMMAND);
  line = joined (c);
  g_assert_nonnull (strstr (line, "--assume-filename=new.hpp "));
  g_assert_nonnull (strstr (line, "UseTab: ForIndentation"));
  g_free (line);
  format_command_free (c);

  /* A project with its .clang-format, two folders up: its style. */
  {
    gchar *root = g_dir_make_tmp ("format-XXXXXX", NULL);
    gchar *deep = g_build_filename (root, "src", "lib", NULL);
    gchar *style = g_build_filename (root, ".clang-format", NULL);
    gchar *file = g_build_filename (deep, "a.c", NULL);

    g_mkdir_with_parents (deep, 0700);
    g_file_set_contents (style, "BasedOnStyle: GNU\n", -1, NULL);
    format_plan ("c", file, 4, TRUE, fake_find, &c, &missing);
    line = joined (c);
    g_assert_true (g_str_has_suffix (line, " --style=file"));
    g_free (line);
    format_command_free (c);
    g_remove (style);
    g_rmdir (deep);
    *strrchr (deep, G_DIR_SEPARATOR) = '\0';
    g_rmdir (deep);
    g_rmdir (root);
    g_free (root);
    g_free (deep);
    g_free (style);
    g_free (file);
  }

  /* HTML: html-beautify first; with tidy only, tidy, warnings are success. */
  installed[0] = "tidy";
  g_assert_cmpint (format_plan ("html", NULL, 2, TRUE, fake_find, &c,
                                &missing), ==, FORMAT_COMMAND);
  g_assert_cmpstr (c->program, ==, "tidy");
  g_assert_cmpint (c->ok_status, ==, 1);
  line = joined (c);
  g_assert_true (g_str_has_suffix (line, "--indent-spaces 2"));
  g_free (line);
  format_command_free (c);
  installed[1] = "html-beautify";
  installed[2] = NULL;
  format_plan ("html", NULL, 3, FALSE, fake_find, &c, &missing);
  line = joined (c);
  g_assert_cmpstr (line, ==, "/usr/bin/html-beautify --indent-with-tabs");
  g_free (line);
  format_command_free (c);

  /* XML: the indent goes in the environment. */
  installed[0] = "xmllint";
  installed[1] = NULL;
  format_plan ("xml", NULL, 2, TRUE, fake_find, &c, &missing);
  line = joined (c);
  g_assert_cmpstr (line, ==, "/usr/bin/xmllint --format -");
  g_assert_cmpstr (c->env, ==, "XMLLINT_INDENT=  ");
  g_assert_cmpint (c->ok_status, ==, 0);
  g_free (line);
  format_command_free (c);

  installed[0] = "shfmt";
  format_plan ("sh", NULL, 4, FALSE, fake_find, &c, &missing);
  line = joined (c);
  g_assert_cmpstr (line, ==, "/usr/bin/shfmt -i 0");
  g_free (line);
  format_command_free (c);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/format/json", test_json);
  g_test_add_func ("/format/json-compact", test_json_compact);
  g_test_add_func ("/format/json-errors", test_json_errors);
  g_test_add_func ("/format/plan", test_plan);
  return g_test_run ();
}
