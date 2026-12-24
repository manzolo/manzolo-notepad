/* test-diff.c - known pairs of texts in, the expected lines out; and
 * random ones, checked against both texts and against the least number
 * of changes, counted another way. */
#include <string.h>

#include "diff.h"

/* `expected`: one character per line, '=' same, '-' removed, '+' added,
 * then the text after a space: "= a", "- b", "+ B". */
static void
assert_diff (const gchar *old_text, const gchar *new_text,
             const gchar *const *expected)
{
  GPtrArray *lines = diff_lines (old_text, new_text, 1000);
  guint      i;

  g_assert_nonnull (lines);
  g_assert_cmpuint (lines->len, ==, g_strv_length ((gchar **) expected));
  for (i = 0; i < lines->len; i++)
    {
      const DiffLine *line = g_ptr_array_index (lines, i);
      gchar          *got = g_strdup_printf (
          "%c %s",
          line->kind == DIFF_SAME ? '=' : line->kind == DIFF_REMOVED ? '-'
                                                                     : '+',
          line->text);

      g_assert_cmpstr (got, ==, expected[i]);
      g_free (got);
    }
  g_ptr_array_unref (lines);
}

static void
test_same (void)
{
  const gchar *const expected[] = { "= a", "= b", NULL };
  GPtrArray         *lines = diff_lines ("a\nb\n", "a\nb\n", 0);
  guint              removed, added;

  assert_diff ("a\nb\n", "a\nb\n", expected);
  /* No change at all fits in no changes. */
  g_assert_nonnull (lines);
  diff_count (lines, &removed, &added);
  g_assert_cmpuint (removed, ==, 0);
  g_assert_cmpuint (added, ==, 0);
  g_ptr_array_unref (lines);
}

/* The lines of the old Macs, and line ends that differ. */
static void
test_line_ends (void)
{
  const gchar *const cr[] = { "= a", "- b", "+ c", NULL };
  const gchar *const converted[] = { "- a", "+ a\r", NULL };
  const gchar *const to_unix[] = { "- a", "+ a", NULL };

  assert_diff ("a\rb\r", "a\rc\r", cr);
  assert_diff ("a\r", "a\r\n", converted);
  assert_diff ("a\r", "a\n", to_unix);
}

/* Nothing in common, and more than may be shown: said at once. With the
 * long way it took a hundred megabytes. */
static void
test_nothing_in_common (void)
{
  GString   *a = g_string_new (NULL), *b = g_string_new (NULL);
  GPtrArray *lines;
  gint       i;

  for (i = 0; i < 200000; i++)
    {
      g_string_append_printf (a, "old %d\n", i);
      g_string_append_printf (b, "new %d\n", i);
    }
  g_test_timer_start ();
  g_assert_null (diff_lines (a->str, b->str, 50000));
  g_assert_cmpfloat (g_test_timer_elapsed (), <, 2.0);
  /* The same lines in another order are not counted as missing. */
  lines = diff_lines ("a\nb\nc\n", "c\na\nb\n", 2);
  g_assert_nonnull (lines);
  g_ptr_array_unref (lines);
  g_string_free (a, TRUE);
  g_string_free (b, TRUE);
}

static void
test_changed_line (void)
{
  const gchar *const expected[] = { "= a", "- b", "+ B", "= c", NULL };
  GPtrArray         *lines = diff_lines ("a\nb\nc\n", "a\nB\nc\n", 10);
  const DiffLine    *line;

  assert_diff ("a\nb\nc\n", "a\nB\nc\n", expected);
  /* The numbers of the lines, in each text. */
  line = g_ptr_array_index (lines, 1);
  g_assert_cmpint (line->old_line, ==, 2);
  g_assert_cmpint (line->new_line, ==, 0);
  line = g_ptr_array_index (lines, 2);
  g_assert_cmpint (line->old_line, ==, 0);
  g_assert_cmpint (line->new_line, ==, 2);
  line = g_ptr_array_index (lines, 3);
  g_assert_cmpint (line->old_line, ==, 3);
  g_assert_cmpint (line->new_line, ==, 3);
  g_ptr_array_unref (lines);
}

static void
test_ends (void)
{
  const gchar *const at_start[] = { "+ new", "= a", "= b", NULL };
  const gchar *const at_end[] = { "= a", "- b", NULL };
  const gchar *const from_nothing[] = { "+ a", "+ b", NULL };
  const gchar *const to_nothing[] = { "- a", NULL };
  const gchar *const two_blocks[] = { "- x", "+ X", "= a", "= b", "- y",
                                      "+ Y", "+ Z", NULL };

  assert_diff ("a\nb\n", "new\na\nb\n", at_start);
  assert_diff ("a\nb\n", "a\n", at_end);
  assert_diff ("", "a\nb\n", from_nothing);
  assert_diff ("a\n", "", to_nothing);
  assert_diff ("x\na\nb\ny\n", "X\na\nb\nY\nZ\n", two_blocks);
}

static void
test_line_endings (void)
{
  /* A '\r' is part of its line: a file turned to Windows endings has
   * every line changed. */
  const gchar *const crlf[] = { "- a", "+ a\r", NULL };
  /* The last line without its '\n' is the same line. */
  const gchar *const no_newline[] = { "= a", "= b", NULL };

  assert_diff ("a\n", "a\r\n", crlf);
  assert_diff ("a\nb", "a\nb\n", no_newline);
}

static void
test_too_different (void)
{
  /* Four lines out, four in: eight changes. */
  GPtrArray *lines;

  g_assert_null (diff_lines ("a\nb\nc\nd\n", "1\n2\n3\n4\n", 7));
  lines = diff_lines ("a\nb\nc\nd\n", "1\n2\n3\n4\n", 8);
  g_assert_nonnull (lines);
  g_ptr_array_unref (lines);
}

/* The longest common subsequence of two lists of lines, the slow sure
 * way: the least changes are n + m - 2 * that. */
static guint
lcs (gchar **a, guint n, gchar **b, guint m)
{
  guint *row = g_new0 (guint, (n + 1) * (m + 1)), i, j, result;

  for (i = 1; i <= n; i++)
    for (j = 1; j <= m; j++)
      row[i * (m + 1) + j] =
          strcmp (a[i - 1], b[j - 1]) == 0
              ? row[(i - 1) * (m + 1) + j - 1] + 1
              : MAX (row[(i - 1) * (m + 1) + j], row[i * (m + 1) + j - 1]);
  result = row[n * (m + 1) + m];
  g_free (row);
  return result;
}

static void
test_random (void)
{
  GRand *rand = g_rand_new_with_seed (20261220);
  gint   round;

  for (round = 0; round < 400; round++)
    {
      GString   *old_text = g_string_new (NULL), *new_text = g_string_new (NULL);
      GString   *back_old = g_string_new (NULL), *back_new = g_string_new (NULL);
      gint       n = g_rand_int_range (rand, 0, 25);
      gint       m = g_rand_int_range (rand, 0, 25), i;
      gchar    **a, **b;
      GPtrArray *lines;
      guint      removed, added;

      /* Few different lines, so that many of them match. */
      for (i = 0; i < n; i++)
        g_string_append_printf (old_text, "%c\n",
                                'a' + g_rand_int_range (rand, 0, 4));
      for (i = 0; i < m; i++)
        g_string_append_printf (new_text, "%c\n",
                                'a' + g_rand_int_range (rand, 0, 4));
      lines = diff_lines (old_text->str, new_text->str, 1000);
      g_assert_nonnull (lines);

      /* Both texts come back out of it. */
      for (i = 0; i < (gint) lines->len; i++)
        {
          const DiffLine *line = g_ptr_array_index (lines, i);

          if (line->kind != DIFF_ADDED)
            g_string_append_printf (back_old, "%s\n", line->text);
          if (line->kind != DIFF_REMOVED)
            g_string_append_printf (back_new, "%s\n", line->text);
        }
      g_assert_cmpstr (back_old->str, ==, old_text->str);
      g_assert_cmpstr (back_new->str, ==, new_text->str);

      /* With the least changes. */
      a = g_strsplit (old_text->str, "\n", -1);
      b = g_strsplit (new_text->str, "\n", -1);
      diff_count (lines, &removed, &added);
      g_assert_cmpuint (removed + added, ==,
                        n + m - 2 * lcs (a, n, b, m));

      g_strfreev (a);
      g_strfreev (b);
      g_ptr_array_unref (lines);
      g_string_free (old_text, TRUE);
      g_string_free (new_text, TRUE);
      g_string_free (back_old, TRUE);
      g_string_free (back_new, TRUE);
    }
  g_rand_free (rand);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/diff/same", test_same);
  g_test_add_func ("/diff/changed-line", test_changed_line);
  g_test_add_func ("/diff/ends", test_ends);
  g_test_add_func ("/diff/line-endings", test_line_endings);
  g_test_add_func ("/diff/too-different", test_too_different);
  g_test_add_func ("/diff/random", test_random);
  g_test_add_func ("/diff/line-ends", test_line_ends);
  g_test_add_func ("/diff/nothing-in-common", test_nothing_in_common);
  return g_test_run ();
}
