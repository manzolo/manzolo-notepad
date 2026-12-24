/* looks.c - the colours the program can wear. See looks.h. */
#include "looks.h"

/* The same names and accents as Manzolo Commander. */
const Look looks[] = {
  { "cream", "_Cream", 0, 0 },
  { "indigo", "_Indigo", 0x5b62c9, 0xf5cf86 },
  { "ocean", "_Ocean", 0x2f7592, 0xf5cf86 },
  { "sage", "_Sage", 0x4d7a5c, 0xf5cf86 },
  { "honey", "_Honey", 0x8c6a24, 0xa9cfe6 },
  { "terracotta", "_Terracotta", 0xb0573a, 0xa9cfe6 },
  { "rose", "_Rose", 0xab5070, 0xa9cfe6 },
  { "slate", "S_late", 0x5a6b7b, 0xf5cf86 },
};

const guint n_looks = G_N_ELEMENTS (looks);

const Look *
look_find (const gchar *id)
{
  guint i;

  for (i = 0; i < n_looks; i++)
    if (g_strcmp0 (id, looks[i].id) == 0)
      return &looks[i];
  return &looks[0];
}

/* `percent` of `colour`, the rest of `ground`. */
static guint32
mix (guint32 ground, guint32 colour, guint percent)
{
  guint32 mixed = 0;
  gint    shift;

  for (shift = 16; shift >= 0; shift -= 8)
    mixed |= (((ground >> shift & 0xff) * (100 - percent) +
               (colour >> shift & 0xff) * percent + 50) / 100) << shift;
  return mixed;
}

static Palette
dark_palette (const Look *look)
{
  static const Palette warm = {
    .page = 0x23211d, .text = 0xe6e1d5, .gutter = 0x2d2a25,
    .gutter_text = 0x9f998b, .gutter_line = 0x403c34,
    .current_line = 0x302d27, .selection = 0x36536e,
    .selection_text = 0xf7f4ea, .column = 0x7a5a20, .column_text = 0xfffaf0,
  };
  const guint32 ground = 0x1b1c1e;
  Palette       p;

  if (look->accent == 0)
    return warm;
  p.page = mix (ground, look->accent, 8);
  p.text = 0xe6e6e6;
  p.current_line = mix (ground, look->accent, 20);
  p.gutter = mix (ground, look->accent, 17);
  p.gutter_line = mix (ground, look->accent, 38);
  p.gutter_text = mix (look->accent, 0xffffff, 55);
  p.selection = mix (ground, look->accent, 65);
  p.selection_text = 0xffffff;
  p.column = mix (look->column, 0x000000, 55);
  p.column_text = 0xffffff;
  return p;
}

Palette
look_palette (const Look *look, gboolean dark)
{
  Palette p = *palette_defaults ();

  if (dark)
    return dark_palette (look);

  if (look->accent == 0)
    return p;
  p.page = mix (0xffffff, look->accent, 4);
  p.current_line = mix (0xffffff, look->accent, 11);
  p.gutter = mix (0xffffff, look->accent, 13);
  p.gutter_line = mix (0xffffff, look->accent, 28);
  p.gutter_text = mix (look->accent, 0x202020, 35);
  p.selection = mix (0xffffff, look->accent, 38);
  p.selection_text = mix (look->accent, 0x000000, 85);
  p.text = 0x2a2a2a;
  p.column = look->column;
  p.column_text = 0x2a2a2a;
  return p;
}

void
look_change (Palette *palette, const Look *to, gboolean dark, guint own)
{
  Palette after = look_palette (to, dark);
  guint   i;

  for (i = 0; i < palette_n_entries; i++)
    if ((own & 1u << i) == 0)
      palette_set (palette, &palette_entries[i],
                   palette_get (&after, &palette_entries[i]));
}

guint
look_own_colors (const Palette *palette, const Look *look, gboolean dark)
{
  Palette its = look_palette (look, dark);
  guint   i, own = 0;

  for (i = 0; i < palette_n_entries; i++)
    if (palette_get (palette, &palette_entries[i]) !=
        palette_get (&its, &palette_entries[i]))
      own |= 1u << i;
  return own;
}

/* The accent under the names the theme has for its own, and the parts of the
 * window in several strengths of it: the menu and the status the deepest,
 * the toolbar nearly white. */
gchar *
look_css (const Look *look)
{
  if (look->accent == 0)
    return NULL;
  return g_strdup_printf (
      "@define-color theme_selected_bg_color #%06x;"
      "@define-color theme_selected_fg_color #ffffff;"
      "menubar { background-image: none; box-shadow: none; border: none;"
      "  background-color: mix(@theme_bg_color, @theme_selected_bg_color, 0.32); }"
      ".notepad-toolbar { background-image: none; border: none;"
      "  background-color: mix(@theme_base_color, @theme_selected_bg_color, 0.09); }"
      ".notepad-window { background-image: none;"
      "  background-color: mix(@theme_bg_color, @theme_selected_bg_color, 0.14); }"
      "notebook.notepad-tabs, notebook.notepad-tabs > stack {"
      "  background-color: transparent; }"
      "notebook.notepad-tabs > header {"
      "  background: mix(@theme_bg_color, @theme_selected_bg_color, 0.24); }"
      "notebook.notepad-tabs > header > tabs > tab {"
      "  background: mix(@theme_bg_color, @theme_selected_bg_color, 0.34);"
      "  border-color: alpha(@theme_selected_bg_color, 0.35); }"
      "notebook.notepad-tabs > header > tabs > tab:hover {"
      "  background: mix(@theme_bg_color, @theme_selected_bg_color, 0.44); }"
      "notebook.notepad-tabs > header > tabs > tab:checked {"
      "  box-shadow: inset 0 2px @theme_selected_bg_color; }"
      ".notepad-key { border-color: alpha(@theme_selected_bg_color, 0.55); }",
      look->accent);
}
