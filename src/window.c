/* window.c - a notepad window: documents in tabs, with their menu actions. */
#include "window.h"

#include "app.h"
#include "activity.h"
#include "changes.h"
#include "compare.h"
#include "positions.h"
#include "document.h"
#include "fileio.h"
#include "format.h"
#include "launch.h"
#include "search.h"
#include "session.h"
#include "settings.h"
#include "shortcuts.h"
#include "syntax.h"
#include "terminal.h"

#define WINDOW_DATA_KEY   "notepad-window"
#define DOCUMENT_DATA_KEY "notepad-document"
#define TAB_LABEL_KEY     "notepad-tab-label"
#define TAB_CLOSE_KEY     "notepad-tab-close"   /* the stack in the × */
#define COMPARE_DATA_KEY  "notepad-compare"
#define APP_TITLE         "Manzolo Notepad"

enum {
  RESPONSE_SAVE = 1,
  RESPONSE_DISCARD,
  RESPONSE_RELOAD,
  RESPONSE_OVERWRITE,
  RESPONSE_CLOSE,
  RESPONSE_SHOW_CHANGES,
  RESPONSE_RUN
};

typedef struct {
  GtkWidget *window;
  GCancellable *formatting;     /* a formatter at work; cancelled on close */
  GtkWidget *notebook;
  GtkCssProvider *tabs_css;
  GtkWidget *toolbar;
  SearchBar *search;
  GtkWidget *summary_label;
  GtkWidget *position_label, *position_button;
  GtkWidget *char_label;      /* the character, or the byte, at the cursor */
  GtkWidget *overwrite_button;
  GtkWidget *caps_label, *num_label;
  guint      summary_timer;   /* the words are counted a moment later */
  GtkWidget *go_to, *go_to_entry, *go_to_hint;   /* NULL until asked for */
  GtkWidget *line_ending_label;
  GtkWidget *encoding_label;
  GtkWidget *language_label;
  Activity  *activity;
  GtkWidget *activity_revealer;
  GtkWidget *activity_view;
  GtkWidget *activity_button;
  GtkWidget *activity_message;
  GtkWidget *status_stack;
  GtkWidget *status_rest;     /* its page when there is no message */
  GtkWidget *open_button, *open_label;  /* what the cursor is on */
  GtkWidget *run_button;                /* a command is selected */
  GtkWidget *paned;           /* the tabs, over the terminal */
#ifdef G_OS_UNIX
  Terminal  *terminal;        /* NULL until asked for */
#endif
  guint      activity_timer;
  GPtrArray *documents;       /* Document*, one for each tab */
  gboolean   column_mode;     /* for every tab: see editor_set_column_mode */
  gboolean   closing;         /* the window is going away with its tabs */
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

  if (w->activity_timer != 0)
    g_source_remove (w->activity_timer);
  if (w->summary_timer != 0)
    g_source_remove (w->summary_timer);
  if (w->formatting != NULL)
    {
      g_cancellable_cancel (w->formatting);
      g_object_unref (w->formatting);
    }
  activity_free (w->activity);
  gtk_style_context_remove_provider_for_screen (
      gdk_screen_get_default (), GTK_STYLE_PROVIDER (w->tabs_css));
  g_object_unref (w->tabs_css);
  search_bar_free (w->search);
  g_ptr_array_unref (w->documents);
  g_free (w);
}

/* ---- activity ---------------------------------------------------------- */

static gboolean
clear_activity_message (gpointer user_data)
{
  NotepadWindow *w = user_data;

  w->activity_timer = 0;
  gtk_stack_set_visible_child (GTK_STACK (w->status_stack), w->status_rest);
  return G_SOURCE_REMOVE;
}

/* The hidden strip does no rendering work when an event arrives. */
static void
refresh_activity (NotepadWindow *w)
{
  GtkTextBuffer *buffer = gtk_text_view_get_buffer (
      GTK_TEXT_VIEW (w->activity_view));
  GString *text = g_string_new (NULL);
  GtkTextIter end;
  guint i;

  for (i = 0; i < activity_count (w->activity); i++)
    {
      if (i > 0)
        g_string_append_c (text, '\n');
      g_string_append (text, activity_get (w->activity, i));
    }
  gtk_text_buffer_set_text (buffer, text->str, -1);
  gtk_text_buffer_get_end_iter (buffer, &end);
  gtk_text_buffer_place_cursor (buffer, &end);
  g_string_free (text, TRUE);
}

/* Said at once on the left of the status bar, for a few seconds: something
 * the user tried was not done. Not in the log, and whatever its setting. */
static void
show_notice (NotepadWindow *w, const gchar *text)
{
  if (w->closing)
    return;
  gtk_label_set_text (GTK_LABEL (w->activity_message), text);
  gtk_widget_set_tooltip_text (w->activity_message, text);
  gtk_stack_set_visible_child (GTK_STACK (w->status_stack),
                               w->activity_message);
  if (w->activity_timer != 0)
    g_source_remove (w->activity_timer);
  w->activity_timer = g_timeout_add (4000, clear_activity_message, w);
}

static void
log_activity (NotepadWindow *w, const gchar *message)
{
  const gchar *line = activity_add (w->activity, message);

  if (!settings_get ()->activity_log || w->closing)
    return;
  if (gtk_revealer_get_reveal_child (GTK_REVEALER (w->activity_revealer)))
    refresh_activity (w);
  gtk_label_set_text (GTK_LABEL (w->activity_message), line);
  gtk_widget_set_tooltip_text (w->activity_message, line);
  gtk_stack_set_visible_child (GTK_STACK (w->status_stack),
                               w->activity_message);
  if (w->activity_timer != 0)
    g_source_remove (w->activity_timer);
  w->activity_timer = g_timeout_add (4000, clear_activity_message, w);
}

static Document *current_document (NotepadWindow *w);

static void
on_document_notice (Document *d, const gchar *text, gpointer user_data)
{
  NotepadWindow *w = user_data;

  if (d == current_document (w))
    show_notice (w, text);
}

static void
on_document_activity (Document *d, const gchar *event, gpointer user_data)
{
  gchar *name = document_get_name (d);
  gchar *message = g_strdup_printf ("%s %s", event, name);

  log_activity (user_data, message);
  g_free (message);
  g_free (name);
}

static void
on_activity_toggled (GtkToggleButton *button, gpointer user_data)
{
  NotepadWindow *w = user_data;
  gboolean open = gtk_toggle_button_get_active (button);

  if (open)
    refresh_activity (w);
  gtk_revealer_set_reveal_child (GTK_REVEALER (w->activity_revealer), open);
}

static void
apply_activity_setting (NotepadWindow *w)
{
  gboolean enabled = settings_get ()->activity_log;

  if (!enabled)
    {
      gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (w->activity_button),
                                    FALSE);
      if (w->activity_timer != 0)
        g_source_remove (w->activity_timer);
      clear_activity_message (w);
    }
  /* Hiding the revealer itself also removes its border and any animation
   * allocation immediately when the feature is switched off. */
  gtk_widget_set_visible (w->activity_revealer, enabled);
  gtk_widget_set_visible (w->activity_button, enabled);
}

static void
on_activity_size_changed (GtkAdjustment *adjustment, gpointer user_data)
{
  /* TextView lays out the new lines later. Follow the newest entry after
   * the scroll range is known, including when the strip first opens. */
  gtk_adjustment_set_value (adjustment,
                             gtk_adjustment_get_upper (adjustment) -
                             gtk_adjustment_get_page_size (adjustment));
}

static GtkWidget *
build_activity_strip (NotepadWindow *w)
{
  GtkWidget *scroller = gtk_scrolled_window_new (NULL, NULL);

  w->activity_view = gtk_text_view_new ();
  gtk_widget_set_name (w->activity_view, "activity-view");
  gtk_style_context_add_class (
      gtk_widget_get_style_context (w->activity_view), "notepad-activity");
  gtk_text_view_set_editable (GTK_TEXT_VIEW (w->activity_view), FALSE);
  gtk_text_view_set_cursor_visible (GTK_TEXT_VIEW (w->activity_view), FALSE);
  gtk_text_view_set_left_margin (GTK_TEXT_VIEW (w->activity_view), 12);
  gtk_text_view_set_right_margin (GTK_TEXT_VIEW (w->activity_view), 12);
  gtk_text_view_set_top_margin (GTK_TEXT_VIEW (w->activity_view), 8);
  gtk_text_view_set_bottom_margin (GTK_TEXT_VIEW (w->activity_view), 8);
  gtk_widget_set_size_request (scroller, -1, 120);
  gtk_container_add (GTK_CONTAINER (scroller), w->activity_view);
  g_signal_connect (gtk_scrolled_window_get_vadjustment (
                        GTK_SCROLLED_WINDOW (scroller)),
                    "changed", G_CALLBACK (on_activity_size_changed), NULL);
  w->activity_revealer = gtk_revealer_new ();
  gtk_widget_set_name (w->activity_revealer, "activity-revealer");
  gtk_style_context_add_class (
      gtk_widget_get_style_context (w->activity_revealer), "notepad-activity");
  gtk_revealer_set_transition_type (GTK_REVEALER (w->activity_revealer),
                                    GTK_REVEALER_TRANSITION_TYPE_SLIDE_UP);
  gtk_revealer_set_transition_duration (GTK_REVEALER (w->activity_revealer),
                                        160);
  gtk_container_add (GTK_CONTAINER (w->activity_revealer), scroller);
  gtk_widget_show_all (scroller);
  gtk_widget_set_no_show_all (w->activity_revealer, TRUE);
  return w->activity_revealer;
}

/* The comparison a document is shown in, or NULL. */
static Compare *
compare_of (Document *d)
{
  return g_object_get_data (G_OBJECT (document_get_widget (d)),
                            COMPARE_DATA_KEY);
}

/* The notebook page that shows `d`: its own, or the comparison's. */
static GtkWidget *
page_of (Document *d)
{
  Compare *c = compare_of (d);

  return c != NULL ? compare_get_widget (c) : document_get_widget (d);
}

static gint
page_num_of (NotepadWindow *w, Document *d)
{
  return gtk_notebook_page_num (GTK_NOTEBOOK (w->notebook), page_of (d));
}

/* The documents a page shows: one, or the two compared. */
static guint
documents_of_page (GtkWidget *child, Document *out[2])
{
  Compare *c = g_object_get_data (G_OBJECT (child), COMPARE_DATA_KEY);

  if (c != NULL)
    {
      out[0] = compare_get_left (c);
      out[1] = compare_get_right (c);
      return 2;
    }
  out[0] = g_object_get_data (G_OBJECT (child), DOCUMENT_DATA_KEY);
  return out[0] != NULL ? 1 : 0;
}

/* The document of the tab in front (of a comparison, the side last
 * typed in); NULL only while the window is closing. */
static Document *
current_document (NotepadWindow *w)
{
  gint       page;
  GtkWidget *child;
  Compare   *c;

  if (w->closing)
    return NULL;
  page = gtk_notebook_get_current_page (GTK_NOTEBOOK (w->notebook));
  if (page < 0)
    return NULL;
  child = gtk_notebook_get_nth_page (GTK_NOTEBOOK (w->notebook), page);
  c = g_object_get_data (G_OBJECT (child), COMPARE_DATA_KEY);
  if (c != NULL)
    return compare_get_active (c);
  return g_object_get_data (G_OBJECT (child), DOCUMENT_DATA_KEY);
}

/* ---- what the window shows about the current document ------------------- */

static void
set_action_enabled (NotepadWindow *w, const gchar *name, gboolean enabled)
{
  GAction *action = g_action_map_lookup_action (G_ACTION_MAP (w->window),
                                                name);

  g_simple_action_set_enabled (G_SIMPLE_ACTION (action), enabled);
}

static gboolean can_save_all (NotepadWindow *w);

#ifdef G_OS_UNIX
static gboolean command_selected (Document *d);
#endif

/* How much text there is: said by the position, under the pointer. */
static guint
count_words (const gchar *text)
{
  guint    words = 0;
  gboolean inside = FALSE;

  for (; *text != '\0'; text = g_utf8_next_char (text))
    {
      gboolean space = g_unichar_isspace (g_utf8_get_char (text));

      if (!space && !inside)
        words++;
      inside = !space;
    }
  return words;
}

/* The same words again are not a change: nothing to lay out anew. */
static void
set_label (GtkWidget *label, const gchar *text)
{
  if (!g_str_equal (gtk_label_get_text (GTK_LABEL (label)), text))
    gtk_label_set_text (GTK_LABEL (label), text);
}

static void
append_count (GString *text, gint n, const gchar *one, const gchar *many)
{
  if (text->len > 0)
    g_string_append (text, "  ·  ");
  g_string_append_printf (text, "%d %s", n, n == 1 ? one : many);
}

static void target_at_cursor (Document *d, LaunchTarget *target);

/* Beyond this many characters on its line, or selected, what the cursor is
 * on is not looked for. */
#define TARGET_CHARS_LIMIT 10000

/* The left of the status bar: what the cursor is on, if it can be opened. */
static void
update_open_button (NotepadWindow *w, Document *d)
{
  LaunchTarget target = { LAUNCH_NOTHING, NULL, 0, 0 };

  if (!document_get_hex_view (d))
    {
      Editor        *editor = document_get_editor (d);
      GtkTextBuffer *buffer = editor_get_buffer (editor);
      GtkTextIter    at;
      gint           chars, lines;

      editor_get_selection_size (editor, &chars, &lines);
      gtk_text_buffer_get_iter_at_mark (buffer, &at,
                                        gtk_text_buffer_get_insert (buffer));
      if (chars <= TARGET_CHARS_LIMIT &&
          gtk_text_iter_get_chars_in_line (&at) <= TARGET_CHARS_LIMIT)
        target_at_cursor (d, &target);
    }
  if (target.kind != LAUNCH_NOTHING)
    {
      gchar *label = g_strdup_printf ("Open %s", target.target);

      set_label (w->open_label, label);
      gtk_widget_set_tooltip_text (w->open_button, target.target);
      g_free (label);
    }
  gtk_widget_set_visible (w->open_button, target.kind != LAUNCH_NOTHING);
  launch_target_clear (&target);
}

/* Beyond this many characters the words are not counted: it would be felt
 * while typing. */
#define SUMMARY_WORDS_LIMIT 5000000

static void
update_summary (NotepadWindow *w)
{
  Document *d = current_document (w);
  GString  *text;

  if (d == NULL)
    return;
  text = g_string_new (NULL);
  update_open_button (w, d);
  /* An empty page: what can be done with it, quietly. */
  gtk_widget_set_visible (w->summary_label, document_get_file (d) == NULL &&
                                                document_is_pristine (d));
  if (document_is_binary (d) || document_is_windowed (d))
    /* Not a text, or only a part of it is here: its size. */
    g_string_append_printf (text, "%" G_GUINT64_FORMAT " bytes",
                            document_get_size (d));
  else
    {
      GtkTextBuffer *buffer = editor_get_buffer (document_get_editor (d));
      gint           chars = gtk_text_buffer_get_char_count (buffer);

      append_count (text, gtk_text_buffer_get_line_count (buffer), "line",
                    "lines");
      if (chars <= SUMMARY_WORDS_LIMIT)
        {
          GtkTextIter start, end;
          gchar      *all;

          gtk_text_buffer_get_bounds (buffer, &start, &end);
          all = gtk_text_buffer_get_text (buffer, &start, &end, FALSE);
          append_count (text, (gint) count_words (all), "word", "words");
          g_free (all);
        }
      append_count (text, chars, "character", "characters");
    }
  if (!document_get_hex_view (d))
    g_string_append (text, "\nClick to go to a line");
  gtk_widget_set_tooltip_text (w->position_button, text->str);
  g_string_free (text, TRUE);
}

static gboolean
on_summary_timer (gpointer user_data)
{
  NotepadWindow *w = user_data;

  w->summary_timer = 0;
  if (!w->closing)
    update_summary (w);
  return G_SOURCE_REMOVE;
}

/* While typing: once, a moment after the last key. */
static void
schedule_summary (NotepadWindow *w)
{
  if (w->closing)
    return;
  if (w->summary_timer != 0)
    g_source_remove (w->summary_timer);
  w->summary_timer = g_timeout_add (300, on_summary_timer, w);
}

static void
set_shown (GtkWidget *widget, gboolean shown)
{
  if (gtk_widget_get_visible (widget) != shown)
    gtk_widget_set_visible (widget, shown);
}

/* The keys that change what typing does: Insert, Caps Lock, Num Lock. Each
 * is in the bar only while it is not as usual, so the bar is quiet until
 * there is something to say: typing writes over (OVR), capitals are locked
 * (CAPS), the number pad moves the cursor (NUM OFF). */
static void
update_indicators (NotepadWindow *w)
{
  Document  *d = current_document (w);
  GdkKeymap *keymap = gdk_keymap_get_for_display (
      gtk_widget_get_display (w->window));

  if (d == NULL || w->closing)
    return;
  /* The hexadecimal view only writes over: nothing to say there. */
  set_shown (w->overwrite_button,
             !document_get_hex_view (d) &&
                 gtk_text_view_get_overwrite (
                     editor_get_view (document_get_editor (d))));
  set_shown (w->caps_label, gdk_keymap_get_caps_lock_state (keymap));
  set_shown (w->num_label, !gdk_keymap_get_num_lock_state (keymap));
}

static void
on_keymap_changed (GdkKeymap *keymap, gpointer window)
{
  NotepadWindow *w = get_data (window);

  if (w != NULL)
    update_indicators (w);
}

/* Insert is the text view's own key: looked at after it. */
static gboolean
on_key_released (GtkWidget *widget, GdkEventKey *event, gpointer user_data)
{
  update_indicators (user_data);
  return FALSE;
}

static void
on_overwrite_clicked (GtkButton *button, gpointer user_data)
{
  NotepadWindow *w = user_data;
  Document      *d = current_document (w);
  GtkTextView   *view;

  if (d == NULL || document_get_hex_view (d))
    return;
  view = editor_get_view (document_get_editor (d));
  gtk_text_view_set_overwrite (view, !gtk_text_view_get_overwrite (view));
  update_indicators (w);
}

/* The character under the cursor and its code point; the names of those
 * that are not seen. */
static void
describe_character (Editor *editor, gchar *text, gsize size)
{
  GtkTextBuffer *buffer = editor_get_buffer (editor);
  GtkTextIter    at;
  gunichar       c;
  const gchar   *name = NULL;
  gchar          shown[8] = "";

  gtk_text_buffer_get_iter_at_mark (buffer, &at,
                                    gtk_text_buffer_get_insert (buffer));
  c = gtk_text_iter_get_char (&at);
  if (c == 0 || c == 0xfffc)
    {
      text[0] = '\0';          /* the end of the text */
      return;
    }
  /* Said only of what is not plain to see: a letter of the keyboard, a
   * space, a tab or a line break need no code. */
  if ((c >= 0x20 && c < 0x7f) || c == '\n' || c == '\r' || c == '\t')
    {
      text[0] = '\0';
      return;
    }
  switch (c)
    {
    case 0xa0: name = "No-break space"; break;
    case 0xfeff: name = "BOM"; break;
    default:
      if (g_unichar_isprint (c) && !g_unichar_isspace (c))
        shown[g_unichar_to_utf8 (c, shown)] = '\0';
      else
        name = g_unichar_isspace (c) ? "Space" : "Control";
    }
  g_snprintf (text, size, "%s  U+%04X", name != NULL ? name : shown, c);
}

/* The byte under the cursor of the hexadecimal view: where it is, and what
 * it is worth in decimal. */
static void
describe_byte (Document *d, gchar *text, gsize size)
{
  guint64 offset;
  guchar  value;

  if (document_hex_get_cursor (d, &offset, &value))
    g_snprintf (text, size,
                "Offset %" G_GUINT64_FORMAT "  ·  0x%02x  ·  %u", offset,
                value, value);
  else
    text[0] = '\0';
}

static void
update_position (NotepadWindow *w)
{
  Document *d = current_document (w);
  gint      line, column;
  gchar     text[96], at_cursor[64];

  if (d == NULL)
    return;
  gtk_label_set_text (GTK_LABEL (w->language_label),
                      syntax_label (editor_get_buffer (
                          document_get_editor (d))));
  if (document_get_hex_view (d))
    {
      g_strlcpy (text, document_hex_is_editable (d)
                           ? "Hexadecimal"
                           : "Hexadecimal, read-only", sizeof text);
      describe_byte (d, at_cursor, sizeof at_cursor);
    }
  else
    {
      gint chars, lines;

      describe_character (document_get_editor (d), at_cursor,
                          sizeof at_cursor);

      editor_get_cursor (document_get_editor (d), &line, &column);
      editor_get_selection_size (document_get_editor (d), &chars, &lines);
      if (lines > 1)
        g_snprintf (text, sizeof text, "Ln %d, Col %d  ·  %d selected, %d lines",
                    line, column, chars, lines);
      else if (lines == 1)
        g_snprintf (text, sizeof text, "Ln %d, Col %d  ·  %d selected", line,
                    column, chars);
      else
        g_snprintf (text, sizeof text, "Ln %d, Col %d", line, column);
    }
  gtk_label_set_text (GTK_LABEL (w->position_label), text);
  set_label (w->char_label, at_cursor);
  set_shown (w->char_label, at_cursor[0] != '\0');
  schedule_summary (w);
  update_indicators (w);
#ifdef G_OS_UNIX
  {
    gboolean can_run = command_selected (d);

    set_action_enabled (w, "run-selected", can_run);
    set_shown (w->run_button, can_run);
  }
#endif
}

/* ---- the session -------------------------------------------------------- */

/* Changes are written a moment after they stop: a burst of typing is one
 * write. */
#define SESSION_DELAY_MS 1500
/* Typing without a pause is written too, this often. */
#define SESSION_MOST_MS  5000

static guint    session_timer;
static gint64   session_first;       /* the first change not written yet */
static gboolean session_frozen;
static gboolean session_restoring;   /* opening it is not changing it */

static void
session_collect (NotepadWindow *w, Session *session, gboolean in_front)
{
  Document *front = current_document (w);
  guint     i;

  for (i = 0; i < w->documents->len; i++)
    {
      Document *d = g_ptr_array_index (w->documents, i);
      Editor   *e = document_get_editor (d);
      GFile    *file = document_get_file (d);
      gchar    *path = file != NULL ? g_file_get_path (file) : NULL;
      gchar    *text = NULL;
      SessionTab *tab;

      if (document_is_pristine (d))
        {
          g_free (path);
          continue;
        }
      /* The bytes written over in a binary file are not kept: they are
       * asked about before closing (confirm_binary_changes). */
      if (!document_is_binary (d) &&
          (path == NULL || document_holds_only_copy (d)))
        text = editor_get_text (e);
      if (in_front && d == front)
        session->current = session->tabs->len;
      tab = session_add (session, path, text, editor_get_cursor_offset (e));
      if (text != NULL)
        {
          tab->etag = g_strdup (document_get_etag (d));
          tab->encoding = g_strdup (document_get_encoding (d));
          tab->line_ending = g_strdup (document_get_line_ending (d));
        }
      g_free (text);
      g_free (path);
    }
}

static gboolean
save_session (GtkApplication *app, GError **error)
{
  GList   *l = gtk_application_get_windows (app);   /* the front one first */
  Session *session;
  gchar   *dir;
  gboolean saved;

  if (session_timer != 0)
    {
      g_source_remove (session_timer);
      session_timer = 0;
    }
  if (session_frozen)
    return TRUE;

  session = session_new ();
  for (; l != NULL; l = l->next)
    {
      NotepadWindow *w = get_data (l->data);

      if (w != NULL && !w->closing)
        session_collect (w, session, l == gtk_application_get_windows (app));
    }
  dir = session_default_dir ();
  saved = session_save (session, dir, error);
  if (saved)
    session_clear_adopted ();
  g_free (dir);
  session_free (session);
  return saved;
}

void
notepad_session_save_now (GtkApplication *app)
{
  GError *error = NULL;

  if (!save_session (app, &error))
    {
      g_warning ("Could not keep the session: %s", error->message);
      g_error_free (error);
    }
}

void
notepad_session_freeze (void)
{
  session_frozen = TRUE;
  if (session_timer != 0)
    {
      g_source_remove (session_timer);
      session_timer = 0;
    }
}

static gboolean
on_session_timer (gpointer user_data)
{
  session_timer = 0;
  notepad_session_save_now (GTK_APPLICATION (g_application_get_default ()));
  return G_SOURCE_REMOVE;
}

static void
session_changed (void)
{
  gint64 since;

  if (session_frozen || session_restoring ||
      g_application_get_default () == NULL)
    return;
  if (session_timer != 0)
    g_source_remove (session_timer);
  else
    session_first = g_get_monotonic_time ();
  since = (g_get_monotonic_time () - session_first) / 1000;
  session_timer = g_timeout_add (
      (guint) CLAMP (SESSION_MOST_MS - since, 0, SESSION_DELAY_MS),
      on_session_timer, NULL);
}

static void
on_text_changed (GtkTextBuffer *buffer, gpointer user_data)
{
  session_changed ();
}

/* GtkNotebook gives a tab the least its label asks for: that is the
 * name's length here, within bounds. */
static void
set_tab_text (GtkWidget *label, const gchar *text, gint most)
{
  gint chars = CLAMP ((gint) g_utf8_strlen (text, -1), 6, most);

  gtk_label_set_text (GTK_LABEL (label), text);
  gtk_label_set_width_chars (GTK_LABEL (label), chars);
  gtk_label_set_max_width_chars (GTK_LABEL (label), chars);
}

/* Unsaved changes in a tab: the name stands out and the × is a dot, as
 * in most editors; the × comes back under the pointer. */
static void
show_tab_modified (GtkWidget *page, gboolean modified)
{
  GtkWidget *label = g_object_get_data (G_OBJECT (page), TAB_LABEL_KEY);
  GtkWidget *close = g_object_get_data (G_OBJECT (page), TAB_CLOSE_KEY);
  GtkWidget *button;

  if (label == NULL || close == NULL)
    return;
  button = gtk_widget_get_parent (close);
  if (modified)
    gtk_style_context_add_class (gtk_widget_get_style_context (label),
                                 "notepad-modified");
  else
    gtk_style_context_remove_class (gtk_widget_get_style_context (label),
                                    "notepad-modified");
  g_object_set_data (G_OBJECT (close), "modified",
                     GINT_TO_POINTER (modified));
  gtk_stack_set_visible_child_name (
      GTK_STACK (close),
      modified && !(gtk_widget_get_state_flags (button) &
                    GTK_STATE_FLAG_PRELIGHT)
          ? "dot"
          : "close");
  gtk_widget_set_tooltip_text (button, modified
                                           ? "Close tab (unsaved changes)"
                                           : "Close tab");
}

static void
update_tab_label (Document *d)
{
  GtkWidget *label = g_object_get_data (G_OBJECT (page_of (d)),
                                        TAB_LABEL_KEY);
  Compare   *c = compare_of (d);
  gchar     *name, *path, *text;

  if (c != NULL)
    {
      /* "left ⇆ right", each name with its star. */
      Document *side[2] = { compare_get_left (c), compare_get_right (c) };
      gchar    *names[2], *paths[2];
      gint      i;

      compare_update_names (c);
      if (label == NULL)
        return;
      for (i = 0; i < 2; i++)
        {
          gchar *plain = document_get_name (side[i]);

          names[i] = g_strdup_printf (
              "%s%s", document_is_modified (side[i]) ? "*" : "", plain);
          paths[i] = document_get_path (side[i]);
          g_free (plain);
        }
      show_tab_modified (page_of (d), document_is_modified (side[0]) ||
                                          document_is_modified (side[1]));
      text = g_strdup_printf ("%s ⇆ %s", names[0], names[1]);
      path = g_strdup_printf ("%s\n%s", paths[0], paths[1]);
      set_tab_text (label, text, 44);
      gtk_widget_set_tooltip_text (label, path);
      g_free (text);
      g_free (path);
      for (i = 0; i < 2; i++)
        {
          g_free (names[i]);
          g_free (paths[i]);
        }
      return;
    }
  if (label == NULL)
    return;
  name = document_get_name (d);
  path = document_get_path (d);
  show_tab_modified (page_of (d), document_is_modified (d));
  text = g_strdup_printf ("%s%s", document_is_modified (d) ? "*" : "", name);
  set_tab_text (label, text, 28);
  gtk_widget_set_tooltip_text (label, path);
  g_free (text);
  g_free (path);
  g_free (name);
}

static gboolean has_changes_to_show (Document *d);

/* Title, status bar and the actions that depend on the document in front. */
static void
update_window (NotepadWindow *w)
{
  Document *d = current_document (w);
  Editor   *editor;
  gchar    *name, *path, *title;
  gboolean  text_shown;
  GAction  *hex;

  if (d == NULL)
    return;
  editor = document_get_editor (d);
  text_shown = !document_get_hex_view (d);

  name = document_get_name (d);
  path = document_get_path (d);
  title = g_strdup_printf ("%s%s — %s", document_is_modified (d) ? "*" : "",
                           name, APP_TITLE);
  gtk_window_set_title (GTK_WINDOW (w->window), title);
  update_summary (w);
  gtk_label_set_text (GTK_LABEL (w->line_ending_label),
                      document_get_line_ending (d));
  gtk_label_set_text (GTK_LABEL (w->encoding_label),
                      document_get_encoding (d));
  g_free (title);
  g_free (path);
  g_free (name);
  update_position (w);

  /* A binary file can only be looked at; the hexadecimal view of a text
   * can be left, but not typed in. */
  set_action_enabled (w, "save", !document_is_read_only (d));
  set_action_enabled (w, "copy-path", document_get_file (d) != NULL);
  set_action_enabled (w, "open-folder", document_get_file (d) != NULL);
  /* The notebook, not the list of documents: on "page-removed" the list
   * still has the tab going away. */
  set_action_enabled (
      w, "close-others",
      gtk_notebook_get_n_pages (GTK_NOTEBOOK (w->notebook)) > 1);
  set_action_enabled (
      w, "close-right",
      gtk_notebook_get_current_page (GTK_NOTEBOOK (w->notebook)) <
          gtk_notebook_get_n_pages (GTK_NOTEBOOK (w->notebook)) - 1);
  /* A large file opened read-only can be saved elsewhere; one read a part
   * at a time cannot. */
  set_action_enabled (w, "save-as", !document_is_windowed (d));
  set_action_enabled (w, "reload", document_get_file (d) != NULL);
  set_action_enabled (w, "undo", text_shown ? editor_can_undo (editor)
                                            : document_hex_can_undo (d));
  set_action_enabled (w, "redo", text_shown ? editor_can_redo (editor)
                                            : document_hex_can_redo (d));
  set_action_enabled (w, "cut", text_shown && !document_is_read_only (d));
  set_action_enabled (w, "paste", text_shown && !document_is_read_only (d));
  set_action_enabled (w, "find", text_shown);
  set_action_enabled (w, "replace", text_shown &&
                                         !document_is_read_only (d));
  search_bar_update (w->search, text_shown && !document_is_read_only (d));
  set_action_enabled (w, "find-next", text_shown);
  set_action_enabled (w, "go-to-line", text_shown);
  set_action_enabled (w, "open-selection", text_shown);
#ifdef G_OS_UNIX
  set_action_enabled (w, "run-selection", text_shown);
  set_action_enabled (w, "run-outside", text_shown);
#endif
  set_action_enabled (w, "save-all", can_save_all (w));
  set_action_enabled (w, "encoding", text_shown &&
                                          !document_is_read_only (d));
  g_simple_action_set_state (
      G_SIMPLE_ACTION (g_action_map_lookup_action (G_ACTION_MAP (w->window),
                                                   "encoding")),
      g_variant_new_string (document_get_encoding (d) != NULL
                                ? document_get_encoding (d)
                                : ""));
  set_action_enabled (w, "find-previous", text_shown);
  set_action_enabled (w, "convert-lf", text_shown &&
                                            !document_is_read_only (d));
  set_action_enabled (w, "convert-crlf", text_shown &&
                                              !document_is_read_only (d));
  set_action_enabled (w, "compact", text_shown && !document_is_read_only (d) &&
                                         !document_is_windowed (d) &&
                                         w->formatting == NULL);
  set_action_enabled (w, "format", text_shown && !document_is_read_only (d) &&
                                        !document_is_windowed (d) &&
                                        w->formatting == NULL);
  set_action_enabled (w, "hex-view", !document_is_binary (d) &&
                                          !document_is_windowed (d));
  set_action_enabled (w, "compare", compare_of (d) == NULL);
  set_action_enabled (w, "show-changes", has_changes_to_show (d));

  hex = g_action_map_lookup_action (G_ACTION_MAP (w->window), "hex-view");
  g_simple_action_set_state (G_SIMPLE_ACTION (hex),
                             g_variant_new_boolean (!text_shown));
}

static void
on_document_state_changed (Document *d, gpointer user_data)
{
  NotepadWindow *w = user_data;

  update_tab_label (d);
  set_action_enabled (w, "save-all", can_save_all (w));
  if (d == current_document (w))
    update_window (w);
}

static void
on_document_cursor_moved (Document *d, gpointer user_data)
{
  NotepadWindow *w = user_data;
  Editor        *editor = document_get_editor (d);

  if (d != current_document (w))
    return;
  update_position (w);
  if (!document_get_hex_view (d))
    {
      set_action_enabled (w, "undo", editor_can_undo (editor));
      set_action_enabled (w, "redo", editor_can_redo (editor));
    }
  else
    {
      set_action_enabled (w, "undo", document_hex_can_undo (d));
      set_action_enabled (w, "redo", document_hex_can_redo (d));
    }
}

/* ---- dialogs ------------------------------------------------------------ */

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

/* The look of an answer: one that destroys something is red, the one
 * proposed (the default, unless it destroys) in the accent colour. */
static void
style_answer (GtkWidget *button, gboolean is_default)
{
  static const gchar *const destructive[] = {
    "Delete", "Overwrite", "Discard", "Close without", "Don't Save",
    "Do not save", "Replace", NULL
  };
  gchar       *plain = g_strdup (gtk_button_get_label (GTK_BUTTON (button)));
  const gchar *const *word;
  gboolean     destroys = FALSE;
  gchar       *underscore;

  /* "_Delete" reads "Delete". */
  while ((underscore = strchr (plain, '_')) != NULL)
    memmove (underscore, underscore + 1, strlen (underscore));
  for (word = destructive; *word != NULL && !destroys; word++)
    destroys = g_str_has_prefix (plain, *word);
  if (destroys)
    gtk_style_context_add_class (gtk_widget_get_style_context (button),
                                 GTK_STYLE_CLASS_DESTRUCTIVE_ACTION);
  else if (is_default && !g_str_equal (plain, "Cancel"))
    gtk_style_context_add_class (gtk_widget_get_style_context (button),
                                 GTK_STYLE_CLASS_SUGGESTED_ACTION);
  g_free (plain);
}

/* A question with named answers: (label, response) pairs, NULL at the end.
 * The last one is the default. Returns the response chosen. */
static gint
ask (NotepadWindow *w, const gchar *question, const gchar *detail, ...)
{
  GtkWidget   *dialog = gtk_message_dialog_new (
      GTK_WINDOW (w->window), GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
      GTK_MESSAGE_QUESTION, GTK_BUTTONS_NONE, "%s", question);
  const gchar *label;
  gint         response = GTK_RESPONSE_CANCEL;
  GtkWidget   *button = NULL;
  va_list      args;

  gtk_message_dialog_format_secondary_text (GTK_MESSAGE_DIALOG (dialog),
                                            "%s", detail);
  va_start (args, detail);
  while ((label = va_arg (args, const gchar *)) != NULL)
    {
      response = va_arg (args, gint);
      if (button != NULL)
        style_answer (button, FALSE);
      button = gtk_dialog_add_button (GTK_DIALOG (dialog), label, response);
    }
  va_end (args);
  if (button != NULL)
    style_answer (button, TRUE);
  gtk_dialog_set_default_response (GTK_DIALOG (dialog), response);

  response = gtk_dialog_run (GTK_DIALOG (dialog));
  gtk_widget_destroy (dialog);
  return response;
}

/* Asks for the files to open, more than one with `several`. A list of
 * GFile, empty if cancelled: free it with g_slist_free_full(). */
static GSList *
choose_to_open (NotepadWindow *w, const gchar *title, gboolean several)
{
  GtkFileChooserNative *chooser = gtk_file_chooser_native_new (
      title, GTK_WINDOW (w->window), GTK_FILE_CHOOSER_ACTION_OPEN, "_Open",
      "_Cancel");
  GSList *files = NULL;

  gtk_file_chooser_set_select_multiple (GTK_FILE_CHOOSER (chooser), several);
  if (gtk_native_dialog_run (GTK_NATIVE_DIALOG (chooser)) ==
      GTK_RESPONSE_ACCEPT)
    files = gtk_file_chooser_get_files (GTK_FILE_CHOOSER (chooser));
  g_object_unref (chooser);
  return files;
}

/* Asks where to save. Returns NULL if cancelled. */
static GFile *
choose_to_save (NotepadWindow *w, Document *d)
{
  GtkFileChooserNative *chooser = gtk_file_chooser_native_new (
      "Save As", GTK_WINDOW (w->window), GTK_FILE_CHOOSER_ACTION_SAVE,
      "_Save", "_Cancel");
  GFile *file = NULL;

  gtk_file_chooser_set_do_overwrite_confirmation (GTK_FILE_CHOOSER (chooser),
                                                  TRUE);
  if (document_get_file (d) != NULL)
    gtk_file_chooser_set_file (GTK_FILE_CHOOSER (chooser),
                               document_get_file (d), NULL);
  else
    gtk_file_chooser_set_current_name (GTK_FILE_CHOOSER (chooser),
                                       "Untitled.txt");
  if (gtk_native_dialog_run (GTK_NATIVE_DIALOG (chooser)) ==
      GTK_RESPONSE_ACCEPT)
    file = gtk_file_chooser_get_file (GTK_FILE_CHOOSER (chooser));
  g_object_unref (chooser);
  return file;
}

/* ---- where the cursor was, file by file ---------------------------------- */

static void
remember_position (Document *d)
{
  GFile *file = document_get_file (d);
  gchar *path;
  gint   line, column;

  /* A file read a part at a time has no single position to keep. */
  if (file == NULL || document_is_windowed (d) || document_is_binary (d))
    return;
  path = g_file_get_path (file);
  if (path == NULL)
    return;
  editor_get_cursor (document_get_editor (d), &line, &column);
  positions_remember (NULL, path, line, column);
  g_free (path);
}

static void
recall_position (Document *d)
{
  GFile *file = document_get_file (d);
  gchar *path;
  gint   line, column;

  if (file == NULL || document_is_windowed (d) || document_is_binary (d))
    return;
  /* Preferences: every file at its start. Where it was is still kept, for
   * when the choice is turned back. */
  if (!settings_get ()->reopen_where_left)
    return;
  path = g_file_get_path (file);
  if (path != NULL && positions_recall (NULL, path, &line, &column))
    editor_set_cursor (document_get_editor (d), line, column);
  g_free (path);
}

/* ---- loading and saving ------------------------------------------------- */

static gboolean
load_into (NotepadWindow *w, Document *d, GFile *file)
{
  GError *error = NULL;
  gboolean reload = document_get_file (d) != NULL;
  gboolean discarded = document_is_modified (d);
  gboolean changed = reload && document_check_disk (d);

  if (document_load (d, file, &error))
    {
      gchar *name = document_get_name (d);
      gchar *message = g_strdup_printf ("%s %s%s", reload ? "Reloaded" : "Opened",
                                        name, changed ? " (changed on disk)" : "");

      if (discarded)
        on_document_activity (d, "Discarded changes to", w);
      log_activity (w, message);
      g_free (message);
      {                                 /* open again: out of Recent */
        GApplication *app = G_APPLICATION (
            gtk_window_get_application (GTK_WINDOW (w->window)));
        gchar        *path = g_file_get_path (file);

        if (app != NULL)
          notepad_app_recent_opened (app, path);
        g_free (path);
      }
      /* A line too long to scroll along, and slow to move in unwrapped:
       * Word Wrap goes on, where the View menu shows it and turns it off. */
      if (document_has_long_lines (d) && !settings_get ()->wrap)
        {
          g_action_group_change_action_state (
              G_ACTION_GROUP (gtk_window_get_application (
                  GTK_WINDOW (w->window))),
              "wrap", g_variant_new_boolean (TRUE));
          log_activity (w, "Word Wrap turned on: a line too long to "
                           "scroll along (View > Word Wrap)");
        }
      g_free (name);
      return TRUE;
    }

  if (g_error_matches (error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND) &&
      document_get_file (d) == NULL)
    {
      /* "manzolo-notepad new.txt": start the file that is not there yet. */
      g_error_free (error);
      document_start_new_file (d, file);
      on_document_activity (d, "Started new file", w);
      return TRUE;
    }
  show_error (w, "Could not open the file", error);
  g_error_free (error);
  return FALSE;
}

/* Saves `d` to `file`. With `check_disk` the file is not written over if
 * another program changed it since it was read: the user decides. */
static gboolean
save_to (NotepadWindow *w, Document *d, GFile *file, gboolean check_disk)
{
  GError *error = NULL;

  for (;;)
    {
      if (document_save (d, file, check_disk, &error))
        return TRUE;

      if (g_error_matches (error, G_IO_ERROR, G_IO_ERROR_WRONG_ETAG))
        {
          gchar *name = document_get_name (d);
          gchar *question = g_strdup_printf (
              "“%s” was changed by another program", name);
          gint   response = ask (
              w, question,
              "The file on disk is no longer the one you opened. "
              "Overwriting it discards the other program's changes; "
              "reloading it discards yours.",
              "_Overwrite", RESPONSE_OVERWRITE,
              "_Reload from Disk", RESPONSE_RELOAD,
              "_Cancel", GTK_RESPONSE_CANCEL, NULL);

          g_free (question);
          g_free (name);
          g_clear_error (&error);
          if (response == RESPONSE_OVERWRITE)
            {
              check_disk = FALSE;
              continue;
            }
          if (response == RESPONSE_RELOAD)
            load_into (w, d, file);
          return FALSE;
        }

      /* The text gained characters that the file's encoding does not have:
       * never drop them silently. */
      if (g_error_matches (error, G_CONVERT_ERROR,
                           G_CONVERT_ERROR_ILLEGAL_SEQUENCE))
        {
          gchar *question = g_strdup_printf (
              "The text has characters that the %s encoding lacks",
              document_get_encoding (d));
          gint   response = ask (
              w, question,
              "The file can be saved as UTF-8, which keeps them all.",
              "_Cancel", GTK_RESPONSE_CANCEL,
              "Save as _UTF-8", GTK_RESPONSE_ACCEPT, NULL);

          g_free (question);
          g_clear_error (&error);
          if (response != GTK_RESPONSE_ACCEPT)
            return FALSE;
          document_set_encoding (d, FILEIO_UTF8);
          continue;
        }

      show_error (w, "Could not save the file", error);
      g_error_free (error);
      return FALSE;
    }
}

static gboolean
save_as (NotepadWindow *w, Document *d)
{
  GFile   *file = choose_to_save (w, d);
  gboolean ok;

  if (file == NULL)
    return FALSE;
  /* The file chooser has already asked about writing over another file. */
  ok = save_to (w, d, file, FALSE);
  g_object_unref (file);
  return ok;
}

static gboolean
save (NotepadWindow *w, Document *d)
{
  gboolean ok;
  GFile   *file;

  if (document_get_file (d) == NULL)
    return save_as (w, d);

  /* Saving replaces the document's file object: keep this one alive. */
  file = g_object_ref (document_get_file (d));
  ok = save_to (w, d, file, TRUE);
  g_object_unref (file);
  return ok;
}

/* ---- the changes not saved yet ----------------------------------------- */

/* Can the changes of `d` be shown: modified, with a file to compare. */
static gboolean
has_changes_to_show (Document *d)
{
  return d != NULL && document_is_modified (d) &&
         document_get_file (d) != NULL && !document_is_binary (d) &&
         !document_is_windowed (d);
}

/* The text of `d` beside what its file holds, removed lines in red and
 * added ones in green; Save, Discard Changes or Close. Returns
 * RESPONSE_SAVE, RESPONSE_DISCARD or GTK_RESPONSE_CLOSE. */
static gint
show_changes (NotepadWindow *w, Document *d)
{
  GError    *error = NULL;
  gchar     *saved = NULL, *encoding = NULL, *now, *name, *title;
  gchar     *summary = NULL;
  GtkWidget *dialog, *view, *label, *box, *button;
  gint       response;

  if (!fileio_load (document_get_file (d), &saved, &encoding, NULL, &error))
    {
      show_error (w, "The saved file cannot be read", error);
      g_error_free (error);
      return GTK_RESPONSE_CLOSE;
    }
  now = editor_get_text (document_get_editor (d));
  name = document_get_name (d);
  title = g_strdup_printf ("Changes to “%s”", name);
  dialog = gtk_dialog_new_with_buttons (
      title, GTK_WINDOW (w->window),
      GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
      "_Discard Changes", RESPONSE_DISCARD, "_Close", GTK_RESPONSE_CLOSE,
      "_Save", RESPONSE_SAVE, NULL);
  button = gtk_dialog_get_widget_for_response (GTK_DIALOG (dialog),
                                               RESPONSE_DISCARD);
  style_answer (button, FALSE);
  gtk_widget_set_tooltip_text (button, "Back to the saved file: the "
                                       "changes are lost");
  style_answer (gtk_dialog_get_widget_for_response (GTK_DIALOG (dialog),
                                                    RESPONSE_SAVE),
                TRUE);
  gtk_dialog_set_default_response (GTK_DIALOG (dialog), GTK_RESPONSE_CLOSE);
  gtk_window_set_default_size (GTK_WINDOW (dialog), 760, 520);

  view = changes_view_new (saved, now, &summary);
  g_object_set_data (G_OBJECT (dialog), "notepad-changes-view", view);
  label = gtk_label_new (NULL);
  {
    gchar *markup = g_markup_printf_escaped (
        "<b>%s</b>\nThe saved file, and the text as it is now: "
        "<span foreground=\"#d9534f\">− removed</span>, "
        "<span foreground=\"#4caf50\">+ added</span>.",
        summary);

    gtk_label_set_markup (GTK_LABEL (label), markup);
    g_free (markup);
  }
  gtk_label_set_xalign (GTK_LABEL (label), 0.0);
  box = gtk_dialog_get_content_area (GTK_DIALOG (dialog));
  gtk_box_set_spacing (GTK_BOX (box), 8);
  g_object_set (label, "margin-start", 12, "margin-end", 12, "margin-top", 10,
                NULL);
  gtk_box_pack_start (GTK_BOX (box), label, FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (box), view, TRUE, TRUE, 0);
  gtk_widget_show_all (box);

  response = gtk_dialog_run (GTK_DIALOG (dialog));
  gtk_widget_destroy (dialog);
  g_free (summary);
  g_free (title);
  g_free (name);
  g_free (now);
  g_free (saved);
  g_free (encoding);
  return response == RESPONSE_SAVE || response == RESPONSE_DISCARD
             ? response
             : GTK_RESPONSE_CLOSE;
}

/* Discard Changes: the document as its file is, at once. */
static void
discard_changes (NotepadWindow *w, Document *d)
{
  GFile *file = g_object_ref (document_get_file (d));

  load_into (w, d, file);
  g_object_unref (file);
}

/* Before throwing a document away (close, reload). Returns TRUE when it is
 * safe to go on: nothing to lose, saved now, or the user said so. */
static gboolean
confirm_discard (NotepadWindow *w, Document *d)
{
  gchar *name, *question;
  gint   response;

  if (!document_holds_only_copy (d))
    return TRUE;

  /* Show what the question is about. */
  gtk_notebook_set_current_page (
      GTK_NOTEBOOK (w->notebook),
      page_num_of (w, d));

  name = document_get_name (d);
  question = g_strdup_printf (document_is_modified (d)
                                  ? "Save the changes to “%s”?"
                                  : "“%s” is no longer on disk. Save it again?",
                              name);
  do
    {
      if (has_changes_to_show (d))
        response = ask (w, question,
                        "If you don't save, the changes will be lost.",
                        "_Don't Save", RESPONSE_DISCARD,
                        "_Cancel", GTK_RESPONSE_CANCEL,
                        "Show C_hanges…", RESPONSE_SHOW_CHANGES,
                        "_Save", RESPONSE_SAVE, NULL);
      else
        response = ask (w, question,
                        document_is_modified (d)
                            ? "If you don't save, the changes will be lost."
                            : "If you don't save, its text will be lost.",
                        "_Don't Save", RESPONSE_DISCARD,
                        "_Cancel", GTK_RESPONSE_CANCEL,
                        "_Save", RESPONSE_SAVE, NULL);
      /* Looked at, then decided there; Close asks again. */
      if (response == RESPONSE_SHOW_CHANGES)
        {
          gint seen = show_changes (w, d);

          if (seen == RESPONSE_SAVE || seen == RESPONSE_DISCARD)
            response = seen;
        }
    }
  while (response == RESPONSE_SHOW_CHANGES);
  g_free (question);
  g_free (name);

  if (response == RESPONSE_SAVE)
    return save (w, d);
  return response == RESPONSE_DISCARD;
}

/* ---- tabs --------------------------------------------------------------- */

static gboolean is_fullscreen (GtkWidget *window);

static void
destroy_window (NotepadWindow *w)
{
  Settings *settings = settings_get ();

  guint     i;

  /* The size to come back to: not the screen's. */
  if (!gtk_window_is_maximized (GTK_WINDOW (w->window)) &&
      !is_fullscreen (w->window))
    gtk_window_get_size (GTK_WINDOW (w->window), &settings->width,
                         &settings->height);
  for (i = 0; i < w->documents->len; i++)
    remember_position (g_ptr_array_index (w->documents, i));
  if (w->activity_timer != 0)
    {
      g_source_remove (w->activity_timer);
      w->activity_timer = 0;
    }
  if (w->summary_timer != 0)
    {
      g_source_remove (w->summary_timer);
      w->summary_timer = 0;
    }
  w->closing = TRUE;
  for (i = 0; i < w->documents->len; i++)
    {
      Document *d = g_ptr_array_index (w->documents, i);
      Compare  *c = compare_of (d);

      if (c != NULL)
        {
          g_object_set_data (G_OBJECT (document_get_widget (
                                 compare_get_left (c))),
                             COMPARE_DATA_KEY, NULL);
          g_object_set_data (G_OBJECT (document_get_widget (
                                 compare_get_right (c))),
                             COMPARE_DATA_KEY, NULL);
          compare_free (c);
        }
    }
  gtk_widget_destroy (w->window);
}

/* Removes the tab of `d`, without asking. The window goes with its last
 * tab, and the session forgets it: the user closed it. */
static void stop_compare (NotepadWindow *w, Compare *c);

static void
remove_document (NotepadWindow *w, Document *d, gboolean closed)
{
  if (closed)
    {
      GFile *file = document_get_file (d);

      if (document_is_modified (d))
        on_document_activity (d, "Discarded changes to", w);
      on_document_activity (d, "Closed tab", w);
      if (file != NULL)                 /* Recently Closed */
        {
          gchar *path = g_file_get_path (file);

          notepad_app_recent_closed (
              G_APPLICATION (gtk_window_get_application (
                  GTK_WINDOW (w->window))), path);
          g_free (path);
        }
    }
  /* Out of a comparison first: the other side stays, in its own tab. */
  if (compare_of (d) != NULL)
    stop_compare (w, compare_of (d));
  if (w->documents->len == 1)
    {
      GtkApplication *app = gtk_window_get_application (GTK_WINDOW (w->window));

      destroy_window (w);
      if (app != NULL)
        notepad_session_save_now (app);
      return;
    }
  remember_position (d);
  gtk_notebook_remove_page (
      GTK_NOTEBOOK (w->notebook),
      page_num_of (w, d));
  g_ptr_array_remove (w->documents, d);       /* which frees it */
}

static void
close_document (NotepadWindow *w, Document *d)
{
  if (confirm_discard (w, d))
    remove_document (w, d, TRUE);
}

/* The × of a tab, or a click on it with the middle button: asks first if
 * there are changes. */
static void
close_tab_of_document (NotepadWindow *w, Document *d)
{
  if (compare_of (d) != NULL)
    {
      /* The tab of a comparison: both files go. */
      Document *left = compare_get_left (compare_of (d));
      Document *right = compare_get_right (compare_of (d));

      if (confirm_discard (w, left) && confirm_discard (w, right))
        {
          remove_document (w, left, TRUE);
          remove_document (w, right, TRUE);
        }
      return;
    }
  close_document (w, d);
}

static void
on_tab_close_clicked (GtkButton *button, gpointer user_data)
{
  NotepadWindow *w = get_data (gtk_widget_get_toplevel (GTK_WIDGET (button)));

  if (w != NULL)
    close_tab_of_document (w, user_data);
}

static gboolean on_tab_button_press (GtkWidget *widget, GdkEventButton *event,
                                     gpointer user_data);

/* Under the pointer the dot is a × again: the button closes the tab. */
static gboolean
on_tab_close_crossing (GtkWidget *button, GdkEventCrossing *event,
                       gpointer user_data)
{
  GtkWidget *close = user_data;
  gboolean   modified = GPOINTER_TO_INT (g_object_get_data (G_OBJECT (close),
                                                            "modified"));

  gtk_stack_set_visible_child_name (
      GTK_STACK (close),
      modified && event->type == GDK_LEAVE_NOTIFY ? "dot" : "close");
  return FALSE;
}

static GtkWidget *
build_tab_label (GtkWidget *page, Document *d)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 4);
  GtkWidget *label = gtk_label_new ("");
  GtkWidget *button = gtk_button_new ();
  GtkWidget *close = gtk_stack_new ();
  GtkWidget *dot = gtk_label_new ("●");

  /* As wide as the name, between bounds (set_tab_text): short names make
   * short tabs, a long one is cut in the middle. */
  gtk_label_set_ellipsize (GTK_LABEL (label), PANGO_ELLIPSIZE_MIDDLE);
  gtk_button_set_relief (GTK_BUTTON (button), GTK_RELIEF_NONE);
  gtk_widget_set_focus_on_click (button, FALSE);
  gtk_widget_set_tooltip_text (button, "Close tab");
  g_signal_connect (button, "clicked", G_CALLBACK (on_tab_close_clicked), d);
  gtk_style_context_add_class (gtk_widget_get_style_context (dot),
                               "notepad-modified-dot");
  gtk_stack_add_named (GTK_STACK (close),
                       gtk_image_new_from_icon_name ("window-close-symbolic",
                                                     GTK_ICON_SIZE_MENU),
                       "close");
  gtk_stack_add_named (GTK_STACK (close), dot, "dot");
  gtk_stack_set_homogeneous (GTK_STACK (close), TRUE);
  gtk_container_add (GTK_CONTAINER (button), close);
  g_signal_connect (button, "enter-notify-event",
                    G_CALLBACK (on_tab_close_crossing), close);
  g_signal_connect (button, "leave-notify-event",
                    G_CALLBACK (on_tab_close_crossing), close);

  gtk_box_pack_start (GTK_BOX (box), label, TRUE, TRUE, 0);
  gtk_box_pack_start (GTK_BOX (box), button, FALSE, FALSE, 0);
  gtk_widget_show_all (box);

  g_object_set_data (G_OBJECT (page), TAB_LABEL_KEY, label);
  g_object_set_data (G_OBJECT (page), TAB_CLOSE_KEY, close);

  {
    /* A box gets no clicks of its own: an event box around it does. */
    GtkWidget *events = gtk_event_box_new ();

    gtk_event_box_set_visible_window (GTK_EVENT_BOX (events), FALSE);
    gtk_container_add (GTK_CONTAINER (events), box);
    g_signal_connect (events, "button-press-event",
                      G_CALLBACK (on_tab_button_press), d);
    gtk_widget_show (events);
    return events;
  }
}

/* ---- the menu of a tab -------------------------------------------------- */

static NotepadFolderOpener folder_opener;

void
notepad_window_set_folder_opener (NotepadFolderOpener opener)
{
  folder_opener = opener;
}

static gboolean
open_folder_for_real (const gchar *uri, GError **error)
{
  GAppLaunchContext *context = notepad_app_launch_context ();
  gboolean           ok = g_app_info_launch_default_for_uri (uri, context,
                                                             error);

  g_object_unref (context);
  return ok;
}

static gboolean
destroy_later (gpointer widget)
{
  gtk_widget_destroy (widget);
  return G_SOURCE_REMOVE;
}

/* Not from inside its own "closed": GTK still holds it there. */
static void
on_tab_menu_closed (GtkPopover *popover, gpointer user_data)
{
  /* Held: the tab it points at may go first (its "Close"). */
  g_idle_add_full (G_PRIORITY_DEFAULT_IDLE, destroy_later,
                   g_object_ref (popover), g_object_unref);
}

/* The right button on a tab: brings it to the front, then offers what is
 * done to a tab. */
static gboolean
on_tab_button_press (GtkWidget *widget, GdkEventButton *event,
                     gpointer user_data)
{
  Document      *d = user_data;
  GtkWidget     *toplevel = gtk_widget_get_toplevel (widget);
  NotepadWindow *w = get_data (toplevel);
  GMenu         *model, *section;
  GtkWidget     *menu;

  if (w == NULL || event->type != GDK_BUTTON_PRESS)
    return FALSE;
  if (event->button == GDK_BUTTON_MIDDLE)       /* closes, like its × */
    {
      close_tab_of_document (w, d);
      return TRUE;
    }
  if (event->button != GDK_BUTTON_SECONDARY)
    return FALSE;
  gtk_notebook_set_current_page (
      GTK_NOTEBOOK (w->notebook),
      page_num_of (w, d));

  model = g_menu_new ();
  section = g_menu_new ();
  g_menu_append (section, "Copy _Path", "win.copy-path");
  g_menu_append (section, "Copy _Name", "win.copy-name");
  g_menu_append (section, "Open Containing _Folder", "win.open-folder");
  g_menu_append (section, "Co_mpare With…", "win.compare");
  g_menu_append_section (model, NULL, G_MENU_MODEL (section));
  g_object_unref (section);
  section = g_menu_new ();
  g_menu_append (section, "_Close", "win.close-tab");
  g_menu_append (section, "Close _Others", "win.close-others");
  g_menu_append (section, "Close Tabs to the _Right", "win.close-right");
  g_menu_append_section (model, NULL, G_MENU_MODEL (section));
  g_object_unref (section);

  /* A popover under the tab: it lives inside the window. */
  menu = gtk_popover_new_from_model (widget, G_MENU_MODEL (model));
  gtk_popover_set_position (GTK_POPOVER (menu), GTK_POS_BOTTOM);
  g_signal_connect (menu, "closed", G_CALLBACK (on_tab_menu_closed), NULL);
  gtk_popover_popup (GTK_POPOVER (menu));
  g_object_unref (model);
  return TRUE;
}

/* "Ricarica" in the bar of a document: the click is the confirmation. */
static void
on_document_reload_requested (Document *d, gpointer user_data)
{
  NotepadWindow *w = user_data;
  GFile         *file = g_object_ref (document_get_file (d));

  load_into (w, d, file);
  g_object_unref (file);
}

/* Esc closes the search bar wherever the cursor is: in its boxes or in
 * the text. A column selection in the text takes its Esc first. */
#ifdef G_OS_UNIX
static gboolean terminal_key_press (NotepadWindow *w, GdkEventKey *event);
static gboolean confirm_running (NotepadWindow *w);
#endif

static gboolean
on_window_key_press (GtkWidget *widget, GdkEventKey *event,
                     gpointer user_data)
{
  NotepadWindow *w = user_data;
  Document      *d = current_document (w);

#ifdef G_OS_UNIX
  if (terminal_key_press (w, event))
    return TRUE;
#endif
  /* The function keys are taken here, ahead of GTK: it keeps F1 for the
   * help of its widgets, and some versions (3.24.49) can take Ctrl+F4 for
   * F4, when both do something. */
  if (event->keyval >= GDK_KEY_F1 && event->keyval <= GDK_KEY_F12)
    {
      GtkApplication *app = gtk_window_get_application (GTK_WINDOW (widget));
      guint           state = event->state &
                              gtk_accelerator_get_default_mod_mask ();
      gchar          *accel = gtk_accelerator_name (event->keyval, state);
      gchar         **actions = app != NULL
                                    ? gtk_application_get_actions_for_accel (
                                          app, accel)
                                    : NULL;
      gboolean        found = actions != NULL && actions[0] != NULL;

      /* What the shortcuts say it does, which may be nothing. */
      if (found && g_str_has_prefix (actions[0], "app."))
        g_action_group_activate_action (G_ACTION_GROUP (app), actions[0] + 4,
                                        NULL);
      else if (found && g_str_has_prefix (actions[0], "win."))
        g_action_group_activate_action (G_ACTION_GROUP (widget),
                                        actions[0] + 4, NULL);
      g_strfreev (actions);
      g_free (accel);
      if (found || (event->keyval == GDK_KEY_F1 && state == 0))
        return TRUE;
    }
  if (event->keyval != GDK_KEY_Escape || !search_bar_is_open (w->search))
    return FALSE;
  if (d != NULL && editor_column_active (document_get_editor (d)))
    return FALSE;
  search_bar_close (w->search);
  return TRUE;
}

/* Ctrl+wheel zooms the text, as Ctrl+plus and Ctrl+minus. A touchpad sends
 * small steps: they add up to one before the size changes. */
static gboolean
on_view_scroll (GtkWidget *widget, GdkEventScroll *event, gpointer user_data)
{
  NotepadWindow  *w = user_data;
  GtkApplication *app = gtk_window_get_application (GTK_WINDOW (w->window));
  static gdouble  pending;
  gint            steps = 0;

  if ((event->state & gtk_accelerator_get_default_mod_mask ()) !=
          GDK_CONTROL_MASK ||
      app == NULL)
    return FALSE;
  if (event->direction == GDK_SCROLL_UP)
    steps = 1;
  else if (event->direction == GDK_SCROLL_DOWN)
    steps = -1;
  else if (event->direction == GDK_SCROLL_SMOOTH)
    {
      pending -= event->delta_y;
      steps = (gint) pending;
      pending -= steps;
    }
  for (; steps > 0; steps--)
    g_action_group_activate_action (G_ACTION_GROUP (app), "zoom-in", NULL);
  for (; steps < 0; steps++)
    g_action_group_activate_action (G_ACTION_GROUP (app), "zoom-out", NULL);
  return TRUE;
}

/* A page for `child` with a tab named after `d`, at `position` (-1: the
 * end). Returns where it went. */
static gint
insert_page (NotepadWindow *w, GtkWidget *child, Document *d, gint position)
{
  gint page = gtk_notebook_insert_page (GTK_NOTEBOOK (w->notebook), child,
                                        build_tab_label (child, d), position);

  gtk_notebook_set_tab_reorderable (GTK_NOTEBOOK (w->notebook), child, TRUE);
  update_tab_label (d);
  return page;
}

/* ---- files dropped on the window ---------------------------------------- */

/* Opens the files of a drop, each in its tab as from File > Open. FALSE
 * when the drop carries no file (text dragged from somewhere). */
static gboolean
open_dropped (NotepadWindow *w, GtkSelectionData *data)
{
  gchar  **uris = gtk_selection_data_get_uris (data);
  gboolean opened = FALSE;
  guint    i;

  for (i = 0; uris != NULL && uris[i] != NULL; i++)
    {
      GFile *file = g_file_new_for_uri (uris[i]);

      /* Local files only: a web link dropped here is not a file. */
      if (g_file_is_native (file) || g_file_has_uri_scheme (file, "sftp") ||
          g_file_has_uri_scheme (file, "smb"))
        opened |= notepad_window_open_file (w->window, file);
      g_object_unref (file);
    }
  g_strfreev (uris);
  return opened;
}

/* On the bars, the tabs, the status: GTK finishes the drop by itself. */
static void
on_window_drag_received (GtkWidget *widget, GdkDragContext *context, gint x,
                         gint y, GtkSelectionData *data, guint info,
                         guint time, gpointer user_data)
{
  open_dropped (user_data, data);
}

/* On the page the text view takes drops of text: files are taken first,
 * before it pastes their names. */
static void
on_view_drag_received (GtkWidget *view, GdkDragContext *context, gint x,
                       gint y, GtkSelectionData *data, guint info,
                       guint time, gpointer user_data)
{
  if (gtk_selection_data_get_uris (data) == NULL)
    return;                             /* plain text: the view's own */
  g_signal_stop_emission_by_name (view, "drag-data-received");
  gtk_drag_finish (context, open_dropped (user_data, data), FALSE, time);
}

/* Does the drag carry files? Then the text view must not paste them. */
static gboolean
drag_has_files (GdkDragContext *context)
{
  GList *l;

  for (l = gdk_drag_context_list_targets (context); l != NULL; l = l->next)
    if (l->data == gdk_atom_intern_static_string ("text/uri-list"))
      return TRUE;
  return FALSE;
}

static gboolean
on_view_drag_motion (GtkWidget *view, GdkDragContext *context, gint x,
                     gint y, guint time, gpointer user_data)
{
  if (!drag_has_files (context))
    return FALSE;                       /* text: the view's own */
  g_signal_stop_emission_by_name (view, "drag-motion");
  gdk_drag_status (context, GDK_ACTION_COPY, time);
  return TRUE;
}

static gboolean
on_view_drag_drop (GtkWidget *view, GdkDragContext *context, gint x, gint y,
                   guint time, gpointer user_data)
{
  if (!drag_has_files (context))
    return FALSE;
  GdkAtom        uris = gdk_atom_intern_static_string ("text/uri-list");
  GtkTargetList *targets = gtk_drag_dest_get_target_list (view);

  g_signal_stop_emission_by_name (view, "drag-drop");
  /* GTK hands the data on only in a target the widget accepts, and the
   * view keeps making its list again without files: put them in now, or
   * the drop ends in nothing. */
  if (targets == NULL)
    {
      targets = gtk_target_list_new (NULL, 0);
      gtk_drag_dest_set_target_list (view, targets);
      gtk_target_list_unref (targets);
    }
  if (!gtk_target_list_find (targets, uris, NULL))
    gtk_target_list_add_uri_targets (targets, 0);
  gtk_drag_get_data (view, context, uris, time);
  return TRUE;
}

/* Files dropped on the text open in tabs. Not through the view's targets:
 * GtkTextView makes them again from the buffer's, and GtkSourceView adds
 * its own, so a list of files put in front was gone by the first drop and
 * the names were pasted as text (2026-12-21). The drag is taken before. */
static void
accept_files_on_view (NotepadWindow *w, GtkWidget *view)
{
  g_signal_connect (view, "drag-motion", G_CALLBACK (on_view_drag_motion), w);
  g_signal_connect (view, "drag-drop", G_CALLBACK (on_view_drag_drop), w);
  g_signal_connect (view, "drag-data-received",
                    G_CALLBACK (on_view_drag_received), w);
}

static void
on_document_save_requested (Document *d, gpointer user_data)
{
  save (user_data, d);
}

static gboolean on_view_button_press (GtkWidget *widget,
                                      GdkEventButton *event,
                                      gpointer user_data);
static void on_view_popup (GtkTextView *view, GtkWidget *popup,
                           gpointer user_data);

/* A new tab with an empty document, brought to the front. */
static Document *
add_document (NotepadWindow *w)
{
  DocumentCallbacks callbacks = {
    on_document_state_changed, on_document_cursor_moved,
    on_document_reload_requested, w, on_document_activity,
    on_document_save_requested, on_document_notice
  };
  Document  *d = document_new (&callbacks);
  GtkWidget *child = document_get_widget (d);
  gint       page;

  g_ptr_array_add (w->documents, d);
  g_object_set_data (G_OBJECT (child), DOCUMENT_DATA_KEY, d);
  editor_set_column_mode (document_get_editor (d), w->column_mode);
  g_signal_connect (editor_get_buffer (document_get_editor (d)), "changed",
                    G_CALLBACK (on_text_changed), NULL);
  g_signal_connect (editor_get_view (document_get_editor (d)), "scroll-event",
                    G_CALLBACK (on_view_scroll), w);
  g_signal_connect (editor_get_view (document_get_editor (d)),
                    "button-press-event",
                    G_CALLBACK (on_view_button_press), w);
  g_signal_connect (editor_get_view (document_get_editor (d)),
                    "populate-popup", G_CALLBACK (on_view_popup), w);
  accept_files_on_view (w, GTK_WIDGET (editor_get_view (document_get_editor (d))));
  page = insert_page (w, child, d, -1);
  gtk_notebook_set_current_page (GTK_NOTEBOOK (w->notebook), page);
  document_grab_focus (d);
  return d;
}

/* ---- comparing two documents -------------------------------------------- */

static void
on_compare_active_changed (Compare *c, gpointer user_data)
{
  NotepadWindow *w = user_data;

  search_bar_set_editor (w->search,
                         document_get_editor (compare_get_active (c)));
  update_window (w);
}

static void
on_compare_stop_requested (Compare *c, gpointer user_data)
{
  stop_compare (user_data, c);
}

/* Takes a document's page out of the notebook; the document lives on. */
static gint
take_out (NotepadWindow *w, Document *d)
{
  gint page = page_num_of (w, d);

  gtk_notebook_remove_page (GTK_NOTEBOOK (w->notebook), page);
  /* Its tab's label went with the page. */
  g_object_set_data (G_OBJECT (document_get_widget (d)), TAB_LABEL_KEY, NULL);
  return page;
}

/* `left` and `right`, each in its own tab now, side by side in one: where
 * `left` was. */
static void
start_compare (NotepadWindow *w, Document *left, Document *right)
{
  CompareCallbacks callbacks = {
    on_compare_active_changed, on_compare_stop_requested, w
  };
  Compare *c;
  gint     page;

  take_out (w, right);
  page = take_out (w, left);
  c = compare_new (left, right, &callbacks);
  g_object_set_data (G_OBJECT (compare_get_widget (c)), COMPARE_DATA_KEY, c);
  g_object_set_data (G_OBJECT (document_get_widget (left)), COMPARE_DATA_KEY,
                     c);
  g_object_set_data (G_OBJECT (document_get_widget (right)), COMPARE_DATA_KEY,
                     c);
  page = insert_page (w, compare_get_widget (c), left, page);
  gtk_notebook_set_current_page (GTK_NOTEBOOK (w->notebook), page);
  search_bar_set_editor (w->search, document_get_editor (left));
  document_grab_focus (left);
  update_window (w);
}

/* Back to a tab each, where the comparison was; the side in use in front. */
static void
stop_compare (NotepadWindow *w, Compare *c)
{
  Document *left = compare_get_left (c);
  Document *right = compare_get_right (c);
  Document *active = compare_get_active (c);
  gint      page = gtk_notebook_page_num (GTK_NOTEBOOK (w->notebook),
                                          compare_get_widget (c));
  gboolean  in_front =
      page == gtk_notebook_get_current_page (GTK_NOTEBOOK (w->notebook));

  g_object_set_data (G_OBJECT (document_get_widget (left)), COMPARE_DATA_KEY,
                     NULL);
  g_object_set_data (G_OBJECT (document_get_widget (right)), COMPARE_DATA_KEY,
                     NULL);
  gtk_notebook_remove_page (GTK_NOTEBOOK (w->notebook), page);
  compare_free (c);
  insert_page (w, document_get_widget (left), left, page);
  insert_page (w, document_get_widget (right), right, page + 1);
  if (in_front && !w->closing)
    {
      gtk_notebook_set_current_page (GTK_NOTEBOOK (w->notebook),
                                     page_num_of (w, active));
      document_grab_focus (active);
    }
}

/* Connected "after": the notebook has already changed its current page. */
static void
on_page_switched (GtkNotebook *notebook, GtkWidget *child, guint page_num,
                  gpointer user_data)
{
  NotepadWindow *w = user_data;
  Document      *d = current_document (w);

  if (d == NULL)
    return;
  search_bar_set_editor (w->search, document_get_editor (d));
  update_window (w);
  document_check_disk (d);
}

/* One document needs no tab bar: the window stays a plain notepad until a
 * second one is opened. */
static void
on_pages_changed (GtkNotebook *notebook, GtkWidget *child, guint page_num,
                  gpointer user_data)
{
  gtk_notebook_set_show_tabs (notebook,
                              gtk_notebook_get_n_pages (notebook) > 1);
  /* "Close Others" and "Close Tabs to the Right" depend on the count. */
  if (!((NotepadWindow *) user_data)->closing)
    update_window (user_data);
  session_changed ();
}

/* ---- actions ------------------------------------------------------------ */

static void
on_new (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  on_document_activity (add_document (user_data), "New tab", user_data);
}

static void
on_open (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  NotepadWindow *w = user_data;
  GSList        *files = choose_to_open (w, "Open Files", TRUE), *l;

  for (l = files; l != NULL; l = l->next)
    notepad_window_open_file (w->window, l->data);
  g_slist_free_full (files, g_object_unref);
}

/* Compare With…: another file beside the one in front. */
static void
on_compare (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  NotepadWindow *w = user_data;
  Document      *d = current_document (w);
  GSList        *files;

  if (d == NULL || compare_of (d) != NULL)
    return;
  files = choose_to_open (w, "Compare With", FALSE);
  if (files != NULL)
    notepad_window_compare_with (w->window, files->data);
  g_slist_free_full (files, g_object_unref);
}

/* File > Show Changes…: then save, go back to the file, or go on. */
static void
on_show_changes (GSimpleAction *action, GVariant *parameter,
                 gpointer user_data)
{
  NotepadWindow *w = user_data;
  Document      *d = current_document (w);
  gint           response;

  if (!has_changes_to_show (d))
    return;
  response = show_changes (w, d);
  if (response == RESPONSE_SAVE)
    save (w, d);
  else if (response == RESPONSE_DISCARD)
    discard_changes (w, d);
}

static gboolean
can_save_all (NotepadWindow *w)
{
  guint i;

  for (i = 0; i < w->documents->len; i++)
    if (document_is_modified (g_ptr_array_index (w->documents, i)))
      return TRUE;
  return FALSE;
}

/* File > Save All: each tab with changes, one after the other. What has to
 * be asked is asked with its tab in front, and a no stops there. */
static void
on_save_all (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  NotepadWindow *w = user_data;
  GtkNotebook   *notebook = GTK_NOTEBOOK (w->notebook);
  gint           was = gtk_notebook_get_current_page (notebook);
  GPtrArray     *documents = g_ptr_array_new ();
  gboolean       all = TRUE;
  guint          i;

  for (i = 0; i < w->documents->len; i++)
    if (document_is_modified (g_ptr_array_index (w->documents, i)))
      g_ptr_array_add (documents, g_ptr_array_index (w->documents, i));
  for (i = 0; all && i < documents->len; i++)
    {
      Document *d = g_ptr_array_index (documents, i);

      gtk_notebook_set_current_page (notebook, page_num_of (w, d));
      all = save (w, d);
    }
  if (all)
    gtk_notebook_set_current_page (notebook, was);
  g_ptr_array_unref (documents);
}

static void
on_save (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  NotepadWindow *w = user_data;

  save (w, current_document (w));
}

static void
on_save_as (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  NotepadWindow *w = user_data;

  save_as (w, current_document (w));
}

static void
on_reload (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  NotepadWindow *w = user_data;
  Document      *d = current_document (w);

  if (document_get_file (d) == NULL)
    return;
  if (document_is_modified (d))
    {
      gchar *name = document_get_name (d);
      gchar *question = g_strdup_printf ("Reload “%s” from disk?", name);
      gint   response = ask (w, question,
                             "The unsaved changes will be lost.",
                             "_Cancel", GTK_RESPONSE_CANCEL,
                             "_Reload", RESPONSE_RELOAD, NULL);

      g_free (question);
      g_free (name);
      if (response != RESPONSE_RELOAD)
        return;
    }
  on_document_reload_requested (d, w);
}

static void
on_close_tab (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  NotepadWindow *w = user_data;

  close_document (w, current_document (w));
}

/* Closes the tabs `keep` says no to, asking about each with unsaved
 * changes; stops at the first "cancel". */
static void
close_tabs (NotepadWindow *w, gboolean only_right)
{
  Document *front = current_document (w);
  gint      front_page = gtk_notebook_get_current_page (
      GTK_NOTEBOOK (w->notebook));
  GPtrArray *going = g_ptr_array_new ();
  gint       page;
  guint      i;

  for (page = 0; page < gtk_notebook_get_n_pages (GTK_NOTEBOOK (w->notebook));
       page++)
    {
      GtkWidget *child = gtk_notebook_get_nth_page (GTK_NOTEBOOK (w->notebook),
                                                    page);
      Document  *shown[2];
      guint      n = documents_of_page (child, shown), k;

      /* The tab in front stays whole: both sides of a comparison. */
      if (page != front_page && (!only_right || page > front_page))
        for (k = 0; k < n; k++)
          g_ptr_array_add (going, shown[k]);
    }
  for (i = 0; i < going->len; i++)
    {
      Document *d = g_ptr_array_index (going, i);

      if (!confirm_discard (w, d))
        break;
      remove_document (w, d, TRUE);
    }
  g_ptr_array_free (going, TRUE);
  if (!w->closing)
    {
      gtk_notebook_set_current_page (
          GTK_NOTEBOOK (w->notebook),
          page_num_of (w, front));
      document_grab_focus (front);
    }
}

static void
on_close_others (GSimpleAction *action, GVariant *parameter,
                 gpointer user_data)
{
  close_tabs (user_data, FALSE);
}

static void
on_close_right (GSimpleAction *action, GVariant *parameter,
                gpointer user_data)
{
  close_tabs (user_data, TRUE);
}

static void
on_copy_path (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  NotepadWindow *w = user_data;
  GFile         *file = document_get_file (current_document (w));
  gchar         *path = file != NULL ? g_file_get_path (file) : NULL;

  if (path == NULL && file != NULL)
    path = g_file_get_uri (file);
  if (path != NULL)
    gtk_clipboard_set_text (gtk_widget_get_clipboard (w->window,
                                                      GDK_SELECTION_CLIPBOARD),
                            path, -1);
  g_free (path);
}

static void
on_copy_name (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  NotepadWindow *w = user_data;
  gchar         *name = document_get_name (current_document (w));

  gtk_clipboard_set_text (gtk_widget_get_clipboard (w->window,
                                                    GDK_SELECTION_CLIPBOARD),
                          name, -1);
  g_free (name);
}

static void
on_open_folder (GSimpleAction *action, GVariant *parameter,
                gpointer user_data)
{
  NotepadWindow *w = user_data;
  GFile         *file = document_get_file (current_document (w));
  GFile         *folder = file != NULL ? g_file_get_parent (file) : NULL;
  gchar         *uri;
  GError        *error = NULL;
  gboolean       ok;

  if (folder == NULL)
    return;
  uri = g_file_get_uri (folder);
  ok = folder_opener != NULL ? folder_opener (uri, &error)
                             : open_folder_for_real (uri, &error);
  if (!ok)
    {
      show_error (w, "Could not open the folder", error);
      g_error_free (error);
    }
  g_free (uri);
  g_object_unref (folder);
}

static void
on_close_window (GSimpleAction *action, GVariant *parameter,
                 gpointer user_data)
{
  NotepadWindow *w = user_data;

  notepad_window_try_close (w->window);
}

/* The shortcuts of the menu win over the widget that has the focus, so
 * Ctrl+C in the search box would copy from the document. The clipboard
 * actions go to whichever is being used: the search box, the hexadecimal
 * view or the text. */
static GtkEditable *
focused_entry (NotepadWindow *w)
{
  GtkWidget *focus = gtk_window_get_focus (GTK_WINDOW (w->window));

  return GTK_IS_EDITABLE (focus) ? GTK_EDITABLE (focus) : NULL;
}

/* The text view the clipboard actions are for when no entry has the focus:
 * the one with the focus (text or hexadecimal), else the editor's. */
static GtkWidget *
target_view (NotepadWindow *w)
{
  GtkWidget *focus = gtk_window_get_focus (GTK_WINDOW (w->window));

  if (GTK_IS_TEXT_VIEW (focus))
    return focus;
  return GTK_WIDGET (editor_get_view (
      document_get_editor (current_document (w))));
}

static void
on_undo (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  NotepadWindow *w = user_data;

  /* In the hexadecimal view: the byte written last. */
  if (document_get_hex_view (current_document (w)))
    {
      document_hex_undo (current_document (w));
      return;
    }
  /* Ctrl+Z typed in the search box is not meant for the document. */
  if (focused_entry (w) == NULL)
    editor_undo (document_get_editor (current_document (w)));
  /* The history changes after the text does: "changed" came too early.
   * And the step undone may have been a change of line endings. */
  document_update_line_ending (current_document (w));
}

static void
on_redo (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  NotepadWindow *w = user_data;

  if (document_get_hex_view (current_document (w)))
    {
      document_hex_redo (current_document (w));
      return;
    }
  if (focused_entry (w) == NULL)
    editor_redo (document_get_editor (current_document (w)));
  document_update_line_ending (current_document (w));
}

static void
on_cut (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  NotepadWindow *w = user_data;
  GtkEditable   *entry = focused_entry (w);

  if (entry != NULL)
    gtk_editable_cut_clipboard (entry);
  else
    g_signal_emit_by_name (target_view (w), "cut-clipboard");
}

static void
on_copy (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  NotepadWindow *w = user_data;
  GtkEditable   *entry = focused_entry (w);

  if (entry != NULL)
    gtk_editable_copy_clipboard (entry);
  else
    g_signal_emit_by_name (target_view (w), "copy-clipboard");
}

static void
on_paste (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  NotepadWindow *w = user_data;
  GtkEditable   *entry = focused_entry (w);

  if (entry != NULL)
    gtk_editable_paste_clipboard (entry);
  else
    g_signal_emit_by_name (target_view (w), "paste-clipboard");
}

static void
on_select_all (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  NotepadWindow *w = user_data;
  GtkEditable   *entry = focused_entry (w);

  if (entry != NULL)
    gtk_editable_select_region (entry, 0, -1);
  else
    g_signal_emit_by_name (target_view (w), "select-all", TRUE);
}

static void
on_find (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  NotepadWindow *w = user_data;

  search_bar_open (w->search, FALSE);
}

static void
on_replace (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  NotepadWindow *w = user_data;

  search_bar_open (w->search, TRUE);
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

static void
on_hex_view_changed (GSimpleAction *action, GVariant *state,
                     gpointer user_data)
{
  NotepadWindow *w = user_data;

  /* The document answers with "state changed", which sets the action. */
  document_set_hex_view (current_document (w), g_variant_get_boolean (state));
}

static void
on_column_mode_changed (GSimpleAction *action, GVariant *state,
                        gpointer user_data)
{
  NotepadWindow *w = user_data;
  guint          i;

  w->column_mode = g_variant_get_boolean (state);
  g_simple_action_set_state (action, state);
  for (i = 0; i < w->documents->len; i++)
    editor_set_column_mode (
        document_get_editor (g_ptr_array_index (w->documents, i)),
        w->column_mode);
}

static void
on_convert_lf (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  NotepadWindow *w = user_data;

  document_convert_line_endings (current_document (w), FILEIO_EOL_LF);
}

static void
on_convert_crlf (GSimpleAction *action, GVariant *parameter,
                 gpointer user_data)
{
  NotepadWindow *w = user_data;

  document_convert_line_endings (current_document (w), FILEIO_EOL_CRLF);
}

/* ---- File > Recently Closed --------------------------------------------- */

/* A file of the list: opened, or told gone and taken out of the list. */
static void
open_recent (NotepadWindow *w, const gchar *path)
{
  GFile *file = g_file_new_for_path (path);

  if (g_file_query_exists (file, NULL))
    notepad_window_open_file (w->window, file);
  else
    {
      GError *error = g_error_new (G_IO_ERROR, G_IO_ERROR_NOT_FOUND,
                                   "%s is no longer there: it was deleted, "
                                   "moved or renamed.", path);

      notepad_app_recent_opened (
          G_APPLICATION (gtk_window_get_application (GTK_WINDOW (w->window))),
          path);
      show_error (w, "The file was not opened", error);
      g_error_free (error);
    }
  g_object_unref (file);
}

static void
on_open_recent (GSimpleAction *action, GVariant *parameter,
                gpointer user_data)
{
  open_recent (user_data, g_variant_get_string (parameter, NULL));
}

/* Ctrl+Shift+T: the tab closed last, back. */
static void
on_reopen_closed (GSimpleAction *action, GVariant *parameter,
                  gpointer user_data)
{
  NotepadWindow *w = user_data;
  const gchar   *last = notepad_app_recent_last (G_APPLICATION (
      gtk_window_get_application (GTK_WINDOW (w->window))));
  gchar         *path = g_strdup (last);

  if (path != NULL)
    open_recent (w, path);
  g_free (path);
}

/* ---- Tools > Format Document --------------------------------------------- */

typedef struct {
  NotepadWindow *w;
  Document      *d;
  gchar         *before;    /* the text given to the formatter */
  gchar         *program;
  gint           ok_status;
} FormatJob;

static void
format_job_free (FormatJob *job)
{
  g_free (job->before);
  g_free (job->program);
  g_free (job);
}

/* The formatted text in place of the old, in one step of Undo, with the
 * document's line endings. */
static void
apply_formatted (NotepadWindow *w, Document *d, const gchar *before,
                 const gchar *formatted, const gchar *how)
{
  gchar *text = fileio_convert_line_endings (formatted,
                                             document_get_line_ending (d));
  gchar *name = document_get_name (d);
  gchar *message;

  if (g_str_equal (text, before))
    message = g_strdup_printf ("%s is already formatted (%s)", name, how);
  else
    {
      editor_replace_text (document_get_editor (d), text);
      /* Short lines now: the colours may come back (or go). */
      syntax_recheck (editor_get_buffer (document_get_editor (d)));
      message = g_strdup_printf ("Formatted %s (%s)", name, how);
    }
  log_activity (w, message);
  g_free (message);
  g_free (name);
  g_free (text);
  update_window (w);                    /* the status bar's language */
}

static void
on_formatter_done (GObject *source, GAsyncResult *result, gpointer user_data)
{
  FormatJob     *job = user_data;
  NotepadWindow *w = job->w;
  GSubprocess   *process = G_SUBPROCESS (source);
  GError        *error = NULL;
  gchar         *out = NULL, *err = NULL;

  if (!g_subprocess_communicate_utf8_finish (process, result, &out, &err,
                                             &error) &&
      g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    {
      g_error_free (error);             /* the window is gone */
      format_job_free (job);
      return;
    }
  g_clear_object (&w->formatting);

  if (error == NULL &&
      (!g_subprocess_get_if_exited (process) ||
       g_subprocess_get_exit_status (process) > job->ok_status ||
       out == NULL || *out == '\0'))
    g_set_error (&error, G_IO_ERROR, G_IO_ERROR_FAILED, "%s",
                 err != NULL && *g_strstrip (err) != '\0'
                     ? err : "It gave back no text.");
  if (!g_ptr_array_find (w->documents, job->d, NULL))
    ;                                   /* its tab was closed meanwhile */
  else if (error != NULL)
    {
      gchar *summary = g_strdup_printf ("%s could not format the document",
                                        job->program);

      show_error (w, summary, error);
      g_free (summary);
    }
  else
    {
      gchar *now = editor_get_text (document_get_editor (job->d));

      if (g_str_equal (now, job->before))
        apply_formatted (w, job->d, job->before, out, job->program);
      else
        log_activity (w, "Not formatted: the text changed meanwhile");
      g_free (now);
    }
  g_clear_error (&error);
  g_free (out);
  g_free (err);
  format_job_free (job);
  update_window (w);
}

static gchar *
find_formatter (const gchar *program)
{
  return g_find_program_in_path (program);
}

static void
on_format (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  NotepadWindow *w = user_data;
  Document      *d = current_document (w);
  Settings      *settings = settings_get ();
  GtkTextBuffer *buffer = editor_get_buffer (document_get_editor (d));
  const gchar   *language = syntax_language_id (buffer);
  GFile         *file = document_get_file (d);
  gchar         *path = file != NULL ? g_file_get_path (file) : NULL;
  gchar         *text = editor_get_text (document_get_editor (d));
  gchar         *missing = NULL;
  FormatCommand *command = NULL;
  GError        *error = NULL;

  switch (format_plan (language, path, settings->tab_width,
                       settings->tab_spaces, find_formatter, &command,
                       &missing))
    {
    case FORMAT_BUILT_IN:
      {
        gchar *indent = settings->tab_spaces
                            ? g_strnfill (settings->tab_width, ' ')
                            : g_strdup ("\t");
        gchar *formatted = format_json (text, indent, &error);

        if (formatted != NULL)
          apply_formatted (w, d, text, formatted, "JSON");
        else
          show_error (w, "The document was not formatted", error);
        g_free (formatted);
        g_free (indent);
      }
      break;
    case FORMAT_MISSING:
      g_set_error (&error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND,
                   "No formatter for %s is installed: install %s.",
                   language, missing);
      show_error (w, "The document was not formatted", error);
      break;
    case FORMAT_UNKNOWN:
      g_set_error (&error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
                   language != NULL
                       ? "There is no formatter for %s."
                       : "The language of this document is not known%s.",
                   language != NULL ? language : "");
      show_error (w, "The document was not formatted", error);
      break;
    case FORMAT_COMMAND:
      {
        GSubprocessLauncher *launcher = g_subprocess_launcher_new (
            G_SUBPROCESS_FLAGS_STDIN_PIPE | G_SUBPROCESS_FLAGS_STDOUT_PIPE |
            G_SUBPROCESS_FLAGS_STDERR_PIPE);
        GSubprocess         *process;

        if (command->env != NULL)
          {
            gchar **pair = g_strsplit (command->env, "=", 2);

            g_subprocess_launcher_setenv (launcher, pair[0], pair[1], TRUE);
            g_strfreev (pair);
          }
        if (path != NULL)               /* where a project's settings are */
          {
            gchar *folder = g_path_get_dirname (path);

            g_subprocess_launcher_set_cwd (launcher, folder);
            g_free (folder);
          }
        process = g_subprocess_launcher_spawnv (
            launcher, (const gchar *const *) command->argv, &error);
        if (process == NULL)
          show_error (w, "The document was not formatted", error);
        else
          {
            FormatJob *job = g_new0 (FormatJob, 1);

            job->w = w;
            job->d = d;
            job->before = g_strdup (text);
            job->program = g_strdup (command->program);
            job->ok_status = command->ok_status;
            w->formatting = g_cancellable_new ();
            g_subprocess_communicate_utf8_async (process, text,
                                                 w->formatting,
                                                 on_formatter_done, job);
            g_object_unref (process);
            update_window (w);
          }
        g_object_unref (launcher);
      }
      break;
    }
  g_clear_error (&error);
  format_command_free (command);
  g_free (missing);
  g_free (text);
  g_free (path);
}

/* Tools > Compact JSON: every space and line break between the values
 * taken out, to make the file smaller. JSON only: in other languages the
 * spaces may mean something. */
static void
on_compact (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  NotepadWindow *w = user_data;
  Document      *d = current_document (w);
  gchar         *text = editor_get_text (document_get_editor (d));
  GError        *error = NULL;
  gchar         *compact = format_json (text, NULL, &error);

  if (compact != NULL)
    apply_formatted (w, d, text, compact, "compact JSON");
  else
    show_error (w, "The document was not compacted", error);
  g_clear_error (&error);
  g_free (compact);
  g_free (text);
}

/* ---- Tools > Open Selection, Run Selection -------------------------------- */

static NotepadCommandRunner command_runner;

void
notepad_window_set_command_runner (NotepadCommandRunner runner)
{
  command_runner = runner;
}

/* The folder of the document, or NULL. */
static gchar *
document_folder (Document *d)
{
  GFile *file = document_get_file (d);
  gchar *path = file != NULL ? g_file_get_path (file) : NULL;
  gchar *folder = path != NULL ? g_path_get_dirname (path) : NULL;

  g_free (path);
  return folder;
}

/* What is selected, a column block too; NULL if nothing is. */
static gchar *
selected_text (Document *d)
{
  Editor        *editor = document_get_editor (d);
  GtkTextBuffer *buffer = editor_get_buffer (editor);
  GtkTextIter    start, end;

  if (editor_column_active (editor))
    return editor_column_get_text (editor);
  if (!gtk_text_buffer_get_selection_bounds (buffer, &start, &end))
    return NULL;
  return gtk_text_buffer_get_text (buffer, &start, &end, TRUE);
}

#ifdef G_OS_UNIX
/* Is something selected that could be run? Looked at while selecting too:
 * a text too long to be an address or a name is not read. */
static gboolean
command_selected (Document *d)
{
  gint     chars, lines;
  gchar   *text, *folder;
  gboolean yes;

  if (document_get_hex_view (d))
    return FALSE;
  editor_get_selection_size (document_get_editor (d), &chars, &lines);
  if (lines == 0 || chars > 4096)
    return lines > 0;
  text = selected_text (d);
  folder = document_folder (d);
  yes = launch_is_command (text, folder);
  g_free (folder);
  g_free (text);
  return yes;
}
#endif

/* The line of the cursor, and where in it the cursor is. */
static gchar *
cursor_line (Document *d, gint *offset)
{
  GtkTextBuffer *buffer = editor_get_buffer (document_get_editor (d));
  GtkTextIter    start, end;

  gtk_text_buffer_get_iter_at_mark (buffer, &start,
                                    gtk_text_buffer_get_insert (buffer));
  *offset = gtk_text_iter_get_line_offset (&start);
  gtk_text_iter_set_line_offset (&start, 0);
  end = start;
  if (!gtk_text_iter_ends_line (&end))
    gtk_text_iter_forward_to_line_end (&end);
  return gtk_text_buffer_get_text (buffer, &start, &end, TRUE);
}

/* What the selection leads to; with none, the word at the cursor. */
static void
target_at_cursor (Document *d, LaunchTarget *target)
{
  gchar *text = selected_text (d);
  gchar *folder = document_folder (d);

  if (text == NULL)
    {
      gint   offset;
      gchar *line = cursor_line (d, &offset);

      text = launch_word_at (line, offset);
      g_free (line);
    }
  launch_target_parse (text, folder, target);
  g_free (folder);
  g_free (text);
}

/* Pictures, sound, video and PDF are for the desktop's programs; anything
 * else opens here, so that no program or script is ever started. */
static gboolean
is_for_the_desktop (const gchar *path)
{
  gchar   *type = g_content_type_guess (path, NULL, 0, NULL);
  gchar   *mime = g_content_type_get_mime_type (type);
  gboolean yes = mime != NULL && !g_content_type_is_a (type, "text/plain") &&
                 (g_str_has_prefix (mime, "image/") ||
                  g_str_has_prefix (mime, "audio/") ||
                  g_str_has_prefix (mime, "video/") ||
                  g_str_equal (mime, "application/pdf"));

  g_free (mime);
  g_free (type);
  return yes;
}

static void
on_open_selection (GSimpleAction *action, GVariant *parameter,
                   gpointer user_data)
{
  NotepadWindow *w = user_data;
  LaunchTarget   target;
  GError        *error = NULL;
  gchar         *uri = NULL;

  target_at_cursor (current_document (w), &target);
  if (target.kind == LAUNCH_NOTHING)
    {
      g_set_error (&error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND,
                   "Select a web or e-mail address, or the name of a file or "
                   "folder that exists; or put the cursor on it.");
      show_error (w, "There is nothing to open here", error);
      g_error_free (error);
      return;
    }
  if (target.kind == LAUNCH_FILE && !is_for_the_desktop (target.target))
    {
      GFile *file = g_file_new_for_path (target.target);

      if (notepad_window_open_file (w->window, file) && target.line > 0)
        {
          Document *d = current_document (w);

          if (!document_get_hex_view (d))
            {
              editor_set_cursor (document_get_editor (d), target.line,
                                 target.column);
              editor_scroll_to_cursor (document_get_editor (d));
            }
        }
      g_object_unref (file);
      launch_target_clear (&target);
      return;
    }

  uri = target.kind == LAUNCH_URI
            ? g_strdup (target.target)
            : g_filename_to_uri (target.target, NULL, &error);
  if (uri != NULL && (folder_opener != NULL
                          ? folder_opener (uri, &error)
                          : open_folder_for_real (uri, &error)))
    {
      gchar *message = g_strdup_printf ("Opened %s", target.target);

      log_activity (w, message);
      g_free (message);
    }
  else
    {
      show_error (w, "The selection was not opened", error);
      g_clear_error (&error);
    }
  g_free (uri);
  launch_target_clear (&target);
}

#ifdef G_OS_UNIX
static gboolean
run_for_real (gchar **argv, GError **error)
{
  GAppLaunchContext *context = notepad_app_launch_context ();
  gchar            **env = g_app_launch_context_get_environment (context);
  gboolean           ok = g_spawn_async (NULL, argv, env, G_SPAWN_DEFAULT,
                                         NULL, NULL, NULL, error);

  g_strfreev (env);
  g_object_unref (context);
  return ok;
}

static gchar *
find_terminal (const gchar *program)
{
  return g_find_program_in_path (program);
}

/* ---- the terminal at the bottom (F4) ------------------------------------- */

static const gchar *
user_shell (void)
{
  const gchar *shell = g_getenv ("SHELL");

  return shell != NULL && g_path_is_absolute (shell) ? shell : "/bin/sh";
}

/* Where a command of the document runs: its folder, or the home one. */
static gchar *
folder_to_run_in (Document *d)
{
  gchar *folder = document_folder (d);

  if (folder != NULL && g_file_test (folder, G_FILE_TEST_IS_DIR))
    return folder;
  g_free (folder);
  return g_strdup (g_get_home_dir ());
}

static gboolean
terminal_shown (NotepadWindow *w)
{
  return w->terminal != NULL &&
         gtk_widget_get_visible (terminal_get_widget (w->terminal));
}

/* The state of the action says what is shown: the check in the menu. */
static void
set_terminal_shown (NotepadWindow *w, gboolean shown)
{
  GAction  *action = g_action_map_lookup_action (G_ACTION_MAP (w->window),
                                                 "terminal");
  Document *d = current_document (w);

  gtk_widget_set_visible (terminal_get_widget (w->terminal), shown);
  g_simple_action_set_state (G_SIMPLE_ACTION (action),
                             g_variant_new_boolean (shown));
  if (shown)
    terminal_grab_focus (w->terminal);
  else if (d != NULL)
    document_grab_focus (d);
}

/* "exit", or a shell that did not start: the text has the window back. */
static void
on_terminal_ended (const GError *error, gpointer user_data)
{
  NotepadWindow *w = user_data;

  if (w->closing)
    return;
  if (terminal_shown (w))
    set_terminal_shown (w, FALSE);
  if (error != NULL)
    show_notice (w, error->message);
}

/* Shows the terminal, with a shell in it. FALSE where there is no VTE. */
static gboolean
open_terminal (NotepadWindow *w)
{
  Settings *settings = settings_get ();
  gchar    *folder;

  if (w->terminal == NULL)
    {
      GtkWidget *widget;
      gint       height = gtk_widget_get_allocated_height (w->paned);

      w->terminal = terminal_new (on_terminal_ended, w);
      if (w->terminal == NULL)
        return FALSE;
      terminal_set_font (w->terminal, settings->font_family,
                         settings->font_size);
      widget = terminal_get_widget (w->terminal);
      gtk_paned_pack2 (GTK_PANED (w->paned), widget, FALSE, FALSE);
      gtk_paned_set_position (GTK_PANED (w->paned),
                              height - MIN (height * 2 / 5, 240));
    }
  folder = folder_to_run_in (current_document (w));
  terminal_start (w->terminal, user_shell (), folder);
  g_free (folder);
  set_terminal_shown (w, TRUE);
  return TRUE;
}

static void
on_terminal_changed (GSimpleAction *action, GVariant *state,
                     gpointer user_data)
{
  NotepadWindow *w = user_data;

  if (!g_variant_get_boolean (state))
    set_terminal_shown (w, FALSE);
  else if (!open_terminal (w))
    {
      GError *error = g_error_new_literal (
          G_IO_ERROR, G_IO_ERROR_NOT_FOUND,
          "It needs the VTE library: install libvte-2.91-0 (Debian, "
          "Ubuntu), vte291 (Fedora) or vte3 (Arch), and start the program "
          "again.");

      show_error (w, "The terminal is not available", error);
      g_error_free (error);
    }
}

/* With the focus in the terminal every key is its own, Ctrl+C and Ctrl+W
 * included, but for the few that act on it. */
static gboolean
terminal_key_press (NotepadWindow *w, GdkEventKey *event)
{
  static const gchar *const kept[] = { "terminal", "fullscreen" };
  GtkApplication *app = gtk_window_get_application (GTK_WINDOW (w->window));
  guint           state = event->state & gtk_accelerator_get_default_mod_mask ();
  guint           key = gdk_keyval_to_lower (event->keyval);
  gsize           i;

  if (!terminal_shown (w) || !terminal_has_focus (w->terminal))
    return FALSE;
  for (i = 0; app != NULL && i < G_N_ELEMENTS (kept); i++)
    {
      gchar   *action = g_strconcat ("win.", kept[i], NULL);
      gchar  **accels = gtk_application_get_accels_for_action (app, action);
      gboolean its = FALSE;
      gsize    j;

      for (j = 0; accels[j] != NULL; j++)
        {
          guint           accel_key;
          GdkModifierType accel_state;

          gtk_accelerator_parse (accels[j], &accel_key, &accel_state);
          its |= accel_key != 0 && accel_key == key && accel_state == state;
        }
      g_strfreev (accels);
      g_free (action);
      if (its)
        {
          g_action_group_activate_action (G_ACTION_GROUP (w->window), kept[i],
                                          NULL);
          return TRUE;
        }
    }
  if (state == (GDK_CONTROL_MASK | GDK_SHIFT_MASK) && key == GDK_KEY_c)
    terminal_copy (w->terminal);
  else if (state == (GDK_CONTROL_MASK | GDK_SHIFT_MASK) && key == GDK_KEY_v)
    terminal_paste (w->terminal);
  else
    gtk_window_propagate_key_event (GTK_WINDOW (w->window), event);
  return TRUE;
}

/* A command still running would end with the window. */
static gboolean
confirm_running (NotepadWindow *w)
{
  if (w->terminal == NULL || !terminal_is_busy (w->terminal))
    return TRUE;
  if (!terminal_shown (w))
    set_terminal_shown (w, TRUE);       /* to see which */
  return ask (w, "A command is still running in the terminal",
              "Closing the window stops it.", "_Cancel", GTK_RESPONSE_CANCEL,
              "Close _Anyway", RESPONSE_CLOSE, NULL) == RESPONSE_CLOSE;
}

/* The selection, or the line of the cursor, as a command. `inside`: at the
 * prompt of the terminal below, where Enter is left to the user. Otherwise,
 * or where that cannot be, in a terminal of its own, shown and asked about
 * first: a text can come from anyone. */
static void
run_selection (NotepadWindow *w, gboolean inside)
{
  Document      *d = current_document (w);
  const gchar   *shell = user_shell ();
  gchar         *text = selected_text (d);
  gchar         *folder = folder_to_run_in (d);
  gchar         *command, *preview, *shell_name, *question;
  gchar        **argv = NULL;
  GError        *error = NULL;
  gint           offset;

  if (text == NULL)
    text = cursor_line (d, &offset);
  command = launch_command_clean (text, &error);
  if (command != NULL && !launch_is_command (command, folder))
    {
      g_clear_pointer (&command, g_free);
      g_set_error (&error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                   "This is an address, a folder or a file, not a command: "
                   "use Open Selection.");
    }
  g_free (text);
  if (command == NULL)
    {
      show_error (w, "There is nothing to run here", error);
      g_error_free (error);
      g_free (folder);
      return;
    }
  if (inside && launch_fits_prompt (command, shell) && open_terminal (w))
    {
      if (terminal_is_busy (w->terminal))
        show_notice (w, "The terminal is busy with another command");
      else
        {
          /* A document never saved has no folder: the shell stays. */
          const gchar *its = document_get_file (d) != NULL ? folder : NULL;
          gchar       *line = terminal_line_for (w->terminal, command, its);

          if (launch_fits_prompt (line, shell))
            terminal_type (w->terminal, line, its);
          else
            show_notice (w, "The name of the folder cannot be shown in the "
                            "terminal: use the external one");
          g_free (line);
        }
      g_free (command);
      g_free (folder);
      return;
    }

  preview = launch_command_preview (command);
  shell_name = g_path_get_basename (shell);
  question = g_strdup_printf ("Run this with %s in %s?", shell_name, folder);
  if (ask (w, question, preview, "_Cancel", GTK_RESPONSE_CANCEL, "_Run",
           RESPONSE_RUN, NULL) == RESPONSE_RUN)
    {
      argv = launch_terminal_argv (command, shell, folder, find_terminal);
      if (argv == NULL)
        g_set_error (&error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND,
                     "No terminal was found: install xdg-terminal-exec, or "
                     "one such as gnome-terminal or xterm.");
      if (argv != NULL && (command_runner != NULL
                               ? command_runner (argv, &error)
                               : run_for_real (argv, &error)))
        log_activity (w, "Ran the selection in a terminal");
      else
        show_error (w, "The command was not run", error);
      g_clear_error (&error);
      g_strfreev (argv);
    }
  g_free (question);
  g_free (shell_name);
  g_free (preview);
  g_free (command);
  g_free (folder);
}

static void
on_run_selection (GSimpleAction *action, GVariant *parameter,
                  gpointer user_data)
{
  run_selection (user_data, TRUE);
}

static void
on_run_outside (GSimpleAction *action, GVariant *parameter,
                gpointer user_data)
{
  run_selection (user_data, FALSE);
}
#endif

/* The right button with nothing selected puts the cursor where it is: its
 * menu is about what is under the pointer. */
static gboolean
on_view_button_press (GtkWidget *widget, GdkEventButton *event,
                      gpointer user_data)
{
  GtkTextView   *view = GTK_TEXT_VIEW (widget);
  GtkTextBuffer *buffer = gtk_text_view_get_buffer (view);
  GtkTextIter    iter;
  gint           x, y;

  if (event->type != GDK_BUTTON_PRESS ||
      event->button != GDK_BUTTON_SECONDARY ||
      event->window != gtk_text_view_get_window (view, GTK_TEXT_WINDOW_TEXT) ||
      gtk_text_buffer_get_has_selection (buffer))
    return FALSE;
  gtk_text_view_window_to_buffer_coords (view, GTK_TEXT_WINDOW_TEXT, event->x,
                                         event->y, &x, &y);
  gtk_text_view_get_iter_at_location (view, &iter, x, y);
  gtk_text_buffer_place_cursor (buffer, &iter);
  return FALSE;
}

static void
prepend_to_popup (GtkWidget *popup, GtkWidget *item, const gchar *action)
{
  if (action != NULL)
    gtk_actionable_set_action_name (GTK_ACTIONABLE (item), action);
  gtk_widget_show (item);
  gtk_menu_shell_prepend (GTK_MENU_SHELL (popup), item);
}

/* GTK's menu on the text, with ours on top when there is something for
 * them. Bottom up: each goes first. */
static void
on_view_popup (GtkTextView *view, GtkWidget *popup, gpointer user_data)
{
  NotepadWindow *w = user_data;
  Document      *d = current_document (w);
  LaunchTarget   target;
  gboolean       can_run = FALSE;

  if (!GTK_IS_MENU_SHELL (popup) || d == NULL ||
      view != editor_get_view (document_get_editor (d)))
    return;
#ifdef G_OS_UNIX
  can_run = command_selected (d);
#endif
  target_at_cursor (d, &target);
  if (can_run || target.kind != LAUNCH_NOTHING)
    prepend_to_popup (popup, gtk_separator_menu_item_new (), NULL);
  if (can_run)
    prepend_to_popup (popup, gtk_menu_item_new_with_label (
                                 "Run Selection in Terminal…"),
                      "win.run-selection");
  if (target.kind != LAUNCH_NOTHING)
    {
      gchar     *label = g_strdup_printf ("Open %s", target.target);
      GtkWidget *item = gtk_menu_item_new_with_label (label);
      GtkWidget *text = gtk_bin_get_child (GTK_BIN (item));

      gtk_label_set_ellipsize (GTK_LABEL (text), PANGO_ELLIPSIZE_MIDDLE);
      gtk_label_set_max_width_chars (GTK_LABEL (text), 50);
      prepend_to_popup (popup, item, "win.open-selection");
      g_free (label);
    }
  launch_target_clear (&target);
}

static void
switch_tab (NotepadWindow *w, gint step)
{
  GtkNotebook *notebook = GTK_NOTEBOOK (w->notebook);
  gint         n = gtk_notebook_get_n_pages (notebook);

  gtk_notebook_set_current_page (
      notebook, (gtk_notebook_get_current_page (notebook) + n + step) % n);
}

static void
on_next_tab (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  switch_tab (user_data, 1);
}

static void
on_previous_tab (GSimpleAction *action, GVariant *parameter,
                 gpointer user_data)
{
  switch_tab (user_data, -1);
}

/* ---- the status bar's buttons ------------------------------------------- */

/* Another encoding for the file: written with the next save. */
static void
on_encoding_changed (GSimpleAction *action, GVariant *state,
                     gpointer user_data)
{
  Document *d = current_document (user_data);

  if (g_strcmp0 (document_get_encoding (d),
                 g_variant_get_string (state, NULL)) == 0)
    return;
  document_set_encoding (d, g_variant_get_string (state, NULL));
  gtk_text_buffer_set_modified (editor_get_buffer (document_get_editor (d)),
                                TRUE);
}

static void
on_go_to_changed (GtkEditable *entry, gpointer user_data)
{
  gtk_style_context_remove_class (
      gtk_widget_get_style_context (GTK_WIDGET (entry)),
      GTK_STYLE_CLASS_ERROR);
}

static void
on_go_to_entered (GtkEntry *entry, gpointer user_data)
{
  NotepadWindow *w = user_data;
  Document      *d = current_document (w);
  gint           line, column;

  if (!position_parse (gtk_entry_get_text (entry), &line, &column))
    {
      gtk_style_context_add_class (
          gtk_widget_get_style_context (GTK_WIDGET (entry)),
          GTK_STYLE_CLASS_ERROR);
      return;
    }
  editor_set_cursor (document_get_editor (d), line, column);
  editor_scroll_to_cursor (document_get_editor (d));
  gtk_popover_popdown (GTK_POPOVER (w->go_to));
  document_grab_focus (d);
}

/* Search > Go to Line…, or a click on the position: a box over it. */
static void
on_go_to_line (GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
  NotepadWindow *w = user_data;
  GtkTextBuffer *buffer = editor_get_buffer (
      document_get_editor (current_document (w)));
  gchar         *hint;

  if (w->go_to == NULL)
    {
      GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 6);
      GtkWidget *entry = gtk_entry_new ();

      w->go_to = gtk_popover_new (w->position_button);
      gtk_popover_set_position (GTK_POPOVER (w->go_to), GTK_POS_TOP);
      gtk_widget_set_name (entry, "go-to-line");
      gtk_entry_set_placeholder_text (GTK_ENTRY (entry),
                                      "Line, or line:column");
      gtk_entry_set_width_chars (GTK_ENTRY (entry), 22);
      w->go_to_hint = gtk_label_new ("");
      gtk_style_context_add_class (
          gtk_widget_get_style_context (w->go_to_hint), "dim-label");
      gtk_label_set_xalign (GTK_LABEL (w->go_to_hint), 0.0);
      g_object_set (box, "margin", 10, NULL);
      gtk_box_pack_start (GTK_BOX (box), entry, FALSE, FALSE, 0);
      gtk_box_pack_start (GTK_BOX (box), w->go_to_hint, FALSE, FALSE, 0);
      gtk_container_add (GTK_CONTAINER (w->go_to), box);
      gtk_widget_show_all (box);
      g_signal_connect (entry, "activate", G_CALLBACK (on_go_to_entered), w);
      g_signal_connect (entry, "changed", G_CALLBACK (on_go_to_changed), w);
      w->go_to_entry = entry;
    }
  hint = g_strdup_printf ("Go to a line, 1 to %d",
                          gtk_text_buffer_get_line_count (buffer));
  gtk_label_set_text (GTK_LABEL (w->go_to_hint), hint);
  g_free (hint);
  gtk_entry_set_text (GTK_ENTRY (w->go_to_entry), "");
  gtk_popover_popup (GTK_POPOVER (w->go_to));
  gtk_widget_grab_focus (w->go_to_entry);
}

/* ---- the whole screen (F11) ---------------------------------------------- */

static void
on_fullscreen_changed (GSimpleAction *action, GVariant *state,
                       gpointer user_data)
{
  GtkWindow *window = GTK_WINDOW (((NotepadWindow *) user_data)->window);

  /* The state follows the window (on_window_state): asked, not set. */
  if (g_variant_get_boolean (state))
    gtk_window_fullscreen (window);
  else
    gtk_window_unfullscreen (window);
}

/* The check in the menu says what the window is, also when the desktop
 * changed it. */
static gboolean
on_window_state (GtkWidget *widget, GdkEventWindowState *event,
                 gpointer user_data)
{
  GAction *action = g_action_map_lookup_action (G_ACTION_MAP (widget),
                                                "fullscreen");

  if (action != NULL &&
      (event->changed_mask & GDK_WINDOW_STATE_FULLSCREEN) != 0)
    g_simple_action_set_state (
        G_SIMPLE_ACTION (action),
        g_variant_new_boolean (
            (event->new_window_state & GDK_WINDOW_STATE_FULLSCREEN) != 0));
  return FALSE;
}

static gboolean
is_fullscreen (GtkWidget *window)
{
  GdkWindow *gdk = gtk_widget_get_window (window);

  return gdk != NULL &&
         (gdk_window_get_state (gdk) & GDK_WINDOW_STATE_FULLSCREEN) != 0;
}

static const GActionEntry window_actions[] = {
  { "new", on_new },
  { "fullscreen", NULL, NULL, "false", on_fullscreen_changed },
  { "open", on_open },
  { "save", on_save },
  { "save-as", on_save_as },
  { "save-all", on_save_all },
  { "go-to-line", on_go_to_line },
  { "encoding", NULL, "s", "'UTF-8'", on_encoding_changed },
  { "reload", on_reload },
  { "close-tab", on_close_tab },
  { "compare", on_compare },
  { "show-changes", on_show_changes },
  { "close-others", on_close_others },
  { "close-right", on_close_right },
  { "copy-path", on_copy_path },
  { "copy-name", on_copy_name },
  { "open-folder", on_open_folder },
  { "close", on_close_window },
  { "undo", on_undo },
  { "redo", on_redo },
  { "cut", on_cut },
  { "copy", on_copy },
  { "paste", on_paste },
  { "select-all", on_select_all },
  { "find", on_find },
  { "replace", on_replace },
  { "find-next", on_find_next },
  { "find-previous", on_find_previous },
  { "hex-view", NULL, NULL, "false", on_hex_view_changed },
  { "column-mode", NULL, NULL, "false", on_column_mode_changed },
  { "convert-lf", on_convert_lf },
  { "convert-crlf", on_convert_crlf },
  { "format", on_format },
  { "compact", on_compact },
  { "open-selection", on_open_selection },
#ifdef G_OS_UNIX
  { "run-selection", on_run_selection },
  /* The button's: the same, but lit only with a command selected. The
   * keys and the menu take the line of the cursor too. */
  { "run-selected", on_run_selection },
  { "run-outside", on_run_outside },
  { "terminal", NULL, NULL, "false", on_terminal_changed },
#endif
  { "open-recent", on_open_recent, "s" },
  { "reopen-closed", on_reopen_closed },
  { "next-tab", on_next_tab },
  { "previous-tab", on_previous_tab },
};

/* ---- the window --------------------------------------------------------- */

/* Asks about every document with unsaved changes. FALSE at the first
 * "cancel". */
static gboolean
confirm_discard_all (NotepadWindow *w)
{
  guint i;

  for (i = 0; i < w->documents->len; i++)
    if (!confirm_discard (w, g_ptr_array_index (w->documents, i)))
      return FALSE;
  return TRUE;
}

/* A double click on the strip of the tabs, where there is none, starts a
 * new one: past the last tab, which is to the left of them where the
 * writing goes from right to left. Not while the tabs do not all fit:
 * there the strip ends with the arrow that scrolls them. */
static gboolean
on_tab_strip_button_press (GtkWidget *notebook, GdkEventButton *event,
                           gpointer user_data)
{
  NotepadWindow *w = user_data;
  gint           n = gtk_notebook_get_n_pages (GTK_NOTEBOOK (notebook));
  gint           i, x, y;
  gint           left = G_MAXINT, right = G_MININT, bottom = G_MININT;

  if (event->type != GDK_2BUTTON_PRESS ||
      event->button != GDK_BUTTON_PRIMARY || event->window == NULL ||
      !gtk_notebook_get_show_tabs (GTK_NOTEBOOK (notebook)))
    return FALSE;
  /* Where the click is on the screen, and where the tabs are. */
  gdk_window_get_origin (event->window, &x, &y);
  x += (gint) event->x;
  y += (gint) event->y;
  for (i = 0; i < n; i++)
    {
      GtkWidget    *label = gtk_notebook_get_tab_label (
          GTK_NOTEBOOK (notebook),
          gtk_notebook_get_nth_page (GTK_NOTEBOOK (notebook), i));
      GtkAllocation at;
      gint          ox, oy;

      if (label == NULL || !gtk_widget_get_mapped (label) ||
          !gtk_widget_get_child_visible (label))
        return FALSE;
      gtk_widget_get_allocation (label, &at);
      gdk_window_get_origin (gtk_widget_get_window (label), &ox, &oy);
      left = MIN (left, ox + at.x);
      right = MAX (right, ox + at.x + at.width);
      bottom = MAX (bottom, oy + at.y + at.height);
    }
  /* Past the last tab and what is around its name, and no lower than the
   * tabs: a click that comes up from the page is not one on the strip. */
  if (n == 0 || y > bottom + 8)
    return FALSE;
  if (gtk_widget_get_direction (notebook) == GTK_TEXT_DIR_RTL
          ? x >= left - 12 : x <= right + 12)
    return FALSE;
  g_action_group_activate_action (G_ACTION_GROUP (w->window), "new", NULL);
  return TRUE;
}

/* The window manager's close button. */
static gboolean
on_delete_event (GtkWidget *widget, GdkEvent *event, gpointer user_data)
{
  notepad_window_try_close (widget);
  return TRUE;      /* closed by hand, or kept open */
}

/* Coming back to the window is when a file changed elsewhere matters. */
static gboolean
on_focus_in (GtkWidget *widget, GdkEvent *event, gpointer user_data)
{
  notepad_window_check_disk (widget);
  return FALSE;
}

/* ---- the toolbar ------------------------------------------------------- */

#define TOOL_ICON_SIZE 24

/* The icons of the toolbar are the program's own, one set drawn on the same
 * grid with the same line: taken from a theme, they came from several
 * hands. They are SVG in three colours, which are replaced here by those of
 * the theme in use: the text's for the lines, the base's for the paper and
 * the selection's for what the command does. */
static gchar *
hex_colour (const GdkRGBA *c)
{
  return g_strdup_printf ("#%02x%02x%02x", (guint) (c->red * 255 + 0.5),
                          (guint) (c->green * 255 + 0.5),
                          (guint) (c->blue * 255 + 0.5));
}

static gchar *
tool_icon_source (const gchar *name)
{
  gchar       *installed = notepad_app_toolbar_icons_dir ();
  const gchar *dirs[] = { installed, SOURCE_TOOLBAR_ICONS_DIR };
  gchar       *file = g_strconcat (name, ".svg", NULL);
  gchar       *text = NULL;
  gsize        i;

  for (i = 0; text == NULL && i < G_N_ELEMENTS (dirs); i++)
    {
      gchar *path = g_build_filename (dirs[i], file, NULL);

      g_file_get_contents (path, &text, NULL, NULL);
      g_free (path);
    }
  g_free (file);
  g_free (installed);
  return text;
}

/* The three colours of the drawing replaced in one go. One after the other,
 * lines that become white (Yaru dark, in a window without the focus) would
 * then be taken for the white of the paper and vanish into it. */
static GString *
recolour (const gchar *svg, const gchar *const *drawn, gchar **hex)
{
  GString *text = g_string_new (NULL);
  gsize    i;

  while (*svg != '\0')
    {
      for (i = 0; i < 3; i++)
        if (g_str_has_prefix (svg, drawn[i]))
          break;
      if (i < 3)
        {
          g_string_append (text, hex[i]);
          svg += strlen (drawn[i]);
        }
      else
        g_string_append_c (text, *svg++);
    }
  return text;
}

static void
paint_tool_icon (GtkWidget *image)
{
  static const gchar *const drawn[] = { "#2e3436", "#ffffff", "#3584e4" };
  GtkStyleContext *context = gtk_widget_get_style_context (image);
  const gchar     *name = g_object_get_data (G_OBJECT (image), "notepad-icon");
  GdkRGBA          colours[3];
  gchar           *hex[3], *key, *svg;
  gint             scale = gtk_widget_get_scale_factor (image);
  gsize            i;

  gtk_style_context_get_color (context, GTK_STATE_FLAG_NORMAL, &colours[0]);
  if (!gtk_style_context_lookup_color (context, "theme_base_color",
                                       &colours[1]))
    gdk_rgba_parse (&colours[1], drawn[1]);
  /* A theme can fade the text with transparency: a drawing has none. */
  colours[0].red += (colours[1].red - colours[0].red) * (1 - colours[0].alpha);
  colours[0].green +=
      (colours[1].green - colours[0].green) * (1 - colours[0].alpha);
  colours[0].blue +=
      (colours[1].blue - colours[0].blue) * (1 - colours[0].alpha);
  if (!gtk_style_context_lookup_color (context, "theme_selected_bg_color",
                                       &colours[2]))
    gdk_rgba_parse (&colours[2], drawn[2]);
  /* On a dark theme the selection's colour is too deep for a thin line,
   * and the base is darker than the toolbar: paper of that colour would be
   * a hole in it. The paper is a sheet a little lighter than the ground,
   * so the drawings have a body as they have on a light theme. */
  if (colours[0].red + colours[0].green + colours[0].blue > 1.5)
    {
      GdkRGBA ground;

      colours[2].red += (1 - colours[2].red) * 0.38;
      colours[2].green += (1 - colours[2].green) * 0.38;
      colours[2].blue += (1 - colours[2].blue) * 0.38;
      if (!gtk_style_context_lookup_color (context, "theme_bg_color",
                                           &ground))
        ground = colours[1];
      colours[1].red = ground.red + (colours[0].red - ground.red) * 0.20;
      colours[1].green = ground.green + (colours[0].green - ground.green) * 0.20;
      colours[1].blue = ground.blue + (colours[0].blue - ground.blue) * 0.20;
      /* Pure white lines look thicker than they are. */
      colours[0].red += (ground.red - colours[0].red) * 0.08;
      colours[0].green += (ground.green - colours[0].green) * 0.08;
      colours[0].blue += (ground.blue - colours[0].blue) * 0.08;
    }
  for (i = 0; i < 3; i++)
    hex[i] = hex_colour (&colours[i]);
  key = g_strdup_printf ("%s %s %s %d", hex[0], hex[1], hex[2], scale);

  /* Painted again only when the theme or the scale changed. */
  if (g_strcmp0 (key, g_object_get_data (G_OBJECT (image), "notepad-painted")) != 0
      && (svg = tool_icon_source (name)) != NULL)
    {
      GString      *text = recolour (svg, drawn, hex);
      GInputStream *in;
      GdkPixbuf    *pixbuf;

      in = g_memory_input_stream_new_from_data (text->str, text->len, NULL);
      pixbuf = gdk_pixbuf_new_from_stream_at_scale (
          in, TOOL_ICON_SIZE * scale, TOOL_ICON_SIZE * scale, TRUE,
          NULL, NULL);
      g_object_unref (in);
      g_string_free (text, TRUE);
      g_free (svg);
      if (pixbuf != NULL)
        {
          cairo_surface_t *surface = gdk_cairo_surface_create_from_pixbuf (
              pixbuf, scale, gtk_widget_get_window (image));

          g_object_set_data_full (G_OBJECT (image), "notepad-painted",
                                  g_strdup (key), g_free);
          gtk_image_set_from_surface (GTK_IMAGE (image), surface);
          cairo_surface_destroy (surface);
          g_object_unref (pixbuf);
        }
    }
  for (i = 0; i < 3; i++)
    g_free (hex[i]);
  g_free (key);
}

static void
on_tool_icon_scale (GObject *image, GParamSpec *pspec, gpointer user_data)
{
  paint_tool_icon (GTK_WIDGET (image));
}

/* Another look can change only the accent, which is not in the style of the
 * images: GTK does not say "style-updated" for it. */
static void
paint_tool_icons (GtkWidget *toolbar)
{
  gint i, n = gtk_toolbar_get_n_items (GTK_TOOLBAR (toolbar));

  for (i = 0; i < n; i++)
    {
      GtkToolItem *item = gtk_toolbar_get_nth_item (GTK_TOOLBAR (toolbar), i);
      GtkWidget   *image = GTK_IS_TOOL_BUTTON (item)
                               ? gtk_tool_button_get_icon_widget (
                                     GTK_TOOL_BUTTON (item))
                               : NULL;

      if (image != NULL)
        paint_tool_icon (image);
    }
}

/* What the button does and the keys that do the same, those of now. */
static gboolean
on_tool_tooltip (GtkWidget *button, gint x, gint y, gboolean keyboard,
                 GtkTooltip *tooltip, gpointer user_data)
{
  gchar *text = shortcuts_describe (
      gtk_tool_button_get_label (GTK_TOOL_BUTTON (user_data)),
      g_object_get_data (G_OBJECT (user_data), "notepad-action"));

  gtk_tooltip_set_text (tooltip, text);
  g_free (text);
  return TRUE;
}

/* The commands used most, as icons. Each button runs a window action, so
 * it is greyed out when the action is (Undo with nothing to undo). */
static GtkWidget *
build_toolbar (void)
{
  static const struct {
    const gchar *icon;      /* NULL: a separator */
    const gchar *label;
    const gchar *action;
    gboolean     toggle;
  } items[] = {
    { "new", "New tab", "win.new" },
    { "open", "Open", "win.open" },
    { "save", "Save", "win.save" },
    { NULL },
    { "undo", "Undo", "win.undo" },
    { "redo", "Redo", "win.redo" },
    { NULL },
    { "cut", "Cut", "win.cut" },
    { "copy", "Copy", "win.copy" },
    { "paste", "Paste", "win.paste" },
    { NULL },
    { "find", "Find", "win.find" },
    { "replace", "Replace", "win.replace" },
    { NULL },
    { "column", "Column selection (also Alt+drag)",
      "win.column-mode", TRUE },
#ifdef G_OS_UNIX
    { NULL },
    { "run", "Run the selection in a terminal", "win.run-selected" },
#endif
  };
  GtkWidget *toolbar = gtk_toolbar_new ();
  gsize      i;

  gtk_toolbar_set_style (GTK_TOOLBAR (toolbar), GTK_TOOLBAR_ICONS);
  gtk_style_context_add_class (gtk_widget_get_style_context (toolbar),
                               "notepad-toolbar");
  for (i = 0; i < G_N_ELEMENTS (items); i++)
    {
      GtkToolItem *item;
      GtkWidget   *image;

      if (items[i].icon == NULL)
        item = gtk_separator_tool_item_new ();
      else
        {
          item = items[i].toggle ? gtk_toggle_tool_button_new ()
                                 : gtk_tool_button_new (NULL, NULL);
          gtk_tool_button_set_label (GTK_TOOL_BUTTON (item), items[i].label);
          image = gtk_image_new ();
          gtk_widget_set_name (image, items[i].icon);
          gtk_widget_set_size_request (image, TOOL_ICON_SIZE, TOOL_ICON_SIZE);
          g_object_set_data (G_OBJECT (image), "notepad-icon",
                             (gpointer) items[i].icon);
          g_signal_connect (image, "style-updated",
                            G_CALLBACK (paint_tool_icon), NULL);
          g_signal_connect (image, "notify::scale-factor",
                            G_CALLBACK (on_tool_icon_scale), NULL);
          gtk_tool_button_set_icon_widget (GTK_TOOL_BUTTON (item), image);
          paint_tool_icon (image);
          gtk_widget_set_has_tooltip (gtk_bin_get_child (GTK_BIN (item)), TRUE);
          g_object_set_data (G_OBJECT (item), "notepad-action",
                             /* The keys are those of the menu's. */
                             g_str_equal (items[i].action, "win.run-selected")
                                 ? (gpointer) "win.run-selection"
                                 : (gpointer) items[i].action);
          g_signal_connect (gtk_bin_get_child (GTK_BIN (item)),
                            "query-tooltip", G_CALLBACK (on_tool_tooltip),
                            item);
          gtk_actionable_set_action_name (GTK_ACTIONABLE (item),
                                          items[i].action);
        }
      gtk_toolbar_insert (GTK_TOOLBAR (toolbar), item, -1);
    }
  gtk_widget_show_all (toolbar);
  gtk_widget_set_no_show_all (toolbar, TRUE);
  return toolbar;
}

/* A field of the status bar that does something: flat, but for the pointer. */
static GtkWidget *
status_button (GtkWidget *button, GtkWidget *label, const gchar *tooltip)
{
  gtk_container_add (GTK_CONTAINER (button), label);
  gtk_button_set_relief (GTK_BUTTON (button), GTK_RELIEF_NONE);
  gtk_widget_set_focus_on_click (button, FALSE);
  gtk_widget_set_tooltip_text (button, tooltip);
  gtk_style_context_add_class (gtk_widget_get_style_context (button),
                               "notepad-status-button");
  return button;
}

static GtkWidget *
status_menu (GtkWidget *label, const gchar *tooltip, GMenu *menu)
{
  GtkWidget *button = status_button (gtk_menu_button_new (), label, tooltip);

  gtk_menu_button_set_direction (GTK_MENU_BUTTON (button), GTK_ARROW_UP);
  gtk_menu_button_set_menu_model (GTK_MENU_BUTTON (button),
                                  G_MENU_MODEL (menu));
  g_object_unref (menu);
  return button;
}

static GMenu *
line_endings_menu (void)
{
  GMenu *menu = g_menu_new ();

  g_menu_append (menu, "Convert to LF (Unix)", "win.convert-lf");
  g_menu_append (menu, "Convert to CRLF (Windows)", "win.convert-crlf");
  return menu;
}

static GMenu *
encodings_menu (void)
{
  static const gchar *const encodings[] = {
    "UTF-8", "UTF-8 BOM", FILEIO_UTF16LE, FILEIO_UTF16BE, "WINDOWS-1252",
    "ISO-8859-15"
  };
  GMenu *menu = g_menu_new (), *items = g_menu_new ();
  gsize  i;

  for (i = 0; i < G_N_ELEMENTS (encodings); i++)
    {
      GMenuItem *item = g_menu_item_new (encodings[i], NULL);

      g_menu_item_set_action_and_target (item, "win.encoding", "s",
                                         encodings[i]);
      g_menu_append_item (items, item);
      g_object_unref (item);
    }
  g_menu_append_section (menu, "Save the file in", G_MENU_MODEL (items));
  g_object_unref (items);
  return menu;
}

static GtkWidget *
build_statusbar (NotepadWindow *w)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 5);

  w->summary_label = gtk_label_new ("Start typing, or open a file with Ctrl+O");
  gtk_style_context_add_class (gtk_widget_get_style_context (w->summary_label),
                               "dim-label");
  gtk_widget_set_no_show_all (w->summary_label, TRUE);
  w->position_label = gtk_label_new ("");
  w->line_ending_label = gtk_label_new ("");
  w->encoding_label = gtk_label_new ("");
  w->language_label = gtk_label_new ("");
  gtk_widget_set_name (w->language_label, "syntax-language");
  gtk_widget_set_tooltip_text (w->language_label, "Detected language");

  gtk_label_set_xalign (GTK_LABEL (w->summary_label), 0.0);
  gtk_label_set_ellipsize (GTK_LABEL (w->summary_label),
                           PANGO_ELLIPSIZE_END);

  g_object_set (box, "margin-start", 12, "margin-end", 8, "margin-top", 4,
                "margin-bottom", 4, NULL);
  gtk_style_context_add_class (gtk_widget_get_style_context (box),
                               "notepad-status");
  w->status_stack = gtk_stack_new ();
  w->activity_message = gtk_label_new ("");
  gtk_widget_set_name (w->activity_message, "activity-message");
  gtk_label_set_xalign (GTK_LABEL (w->activity_message), 0.0);
  gtk_label_set_ellipsize (GTK_LABEL (w->activity_message), PANGO_ELLIPSIZE_END);
  w->status_rest = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 5);
  w->open_label = gtk_label_new ("");
  gtk_label_set_ellipsize (GTK_LABEL (w->open_label), PANGO_ELLIPSIZE_MIDDLE);
  gtk_widget_show (w->open_label);
  w->open_button = status_button (gtk_button_new (), w->open_label, NULL);
  gtk_widget_set_name (w->open_button, "open-button");
  gtk_widget_set_no_show_all (w->open_button, TRUE);
  gtk_actionable_set_action_name (GTK_ACTIONABLE (w->open_button),
                                  "win.open-selection");
  w->run_button = status_button (gtk_button_new (), gtk_label_new ("Run…"),
                                 "Run the selection in a terminal");
  gtk_widget_show (gtk_bin_get_child (GTK_BIN (w->run_button)));
  gtk_widget_set_name (w->run_button, "run-button");
  gtk_widget_set_no_show_all (w->run_button, TRUE);
#ifdef G_OS_UNIX
  gtk_actionable_set_action_name (GTK_ACTIONABLE (w->run_button),
                                  "win.run-selected");
#endif
  gtk_box_pack_start (GTK_BOX (w->status_rest), w->summary_label, FALSE,
                      TRUE, 0);
  gtk_box_pack_start (GTK_BOX (w->status_rest), w->run_button, FALSE, FALSE,
                      0);
  gtk_box_pack_start (GTK_BOX (w->status_rest), w->open_button, FALSE, TRUE,
                      0);
  gtk_stack_add_named (GTK_STACK (w->status_stack), w->status_rest, "rest");
  gtk_stack_add_named (GTK_STACK (w->status_stack), w->activity_message,
                       "activity");
  w->position_button = status_button (gtk_button_new (), w->position_label,
                                      "Go to a line");
  gtk_actionable_set_action_name (GTK_ACTIONABLE (w->position_button),
                                  "win.go-to-line");
  gtk_box_pack_start (GTK_BOX (box), w->status_stack, TRUE, TRUE, 0);
  gtk_box_pack_start (GTK_BOX (box), w->position_button, FALSE, FALSE, 0);
  w->char_label = gtk_label_new ("");
  gtk_widget_set_name (w->char_label, "at-cursor");
  gtk_widget_set_tooltip_text (
      w->char_label,
      "What is under the cursor: the character and its Unicode code "
      "point; in the hexadecimal view, the byte, where it is in the file "
      "and its value in decimal");
  gtk_style_context_add_class (gtk_widget_get_style_context (w->char_label),
                               "notepad-status-field");
  gtk_widget_set_no_show_all (w->char_label, TRUE);
  gtk_box_pack_start (GTK_BOX (box), w->char_label, FALSE, FALSE, 0);
  w->overwrite_button = status_button (
      gtk_button_new (), gtk_label_new ("OVR"),
      "Typing writes over what is there: the Insert key, or a click "
      "here, goes back to inserting");
  gtk_widget_set_name (w->overwrite_button, "overwrite-button");
  gtk_widget_show (gtk_bin_get_child (GTK_BIN (w->overwrite_button)));
  gtk_widget_set_no_show_all (w->overwrite_button, TRUE);
  g_signal_connect (w->overwrite_button, "clicked",
                    G_CALLBACK (on_overwrite_clicked), w);
  gtk_box_pack_start (GTK_BOX (box), w->overwrite_button, FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (box),
                      status_menu (w->line_ending_label,
                                   "How the lines of the file end",
                                   line_endings_menu ()),
                      FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (box),
                      status_menu (w->encoding_label, "Encoding of the file",
                                   encodings_menu ()),
                      FALSE, FALSE, 0);
  gtk_style_context_add_class (gtk_widget_get_style_context (w->language_label),
                               "notepad-status-field");
  gtk_box_pack_start (GTK_BOX (box), w->language_label, FALSE, FALSE, 0);
  /* There only when the key is not as usual. */
  w->caps_label = gtk_label_new ("CAPS");
  gtk_widget_set_name (w->caps_label, "caps-lock");
  gtk_widget_set_tooltip_text (w->caps_label, "Caps Lock");
  w->num_label = gtk_label_new ("NUM OFF");
  gtk_widget_set_name (w->num_label, "num-lock");
  gtk_widget_set_tooltip_text (w->num_label,
                               "Num Lock is off: the number pad moves the "
                               "cursor");
  gtk_widget_set_no_show_all (w->caps_label, TRUE);
  gtk_widget_set_no_show_all (w->num_label, TRUE);
  gtk_style_context_add_class (gtk_widget_get_style_context (w->caps_label),
                               "notepad-lock");
  gtk_style_context_add_class (gtk_widget_get_style_context (w->num_label),
                               "notepad-lock");
  gtk_widget_set_valign (w->caps_label, GTK_ALIGN_CENTER);
  gtk_widget_set_valign (w->num_label, GTK_ALIGN_CENTER);
  gtk_box_pack_start (GTK_BOX (box), w->caps_label, FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (box), w->num_label, FALSE, FALSE, 0);
  w->activity_button = gtk_toggle_button_new_with_label ("Activity");
  gtk_widget_set_name (w->activity_button, "activity-button");
  gtk_widget_set_tooltip_text (w->activity_button, "Show or hide the activity log");
  gtk_style_context_add_class (gtk_widget_get_style_context (w->activity_button),
                               "notepad-activity");
  gtk_widget_set_no_show_all (w->activity_button, TRUE);
  g_signal_connect (w->activity_button, "toggled",
                    G_CALLBACK (on_activity_toggled), w);
  gtk_box_pack_start (GTK_BOX (box), w->activity_button, FALSE, FALSE, 0);
  return box;
}

/* The selected tab meets the actual page colour, including a custom
 * palette; only the chrome changes, never the editor's styling. */
static void
apply_tab_palette (NotepadWindow *w)
{
  const Palette *p = settings_page (settings_get ());
  gchar *css = g_strdup_printf (
      "notebook.notepad-tabs > header > tabs > tab:checked {"
      " color: #%06x; border-bottom-color: #%06x;"
      " background: #%06x; }"
      "notebook.notepad-tabs > header > tabs > tab:checked label.notepad-modified {"
      " color: #%06x; }"
      "notebook.notepad-tabs > stack > box > stack > scrolledwindow.frame {"
      " background-color: #%06x; }",
      p->text, p->page, p->page, p->text, p->page);

  gtk_css_provider_load_from_data (w->tabs_css, css, -1, NULL);
  g_free (css);
}

static void
on_window_destroyed (GtkWidget *widget, gpointer user_data)
{
  NotepadWindow *w = user_data;

  /* A window can also be destroyed directly, while a message is timed. */
  if (w->activity_timer != 0)
    {
      g_source_remove (w->activity_timer);
      w->activity_timer = 0;
    }
  if (w->summary_timer != 0)
    {
      g_source_remove (w->summary_timer);
      w->summary_timer = 0;
    }
  w->closing = TRUE;
}

GtkWidget *
notepad_window_new (GtkApplication *app)
{
  NotepadWindow *w = g_new0 (NotepadWindow, 1);
  Settings      *settings = settings_get ();
  GtkWidget     *box;

  w->activity = activity_new ();
  w->window = gtk_application_window_new (app);
  gtk_style_context_add_class (gtk_widget_get_style_context (w->window),
                               "notepad-window");
  g_object_set_data_full (G_OBJECT (w->window), WINDOW_DATA_KEY, w,
                          notepad_window_free);
  gtk_window_set_default_size (GTK_WINDOW (w->window), settings->width,
                               settings->height);

  w->documents = g_ptr_array_new_with_free_func (
      (GDestroyNotify) document_free);
  w->search = search_bar_new (NULL);

  w->notebook = gtk_notebook_new ();
  w->tabs_css = gtk_css_provider_new ();
  /* On the screen, not on the notebook: a provider added to a widget does
   * not reach its children, and the editor's frame is one of them. The
   * rules all start from notebook.notepad-tabs, so nothing else is touched. */
  gtk_style_context_add_provider_for_screen (
      gdk_screen_get_default (), GTK_STYLE_PROVIDER (w->tabs_css),
      GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
  apply_tab_palette (w);
  gtk_notebook_set_scrollable (GTK_NOTEBOOK (w->notebook), TRUE);
  gtk_notebook_set_show_border (GTK_NOTEBOOK (w->notebook), FALSE);
  gtk_notebook_set_show_tabs (GTK_NOTEBOOK (w->notebook), FALSE);
  gtk_style_context_add_class (gtk_widget_get_style_context (w->notebook),
                               "notepad-tabs");

  box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  w->toolbar = build_toolbar ();
  gtk_box_pack_start (GTK_BOX (box), w->toolbar, FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (box), search_bar_get_widget (w->search),
                      FALSE, FALSE, 0);
  w->paned = gtk_paned_new (GTK_ORIENTATION_VERTICAL);
  gtk_paned_pack1 (GTK_PANED (w->paned), w->notebook, TRUE, FALSE);
  gtk_box_pack_start (GTK_BOX (box), w->paned, TRUE, TRUE, 0);
  gtk_box_pack_start (GTK_BOX (box), build_activity_strip (w), FALSE, FALSE, 0);
  {
    GtkWidget *line = gtk_separator_new (GTK_ORIENTATION_HORIZONTAL);

    gtk_style_context_add_class (gtk_widget_get_style_context (line),
                                 "notepad-status-line");
    gtk_box_pack_start (GTK_BOX (box), line, FALSE, FALSE, 0);
  }
  gtk_box_pack_start (GTK_BOX (box), build_statusbar (w), FALSE, FALSE, 0);
  gtk_container_add (GTK_CONTAINER (w->window), box);
  gtk_widget_show_all (box);

  g_action_map_add_action_entries (G_ACTION_MAP (w->window), window_actions,
                                   G_N_ELEMENTS (window_actions), w);
  g_signal_connect (w->window, "window-state-event",
                    G_CALLBACK (on_window_state), NULL);

  g_signal_connect_after (w->notebook, "switch-page",
                          G_CALLBACK (on_page_switched), w);
  g_signal_connect (w->notebook, "button-press-event",
                    G_CALLBACK (on_tab_strip_button_press), w);
  g_signal_connect (w->notebook, "page-added", G_CALLBACK (on_pages_changed),
                    w);
  g_signal_connect (w->notebook, "page-removed",
                    G_CALLBACK (on_pages_changed), w);
  g_signal_connect (w->notebook, "page-reordered",
                    G_CALLBACK (on_pages_changed), w);
  g_signal_connect (w->window, "key-press-event",
                    G_CALLBACK (on_window_key_press), w);
  g_signal_connect (w->window, "destroy",
                    G_CALLBACK (on_window_destroyed), w);
  g_signal_connect (w->window, "delete-event",
                    G_CALLBACK (on_delete_event), w);
  g_signal_connect (w->window, "focus-in-event", G_CALLBACK (on_focus_in),
                    w);
  g_signal_connect_after (w->window, "key-release-event",
                          G_CALLBACK (on_key_released), w);
  g_signal_connect_object (
      gdk_keymap_get_for_display (gtk_widget_get_display (w->window)),
      "state-changed", G_CALLBACK (on_keymap_changed), w->window, 0);
  gtk_drag_dest_set (w->window, GTK_DEST_DEFAULT_ALL, NULL, 0,
                     GDK_ACTION_COPY);
  gtk_drag_dest_add_uri_targets (w->window);
  g_signal_connect (w->window, "drag-data-received",
                    G_CALLBACK (on_window_drag_received), w);

  add_document (w);
  apply_activity_setting (w);
  gtk_widget_set_visible (w->toolbar, settings_get ()->toolbar);
  update_window (w);
  return w->window;
}

gboolean
notepad_window_open_file (GtkWidget *window, GFile *file)
{
  NotepadWindow *w = get_data (window);
  Document      *d = current_document (w);
  gboolean       added = FALSE;
  guint          i;

  /* Already open: show it, do not open it twice. */
  for (i = 0; i < w->documents->len; i++)
    {
      Document *open = g_ptr_array_index (w->documents, i);

      if (document_get_file (open) != NULL &&
          g_file_equal (document_get_file (open), file))
        {
          gtk_notebook_set_current_page (
              GTK_NOTEBOOK (w->notebook),
              page_num_of (w, open));
          document_grab_focus (open);
          return TRUE;
        }
    }

  if (d == NULL || !document_is_pristine (d))
    {
      d = add_document (w);
      added = TRUE;
    }
  if (!load_into (w, d, file))
    {
      /* Do not leave behind the empty tab made for it. */
      if (added)
        remove_document (w, d, FALSE);
      return FALSE;
    }
  recall_position (d);
  document_grab_focus (d);
  return TRUE;
}

gboolean
notepad_window_try_close (GtkWidget *window)
{
  NotepadWindow  *w = get_data (window);
  GtkApplication *app = gtk_window_get_application (GTK_WINDOW (window));
  GList          *windows = app != NULL ? gtk_application_get_windows (app)
                                        : NULL;

  if (session_frozen)
    {
      /* Quitting: the session is already written. */
      destroy_window (w);
      return TRUE;
    }
#ifdef G_OS_UNIX
  if (!confirm_running (w))
    return FALSE;
#endif
  if (app != NULL && windows != NULL && windows->next == NULL)
    {
      /* The last window: its tabs wait for the next start, unsaved
       * changes included; said first, when the preferences ask for it. */
      if (!notepad_window_confirm_unsaved (app))
        return FALSE;
      if (!notepad_session_save_to_quit (app))
        return FALSE;
      notepad_session_freeze ();
      destroy_window (w);
      return TRUE;
    }
  /* Another window stays open: what this one holds would be lost. */
  if (!confirm_discard_all (w))
    return FALSE;
  destroy_window (w);
  session_changed ();
  return TRUE;
}

gint
notepad_window_restore_session (GtkWidget *window)
{
  NotepadWindow *w = get_data (window);
  gchar         *dir = session_default_dir ();
  Session       *session = session_load (dir);
  guint          adopted = session_adopt (session, NULL);
  Document      *front = NULL;
  gint           restored = 0;
  guint          i;

  session_restoring = TRUE;
  for (i = 0; i < session->tabs->len; i++)
    {
      SessionTab *tab = g_ptr_array_index (session->tabs, i);
      Document   *d = current_document (w);
      GFile      *file = tab->path != NULL ? g_file_new_for_path (tab->path)
                                           : NULL;
      gboolean    kept = TRUE;

      if (d == NULL || !document_is_pristine (d))
        d = add_document (w);
      if (file != NULL)
        {
          GError *error = NULL;

          if (!document_load (d, file, &error))
            {
              /* Gone from disk: with text kept, it comes back as a file to
               * be made again; without, there is nothing left of it. */
              if (tab->text != NULL &&
                  g_error_matches (error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND))
                document_start_new_file (d, file);
              /* It cannot be read now: the text comes back without a
               * name, in this tab. */
              else
                kept = tab->text != NULL;
              g_error_free (error);
            }
        }
      /* The file grew too large to be read whole since, or is not text any
       * more: the text kept cannot go in it, and is not lost either. It
       * comes back in a new tab of its own, without a name, next to it. */
      if (kept && tab->text != NULL &&
          (document_is_windowed (d) || document_is_binary (d)))
        d = add_document (w);
      if (kept && tab->text != NULL)
        document_restore_text (d, tab->text, tab->etag, tab->encoding,
                               tab->line_ending);
      if (kept)
        {
          editor_set_cursor_offset (document_get_editor (d),
                                    settings_get ()->reopen_where_left
                                        ? tab->cursor
                                        : 0);
          if ((gint) i == session->current)
            front = d;
          restored++;
        }
      else if (w->documents->len > 1)
        remove_document (w, d, FALSE);
      g_clear_object (&file);
    }

  if (front != NULL)
    gtk_notebook_set_current_page (
        GTK_NOTEBOOK (w->notebook),
        page_num_of (w, front));
  session_restoring = FALSE;
  /* What the window did before (its first empty tab) changed nothing
   * either: the session is still the one just read. */
  if (session_timer != 0)
    {
      g_source_remove (session_timer);
      session_timer = 0;
    }
  session_free (session);
  g_free (dir);
  /* Another run's tabs are ours now: written here before they go there. */
  if (adopted > 0)
    notepad_session_save_now (
        GTK_APPLICATION (g_application_get_default ()));
  if (restored > 0)
    {
      gchar *message = g_strdup_printf ("Session restored (%d documents)",
                                        restored);

      log_activity (w, message);
      g_free (message);
    }
  return restored;
}

void
notepad_window_apply_settings (GtkWidget *window)
{
  NotepadWindow *w = get_data (window);
  guint          i;

  if (w == NULL)
    return;
  apply_tab_palette (w);
  apply_activity_setting (w);
  gtk_widget_set_visible (w->toolbar, settings_get ()->toolbar);
  paint_tool_icons (w->toolbar);
  for (i = 0; i < w->documents->len; i++)
    document_apply_settings (g_ptr_array_index (w->documents, i));
#ifdef G_OS_UNIX
  if (w->terminal != NULL)
    terminal_set_font (w->terminal, settings_get ()->font_family,
                       settings_get ()->font_size);
#endif
  update_position (w);
}

void
notepad_window_check_disk (GtkWidget *window)
{
  NotepadWindow *w = get_data (window);
  Document      *d = w != NULL ? current_document (w) : NULL;

  if (d != NULL)
    document_check_disk (d);
}

struct _Document *
notepad_window_get_current_document (GtkWidget *window)
{
  return current_document (get_data (window));
}

gint
notepad_window_get_n_documents (GtkWidget *window)
{
  NotepadWindow *w = get_data (window);

  return w != NULL ? (gint) w->documents->len : 0;
}

gboolean
notepad_window_compare_with (GtkWidget *window, GFile *file)
{
  NotepadWindow *w = get_data (window);
  Document      *d = current_document (w);
  Document      *other = NULL;
  guint          i;

  if (d == NULL || compare_of (d) != NULL)
    return FALSE;
  /* Already open: that tab, not a second copy. */
  for (i = 0; i < w->documents->len && other == NULL; i++)
    {
      Document *open = g_ptr_array_index (w->documents, i);

      if (document_get_file (open) != NULL &&
          g_file_equal (document_get_file (open), file))
        other = open;
    }
  if (other == d)
    {
      show_error (w, "This file is the one already shown", NULL);
      return FALSE;
    }
  if (other != NULL && compare_of (other) != NULL)
    stop_compare (w, compare_of (other));
  if (other == NULL)
    {
      other = add_document (w);
      if (!load_into (w, other, file))
        {
          remove_document (w, other, FALSE);
          gtk_notebook_set_current_page (GTK_NOTEBOOK (w->notebook),
                                         page_num_of (w, d));
          return FALSE;
        }
    }
  start_compare (w, d, other);
  return TRUE;
}

gboolean
notepad_window_confirm_running (GtkApplication *app)
{
#ifdef G_OS_UNIX
  GList   *windows = g_list_copy (gtk_application_get_windows (app)), *l;
  gboolean go_on = TRUE;

  for (l = windows; l != NULL && go_on; l = l->next)
    {
      NotepadWindow *w = get_data (l->data);

      if (w != NULL && !w->closing)
        go_on = confirm_running (w);
    }
  g_list_free (windows);
  return go_on;
#else
  return TRUE;
#endif
}

gboolean
notepad_window_confirm_unsaved (GtkApplication *app)
{
  GPtrArray     *names = g_ptr_array_new_with_free_func (g_free);
  NotepadWindow *front = NULL;
  GString       *detail;
  gchar         *question;
  GList         *l;
  guint          i;
  gint           response;

  /* The bytes written over in a binary file are not kept for the next
   * start, as a text is: saved or given up now, whatever the preferences
   * say about asking. */
  for (l = gtk_application_get_windows (app); l != NULL; l = l->next)
    {
      NotepadWindow *w = get_data (l->data);

      for (i = 0; w != NULL && i < w->documents->len; i++)
        {
          Document *d = g_ptr_array_index (w->documents, i);

          if (document_is_binary (d) && document_is_modified (d) &&
              !confirm_discard (w, d))
            {
              g_ptr_array_unref (names);
              return FALSE;
            }
        }
    }
  if (!settings_get ()->warn_unsaved)
    {
      g_ptr_array_unref (names);
      return TRUE;
    }
  /* The window last used first: the question goes over it. */
  for (l = gtk_application_get_windows (app); l != NULL; l = l->next)
    {
      NotepadWindow *w = get_data (l->data);

      if (w == NULL)
        continue;
      if (front == NULL)
        front = w;
      for (i = 0; i < w->documents->len; i++)
        if (!document_is_binary (g_ptr_array_index (w->documents, i)) &&
            document_holds_only_copy (g_ptr_array_index (w->documents, i)))
          g_ptr_array_add (names, document_get_name (
                                      g_ptr_array_index (w->documents, i)));
    }
  if (names->len == 0 || front == NULL)
    {
      g_ptr_array_unref (names);
      return TRUE;
    }

  detail = g_string_new (NULL);
  if (names->len == 1)
    question = g_strdup_printf ("“%s” has unsaved changes",
                                (gchar *) g_ptr_array_index (names, 0));
  else
    {
      question = g_strdup_printf ("%u documents have unsaved changes",
                                  names->len);
      for (i = 0; i < names->len && i < 6; i++)
        g_string_append_printf (detail, "%s“%s”", i > 0 ? ", " : "",
                                (gchar *) g_ptr_array_index (names, i));
      if (names->len > 6)
        g_string_append_printf (detail, " and %u more", names->len - 6);
      g_string_append (detail, ".\n\n");
    }
  g_string_append (detail,
                   "They are not lost: the next start opens them again, "
                   "changes included. To save them first, choose Cancel.");
  response = ask (front, question, detail->str,
                  "_Cancel", GTK_RESPONSE_CANCEL,
                  "_Close", RESPONSE_CLOSE, NULL);
  g_free (question);
  g_string_free (detail, TRUE);
  g_ptr_array_unref (names);
  return response == RESPONSE_CLOSE;
}

gboolean
notepad_session_save_to_quit (GtkApplication *app)
{
  GError        *error = NULL;
  NotepadWindow *front = NULL;
  gboolean       something = FALSE;
  gchar         *detail;
  gint           response;
  GList         *l;
  guint          i;

  if (save_session (app, &error))
    return TRUE;
  for (l = gtk_application_get_windows (app); l != NULL; l = l->next)
    {
      NotepadWindow *w = get_data (l->data);

      if (w == NULL)
        continue;
      if (front == NULL)
        front = w;
      for (i = 0; i < w->documents->len; i++)
        something = something || document_holds_only_copy (
                                     g_ptr_array_index (w->documents, i));
    }
  if (!something || front == NULL)
    {
      g_warning ("Could not keep the session: %s", error->message);
      g_error_free (error);
      return TRUE;
    }
  detail = g_strdup_printf (
      "%s\n\nClosing now would lose it: save it in a file first, with "
      "Save As, or make room and close again.", error->message);
  response = ask (front, "The text not saved could not be kept", detail,
                  "Close _without Saving", RESPONSE_DISCARD,
                  "_Cancel", GTK_RESPONSE_CANCEL, NULL);
  g_free (detail);
  g_error_free (error);
  return response == RESPONSE_DISCARD;
}
