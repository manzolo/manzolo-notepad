/* test-launch.c - Open Selection and Run Selection: what a text leads to,
 * and the command line made of it. No display needed, no terminal opened. */
#define _GNU_SOURCE             /* posix_openpt() */
#include <string.h>
#include <gio/gio.h>
#include <glib/gstdio.h>
#include "launch.h"
#ifdef G_OS_UNIX
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdlib.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

static gchar *folder;

static void
check (const gchar *text, LaunchKind kind, const gchar *expected, gint line,
       gint column)
{
  LaunchTarget t;

  launch_target_parse (text, folder, &t);
  if (t.kind != kind)
    g_error ("«%s»: kind %d, not %d", text, t.kind, kind);
  g_assert_cmpstr (t.target, ==, expected);
  g_assert_cmpint (t.line, ==, line);
  g_assert_cmpint (t.column, ==, column);
  launch_target_clear (&t);
}

static void
check_uri (const gchar *text, const gchar *expected)
{
  check (text, LAUNCH_URI, expected, 0, 0);
}

static void
test_addresses (void)
{
  check_uri ("https://example.org/a?b=c&d=%20#e",
             "https://example.org/a?b=c&d=%20#e");
  check_uri ("  HTTP://example.org\n", "HTTP://example.org");
  check_uri ("www.example.org", "https://www.example.org");
  check_uri ("See https://example.org/page.", "https://example.org/page");
  check_uri ("(https://example.org/a)", "https://example.org/a");
  check_uri ("https://example.org/a_(b)", "https://example.org/a_(b)");
  check_uri ("[text](https://example.org/x),", "https://example.org/x");
  check_uri ("href=\"https://example.org/x\">", "https://example.org/x");
  check_uri ("<someone@example.org>,", "mailto:someone@example.org");
  check_uri ("mailto:someone@example.org", "mailto:someone@example.org");

  check ("", LAUNCH_NOTHING, NULL, 0, 0);
  check (NULL, LAUNCH_NOTHING, NULL, 0, 0);
  check ("just words", LAUNCH_NOTHING, NULL, 0, 0);
  check ("http://", LAUNCH_NOTHING, NULL, 0, 0);
  /* Schemes that could start a program. */
  check ("javascript:alert(1)", LAUNCH_NOTHING, NULL, 0, 0);
  check ("vscode://file/x", LAUNCH_NOTHING, NULL, 0, 0);
  check ("file://elsewhere/etc", LAUNCH_NOTHING, NULL, 0, 0);
}

static void
test_paths (void)
{
  gchar *file = g_build_filename (folder, "main.c", NULL);
  gchar *spaced = g_build_filename (folder, "two words.txt", NULL);
  gchar *sub = g_build_filename (folder, "sub", NULL);
  gchar *uri = g_filename_to_uri (file, NULL, NULL);
  gchar *with_line = g_strconcat (file, ":7", NULL);
  LaunchTarget t;

  g_assert_true (g_file_set_contents (file, "x\n", -1, NULL));
  g_assert_true (g_file_set_contents (spaced, "x\n", -1, NULL));
  g_assert_cmpint (g_mkdir (sub, 0700), ==, 0);

  check (file, LAUNCH_FILE, file, 0, 0);
  check (uri, LAUNCH_FILE, file, 0, 0);
  check (with_line, LAUNCH_FILE, file, 7, 1);
  check ("main.c", LAUNCH_FILE, file, 0, 0);
  check ("\"main.c\",", LAUNCH_FILE, file, 0, 0);
  check ("main.c:12:5:", LAUNCH_FILE, file, 12, 5);
  check ("main.c:12:5: error: no", LAUNCH_FILE, file, 12, 5);
  check ("two words.txt", LAUNCH_FILE, spaced, 0, 0);
  check ("sub", LAUNCH_FOLDER, sub, 0, 0);
  check ("missing.c:3", LAUNCH_NOTHING, NULL, 0, 0);
  check ("main.c\nmain.c", LAUNCH_NOTHING, NULL, 0, 0);

  launch_target_parse ("main.c", NULL, &t);     /* a document with no file */
  g_assert_cmpint (t.kind, ==, LAUNCH_NOTHING);
  launch_target_parse ("~", NULL, &t);
  g_assert_cmpint (t.kind, ==, LAUNCH_FOLDER);
  launch_target_clear (&t);

  g_remove (file);
  g_remove (spaced);
  g_rmdir (sub);
  g_free (file);
  g_free (spaced);
  g_free (sub);
  g_free (uri);
  g_free (with_line);
}

static void
check_word (const gchar *line, gint offset, const gchar *expected)
{
  gchar *word = launch_word_at (line, offset);

  g_assert_cmpstr (word, ==, expected);
  g_free (word);
}

static void
test_word (void)
{
  check_word ("è qui: a.c", 0, "è");
  check_word ("è qui: a.c", 8, "a.c");
  check_word ("è qui: a.c", 10, "a.c");         /* just after it */
  check_word ("a  b", 2, NULL);
  check_word ("", 0, NULL);
  check_word ("a", 9, NULL);
}

static void
check_command (const gchar *text, const gchar *expected)
{
  GError *error = NULL;
  gchar  *command = launch_command_clean (text, &error);

  g_assert_no_error (error);
  g_assert_cmpstr (command, ==, expected);
  g_free (command);
}

static void
test_command (void)
{
  GError *error = NULL;
  gchar  *text;

  check_command ("  ls -l\r\n", "ls -l");
  check_command ("a\r\nb\rc", "a\nb\nc");
  check_command ("$ cd x\n$ make\nout", "cd x\nmake\nout");
  check_command ("$HOME/run", "$HOME/run");
  g_assert_null (launch_command_clean (" \n", &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT);
  g_clear_error (&error);
  text = g_strnfill (LAUNCH_COMMAND_MAX + 1, 'x');
  g_assert_null (launch_command_clean (text, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT);
  g_clear_error (&error);
  g_free (text);

  text = launch_command_preview ("a\tb\nè \xE2\x80\xAE\x1b");
  g_assert_cmpstr (text, ==, "a\tb\nè <U+202E><U+001B>");
  g_free (text);
  {
    gchar *lines = g_strnfill (20, '\n');

    text = launch_command_preview (lines);
    g_assert_nonnull (strstr (text, "… and 6 more characters"));
    g_free (text);
    g_free (lines);
  }
}

#ifdef G_OS_UNIX
static void
test_is_command (void)
{
  gchar *file = g_build_filename (folder, "script", NULL);

  g_assert_true (g_file_set_contents (file, "x\n", -1, NULL));
  g_assert_true (launch_is_command ("ls -l", folder));
  g_assert_true (launch_is_command ("curl https://example.org", folder));
  g_assert_true (launch_is_command ("$ make", folder));
  g_assert_false (launch_is_command ("https://example.org/a", folder));
  g_assert_false (launch_is_command (" www.example.org\n", folder));
  g_assert_false (launch_is_command ("someone@example.org", folder));
  g_assert_false (launch_is_command (folder, folder));
  g_assert_false (launch_is_command ("./script", folder));
  g_assert_false (launch_is_command (" ", folder));
  g_assert_false (launch_is_command (NULL, folder));
  g_assert_cmpint (g_chmod (file, 0700), ==, 0);
  g_assert_true (launch_is_command ("./script", folder));
  g_assert_true (launch_is_command ("./script --all", folder));
  g_remove (file);
  g_free (file);
}
#endif

static const gchar *installed;

static gchar *
fake_find (const gchar *program)
{
  return g_strcmp0 (program, installed) == 0
             ? g_strconcat ("/usr/bin/", program, NULL) : NULL;
}

static void
test_terminal (void)
{
  gchar **argv;

  installed = NULL;
  g_assert_null (launch_terminal_argv ("ls", "/bin/sh", NULL, fake_find));
  installed = "konsole";
  argv = launch_terminal_argv ("ls", "/bin/sh", "/tmp", fake_find);
  g_assert_cmpstr (argv[0], ==, "/usr/bin/konsole");
  g_assert_cmpstr (argv[1], ==, "-e");
  g_assert_cmpstr (argv[2], ==, "/bin/sh");
  g_strfreev (argv);

#ifdef G_OS_UNIX
  {
    /* What the terminal would run, run here: quotes and "$" get to the
     * shell as written, in the folder asked for. */
    GError *error = NULL;
    gchar  *out = NULL, *expected;
    gint    status;

    installed = "xdg-terminal-exec";
    argv = launch_terminal_argv ("x='a \"b\"'\necho \"$x\" # end\npwd\n(exit 3)",
                                 "/bin/sh", folder, fake_find);
    g_assert_cmpstr (argv[1], ==, "/bin/sh");
    g_spawn_sync (NULL, argv + 1, NULL,
                  G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, &out, NULL, &status,
                  &error);
    g_assert_no_error (error);
    expected = g_strdup_printf ("a \"b\"\n%s\n\n[Exit status 3.", folder);
    if (strstr (out, expected) == NULL)
      g_error ("«%s» lacks «%s»", out, expected);
    g_free (expected);
    g_free (out);
    g_strfreev (argv);
  }
#endif
}

#ifdef G_OS_UNIX
static void
test_prompt (void)
{
  g_assert_true (launch_fits_prompt ("ls -l", "/bin/sh"));
  g_assert_true (launch_fits_prompt ("perché è così", "/usr/bin/zsh"));
  /* A line break is a key for a shell that does not know pastes. */
  g_assert_false (launch_fits_prompt ("ls\npwd", "/bin/sh"));
  g_assert_false (launch_fits_prompt ("ls\t-l", "/bin/dash"));
  g_assert_true (launch_fits_prompt ("ls\npwd", "/usr/bin/zsh"));
  g_assert_true (launch_fits_prompt ("ls\t-l", "/bin/bash"));
  /* What would not be seen, or would end the paste early. */
  g_assert_false (launch_fits_prompt ("ls\033[201~\nrm x", "/bin/zsh"));
  g_assert_false (launch_fits_prompt ("ls \342\200\256x", "/bin/zsh"));
  g_assert_false (launch_fits_prompt ("ls\rpwd", "/bin/zsh"));
}

/* On a terminal of its own, as in the window: when the command ends, what
 * it said must stay there until Enter. */
static void
check_waits (const gchar *shell, const gchar *command)
{
  gchar  **argv;
  GString *out = g_string_new (NULL);
  gint     master = posix_openpt (O_RDWR | O_NOCTTY), status, i;
  pid_t    pid;

  installed = "xdg-terminal-exec";
  argv = launch_terminal_argv (command, shell, folder, fake_find);
  g_assert_cmpint (master, >=, 0);
  g_assert_cmpint (grantpt (master), ==, 0);
  g_assert_cmpint (unlockpt (master), ==, 0);
  pid = fork ();
  g_assert_cmpint (pid, >=, 0);
  if (pid == 0)
    {
      gint slave;

      setsid ();
      slave = open (ptsname (master), O_RDWR);
      ioctl (slave, TIOCSCTTY, 0);
      dup2 (slave, 0);
      dup2 (slave, 1);
      dup2 (slave, 2);
      close (master);
      execv (argv[1], argv + 1);
      _exit (127);
    }
  for (i = 0; i < 100 && strstr (out->str, "Press Enter") == NULL; i++)
    {
      struct pollfd p = { master, POLLIN, 0 };
      gchar         part[512];
      gssize        n;

      if (poll (&p, 1, 100) <= 0)
        continue;
      n = read (master, part, sizeof part);
      if (n <= 0)
        break;
      g_string_append_len (out, part, n);
    }
  if (strstr (out->str, "Exit status 1.") == NULL)
    g_error ("%s: «%s»", shell, out->str);
  g_usleep (300000);
  if (waitpid (pid, &status, WNOHANG) != 0)
    g_error ("%s: closed without waiting for Enter", shell);
  g_assert_cmpint (write (master, "\n", 1), ==, 1);
  for (i = 0; i < 50 && waitpid (pid, &status, WNOHANG) == 0; i++)
    g_usleep (100000);
  if (i == 50)
    {
      kill (pid, SIGKILL);
      g_error ("%s: Enter did not close it", shell);
    }
  close (master);
  g_string_free (out, TRUE);
  g_strfreev (argv);
}

static void
test_waits (void)
{
  static const gchar *const shells[] = { "sh", "bash", "zsh" };
  gsize i;

  for (i = 0; i < G_N_ELEMENTS (shells); i++)
    {
      gchar *shell = g_find_program_in_path (shells[i]);

      if (shell != NULL)
        check_waits (shell, "env false");
      g_free (shell);
    }
}
#endif

int
main (int argc, char **argv)
{
  gint result;

  g_test_init (&argc, &argv, NULL);
  folder = g_dir_make_tmp ("notepad-launch-XXXXXX", NULL);
  g_test_add_func ("/launch/addresses", test_addresses);
  g_test_add_func ("/launch/paths", test_paths);
  g_test_add_func ("/launch/word", test_word);
  g_test_add_func ("/launch/command", test_command);
  g_test_add_func ("/launch/terminal", test_terminal);
#ifdef G_OS_UNIX
  g_test_add_func ("/launch/prompt", test_prompt);
  g_test_add_func ("/launch/is-command", test_is_command);
  g_test_add_func ("/launch/waits", test_waits);
#endif
  result = g_test_run ();
  g_rmdir (folder);
  g_free (folder);
  return result;
}
