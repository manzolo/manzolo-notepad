/* diff.h - what changed between two texts, line by line.
 *
 * Myers' algorithm: the shortest list of lines removed and added that
 * turns the old text into the new one. The lines both texts share at the
 * start and at the end are set aside first, so that a small change in a
 * long text costs little. A line is what comes before a '\n' (a '\r'
 * before it is part of the line) or before a '\r' alone, and two lines that
 * end in a different way are different; a text that ends with a line break
 * has no empty last line.
 */
#ifndef MANZOLO_NOTEPAD_DIFF_H
#define MANZOLO_NOTEPAD_DIFF_H

#include <glib.h>

typedef enum {
  DIFF_SAME,
  DIFF_REMOVED,     /* in the old text only */
  DIFF_ADDED        /* in the new text only */
} DiffKind;

typedef struct {
  DiffKind kind;
  gint     old_line;  /* 1 = the first; 0 for an added line */
  gint     new_line;  /* 1 = the first; 0 for a removed line */
  gchar   *text;      /* without its '\n' or its '\r' alone */
} DiffLine;

/* Every line of both texts, in order: the same ones once, a removed one
 * before the added ones that take its place. NULL when more than
 * `max_changes` lines would be removed and added (the texts are too
 * different to show). Free with g_ptr_array_unref(). */
GPtrArray *diff_lines (const gchar *old_text, const gchar *new_text,
                       guint max_changes);

/* How many lines of `lines` are removed and added. */
void diff_count (const GPtrArray *lines, guint *removed, guint *added);

#endif
