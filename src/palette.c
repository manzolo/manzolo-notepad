/* palette.c - the colours of the page. */
#include "palette.h"

#include <string.h>

const PaletteEntry palette_entries[] = {
  { "page", "Page", G_STRUCT_OFFSET (Palette, page) },
  { "text", "Text", G_STRUCT_OFFSET (Palette, text) },
  { "current-line", "Current line", G_STRUCT_OFFSET (Palette, current_line) },
  { "selection", "Selection", G_STRUCT_OFFSET (Palette, selection) },
  { "selection-text", "Selected text",
    G_STRUCT_OFFSET (Palette, selection_text) },
  { "column", "Column block", G_STRUCT_OFFSET (Palette, column) },
  { "column-text", "Column block text",
    G_STRUCT_OFFSET (Palette, column_text) },
  { "gutter", "Line numbers background", G_STRUCT_OFFSET (Palette, gutter) },
  { "gutter-text", "Line numbers", G_STRUCT_OFFSET (Palette, gutter_text) },
  { "gutter-line", "Line numbers border",
    G_STRUCT_OFFSET (Palette, gutter_line) },
};

const guint palette_n_entries = G_N_ELEMENTS (palette_entries);

const Palette *
palette_defaults (void)
{
  static const Palette defaults = PALETTE_DEFAULTS;

  return &defaults;
}

guint32
palette_get (const Palette *palette, const PaletteEntry *entry)
{
  return G_STRUCT_MEMBER (guint32, palette, entry->offset);
}

void
palette_set (Palette *palette, const PaletteEntry *entry, guint32 color)
{
  G_STRUCT_MEMBER (guint32, palette, entry->offset) = color & 0xffffff;
}

gboolean
palette_is_dark (const Palette *palette)
{
  guint32 page = palette->page;

  return (page >> 16 & 0xff) * 299 + (page >> 8 & 0xff) * 587 +
             (page & 0xff) * 114 < 128 * 1000;
}

gboolean
palette_parse (const gchar *text, guint32 *color)
{
  guint32 value = 0;
  gint    i;

  if (text == NULL || strlen (text) != 7 || text[0] != '#')
    return FALSE;
  for (i = 1; i < 7; i++)
    {
      gint digit = g_ascii_xdigit_value (text[i]);

      if (digit < 0)
        return FALSE;
      value = value << 4 | (guint32) digit;
    }
  *color = value;
  return TRUE;
}

gchar *
palette_format (guint32 color)
{
  return g_strdup_printf ("#%06x", color & 0xffffff);
}
