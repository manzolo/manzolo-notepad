/* launch.h - Tools > Open Selection and Run Selection in Terminal: what a
 * piece of text leads to, and the command line that runs it. Nothing here
 * needs a display, and nothing here starts a program. */
#ifndef MANZOLO_NOTEPAD_LAUNCH_H
#define MANZOLO_NOTEPAD_LAUNCH_H

#include <glib.h>

/* The longest command run, in bytes: it travels as one argument. */
#define LAUNCH_COMMAND_MAX (32 * 1024)

typedef enum {
  LAUNCH_NOTHING,
  LAUNCH_URI,         /* a web address, or an e-mail one as mailto: */
  LAUNCH_FILE,        /* a file that exists */
  LAUNCH_FOLDER       /* a folder that exists */
} LaunchKind;

typedef struct {
  LaunchKind  kind;
  gchar      *target;       /* the address, or the absolute path */
  gint        line, column; /* of a file as "main.c:12:5"; 0 if not said */
} LaunchTarget;

/* What `text` leads to. Quotes, brackets and the punctuation of a sentence
 * around it do not count; the first web address inside a longer text is
 * found too. Only http, https, ftp and mailto: any other scheme could start
 * a program with what the text says. Relative paths start from `folder`
 * (NULL: only absolute ones and those from ~). */
void launch_target_parse (const gchar  *text,
                          const gchar  *folder,
                          LaunchTarget *target);
void launch_target_clear (LaunchTarget *target);

/* The word at character `offset` of `line`, from space to space; NULL if
 * there is a space, or nothing. */
gchar *launch_word_at (const gchar *line, gint offset);

/* Could `text` be a command? Not when it is only an address, a folder or a
 * file that cannot be run: those are opened. "curl https://…" is one. */
gboolean launch_is_command (const gchar *text, const gchar *folder);

/* The command in `text` as it will run: Unix line breaks, no space around,
 * and without the "$ " of a prompt copied with it. NULL and `error` if
 * there is none, or it is too long. */
gchar *launch_command_clean (const gchar *text, GError **error);

/* The command as shown before running it: characters that do not show, or
 * that change the order of the others, as <U+202E>, and a long one cut,
 * saying how much is missing. */
gchar *launch_command_preview (const gchar *command);

/* Does this shell know the marks around a pasted text, so that its line
 * breaks do not run anything? */
gboolean launch_shell_takes_pastes (const gchar *shell);

/* Can `command` be written at the prompt of `shell` for the user to read
 * and confirm with Enter? Not if part of it would not be seen there (see
 * launch_command_preview()), nor if a line break or a tab in it would act
 * as a key. */
gboolean launch_fits_prompt (const gchar *command, const gchar *shell);

/* The command line that opens a terminal, runs `command` there with `shell`
 * in `folder` (NULL: the home folder), and waits for Enter before closing.
 * `find` looks a program up, as g_find_program_in_path() does. NULL if no
 * terminal is found. Free with g_strfreev(). */
gchar **launch_terminal_argv (const gchar *command,
                              const gchar *shell,
                              const gchar *folder,
                              gchar     *(*find) (const gchar *program));

#endif
