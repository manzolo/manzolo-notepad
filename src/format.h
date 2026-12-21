/* format.h - Tools > Format Document: a document laid out again. JSON is
 * done here; other languages by the formatter installed for them. Nothing
 * here needs a display. */
#ifndef MANZOLO_NOTEPAD_FORMAT_H
#define MANZOLO_NOTEPAD_FORMAT_H

#include <glib.h>

/* JSON with one value per line, each level indented by `indent`; the text
 * of strings and numbers is kept as written. `indent` NULL: compact, with
 * no space or line break between the values (Tools > Compact JSON). A text ending with a line
 * break keeps one. Line breaks are "\n". NULL and `error` (with the line
 * and column, counted from 1) if the text is not JSON. */
gchar *format_json (const gchar *text, const gchar *indent, GError **error);

/* A formatter to run: the text goes to its standard input, the result
 * comes from its standard output. */
typedef struct {
  gchar **argv;
  gchar  *env;        /* one more "NAME=value" for it, or NULL */
  gchar  *program;    /* its name, for the messages */
  gint    ok_status;  /* the highest exit status that is still success */
} FormatCommand;

typedef enum {
  FORMAT_BUILT_IN,    /* format_json() */
  FORMAT_COMMAND,     /* *command is set */
  FORMAT_MISSING,     /* known formatters, none installed: *missing says
                       * which package to install */
  FORMAT_UNKNOWN      /* no formatter known for this language */
} FormatPlan;

/* How a document is formatted. `language` is a GtkSourceView language id
 * ("json", "c", "html"...), `path` the file's (NULL for a new document),
 * used to find a project's .clang-format and the kind of file. Tabs or
 * `tab_width` spaces as the editor indents. `find` looks a program up, as
 * g_find_program_in_path() does (tests pass their own). */
FormatPlan format_plan (const gchar    *language,
                        const gchar    *path,
                        gint            tab_width,
                        gboolean        spaces,
                        gchar        *(*find) (const gchar *program),
                        FormatCommand **command,
                        gchar         **missing);

void format_command_free (FormatCommand *command);

#endif
