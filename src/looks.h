/* looks.h - the colours the program can wear: an accent for the window, and
 * a page to go with it. */
#ifndef MANZOLO_NOTEPAD_LOOKS_H
#define MANZOLO_NOTEPAD_LOOKS_H

#include "palette.h"

typedef struct {
  const gchar *id;              /* in the settings */
  const gchar *label;
  guint32      accent;          /* 0xRRGGBB, white is read on it */
  guint32      column;          /* the column block: a colour far from it */
} Look;

/* The first, "cream", is the one the program comes with: it has no accent
 * (0), and the window is the desktop's. */
extern const Look  looks[];
extern const guint n_looks;

/* The one with this id; the first for NULL or one there is not. */
const Look *look_find (const gchar *id);

/* The page of a look: the light one, or the one of the dark theme. */
Palette look_palette (const Look *look, gboolean dark);

/* The colours of another look, but for those chosen by hand: `own` has a
 * bit for each, by its place in palette_entries[]. */
void look_change (Palette *palette, const Look *to, gboolean dark, guint own);
/* The colours of `palette` that are not the look's, as such bits. */
guint look_own_colors (const Palette *palette, const Look *look,
                       gboolean dark);

/* The style of the window, to be freed; NULL for the desktop's own. */
gchar *look_css (const Look *look);

#endif
