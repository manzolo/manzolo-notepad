/* settings.h - the few preferences kept between runs. */
#ifndef MANZOLO_NOTEPAD_SETTINGS_H
#define MANZOLO_NOTEPAD_SETTINGS_H

#include <glib.h>

#include "looks.h"
#include "palette.h"

#define SETTINGS_FONT_SIZE_MIN      6
#define SETTINGS_FONT_SIZE_MAX      48
#define SETTINGS_FONT_SIZE_DEFAULT  11
#define SETTINGS_FONT_FAMILY_MAX    128
#define SETTINGS_TAB_WIDTH_MIN      1
#define SETTINGS_TAB_WIDTH_MAX      16
#define SETTINGS_TAB_WIDTH_DEFAULT  8

/* What a new file is written in: a NULL-ended list, the first the default.
 * The encodings are fileio's names. */
extern const gchar *const settings_new_encodings[];
extern const gchar *const settings_new_line_endings[];
/* The colour schemes of the syntax (GtkSourceView's), the first the
 * default: all four ship with GtkSourceView 4 and suit a light page; each
 * has one that suits a dark page. */
extern const gchar *const settings_syntax_schemes[];
extern const gchar *const settings_dark_syntax_schemes[];

typedef struct {
  gboolean wrap;
  gboolean line_numbers;
  gboolean highlight_line;
  gboolean syntax_highlighting;
  gchar    syntax_scheme[24]; /* one of settings_syntax_schemes */
  gboolean line_endings;  /* show where the lines end */
  gboolean toolbar;       /* the bar of icons under the menus */
  gboolean activity_log;  /* show the optional activity strip */
  gboolean dark_theme;
  gboolean light_page;    /* the light page also with the dark theme */
  gboolean manzolo_icons; /* the Manzolo icon theme, not the desktop's */
  /* A file opens again where it was left (else at its start). */
  gboolean reopen_where_left;
  /* Closing with unsaved changes says so first (they are kept anyway). */
  gboolean warn_unsaved;
  gint     tab_width;     /* columns between tab stops */
  gboolean tab_spaces;    /* Tab types spaces up to the next stop */
  /* What File > New starts with: one of the lists above. */
  gchar    new_encoding[16];
  gchar    new_line_ending[8];
  /* The searches and replacements typed are kept for the next start. */
  gboolean remember_searches;
  gint     font_size;     /* points */
  /* Empty: the desktop's monospace font. */
  gchar    font_family[SETTINGS_FONT_FAMILY_MAX];
  gint     width;         /* window size, pixels */
  gint     height;
  const gchar *look;      /* the id of one of looks[], never NULL */
  Palette  colors;        /* of the page */
  guint    own_colors;    /* those chosen by hand: see look_change() */
  Palette  dark_colors;   /* the same with the dark theme */
  guint    own_dark_colors;
} Settings;

/* The settings of the running application. */
Settings *settings_get (void);

void settings_set_defaults (Settings *settings);

/* A missing or damaged file is not an error: the defaults stay, and values
 * out of range are brought back in. */
void settings_load_from (Settings *settings, const gchar *path);
gboolean settings_save_to (const Settings *settings, const gchar *path);

/* Is the page now the dark one? */
gboolean settings_page_is_dark (const Settings *settings);
/* The colours of the page now, and those chosen by hand. */
Palette *settings_page       (Settings *settings);
guint   *settings_own_colors (Settings *settings);
/* What the page of a look is brought to, keeping those. */
void     settings_set_look   (Settings *settings, const Look *look);

/* ~/.config/manzolo-notepad/settings.ini; free with g_free(). */
gchar *settings_default_path (void);

#endif
