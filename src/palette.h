/* palette.h - the colours of the page, whatever the desktop's theme. */
#ifndef MANZOLO_NOTEPAD_PALETTE_H
#define MANZOLO_NOTEPAD_PALETTE_H

#include <glib.h>

/* Each colour is 0xRRGGBB. */
typedef struct {
  guint32 page, text;
  guint32 gutter, gutter_text, gutter_line;
  guint32 current_line;
  guint32 selection, selection_text;
  guint32 column, column_text;
} Palette;

/* The colours it comes with: a soft cream, not a glaring white; a grey
 * column of line numbers set apart by a line; a selection light enough to
 * read dark text on, and the column block in a colour of its own. */
#define PALETTE_DEFAULTS                                                      \
  {                                                                           \
    .page = 0xfbf8f0, .text = 0x2b2a27, .gutter = 0xefece4,                   \
    .gutter_text = 0x726e63, .gutter_line = 0xdcd7ca,                         \
    .current_line = 0xf3eddf, .selection = 0xb9d6f2,                          \
    .selection_text = 0x1b2733, .column = 0xf5cf86, .column_text = 0x2b2a27,  \
  }

/* One colour of the palette: its key in the settings, its name for people,
 * and where it is in the struct. */
typedef struct {
  const gchar *key;
  const gchar *label;
  gsize        offset;
} PaletteEntry;

extern const PaletteEntry palette_entries[];
extern const guint        palette_n_entries;

const Palette *palette_defaults (void);

/* The colour an entry names, read and written. */
guint32 palette_get (const Palette *palette, const PaletteEntry *entry);
void    palette_set (Palette *palette, const PaletteEntry *entry,
                     guint32 color);

/* Is its page a dark one, to be read in light letters? */
gboolean palette_is_dark (const Palette *palette);

/* "#rrggbb" (case ignored) to 0xRRGGBB; FALSE for anything else. */
gboolean palette_parse (const gchar *text, guint32 *color);

/* 0xRRGGBB to "#rrggbb"; free with g_free(). */
gchar *palette_format (guint32 color);

#endif
