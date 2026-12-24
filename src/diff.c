/* diff.c - see diff.h. */
#include "diff.h"

#include <string.h>

typedef struct {
  gchar **line;
  guint  *hash;
  gint    n;
} Lines;

static void
lines_split (Lines *l, const gchar *text)
{
  GPtrArray  *line = g_ptr_array_new ();
  GArray     *hash = g_array_new (FALSE, FALSE, sizeof (guint));

  while (text != NULL && *text != '\0')
    {
      const gchar *end = text + strcspn (text, "\r\n");
      gboolean     cr_alone;
      gchar       *one;
      guint        h;

      if (end[0] == '\r' && end[1] == '\n')
        end++;
      cr_alone = *end == '\r';
      one = g_strndup (text, end - text);
      /* The way it ends is told by the lowest bit. */
      h = g_str_hash (one) << 1 | (cr_alone ? 1 : 0);
      g_ptr_array_add (line, one);
      g_array_append_val (hash, h);
      text = *end != '\0' ? end + 1 : end;
    }
  l->n = (gint) line->len;
  g_ptr_array_add (line, NULL);
  l->line = (gchar **) g_ptr_array_free (line, FALSE);
  l->hash = (guint *) g_array_free (hash, FALSE);
}

static void
lines_clear (Lines *l)
{
  g_strfreev (l->line);
  g_free (l->hash);
}

static gboolean
same (const Lines *a, gint i, const Lines *b, gint j)
{
  return a->hash[i] == b->hash[j] && strcmp (a->line[i], b->line[j]) == 0;
}

/* The lines of each side the other does not have: fewer changes than these
 * cannot be. They are counted by their hash, so never too many. */
static guint
least_changes (const Lines *a, gint from_a, gint to_a,
               const Lines *b, gint from_b, gint to_b)
{
  GHashTable    *count = g_hash_table_new (NULL, NULL);
  GHashTableIter iter;
  gpointer       value;
  guint          least = 0;
  gint           i;

  for (i = from_a; i < to_a; i++)
    {
      gpointer key = GUINT_TO_POINTER (a->hash[i]);

      g_hash_table_insert (count, key, GINT_TO_POINTER (GPOINTER_TO_INT (
                                           g_hash_table_lookup (count, key)) + 1));
    }
  for (i = from_b; i < to_b; i++)
    {
      gpointer key = GUINT_TO_POINTER (b->hash[i]);

      g_hash_table_insert (count, key, GINT_TO_POINTER (GPOINTER_TO_INT (
                                           g_hash_table_lookup (count, key)) - 1));
    }
  g_hash_table_iter_init (&iter, count);
  while (g_hash_table_iter_next (&iter, NULL, &value))
    least += (guint) ABS (GPOINTER_TO_INT (value));
  g_hash_table_unref (count);
  return least;
}

typedef struct {
  DiffKind kind;
  gint     index;   /* in the old lines for SAME and REMOVED, else the new */
} Step;

/* The middle of the two texts, a[from_a, to_a) and b[from_b, to_b), as
 * steps appended to `steps`. FALSE if it takes more than `max` changes. */
static gboolean
myers (const Lines *a, gint from_a, gint to_a,
       const Lines *b, gint from_b, gint to_b,
       guint max, GArray *steps)
{
  gint       n = to_a - from_a, m = to_b - from_b;
  GPtrArray *trace = g_ptr_array_new_with_free_func (g_free);
  GArray    *back = g_array_new (FALSE, FALSE, sizeof (Step));
  gint      *prev = NULL;
  gint       d, found = -1, x, y, i;

  /* Too different: known before the long way, which would keep much. */
  if ((guint) (n + m) > max && least_changes (a, from_a, to_a, b, from_b,
                                              to_b) > max)
    n = m = -1;

  /* For each number of changes d, the furthest x reached on each
   * diagonal k = x - y. With d changes k is as odd as d: place (k + d) / 2,
   * d + 1 numbers, all kept to come back along them: d * d / 2 in all. */
  for (d = 0; n >= 0 && d <= n + m && (guint) d <= max && found < 0; d++)
    {
      gint *v = g_new0 (gint, d + 1);
      gint  k;

      for (k = -d; k <= d; k += 2)
        {
          if (d == 0)
            x = 0;
          else if (k == -d ||
                   (k != d && prev[(k + d) / 2 - 1] < prev[(k + d) / 2]))
            x = prev[(k + d) / 2];          /* down: a line added */
          else
            x = prev[(k + d) / 2 - 1] + 1;      /* right: a line removed */
          y = x - k;
          while (x < n && y < m && same (a, from_a + x, b, from_b + y))
            {
              x++;
              y++;
            }
          v[(k + d) / 2] = x;
          if (x >= n && y >= m)
            {
              found = d;
              break;
            }
        }
      g_ptr_array_add (trace, v);
      prev = v;
    }
  if (found < 0)
    {
      g_ptr_array_unref (trace);
      g_array_unref (back);
      return FALSE;
    }

  /* Back from the end, the way that was taken: steps in reverse. */
  x = n;
  y = m;
  for (d = found; d > 0; d--)
    {
      const gint *p = g_ptr_array_index (trace, d - 1);
      gint        k = x - y, prev_k, prev_x, prev_y;
      Step        step;

      if (k == -d || (k != d && p[(k + d) / 2 - 1] < p[(k + d) / 2]))
        prev_k = k + 1;
      else
        prev_k = k - 1;
      prev_x = p[(prev_k + d - 1) / 2];
      prev_y = prev_x - prev_k;
      while (x > prev_x && y > prev_y)
        {
          step.kind = DIFF_SAME;
          step.index = from_a + --x;
          y--;
          g_array_append_val (back, step);
        }
      if (prev_k == k + 1)
        {
          step.kind = DIFF_ADDED;
          step.index = from_b + --y;
        }
      else
        {
          step.kind = DIFF_REMOVED;
          step.index = from_a + --x;
        }
      g_array_append_val (back, step);
    }
  while (x > 0 && y > 0)
    {
      Step step = { DIFF_SAME, from_a + --x };

      y--;
      g_array_append_val (back, step);
    }
  for (i = (gint) back->len - 1; i >= 0; i--)
    g_array_append_val (steps, g_array_index (back, Step, i));

  g_ptr_array_unref (trace);
  g_array_unref (back);
  return TRUE;
}

static void
free_line (gpointer data)
{
  DiffLine *line = data;

  g_free (line->text);
  g_free (line);
}

GPtrArray *
diff_lines (const gchar *old_text, const gchar *new_text, guint max_changes)
{
  Lines      a, b;
  GArray    *steps = g_array_new (FALSE, FALSE, sizeof (Step));
  GPtrArray *out = NULL;
  gint       head = 0, tail = 0, i, old_line = 0, new_line = 0;
  guint      s;

  lines_split (&a, old_text);
  lines_split (&b, new_text);

  /* What both share at the start and at the end costs nothing. */
  while (head < a.n && head < b.n && same (&a, head, &b, head))
    head++;
  while (tail < a.n - head && tail < b.n - head &&
         same (&a, a.n - 1 - tail, &b, b.n - 1 - tail))
    tail++;

  for (i = 0; i < head; i++)
    {
      Step step = { DIFF_SAME, i };

      g_array_append_val (steps, step);
    }
  if (!myers (&a, head, a.n - tail, &b, head, b.n - tail, max_changes,
              steps))
    goto out;
  for (i = a.n - tail; i < a.n; i++)
    {
      Step step = { DIFF_SAME, i };

      g_array_append_val (steps, step);
    }

  /* In each run of changes, the lines removed first, then those added in
   * their place: how a reader expects them. */
  for (s = 0; s < steps->len;)
    {
      guint end = s, k, w;
      Step *run;

      while (end < steps->len &&
             g_array_index (steps, Step, end).kind != DIFF_SAME)
        end++;
      if (end == s)
        {
          s++;
          continue;
        }
      run = g_memdup2 (&g_array_index (steps, Step, s),
                       (end - s) * sizeof (Step));
      w = s;
      for (k = 0; k < end - s; k++)
        if (run[k].kind == DIFF_REMOVED)
          g_array_index (steps, Step, w++) = run[k];
      for (k = 0; k < end - s; k++)
        if (run[k].kind == DIFF_ADDED)
          g_array_index (steps, Step, w++) = run[k];
      g_free (run);
      s = end;
    }

  out = g_ptr_array_new_with_free_func (free_line);
  for (s = 0; s < steps->len; s++)
    {
      const Step *step = &g_array_index (steps, Step, s);
      DiffLine   *line = g_new0 (DiffLine, 1);

      line->kind = step->kind;
      if (step->kind != DIFF_ADDED)
        line->old_line = ++old_line;
      if (step->kind != DIFF_REMOVED)
        line->new_line = ++new_line;
      line->text = g_strdup (step->kind == DIFF_ADDED ? b.line[step->index]
                                                      : a.line[step->index]);
      g_ptr_array_add (out, line);
    }

out:
  g_array_unref (steps);
  lines_clear (&a);
  lines_clear (&b);
  return out;
}

void
diff_count (const GPtrArray *lines, guint *removed, guint *added)
{
  guint i;

  *removed = 0;
  *added = 0;
  for (i = 0; i < lines->len; i++)
    {
      const DiffLine *line = g_ptr_array_index (lines, i);

      if (line->kind == DIFF_REMOVED)
        (*removed)++;
      else if (line->kind == DIFF_ADDED)
        (*added)++;
    }
}
