/* document.h - one open document: what a tab of the window holds.
 *
 * The text in its editor, the file it came from with its encoding and line
 * endings, the hexadecimal view of its bytes, and the watch on
 * the file changing on disk behind the editor's back.
 */
#ifndef MANZOLO_NOTEPAD_DOCUMENT_H
#define MANZOLO_NOTEPAD_DOCUMENT_H

#include <gtk/gtk.h>

#include "editor.h"

typedef struct _Document Document;

/* What the document tells the window. */
typedef struct {
  /* Name, modified flag, encoding, view: anything shown in the title, the
   * tab or the status bar may have changed. */
  void (*state_changed) (Document *document, gpointer user_data);
  /* The cursor moved, or the text changed. */
  void (*cursor_moved) (Document *document, gpointer user_data);
  /* The user asked, from the bar that says the file changed on disk, to
   * read it again. */
  void (*reload_requested) (Document *document, gpointer user_data);
  gpointer user_data;
  /* A completed operation, never cursor movement or typing. */
  void (*activity) (Document *document, const gchar *event,
                    gpointer user_data);
  /* The user asked, from the bar that says the file is gone, to save. */
  void (*save_requested) (Document *document, gpointer user_data);
  /* Something the user tried was not done, and why: to be said at once. */
  void (*notice) (Document *document, const gchar *text, gpointer user_data);
} DocumentCallbacks;

Document *document_new  (const DocumentCallbacks *callbacks);

/* A line of the text read last is too long to show unwrapped. */
gboolean document_has_long_lines (Document *document);
void      document_free (Document *document);

/* The widget to put in a tab. */
GtkWidget *document_get_widget (Document *document);
Editor    *document_get_editor (Document *document);

/* ---- the file ----------------------------------------------------------- */

/* Reads `file` into the document. A binary file is not refused: it is
 * shown in the hexadecimal view only, where its bytes can be written
 * over. */
gboolean document_load (Document *document, GFile *file, GError **error);

/* Makes the document an empty one that will be saved as `file`, which does
 * not exist yet. */
void document_start_new_file (Document *document, GFile *file);

/* Puts back a text that was not saved in a document just loaded or started,
 * as an edit of it. `etag` is the version of the file it was made from
 * (document_get_etag()): if the file is another by now the bar says so, and
 * saving stops and asks. NULL for what is not known. */
void document_restore_text (Document *document, const gchar *text,
                            const gchar *etag, const gchar *encoding,
                            const gchar *line_ending);

/* The version of the file the text comes from: "" for a document whose file
 * was not there yet, NULL for one without a file. */
const gchar *document_get_etag (Document *document);

/* Writes the text to `file`, which becomes the document's file.
 *
 * With `check_disk`, and when `file` is the document's own, the file is
 * written only if it is still as it was last read or written: otherwise the
 * call fails with G_IO_ERROR_WRONG_ETAG and nothing is touched. A text with
 * characters that the encoding lacks fails with
 * G_CONVERT_ERROR_ILLEGAL_SEQUENCE. */
gboolean document_save (Document *document, GFile *file, gboolean check_disk,
                        GError **error);

/* Looks whether the file changed on disk since it was read or written. If
 * so, shows the bar that offers to read it again, unless the user already
 * dismissed it for this very change. Returns TRUE if it changed. */
gboolean document_check_disk (Document *document);

/* May be NULL. */
GFile       *document_get_file        (Document *document);
const gchar *document_get_encoding    (Document *document);
void         document_set_encoding    (Document *document,
                                       const gchar *encoding);
/* "LF", "CRLF", "CR", "Mixed"; "" for a binary file. */
const gchar *document_get_line_ending (Document *document);

/* The file's name, or "Untitled"; and its full path, or "New
 * document". Free with g_free(). */
gchar *document_get_name (Document *document);
gchar *document_get_path (Document *document);

/* How many bytes the file had when read or written last. */
guint64 document_get_size (Document *document);

gboolean document_is_modified (Document *document);
/* The text would be lost with the document: it has changes, or its file is
 * no longer on disk. Looks at the disk. */
gboolean document_holds_only_copy (Document *document);
/* A binary file: hexadecimal view only. */
gboolean document_is_binary   (Document *document);
/* Untouched, unnamed and empty: a file can be opened right into it. */
gboolean document_is_pristine (Document *document);

/* ---- views -------------------------------------------------------------- */

/* The hexadecimal view shows the bytes the document would be saved as. */
/* Not to be typed in: large (see document_set_large_limits()). */
gboolean document_is_read_only (Document *document);
/* Only a part of the file is read, the part document_seek() asks for. */
gboolean document_is_windowed  (Document *document);

/* Shows the part of a windowed file near `offset`. */
void     document_seek (Document *document, guint64 offset);
/* The bytes shown, [start, end), of a file of `total`; FALSE if the whole
 * file is read. Any pointer may be NULL. */
gboolean document_get_window (Document *document, guint64 *start,
                              guint64 *end, guint64 *total);

/* Beyond `read_only` bytes a file opens read-only; beyond `windowed` it is
 * read `span` bytes at a time. 50 MB, 200 MB and 4 MB unless changed. */
void     document_set_large_limits (guint64 read_only, guint64 windowed,
                                    gsize span);

void     document_set_hex_view (Document *document, gboolean hex);
gboolean document_get_hex_view (Document *document);

/* In the hexadecimal view a key writes over the byte under the cursor: two
 * digits on its left side, a character on its right. Bytes are never added
 * or removed. In a text, a byte that would make it no longer a text in its
 * encoding is not written (the `notice` callback says so). Not in a file
 * shown a part at a time or opened read-only, nor past the bytes shown. */
gboolean document_hex_is_editable (Document *document);
/* A step back and forth. In a text each byte written is an edit of the
 * text, in its history with the others: the same steps as in the text
 * view. A binary file has a history of the bytes written. */
gboolean document_hex_can_undo (Document *document);
gboolean document_hex_can_redo (Document *document);
void     document_hex_undo     (Document *document);
void     document_hex_redo     (Document *document);
/* The byte under the cursor of the hexadecimal view and where it is;
 * FALSE when the cursor is on none. */
gboolean document_hex_get_cursor (Document *document, guint64 *offset,
                                  guchar *value);

/* Turns every line ending of the text into LF or CRLF, as one step that
 * can be undone. */
void document_convert_line_endings (Document *document,
                                    const gchar *line_ending);

/* Looks again at how the lines of the text end. The document does it by
 * itself when it loads, saves and converts; the window asks after an undo
 * or a redo, which may bring the old line endings back. Not done at every
 * keystroke: it reads the whole text. */
void document_update_line_ending (Document *document);

/* Applies the current settings (wrap, line numbers, font...). */
void document_apply_settings (Document *document);

void document_grab_focus (Document *document);

#endif
