/* window.c - a notepad window: one document, with its menu actions. */
#include "window.h"

#include "editor.h"
#include "fileio.h"
#include "search.h"
#include "settings.h"

#define WINDOW_DATA_KEY "notepad-window"
#define APP_TITLE       "Manzolo Notepad"

enum {
  RESPONSE_SAVE = 1,
  RESPONSE_DISCARD
};

typedef struct {
  GtkWidget *window;
  Editor    *editor;
  SearchBar *search;
  GtkWidget *path_label;
  GtkWidget *position_label;
  GtkWidget *encoding_label;
  GFile     *file;          /* NULL for a document never saved */
  gchar     *encoding;
} NotepadWindow;

static NotepadWindow *
get_data (GtkWidget *window)
{
  return g_object_get_data (G_OBJECT (window), WINDOW_DATA_KEY);
}

static void
notepad_window_free (gpointer data)
{
  NotepadWindow *w = data;

  search_bar_free (w->search);
  editor_free (w->editor);
  g_clear_object (&w->file);
  g_free (w->encoding);
  g_free (w);
}

/* ---- what the window shows about the document -------------------------- */

static gchar *
document_name (NotepadWindow *w)
{
  return w->file != NULL ? g_file_get_basename (w->file)
                         : g_strdup ("Senza titolo");
}

static void
update_title (NotepadWindow *w)
{
  gboolean modified =
      gtk_text_buffer_get_modified (editor_get_buffer (w->editor));
  gchar   *name = document_name (w);
  gchar   *title = g_strdup_printf ("%s%s — %s", modified ? "*" : "", name,
                                    APP_TITLE);

  gtk_window_set_title (GTK_WINDOW (w->window), title);
  g_free (title);
  g_free (name);
}

static void
update_position (NotepadWindow *w)
{
  gint  line, column;
  gchar text[64];

  editor_get_cursor (w->editor, &line, &column);
  g_snprintf (text, sizeof text, "Riga %d, Col %d", line, column);
  gtk_label_set_text (GTK_LABEL (w->position_label), text);
}

static void
update_document_info (NotepadWindow *w)
{
  gchar *path = w->file != NULL ? g_file_get_parse_name (w->file)
                                : g_strdup ("Nuovo documento");

  gtk_label_set_text (GTK_LABEL (w->path_label), path);
  gtk_label_set_text (GTK_LABEL (w->encoding_label), w->encoding);
  g_free (path);
  update_title (w);
}

static void
set_action_enabled (NotepadWindow *w, const gchar *name, gboolean enabled)
{
  GAction *action = g_action_map_lookup_action (G_ACTION_MAP (w->window),
                                                name);

  g_simple_action_set_enabled (G_SIMPLE_ACTION (action), enabled);
}

static void
update_undo_actions (NotepadWindow *w)
{
  set_action_enabled (w, "undo", editor_can_undo (w->editor));
  set_action_enabled (w, "redo", editor_can_redo (w->editor));
}

static void
on_buffer_changed (GtkTextBuffer *buffer, gpointer user_data)
{
  update_undo_actions (user_data);
  update_position (user_data);
}

static void
on_mark_set (GtkTextBuffer *buffer,
             GtkTextIter   *location,
             GtkTextMark   *mark,
             gpointer       user_data)
{
  if (mark == gtk_text_buffer_get_insert (buffer))
    update_position (user_data);
}

static void
on_modified_changed (GtkTextBuffer *buffer, gpointer user_data)
{
  update_title (user_data);
}

/* ---- dialogs ----------------------------------------------------------- */

static void
show_error (NotepadWindow *w, const gchar *summary, const GError *error)
{
  GtkWidget *dialog = gtk_message_dialog_new (
      GTK_WINDOW (w->window), GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
      GTK_MESSAGE_ERROR, GTK_BUTTONS_CLOSE, "%s", summary);

  if (error != NULL)
    gtk_message_dialog_format_secondary_text (GTK_MESSAGE_DIALOG (dialog),
                                              "%s", error->message);
  gtk_dialog_run (GTK_DIALOG (dialog));
  gtk_widget_destroy (dialog);
}

/* Asks where to open from or save to. Returns NULL if cancelled. */
static GFile *
choose_file (NotepadWindow *w, gboolean save)
{
  GtkFileChooserNative *chooser = gtk_file_chooser_native_new (
      save ? "Salva con nome" : "Apri file", GTK_WINDOW (w->window),
      save ? GTK_FILE_CHOOSER_ACTION_SAVE : GTK_FILE_CHOOSER_ACTION_OPEN,
      save ? "_Salva" : "_Apri", "A_nnulla");
  GFile *file = NULL;

  if (save)
    {
      gtk_file_chooser_set_do_overwrite_confirmation (
          GTK_FILE_CHOOSER (chooser), TRUE);
      if (w->file != NULL)
        gtk_file_chooser_set_file (GTK_FILE_CHOOSER (chooser), w->file, NULL);
      else
        gtk_file_chooser_set_current_name (GTK_FILE_CHOOSER (chooser),
                                           "Senza titolo.txt");
    }

  if (gtk_native_dialog_run (GTK_NATIVE_DIALOG (chooser)) ==
      GTK_RESPONSE_ACCEPT)
    file = gtk_file_chooser_get_file (GTK_FILE_CHOOSER (chooser));

  g_object_unref (chooser);
  return file;
}

/* ---- saving ------------------------------------------------------------ */

static gboolean
save_to (NotepadWindow *w, GFile *file)
{
  gchar   *text = editor_get_text (w->editor);
  GError  *error = NULL;
  gboolean ok = fileio_save (file, text, w->encoding, &error);

  /* The text gained characters that the file's old encoding does not have:
   * never drop them silently. */
  if (!ok && g_error_matches (error, G_CONVERT_ERROR,
                              G_CONVERT_ERROR_ILLEGAL_SEQUENCE))
    {
      GtkWidget *dialog = gtk_message_dialog_new (
          GTK_WINDOW (w->window),
          GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
          GTK_MESSAGE_QUESTION, GTK_BUTTONS_NONE,
          "Il testo contiene caratteri che la codifica %s non ha",
          w->encoding);
      gint response;

      gtk_message_dialog_format_secondary_text (
          GTK_MESSAGE_DIALOG (dialog),
          "Si può salvare il file in UTF-8, che li conserva tutti.");
      gtk_dialog_add_buttons (GTK_DIALOG (dialog),
                              "A_nnulla", GTK_RESPONSE_CANCEL,
                              "Salva in _UTF-8", GTK_RESPONSE_ACCEPT, NULL);
      gtk_dialog_set_default_response (GTK_DIALOG (dialog),
                                       GTK_RESPONSE_ACCEPT);
      response = gtk_dialog_run (GTK_DIALOG (dialog));
      gtk_widget_destroy (dialog);
      g_clear_error (&error);

      if (response != GTK_RESPONSE_ACCEPT)
        {
          g_free (text);
          return FALSE;
        }
      ok = fileio_save (file, text, FILEIO_UTF8, &error);
      if (ok)
        {
          g_free (w->encoding);
          w->encoding = g_strdup (FILEIO_UTF8);
        }
    }
  g_free (text);

  if (!ok)
    {
      show_error (w, "Non è stato possibile salvare il file", error);
      g_clear_error (&error);
      return FALSE;
    }

  g_set_object (&w->file, file);
  editor_mark_saved (w->editor);
  update_document_info (w);
  return TRUE;
}

static gboolean
save_as (NotepadWindow *w)
{
  GFile   *file = choose_file (w, TRUE);
  gboolean ok;

  if (file == NULL)
    return FALSE;
  ok = save_to (w, file);
  g_object_unref (file);
  return ok;
}

static gboolean
save (NotepadWindow *w)
{
  return w->file != NULL ? save_to (w, w->file) : save_as (w);
}

/* Before throwing the document away (new, open, close). Returns TRUE when it
 * is safe to go on: nothing to lose, saved now, or the user said so. */
static gboolean
confirm_discard (NotepadWindow *w)
{
  GtkWidget *dialog;
  gchar     *name;
  gint       response;

  if (!gtk_text_buffer_get_modified (editor_get_buffer (w->editor)))
    return TRUE;

  name = document_name (w);
  dialog = gtk_message_dialog_new (
      GTK_WINDOW (w->window), GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
      GTK_MESSAGE_QUESTION, GTK_BUTTONS_NONE,
      "Salvare le modifiche a «%s»?", name);
  g_free (name);
  gtk_message_dialog_format_secondary_text (
      GTK_MESSAGE_DIALOG (dialog),
      "Se non le salvi, le modifiche andranno perse.");
  gtk_dialog_add_buttons (GTK_DIALOG (dialog),
                          "_Non salvare", RESPONSE_DISCARD,
                          "A_nnulla", GTK_RESPONSE_CANCEL,
                          "_Salva", RESPONSE_SAVE, NULL);
  gtk_dialog_set_default_response (GTK_DIALOG (dialog), RESPONSE_SAVE);

  response = gtk_dialog_run (GTK_DIALOG (dialog));
  gtk_widget_destroy (dialog);

  if (response == RESPONSE_SAVE)
    return save (w);
  return response == RESPONSE_DISCARD;
}

/* ---- actions ----------------------------------------------------------- */

static void
on_new (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  NotepadWindow *w = user_data;

  if (!confirm_discard (w))
    return;

  g_clear_object (&w->file);
  g_free (w->encoding);
  w->encoding = g_strdup (FILEIO_UTF8);
  editor_set_text (w->editor, "");
  update_document_info (w);
  editor_grab_focus (w->editor);
}

static void
on_open (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  NotepadWindow *w = user_data;
  GFile         *file;

  if (!confirm_discard (w))
    return;
  file = choose_file (w, FALSE);
  if (file != NULL)
    {
      notepad_window_open_file (w->window, file);
      g_object_unref (file);
    }
}

static void
on_save (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  save (user_data);
}

static void
on_save_as (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  save_as (user_data);
}

static void
on_close (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  NotepadWindow *w = user_data;

  notepad_window_try_close (w->window);
}

/* The shortcuts of the menu win over the widget that has the focus, so
 * Ctrl+C in the search box would copy from the document. The clipboard
 * actions go to whichever of the two is being used. */
static GtkEditable *
focused_entry (NotepadWindow *w)
{
  GtkWidget *focus = gtk_window_get_focus (GTK_WINDOW (w->window));

  return GTK_IS_EDITABLE (focus) ? GTK_EDITABLE (focus) : NULL;
}

static void
on_undo (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  NotepadWindow *w = user_data;

  /* Ctrl+Z typed in the search box is not meant for the document. */
  if (focused_entry (w) == NULL)
    editor_undo (w->editor);
  /* The history changes after the text does: "changed" came too early. */
  update_undo_actions (w);
}

static void
on_redo (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  NotepadWindow *w = user_data;

  if (focused_entry (w) == NULL)
    editor_redo (w->editor);
  /* The history changes after the text does: "changed" came too early. */
  update_undo_actions (w);
}

static void
on_cut (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  NotepadWindow *w = user_data;
  GtkEditable   *entry = focused_entry (w);

  if (entry != NULL)
    gtk_editable_cut_clipboard (entry);
  else
    g_signal_emit_by_name (editor_get_view (w->editor), "cut-clipboard");
}

static void
on_copy (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  NotepadWindow *w = user_data;
  GtkEditable   *entry = focused_entry (w);

  if (entry != NULL)
    gtk_editable_copy_clipboard (entry);
  else
    g_signal_emit_by_name (editor_get_view (w->editor), "copy-clipboard");
}

static void
on_paste (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  NotepadWindow *w = user_data;
  GtkEditable   *entry = focused_entry (w);

  if (entry != NULL)
    gtk_editable_paste_clipboard (entry);
  else
    g_signal_emit_by_name (editor_get_view (w->editor), "paste-clipboard");
}

static void
on_select_all (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  NotepadWindow *w = user_data;
  GtkEditable   *entry = focused_entry (w);

  if (entry != NULL)
    gtk_editable_select_region (entry, 0, -1);
  else
    g_signal_emit_by_name (editor_get_view (w->editor), "select-all", TRUE);
}

static void
on_find (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  NotepadWindow *w = user_data;

  search_bar_open (w->search);
}

static void
on_find_next (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  NotepadWindow *w = user_data;

  search_bar_find (w->search, TRUE);
}

static void
on_find_previous (GSimpleAction *action, GVariant *parameter,
                  gpointer user_data)
{
  NotepadWindow *w = user_data;

  search_bar_find (w->search, FALSE);
}

static const GActionEntry window_actions[] = {
  { "new", on_new },
  { "open", on_open },
  { "save", on_save },
  { "save-as", on_save_as },
  { "close", on_close },
  { "undo", on_undo },
  { "redo", on_redo },
  { "cut", on_cut },
  { "copy", on_copy },
  { "paste", on_paste },
  { "select-all", on_select_all },
  { "find", on_find },
  { "find-next", on_find_next },
  { "find-previous", on_find_previous },
};

/* ---- the window -------------------------------------------------------- */

static void
remember_size (NotepadWindow *w)
{
  Settings *settings = settings_get ();

  if (!gtk_window_is_maximized (GTK_WINDOW (w->window)))
    gtk_window_get_size (GTK_WINDOW (w->window), &settings->width,
                         &settings->height);
}

/* The window manager's close button. */
static gboolean
on_delete_event (GtkWidget *widget, GdkEvent *event, gpointer user_data)
{
  NotepadWindow *w = user_data;

  if (!confirm_discard (w))
    return TRUE;      /* stay open */
  remember_size (w);
  return FALSE;
}

static GtkWidget *
build_statusbar (NotepadWindow *w)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 12);

  w->path_label = gtk_label_new ("");
  w->position_label = gtk_label_new ("");
  w->encoding_label = gtk_label_new ("");

  gtk_label_set_xalign (GTK_LABEL (w->path_label), 0.0);
  gtk_label_set_ellipsize (GTK_LABEL (w->path_label),
                           PANGO_ELLIPSIZE_START);

  g_object_set (box, "margin-start", 8, "margin-end", 8, "margin-top", 3,
                "margin-bottom", 3, NULL);
  gtk_box_pack_start (GTK_BOX (box), w->path_label, TRUE, TRUE, 0);
  gtk_box_pack_start (GTK_BOX (box), w->position_label, FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (box), w->encoding_label, FALSE, FALSE, 0);
  return box;
}

GtkWidget *
notepad_window_new (GtkApplication *app)
{
  NotepadWindow *w = g_new0 (NotepadWindow, 1);
  Settings      *settings = settings_get ();
  GtkTextBuffer *buffer;
  GtkWidget     *box;

  w->window = gtk_application_window_new (app);
  g_object_set_data_full (G_OBJECT (w->window), WINDOW_DATA_KEY, w,
                          notepad_window_free);
  gtk_window_set_default_size (GTK_WINDOW (w->window), settings->width,
                               settings->height);

  w->editor = editor_new ();
  w->search = search_bar_new (w->editor);
  w->encoding = g_strdup (FILEIO_UTF8);

  box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_box_pack_start (GTK_BOX (box), search_bar_get_widget (w->search),
                      FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (box), editor_get_widget (w->editor),
                      TRUE, TRUE, 0);
  gtk_box_pack_start (GTK_BOX (box),
                      gtk_separator_new (GTK_ORIENTATION_HORIZONTAL),
                      FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (box), build_statusbar (w), FALSE, FALSE, 0);
  gtk_container_add (GTK_CONTAINER (w->window), box);

  g_action_map_add_action_entries (G_ACTION_MAP (w->window), window_actions,
                                   G_N_ELEMENTS (window_actions), w);

  buffer = editor_get_buffer (w->editor);
  g_signal_connect (buffer, "changed", G_CALLBACK (on_buffer_changed), w);
  g_signal_connect (buffer, "mark-set", G_CALLBACK (on_mark_set), w);
  g_signal_connect (buffer, "modified-changed",
                    G_CALLBACK (on_modified_changed), w);
  g_signal_connect (w->window, "delete-event",
                    G_CALLBACK (on_delete_event), w);

  notepad_window_apply_settings (w->window);
  update_document_info (w);
  update_undo_actions (w);
  update_position (w);

  gtk_widget_show_all (box);
  editor_grab_focus (w->editor);
  return w->window;
}

gboolean
notepad_window_open_file (GtkWidget *window, GFile *file)
{
  NotepadWindow *w = get_data (window);
  gchar         *text = NULL;
  gchar         *encoding = NULL;
  GError        *error = NULL;

  if (!fileio_load (file, &text, &encoding, &error))
    {
      if (!g_error_matches (error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND))
        {
          show_error (w, "Non è stato possibile aprire il file", error);
          g_clear_error (&error);
          return FALSE;
        }
      /* "manzolo-notepad new.txt": start the file that is not there yet. */
      g_clear_error (&error);
      text = g_strdup ("");
      encoding = g_strdup (FILEIO_UTF8);
    }

  editor_set_text (w->editor, text);
  g_free (text);

  g_set_object (&w->file, file);
  g_free (w->encoding);
  w->encoding = encoding;

  update_document_info (w);
  editor_grab_focus (w->editor);
  return TRUE;
}

gboolean
notepad_window_is_pristine (GtkWidget *window)
{
  NotepadWindow *w = get_data (window);
  GtkTextBuffer *buffer;

  if (w == NULL || w->file != NULL)
    return FALSE;
  buffer = editor_get_buffer (w->editor);
  return !gtk_text_buffer_get_modified (buffer) &&
         gtk_text_buffer_get_char_count (buffer) == 0;
}

gboolean
notepad_window_try_close (GtkWidget *window)
{
  NotepadWindow *w = get_data (window);

  if (!confirm_discard (w))
    return FALSE;
  remember_size (w);
  gtk_widget_destroy (window);
  return TRUE;
}

void
notepad_window_apply_settings (GtkWidget *window)
{
  NotepadWindow *w = get_data (window);
  Settings      *settings = settings_get ();

  if (w == NULL)
    return;
  editor_set_wrap (w->editor, settings->wrap);
  editor_set_line_numbers (w->editor, settings->line_numbers);
  editor_set_highlight_line (w->editor, settings->highlight_line);
  editor_set_font_size (w->editor, settings->font_size);
}
