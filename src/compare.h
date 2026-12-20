/* compare.h - two documents side by side in one tab.
 *
 * Each side is a document as any other (typed in, saved, searched); the
 * tab holds both. While they are anchored, scrolling one scrolls the other
 * to the same line, and sideways by as much; the anchor is a toggle in the
 * bar above them. The window decides what happens to the documents: this
 * only shows them and keeps them in step.
 */
#ifndef MANZOLO_NOTEPAD_COMPARE_H
#define MANZOLO_NOTEPAD_COMPARE_H

#include "document.h"

typedef struct _Compare Compare;

typedef struct {
  /* The side the keyboard went to: it is now the one actions work on. */
  void (*active_changed) (Compare *compare, gpointer user_data);
  /* "Stop Comparing" in the bar: both documents to stay, apart. */
  void (*stop_requested) (Compare *compare, gpointer user_data);
  gpointer user_data;
} CompareCallbacks;

/* Puts the widgets of `left` and `right` side by side; they must not be in
 * a container. The left one starts active. */
Compare   *compare_new (Document *left, Document *right,
                        const CompareCallbacks *callbacks);
/* Takes the documents' widgets out again and frees the rest: the
 * documents are left as they were, outside any container. */
void       compare_free (Compare *compare);

GtkWidget *compare_get_widget (Compare *compare);

Document  *compare_get_left   (Compare *compare);
Document  *compare_get_right  (Compare *compare);
Document  *compare_get_active (Compare *compare);
void       compare_set_active (Compare *compare, Document *document);
/* The other side's document. */
Document  *compare_get_other  (Compare *compare, Document *document);

gboolean   compare_get_anchored (Compare *compare);
/* Anchored again, the right side catches up with the left. */
void       compare_set_anchored (Compare *compare, gboolean anchored);

/* The names above the two sides: to be called when a name changes. */
void       compare_update_names (Compare *compare);

/* For the tests: the line at the top of a side's view (1 = the first). */
gint       compare_top_line (Document *document);

#endif
