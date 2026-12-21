/* syntax.h - optional language colours, with bounded parsing work. */
#ifndef MANZOLO_NOTEPAD_SYNTAX_H
#define MANZOLO_NOTEPAD_SYNTAX_H

#include <gtksourceview/gtksource.h>

#define SYNTAX_MAX_BYTES (1024 * 1024)
#define SYNTAX_MAX_LINE 4096

/* UTF-8 bytes and characters on a line, excluding line endings. The
 * prefix/suffix belong to the line around an insertion. No display needed. */
gboolean syntax_too_long (const gchar *text, gsize length,
                          guint prefix, guint suffix);

/* A source buffer with the editor's undo and bracket matching left alone.
 * Guards run before edits reach the parser, including paste and line joins. */
GtkTextBuffer *syntax_buffer_new (void);

/* Re-detect on load, Save As and settings changes. unavailable means binary;
 * callers also disable partial documents. file_size is the original byte size
 * (zero when edits supersede it), or the total size of a partial document. */
void syntax_configure (GtkTextBuffer *buffer, const gchar *filename,
                       guint64 file_size, gboolean unavailable,
                       gboolean enabled);
const gchar *syntax_label (GtkTextBuffer *buffer);
/* The limits checked again on the whole text, the language and the
 * settings kept: after Tools > Format, which can make lines short (colours
 * back) or one long line (colours off). */
void syntax_recheck (GtkTextBuffer *buffer);
/* The language found by the last syntax_configure(), as a GtkSourceView id
 * ("json", "c"...), even when its colours are off or blocked; NULL if
 * none. */
const gchar *syntax_language_id (GtkTextBuffer *buffer);
/* GtkSourceView's guess, plus the file names it misses where its globs
 * lose their [Mm] classes (Windows: "Makefile"). NULL if none. */
GtkSourceLanguage *syntax_guess_language (const gchar *filename,
                                          const gchar *content_type);

#endif
