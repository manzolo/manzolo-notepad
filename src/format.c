/* format.c - Tools > Format Document. See format.h. */
#include "format.h"

#include <string.h>
#include <gio/gio.h>

/* ---- JSON --------------------------------------------------------------- */

/* Deeper than this a hand-written file never goes; the reader recurses. */
#define JSON_MAX_DEPTH 512

typedef struct {
  const gchar *text;
  const gchar *p;
  const gchar *indent;
  GString     *out;
  gint         depth;
  GError     **error;
} Json;

static gboolean
json_fail (Json *j, const gchar *what)
{
  const gchar *c;
  gint         line = 1, column = 1;

  for (c = j->text; c < j->p; c = g_utf8_next_char (c))
    if (*c == '\n')
      {
        line++;
        column = 1;
      }
    else
      column++;
  g_set_error (j->error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
               "Not valid JSON at line %d, column %d: %s", line, column, what);
  return FALSE;
}

static void
json_skip_space (Json *j)
{
  while (*j->p == ' ' || *j->p == '\t' || *j->p == '\n' || *j->p == '\r')
    j->p++;
}

static void
json_new_line (Json *j)
{
  gint level;

  if (j->indent == NULL)                /* compact: all on one line */
    return;
  g_string_append_c (j->out, '\n');
  for (level = 0; level < j->depth; level++)
    g_string_append (j->out, j->indent);
}

static gboolean
json_string (Json *j)
{
  const gchar *start = j->p++;          /* the opening quote */

  for (;;)
    {
      guchar c = (guchar) *j->p;

      if (c == '"')
        break;
      if (c == '\0')
        {
          j->p = start;
          return json_fail (j, "a string is not closed");
        }
      if (c < 0x20)
        return json_fail (j, "a line break or control character in a string");
      if (c == '\\')
        {
          j->p++;
          if (*j->p == 'u')
            {
              gint k;

              for (k = 1; k <= 4; k++)
                if (!g_ascii_isxdigit (j->p[k]))
                  return json_fail (j, "\\u needs four hexadecimal digits");
              j->p += 4;
            }
          else if (*j->p == '\0' || strchr ("\"\\/bfnrt", *j->p) == NULL)
            return json_fail (j, "an unknown escape after \\");
        }
      j->p++;
    }
  j->p++;                               /* the closing quote */
  g_string_append_len (j->out, start, j->p - start);
  return TRUE;
}

static gboolean
json_digits (Json *j)
{
  if (!g_ascii_isdigit (*j->p))
    return json_fail (j, "a digit expected");
  while (g_ascii_isdigit (*j->p))
    j->p++;
  return TRUE;
}

static gboolean
json_number (Json *j)
{
  const gchar *start = j->p;

  if (*j->p == '-')
    j->p++;
  if (*j->p == '0')
    j->p++;
  else if (!json_digits (j))
    return FALSE;
  if (*j->p == '.')
    {
      j->p++;
      if (!json_digits (j))
        return FALSE;
    }
  if (*j->p == 'e' || *j->p == 'E')
    {
      j->p++;
      if (*j->p == '+' || *j->p == '-')
        j->p++;
      if (!json_digits (j))
        return FALSE;
    }
  g_string_append_len (j->out, start, j->p - start);
  return TRUE;
}

static gboolean json_value (Json *j);

/* An object or an array: `close` is '}' or ']'. */
static gboolean
json_container (Json *j, gchar close)
{
  gboolean object = close == '}';

  g_string_append_c (j->out, *j->p++);
  json_skip_space (j);
  if (*j->p == close)                   /* {} and [] stay on their line */
    {
      g_string_append_c (j->out, *j->p++);
      return TRUE;
    }
  if (++j->depth > JSON_MAX_DEPTH)
    return json_fail (j, "nested too deep");

  for (;;)
    {
      json_new_line (j);
      json_skip_space (j);
      if (object)
        {
          if (*j->p != '"')
            return json_fail (j, "a name in double quotes expected");
          if (!json_string (j))
            return FALSE;
          json_skip_space (j);
          if (*j->p != ':')
            return json_fail (j, "':' expected after the name");
          j->p++;
          g_string_append (j->out, j->indent != NULL ? ": " : ":");
        }
      if (!json_value (j))
        return FALSE;
      json_skip_space (j);
      if (*j->p == ',')
        {
          g_string_append_c (j->out, *j->p++);
          continue;
        }
      if (*j->p == close)
        break;
      return json_fail (j, object ? "',' or '}' expected"
                                  : "',' or ']' expected");
    }
  j->depth--;
  json_new_line (j);
  g_string_append_c (j->out, *j->p++);
  return TRUE;
}

static gboolean
json_word (Json *j, const gchar *word)
{
  gsize length = strlen (word);

  if (strncmp (j->p, word, length) != 0)
    return json_fail (j, "a value expected");
  g_string_append (j->out, word);
  j->p += length;
  return TRUE;
}

static gboolean
json_value (Json *j)
{
  json_skip_space (j);
  switch (*j->p)
    {
    case '{':
      return json_container (j, '}');
    case '[':
      return json_container (j, ']');
    case '"':
      return json_string (j);
    case 't':
      return json_word (j, "true");
    case 'f':
      return json_word (j, "false");
    case 'n':
      return json_word (j, "null");
    case '\0':
      return json_fail (j, "the text ends where a value was expected");
    default:
      if (*j->p == '-' || g_ascii_isdigit (*j->p))
        return json_number (j);
      return json_fail (j, "a value expected");
    }
}

gchar *
format_json (const gchar *text, const gchar *indent, GError **error)
{
  Json         j = { text, text, indent, g_string_new (NULL), 0, error };
  const gchar *end;

  if (g_str_has_prefix (j.p, "\xEF\xBB\xBF"))     /* a byte order mark */
    j.p += 3;
  if (!json_value (&j))
    {
      g_string_free (j.out, TRUE);
      return NULL;
    }
  json_skip_space (&j);
  if (*j.p != '\0')
    {
      json_fail (&j, "more text after the end of the JSON");
      g_string_free (j.out, TRUE);
      return NULL;
    }
  /* A line break after the last value: one stays. */
  end = j.p;
  while (end > text && strchr (" \t\r\n", end[-1]) != NULL)
    if (*--end == '\n')
      {
        g_string_append_c (j.out, '\n');
        break;
      }
  return g_string_free (j.out, FALSE);
}

/* ---- the others, by their formatter ------------------------------------- */

typedef enum {
  NO_FORMATTER = -1,
  CLANG_FORMAT, JS_BEAUTIFY, HTML_BEAUTIFY, CSS_BEAUTIFY, TIDY, XMLLINT,
  BLACK, SHFMT
} Formatter;

static const struct {
  const gchar *program;
  const gchar *package;    /* Debian and Ubuntu */
} formatters[] = {
  [CLANG_FORMAT] = { "clang-format", "clang-format" },
  [JS_BEAUTIFY] = { "js-beautify", "node-js-beautify" },
  [HTML_BEAUTIFY] = { "html-beautify", "node-js-beautify" },
  [CSS_BEAUTIFY] = { "css-beautify", "node-js-beautify" },
  [TIDY] = { "tidy", "tidy" },
  [XMLLINT] = { "xmllint", "libxml2-utils" },
  [BLACK] = { "black", "black" },
  [SHFMT] = { "shfmt", "shfmt" },
};

/* The languages each formatter takes, first choice first, and the file
 * name clang-format is told for a new document (it picks the language from
 * it). */
static const struct {
  const gchar *language;
  Formatter    first, second;   /* second: NO_FORMATTER if none */
  const gchar *name;
} by_language[] = {
  { "c", CLANG_FORMAT, NO_FORMATTER, "new.c" },
  { "chdr", CLANG_FORMAT, NO_FORMATTER, "new.h" },
  { "cpp", CLANG_FORMAT, NO_FORMATTER, "new.cpp" },
  { "cpphdr", CLANG_FORMAT, NO_FORMATTER, "new.hpp" },
  { "objc", CLANG_FORMAT, NO_FORMATTER, "new.m" },
  { "java", CLANG_FORMAT, NO_FORMATTER, "new.java" },
  { "c-sharp", CLANG_FORMAT, NO_FORMATTER, "new.cs" },
  { "js", CLANG_FORMAT, JS_BEAUTIFY, "new.js" },
  { "typescript", CLANG_FORMAT, NO_FORMATTER, "new.ts" },
  { "html", HTML_BEAUTIFY, TIDY, NULL },
  { "css", CSS_BEAUTIFY, NO_FORMATTER, NULL },
  { "xml", XMLLINT, NO_FORMATTER, NULL },
  { "python", BLACK, NO_FORMATTER, NULL },
  { "python3", BLACK, NO_FORMATTER, NULL },
  { "sh", SHFMT, NO_FORMATTER, NULL },
};

/* A .clang-format of the project, in the file's folder or above it. */
static gboolean
has_clang_format_file (const gchar *path)
{
  gchar   *folder = path != NULL ? g_path_get_dirname (path) : NULL;
  gboolean found = FALSE;

  while (folder != NULL && !found)
    {
      gchar *one = g_build_filename (folder, ".clang-format", NULL);
      gchar *other = g_build_filename (folder, "_clang-format", NULL);
      gchar *up = g_path_get_dirname (folder);

      found = g_file_test (one, G_FILE_TEST_IS_REGULAR) ||
              g_file_test (other, G_FILE_TEST_IS_REGULAR);
      g_free (one);
      g_free (other);
      if (g_str_equal (up, folder))
        g_clear_pointer (&up, g_free);
      g_free (folder);
      folder = up;
    }
  g_free (folder);
  return found;
}

static FormatCommand *
command_for (Formatter f, gchar *program, const gchar *path,
             const gchar *name, gint tab_width, gboolean spaces)
{
  FormatCommand *c = g_new0 (FormatCommand, 1);
  GPtrArray     *argv = g_ptr_array_new ();
  gchar         *width = g_strdup_printf ("%d", tab_width);

  c->program = g_strdup (formatters[f].program);
  g_ptr_array_add (argv, program);
  switch (f)
    {
    case CLANG_FORMAT:
      g_ptr_array_add (argv, g_strconcat ("--assume-filename=",
                                          path != NULL ? path : name, NULL));
      /* The project's style if it has one, else the editor's indent. */
      if (has_clang_format_file (path))
        g_ptr_array_add (argv, g_strdup ("--style=file"));
      else
        g_ptr_array_add (argv, g_strdup_printf (
            "--style={BasedOnStyle: LLVM, IndentWidth: %d, TabWidth: %d, "
            "UseTab: %s}", tab_width, tab_width,
            spaces ? "Never" : "ForIndentation"));
      break;
    case JS_BEAUTIFY:
    case HTML_BEAUTIFY:
    case CSS_BEAUTIFY:
      if (spaces)
        {
          g_ptr_array_add (argv, g_strdup ("--indent-size"));
          g_ptr_array_add (argv, g_strdup (width));
        }
      else
        g_ptr_array_add (argv, g_strdup ("--indent-with-tabs"));
      break;
    case TIDY:
      {
        static const gchar *const options[] = {
          "-quiet", "-indent", "--tidy-mark", "no", "--show-warnings", "no",
          "--wrap", "0", "--show-body-only", "auto", "--indent-spaces",
        };
        guint i;

        for (i = 0; i < G_N_ELEMENTS (options); i++)
          g_ptr_array_add (argv, g_strdup (options[i]));
        g_ptr_array_add (argv, g_strdup (width));
        if (!spaces)
          {
            g_ptr_array_add (argv, g_strdup ("--indent-with-tabs"));
            g_ptr_array_add (argv, g_strdup ("yes"));
          }
        c->ok_status = 1;               /* 1: warnings only */
      }
      break;
    case XMLLINT:
      g_ptr_array_add (argv, g_strdup ("--format"));
      g_ptr_array_add (argv, g_strdup ("-"));
      if (spaces)
        {
          gchar *indent = g_strnfill (tab_width, ' ');

          c->env = g_strconcat ("XMLLINT_INDENT=", indent, NULL);
          g_free (indent);
        }
      else
        c->env = g_strdup ("XMLLINT_INDENT=\t");
      break;
    case BLACK:                         /* four spaces, its own rule */
      g_ptr_array_add (argv, g_strdup ("--quiet"));
      g_ptr_array_add (argv, g_strdup ("-"));
      break;
    case SHFMT:
      g_ptr_array_add (argv, g_strdup ("-i"));
      g_ptr_array_add (argv, g_strdup (spaces ? width : "0"));
      break;
    case NO_FORMATTER:
      break;
    }
  g_ptr_array_add (argv, NULL);
  c->argv = (gchar **) g_ptr_array_free (argv, FALSE);
  g_free (width);
  return c;
}

FormatPlan
format_plan (const gchar *language, const gchar *path, gint tab_width,
             gboolean spaces, gchar *(*find) (const gchar *program),
             FormatCommand **command, gchar **missing)
{
  guint i;

  *command = NULL;
  *missing = NULL;
  if (g_strcmp0 (language, "json") == 0)
    return FORMAT_BUILT_IN;

  for (i = 0; language != NULL && i < G_N_ELEMENTS (by_language); i++)
    {
      Formatter choice[2] = { by_language[i].first, by_language[i].second };
      gint      k;

      if (!g_str_equal (language, by_language[i].language))
        continue;
      for (k = 0; k < 2; k++)
        {
          gchar *program;

          if (choice[k] == NO_FORMATTER)
            continue;
          program = find (formatters[choice[k]].program);
          if (program != NULL)
            {
              *command = command_for (choice[k], program, path,
                                      by_language[i].name, tab_width, spaces);
              return FORMAT_COMMAND;
            }
        }
      if (choice[1] == NO_FORMATTER ||
          g_str_equal (formatters[choice[0]].package,
                       formatters[choice[1]].package))
        *missing = g_strdup (formatters[choice[0]].package);
      else
        *missing = g_strdup_printf ("%s or %s",
                                    formatters[choice[0]].package,
                                    formatters[choice[1]].package);
      return FORMAT_MISSING;
    }
  return FORMAT_UNKNOWN;
}

void
format_command_free (FormatCommand *command)
{
  if (command == NULL)
    return;
  g_strfreev (command->argv);
  g_free (command->env);
  g_free (command->program);
  g_free (command);
}
