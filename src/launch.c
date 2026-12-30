/* launch.c - what a piece of text leads to, and how a command is run. */
#include "launch.h"

#include <gio/gio.h>
#include <stdlib.h>
#include <string.h>

#define PREVIEW_LINES 15
#define PREVIEW_CHARS 1500

/* ---- addresses ----------------------------------------------------------- */

/* The end of a sentence is not part of the address; nor is a ")" that was
 * opened before it, as in "(see https://example.org)". */
static void
trim_end (gchar *text)
{
  gsize len = strlen (text);

  while (len > 0)
    {
      gchar        last = text[len - 1];
      const gchar *p;
      gint         open = 0;

      if (last == ')' || last == ']' || last == '}')
        {
          gchar opening = last == ')' ? '(' : last == ']' ? '[' : '{';

          for (p = text; *p != '\0'; p++)
            open += *p == opening ? 1 : *p == last ? -1 : 0;
          if (open >= 0)
            break;
        }
      else if (strchr (".,;:!?*", last) == NULL)
        break;
      text[--len] = '\0';
    }
}

/* The first web address in `text`, or NULL. */
static gchar *
find_address (const gchar *text)
{
  static GRegex *regex;
  GMatchInfo    *match;
  gchar         *found = NULL;

  if (regex == NULL)
    regex = g_regex_new ("\\b(?:(?:https?|ftp)://|www\\.)[^\\s<>\"'`\\\\|^]+",
                         G_REGEX_CASELESS | G_REGEX_OPTIMIZE, 0, NULL);
  if (g_regex_match (regex, text, 0, &match))
    found = g_match_info_fetch (match, 0);
  g_match_info_free (match);
  if (found == NULL)
    return NULL;
  trim_end (found);
  if (g_ascii_strncasecmp (found, "www.", 4) == 0)
    {
      gchar *whole = g_strconcat ("https://", found, NULL);

      g_free (found);
      found = whole;
    }
  if (g_str_has_suffix (found, "//"))           /* "http://" and no more */
    g_clear_pointer (&found, g_free);
  return found;
}

static gchar *
find_mail (const gchar *text)
{
  const gchar *address = g_ascii_strncasecmp (text, "mailto:", 7) == 0
                             ? text + 7 : text;

  if (!g_regex_match_simple ("^[a-z0-9._%+-]+@[a-z0-9-]+(\\.[a-z0-9-]+)+$",
                             address, G_REGEX_CASELESS, 0))
    return NULL;
  return g_strconcat ("mailto:", address, NULL);
}

/* ---- files --------------------------------------------------------------- */

/* `name` as an absolute path, or NULL. */
static gchar *
absolute_path (const gchar *name, const gchar *folder)
{
  if (*name == '\0')
    return NULL;
#ifdef G_OS_WIN32
  /* A computer named by the text would be asked, with the user's name. */
  if (G_IS_DIR_SEPARATOR (name[0]) && G_IS_DIR_SEPARATOR (name[1]))
    return NULL;
#endif
  if (g_ascii_strncasecmp (name, "file:", 5) == 0)
    {
      gchar *host = NULL;
      gchar *path = g_filename_from_uri (name, &host, NULL);

      if (host != NULL && *host != '\0' && !g_str_equal (host, "localhost"))
        g_clear_pointer (&path, g_free);
      g_free (host);
      return path;
    }
  if (name[0] == '~' && (name[1] == '\0' || G_IS_DIR_SEPARATOR (name[1])))
    return g_build_filename (g_get_home_dir (), name + 1, NULL);
  if (g_path_is_absolute (name))
    return g_strdup (name);
  return folder != NULL ? g_build_filename (folder, name, NULL) : NULL;
}

static gboolean
try_path (const gchar *name, const gchar *folder, LaunchTarget *target)
{
  gchar *path = absolute_path (name, folder);

  if (path != NULL && g_file_test (path, G_FILE_TEST_IS_DIR))
    target->kind = LAUNCH_FOLDER;
  else if (path != NULL && g_file_test (path, G_FILE_TEST_IS_REGULAR))
    target->kind = LAUNCH_FILE;
  else
    {
      g_free (path);
      return FALSE;
    }
  target->target = path;
  return TRUE;
}

/* A path, or one with a line and a column as compilers and grep write it:
 * "main.c:12", "main.c:12:5: error". */
static gboolean
find_path (const gchar *text, const gchar *folder, LaunchTarget *target)
{
  GMatchInfo *match = NULL;
  GRegex     *regex;
  gboolean    found = FALSE;

  if (strpbrk (text, "\r\n") != NULL)
    return FALSE;
  if (try_path (text, folder, target))
    return TRUE;
  regex = g_regex_new ("^(.+?):(\\d{1,9})(?::(\\d{1,9}))?(?::.*)?$", 0, 0,
                       NULL);
  if (g_regex_match (regex, text, 0, &match))
    {
      gchar *name = g_match_info_fetch (match, 1);
      gchar *line = g_match_info_fetch (match, 2);
      gchar *column = g_match_info_fetch (match, 3);

      found = try_path (name, folder, target);
      if (found && target->kind == LAUNCH_FILE)
        {
          target->line = MAX (1, atoi (line));
          target->column = column != NULL && *column != '\0'
                               ? MAX (1, atoi (column)) : 1;
        }
      g_free (name);
      g_free (line);
      g_free (column);
    }
  g_match_info_free (match);
  g_regex_unref (regex);
  return found;
}

void
launch_target_parse (const gchar *text, const gchar *folder,
                     LaunchTarget *target)
{
  gchar *whole, *bare;

  memset (target, 0, sizeof *target);
  if (text == NULL || strlen (text) > LAUNCH_COMMAND_MAX)
    return;
  whole = g_strstrip (g_strdup (text));

  target->target = find_address (whole);
  if (target->target != NULL)
    target->kind = LAUNCH_URI;
  else if (!find_path (whole, folder, target))
    {
      /* Again without what is around it. */
      gsize skip = strspn (whole, "\"'`<([{*");

      bare = g_strdup (whole + skip);
      trim_end (bare);
      while (*bare != '\0' && strchr ("\"'`>", bare[strlen (bare) - 1]))
        {
          bare[strlen (bare) - 1] = '\0';
          trim_end (bare);
        }
      target->target = find_mail (bare);
      if (target->target != NULL)
        target->kind = LAUNCH_URI;
      else if (!g_str_equal (bare, whole))
        find_path (bare, folder, target);
      g_free (bare);
    }
  g_free (whole);
}

void
launch_target_clear (LaunchTarget *target)
{
  g_free (target->target);
  memset (target, 0, sizeof *target);
}

gchar *
launch_word_at (const gchar *line, gint offset)
{
  const gchar *at, *start, *end;

  if (offset < 0 || offset > g_utf8_strlen (line, -1))
    return NULL;
  at = g_utf8_offset_to_pointer (line, offset);
  for (start = at; start > line; )
    {
      const gchar *before = g_utf8_prev_char (start);

      if (g_unichar_isspace (g_utf8_get_char (before)))
        break;
      start = before;
    }
  for (end = at; *end != '\0' && !g_unichar_isspace (g_utf8_get_char (end)); )
    end = g_utf8_next_char (end);
  return end > start ? g_strndup (start, end - start) : NULL;
}

/* ---- commands ------------------------------------------------------------ */

gboolean
launch_is_command (const gchar *text, const gchar *folder)
{
  LaunchTarget target;
  gchar       *whole = g_strstrip (g_strdup (text != NULL ? text : ""));
  gchar       *program = NULL;
  gboolean     yes = *whole != '\0';

  launch_target_parse (whole, folder, &target);
  if (target.kind == LAUNCH_URI)
    yes = strpbrk (whole, " \t\r\n") != NULL;
  else if (target.kind != LAUNCH_NOTHING)
    {
      /* A program wins over a file or folder of the same name. */
      if (strchr (whole, '/') == NULL)
        program = g_find_program_in_path (whole);
      yes = program != NULL ||
            (target.kind == LAUNCH_FILE && target.line == 0 &&
             g_file_test (target.target, G_FILE_TEST_IS_EXECUTABLE));
    }
  g_free (program);
  launch_target_clear (&target);
  g_free (whole);
  return yes;
}

gchar *
launch_command_clean (const gchar *text, GError **error)
{
  gchar **lines;
  gchar  *unix_text, *command;
  guint   i;

  unix_text = g_strstrip (g_strdup (text != NULL ? text : ""));
  if (*unix_text == '\0' || strlen (unix_text) > LAUNCH_COMMAND_MAX)
    {
      if (*unix_text == '\0')
        g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                     "Select a command, or put the cursor on its line.");
      else
        g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                     "The selection is too long for a command (more than "
                     "%d KiB): save it as a script, and run that.",
                     LAUNCH_COMMAND_MAX / 1024);
      g_free (unix_text);
      return NULL;
    }
  lines = g_regex_split_simple ("\r\n|\r|\n", unix_text, 0, 0);
  if (g_str_has_prefix (lines[0], "$ "))
    for (i = 0; lines[i] != NULL; i++)
      if (g_str_has_prefix (lines[i], "$ "))
        memmove (lines[i], lines[i] + 2, strlen (lines[i] + 2) + 1);
  command = g_strstrip (g_strjoinv ("\n", lines));
  g_strfreev (lines);
  g_free (unix_text);
  return command;
}

gchar *
launch_command_preview (const gchar *command)
{
  GString     *out = g_string_new (NULL);
  const gchar *p;
  gint         chars = 0, lines = 1;

  for (p = command; *p != '\0'; p = g_utf8_next_char (p))
    {
      gunichar     c = g_utf8_get_char (p);
      GUnicodeType type = g_unichar_type (c);

      if (chars++ == PREVIEW_CHARS || (c == '\n' && lines++ == PREVIEW_LINES))
        {
          g_string_append_printf (
              out, "\n… and %ld more characters, not shown here",
              g_utf8_strlen (p, -1));
          break;
        }
      if (c != '\n' && c != '\t' &&
          (type == G_UNICODE_CONTROL || type == G_UNICODE_FORMAT ||
           type == G_UNICODE_LINE_SEPARATOR ||
           type == G_UNICODE_PARAGRAPH_SEPARATOR))
        g_string_append_printf (out, "<U+%04X>", c);
      else
        g_string_append_unichar (out, c);
    }
  return g_string_free (out, FALSE);
}

gboolean
launch_shell_takes_pastes (const gchar *shell)
{
  gchar   *name = g_path_get_basename (shell);
  gboolean yes = g_str_equal (name, "zsh") || g_str_equal (name, "bash") ||
                 g_str_equal (name, "fish");

  g_free (name);
  return yes;
}

gboolean
launch_fits_prompt (const gchar *command, const gchar *shell)
{
  gchar   *preview = launch_command_preview (command);
  gboolean plain = g_str_equal (preview, command);

  g_free (preview);
  return plain && (strpbrk (command, "\n\t") == NULL ||
                   launch_shell_takes_pastes (shell));
}

gchar **
launch_terminal_argv (const gchar *command, const gchar *shell,
                      const gchar *folder,
                      gchar     *(*find) (const gchar *program))
{
  /* The desktop's own choice first; "option" is what comes before the
   * command to run. */
  static const struct {
    const gchar *program;
    const gchar *option;
  } terminals[] = {
    { "xdg-terminal-exec", NULL },
    { "gnome-terminal", "--" },
    { "konsole", "-e" },
    { "xfce4-terminal", "-x" },
    { "kitty", NULL },
    { "foot", NULL },
    { "alacritty", "-e" },
    { "x-terminal-emulator", "-e" },
    { "xterm", "-e" },
  };
  /* $1 folder, $2 shell, $3 command: never pasted into the script. The
   * shell is interactive, for the PATH and the aliases of its own file. A
   * Ctrl+C stops the command, not the wait after it. "set -m": zsh takes
   * the terminal for itself and ends without giving it back; with it sh
   * takes it back, or the wait would fail and the window close at once. The
   * wait is on EXIT: bash as sh ends there when Ctrl+C stops the command. */
  static const gchar script[] =
      "trap 'printf \"\\n[Exit status %d. Press Enter to close]\" $?; "
      "read -r _' EXIT; trap : INT; "
      "cd \"$1\" || exit; set -m; "
      "case ${2##*/} in "
      "zsh) \"$2\" -o interactivecomments -i -c \"$3\";; "
      "sh|dash) \"$2\" -c \"$3\";; "
      "*) \"$2\" -i -c \"$3\";; esac; exit $?";
  GPtrArray *argv;
  gchar     *program = NULL;
  gsize      i;

  for (i = 0; i < G_N_ELEMENTS (terminals) && program == NULL; i++)
    program = find (terminals[i].program);
  if (program == NULL)
    return NULL;
  argv = g_ptr_array_new ();
  g_ptr_array_add (argv, program);
  if (terminals[i - 1].option != NULL)
    g_ptr_array_add (argv, g_strdup (terminals[i - 1].option));
  g_ptr_array_add (argv, g_strdup ("/bin/sh"));
  g_ptr_array_add (argv, g_strdup ("-c"));
  g_ptr_array_add (argv, g_strdup (script));
  g_ptr_array_add (argv, g_strdup ("manzolo-notepad"));
  g_ptr_array_add (argv, g_strdup (folder != NULL ? folder
                                                  : g_get_home_dir ()));
  g_ptr_array_add (argv, g_strdup (shell));
  g_ptr_array_add (argv, g_strdup (command));
  g_ptr_array_add (argv, NULL);
  return (gchar **) g_ptr_array_free (argv, FALSE);
}
