/* search.c - "find text". See search.h. */
#include <glib/gstdio.h>
#include <string.h>

#include "history.h"
#include "search.h"

/* A longer selection is not taken into the bar. */
#define SEARCH_SELECTION_MAX 1000

struct _SearchBar {
  Editor    *editor;
  gboolean   can_change; /* said by the window: search_bar_update() */
  GtkWidget *bar;       /* GtkSearchBar */
  GtkWidget *entry;
  GtkWidget *status;
  GtkWidget *match_case, *whole_word;
  GtkWidget *replace_parts[3];  /* the box and its two buttons: Ctrl+H */
  GtkWidget *replace_entry;
  GtkWidget *replace_button;
  GtkWidget *replace_all_button;
  /* Up and Down walking through what was typed before: where (-1, the
   * box's own text) and that text, kept to come back to. */
  gint       find_step, replace_step;
  gchar     *find_typed, *replace_typed;
  gboolean   stepping;           /* the box changed by a step, not typing */
  gchar     *last_sought;        /* the last text searched for, typed or
                                  * not: the bar empties its box on closing */
};

/* ---- what was typed before -------------------------------------------- */

/* Shared by every window: the searches and the replacements, most recent
 * first, and the models the boxes suggest from. */
static GPtrArray    *find_history, *replace_history;
static GtkListStore *find_model, *replace_model;
static gchar        *history_path;      /* NULL: kept for this run only */

static void
ensure_history (void)
{
  if (find_history != NULL)
    return;
  find_history = g_ptr_array_new_with_free_func (g_free);
  replace_history = g_ptr_array_new_with_free_func (g_free);
  find_model = gtk_list_store_new (1, G_TYPE_STRING);
  replace_model = gtk_list_store_new (1, G_TYPE_STRING);
}

static void
fill_model (GtkListStore *model, GPtrArray *items)
{
  guint i;

  gtk_list_store_clear (model);
  for (i = 0; i < items->len; i++)
    gtk_list_store_insert_with_values (model, NULL, -1, 0,
                                       g_ptr_array_index (items, i), -1);
}

static void
history_changed (void)
{
  fill_model (find_model, find_history);
  fill_model (replace_model, replace_history);
  if (history_path != NULL)
    history_save (history_path, find_history, replace_history);
}

void
search_history_init (const gchar *path, gboolean remember)
{
  ensure_history ();
  g_free (history_path);
  history_path = g_strdup (path);
  if (remember)
    history_load (path, find_history, replace_history);
  else
    {
      g_clear_pointer (&history_path, g_free);
      g_unlink (path);
    }
  fill_model (find_model, find_history);
  fill_model (replace_model, replace_history);
}

void
search_history_set_remember (const gchar *path, gboolean remember)
{
  ensure_history ();
  g_clear_pointer (&history_path, g_free);
  if (remember)
    {
      history_path = g_strdup (path);
      history_save (path, find_history, replace_history);
    }
  else
    g_unlink (path);   /* nothing of it stays on disk */
}

GPtrArray *
search_history_get (gboolean replacements)
{
  ensure_history ();
  return replacements ? replace_history : find_history;
}

static void
remember_box (GtkWidget *entry, GPtrArray *items)
{
  history_add (items, gtk_entry_get_text (GTK_ENTRY (entry)), HISTORY_MAX);
  history_changed ();
}

/* Suggestions from the history while typing. */
static void
add_completion (GtkWidget *entry, GtkListStore *model)
{
  GtkEntryCompletion *completion = gtk_entry_completion_new ();

  gtk_entry_completion_set_model (completion, GTK_TREE_MODEL (model));
  gtk_entry_completion_set_text_column (completion, 0);
  gtk_entry_completion_set_minimum_key_length (completion, 1);
  gtk_entry_completion_set_inline_completion (completion, FALSE);
  gtk_entry_completion_set_popup_single_match (completion, TRUE);
  gtk_entry_set_completion (GTK_ENTRY (entry), completion);
  g_object_unref (completion);
}

/* Up: an older one; Down: a newer one, then back to what was typed. */
static gboolean
step_history (SearchBar *sb, GtkWidget *entry, gboolean older)
{
  gboolean   find = entry == sb->entry;
  GPtrArray *items = find ? find_history : replace_history;
  gint      *step = find ? &sb->find_step : &sb->replace_step;
  gchar    **typed = find ? &sb->find_typed : &sb->replace_typed;
  gint       next = *step + (older ? 1 : -1);

  if (next >= (gint) items->len || next < -1)
    return TRUE;          /* at either end: stay */
  if (*step == -1)
    {
      g_free (*typed);
      *typed = g_strdup (gtk_entry_get_text (GTK_ENTRY (entry)));
    }
  *step = next;
  sb->stepping = TRUE;
  gtk_entry_set_text (GTK_ENTRY (entry),
                      next == -1 ? *typed
                                 : (const gchar *) g_ptr_array_index (items,
                                                                      next));
  sb->stepping = FALSE;
  gtk_editable_set_position (GTK_EDITABLE (entry), -1);
  return TRUE;
}

static void
on_box_changed (GtkEditable *editable, gpointer user_data)
{
  SearchBar   *sb = user_data;
  const gchar *text = gtk_entry_get_text (GTK_ENTRY (editable));

  /* At once, not after the pause of "search-changed": closing the bar
   * right after typing must not lose it. */
  if (GTK_WIDGET (editable) == sb->entry && *text != '\0')
    {
      g_free (sb->last_sought);
      sb->last_sought = g_strdup (text);
    }
  if (sb->stepping)
    return;
  if (GTK_WIDGET (editable) == sb->entry)
    sb->find_step = -1;
  else
    sb->replace_step = -1;
}

/* Can the text of the editor be changed? A large file is shown read-only,
 * the hexadecimal view hides the text, and the replace row, open from
 * before, must not change it. */
static gboolean
can_replace (SearchBar *sb)
{
  return sb->editor != NULL && sb->can_change &&
         gtk_text_view_get_editable (editor_get_view (sb->editor));
}

/* The message beside the box, whole in its tooltip when it is cut. */
static void
show_status (SearchBar *sb, const gchar *message)
{
  gtk_label_set_text (GTK_LABEL (sb->status), message);
  gtk_widget_set_tooltip_text (sb->status,
                               message != NULL && *message != '\0' ? message
                                                                   : NULL);
}

static const gchar *const signs[] = {
  SEARCH_SIGN_LINE_BREAK, SEARCH_SIGN_TAB, SEARCH_SIGN_RETURN, NULL
};
static const gchar meanings[] = { '\n', '\t', '\r' };

/* Which sign `text` starts with, or -1. */
static gint
sign_at (const gchar *text)
{
  gint i;

  for (i = 0; signs[i] != NULL; i++)
    if (g_str_has_prefix (text, signs[i]))
      return i;
  return -1;
}

static void
append_backslashes (GString *out, gsize n)
{
  while (n-- > 0)
    g_string_append_c (out, '\\');
}

gchar *
search_unescape (const gchar *text)
{
  GString *out = g_string_new (NULL);

  while (*text != '\0')
    {
      gsize n = strspn (text, "\\");
      gint  sign = sign_at (text + n);

      text += n;
      append_backslashes (out, sign < 0 ? n : n / 2);
      if (sign >= 0)
        {
          if (n % 2 == 1)
            g_string_append (out, signs[sign]);
          else
            g_string_append_c (out, meanings[sign]);
          text += strlen (signs[sign]);
        }
      else if (*text != '\0')
        g_string_append_c (out, *text++);
    }
  return g_string_free (out, FALSE);
}

gchar *
search_escape (const gchar *text)
{
  GString *out = g_string_new (NULL);

  while (*text != '\0')
    {
      gsize        n = strspn (text, "\\");
      gint         sign = sign_at (text + n);
      const gchar *meant;

      text += n;
      meant = *text != '\0' ? memchr (meanings, *text, sizeof meanings) : NULL;
      append_backslashes (out, sign >= 0       ? 2 * n + 1
                               : meant != NULL ? 2 * n
                                               : n);
      if (sign >= 0)
        {
          g_string_append (out, signs[sign]);
          text += strlen (signs[sign]);
        }
      else if (meant != NULL)
        {
          g_string_append (out, signs[meant - meanings]);
          text++;
        }
      else if (*text != '\0')
        g_string_append_c (out, *text++);
    }
  return g_string_free (out, FALSE);
}

/* What a box of the bar asks for: its text, with the signs read. Free
 * with g_free(). */
static gchar *
box_text (SearchBar *sb, GtkWidget *entry)
{
  return search_unescape (gtk_entry_get_text (GTK_ENTRY (entry)));
}

static void
insert_sign (GtkWidget *entry, const gchar *sign)
{
  gint position = gtk_editable_get_position (GTK_EDITABLE (entry));

  gtk_editable_delete_selection (GTK_EDITABLE (entry));
  position = gtk_editable_get_position (GTK_EDITABLE (entry));
  gtk_editable_insert_text (GTK_EDITABLE (entry), sign, -1, &position);
  gtk_editable_set_position (GTK_EDITABLE (entry), position);
}

/* Ctrl+Enter puts a line break in a box, Ctrl+Shift+Enter a tab. */
static gboolean
on_box_key_press (GtkWidget *entry, GdkEventKey *event, gpointer user_data)
{
  GdkModifierType mods = event->state & gtk_accelerator_get_default_mod_mask ();

  if (mods == 0 && (event->keyval == GDK_KEY_Up ||
                    event->keyval == GDK_KEY_KP_Up))
    return step_history (user_data, entry, TRUE);
  if (mods == 0 && (event->keyval == GDK_KEY_Down ||
                    event->keyval == GDK_KEY_KP_Down))
    return step_history (user_data, entry, FALSE);

  if (event->keyval != GDK_KEY_Return && event->keyval != GDK_KEY_KP_Enter)
    return FALSE;
  if (mods == GDK_CONTROL_MASK)
    insert_sign (entry, SEARCH_SIGN_LINE_BREAK);
  else if (mods == (GDK_CONTROL_MASK | GDK_SHIFT_MASK))
    insert_sign (entry, SEARCH_SIGN_TAB);
  else
    return FALSE;
  return TRUE;
}

static void
on_insert_line_break (GtkMenuItem *item, gpointer entry)
{
  insert_sign (entry, SEARCH_SIGN_LINE_BREAK);
}

static void
on_insert_tab (GtkMenuItem *item, gpointer entry)
{
  insert_sign (entry, SEARCH_SIGN_TAB);
}

/* The same from the right button. */
static void
on_box_popup (GtkEntry *entry, GtkWidget *popup, gpointer user_data)
{
  GtkWidget *item;

  if (!GTK_IS_MENU_SHELL (popup))
    return;
  item = gtk_separator_menu_item_new ();
  gtk_widget_show (item);
  gtk_menu_shell_append (GTK_MENU_SHELL (popup), item);
  item = gtk_menu_item_new_with_label ("Insert Line Break  ↵  (Ctrl+Enter)");
  g_signal_connect (item, "activate", G_CALLBACK (on_insert_line_break),
                    entry);
  gtk_widget_show (item);
  gtk_menu_shell_append (GTK_MENU_SHELL (popup), item);
  item = gtk_menu_item_new_with_label ("Insert Tab  ⇥  (Ctrl+Shift+Enter)");
  g_signal_connect (item, "activate", G_CALLBACK (on_insert_tab), entry);
  gtk_widget_show (item);
  gtk_menu_shell_append (GTK_MENU_SHELL (popup), item);
}

static gboolean
is_word_letter (gunichar c)
{
  return c == '_' || g_unichar_isalnum (c) || g_unichar_ismark (c);
}

/* Is there a word going on through this place? */
static gboolean
inside_word (const GtkTextIter *at)
{
  GtkTextIter before = *at;

  return is_word_letter (gtk_text_iter_get_char (at)) &&
         gtk_text_iter_backward_char (&before) &&
         is_word_letter (gtk_text_iter_get_char (&before));
}

/* The next match from `from`, or the one before it: `limit` may be NULL. */
static gboolean
next_match (const GtkTextIter *from, const gchar *needle,
            SearchOptions options, gboolean forward, GtkTextIter *match_start,
            GtkTextIter *match_end, const GtkTextIter *limit)
{
  GtkTextSearchFlags flags = GTK_TEXT_SEARCH_TEXT_ONLY;
  GtkTextIter        at = *from;

  if ((options & SEARCH_CASE) == 0)
    flags |= GTK_TEXT_SEARCH_CASE_INSENSITIVE;
  while (forward ? gtk_text_iter_forward_search (&at, needle, flags,
                                                 match_start, match_end, limit)
                 : gtk_text_iter_backward_search (&at, needle, flags,
                                                  match_start, match_end,
                                                  limit))
    {
      if ((options & SEARCH_WORD) == 0 ||
          (!inside_word (match_start) && !inside_word (match_end)))
        return TRUE;
      /* A part of a word: from one letter further on. */
      at = forward ? *match_start : *match_end;
      if (forward ? !gtk_text_iter_forward_char (&at)
                  : !gtk_text_iter_backward_char (&at))
        return FALSE;
    }
  return FALSE;
}

gboolean
search_find (GtkTextBuffer *buffer,
             const gchar   *needle,
             SearchOptions  options,
             gboolean       forward,
             gboolean       from_selection_start,
             gboolean      *wrapped)
{
  GtkTextIter sel_start, sel_end, from, match_start, match_end;
  gboolean    found;

  if (wrapped != NULL)
    *wrapped = FALSE;
  if (needle == NULL || *needle == '\0')
    return FALSE;

  /* Without a selection both ends are the cursor. */
  gtk_text_buffer_get_selection_bounds (buffer, &sel_start, &sel_end);
  from = forward && !from_selection_start ? sel_end : sel_start;
  found = next_match (&from, needle, options, forward, &match_start,
                      &match_end, NULL);
  if (!found)
    {
      if (forward)
        gtk_text_buffer_get_start_iter (buffer, &from);
      else
        gtk_text_buffer_get_end_iter (buffer, &from);
      found = next_match (&from, needle, options, forward, &match_start,
                          &match_end, NULL);
      if (found && wrapped != NULL)
        *wrapped = TRUE;
    }

  if (found)
    gtk_text_buffer_select_range (buffer, &match_start, &match_end);
  return found;
}

guint
search_count (GtkTextBuffer *buffer,
              const gchar   *needle,
              SearchOptions  options,
              guint         *current,
              gboolean      *more)
{
  GtkTextIter from, match_start, match_end, sel_start, sel_end;
  gint64      until = g_get_monotonic_time () + 150 * 1000;
  guint       count = 0;

  *current = 0;
  *more = FALSE;
  if (needle == NULL || *needle == '\0')
    return 0;
  gtk_text_buffer_get_selection_bounds (buffer, &sel_start, &sel_end);
  gtk_text_buffer_get_start_iter (buffer, &from);
  while (next_match (&from, needle, options, TRUE, &match_start, &match_end,
                     NULL))
    {
      if (count == SEARCH_COUNT_MAX || g_get_monotonic_time () > until)
        {
          *more = TRUE;
          break;
        }
      count++;
      if (gtk_text_iter_equal (&match_start, &sel_start) &&
          gtk_text_iter_equal (&match_end, &sel_end))
        *current = count;
      from = match_end;
    }
  return count;
}

/* Is [start, end) a match of `needle`, as the search would find it? */
static gboolean
is_match (const GtkTextIter *start, const GtkTextIter *end,
          const gchar *needle, SearchOptions options)
{
  GtkTextIter match_start, match_end;

  return next_match (start, needle, options, TRUE, &match_start, &match_end,
                     end) &&
         gtk_text_iter_equal (&match_start, start) &&
         gtk_text_iter_equal (&match_end, end);
}

gboolean
search_replace (GtkTextBuffer *buffer,
                const gchar   *needle,
                SearchOptions  options,
                const gchar   *replacement,
                gboolean      *wrapped)
{
  GtkTextIter start, end;
  gboolean    replaced = FALSE;

  if (wrapped != NULL)
    *wrapped = FALSE;
  if (needle == NULL || *needle == '\0')
    return FALSE;

  if (gtk_text_buffer_get_selection_bounds (buffer, &start, &end) &&
      is_match (&start, &end, needle, options))
    {
      gtk_text_buffer_begin_user_action (buffer);
      gtk_text_buffer_delete (buffer, &start, &end);
      gtk_text_buffer_insert (buffer, &start, replacement, -1);
      gtk_text_buffer_end_user_action (buffer);
      /* The cursor is after what was put in: the next match is searched
       * from there. */
      gtk_text_buffer_place_cursor (buffer, &start);
      replaced = TRUE;
    }

  search_find (buffer, needle, options, TRUE, FALSE, wrapped);
  return replaced;
}

guint
search_replace_all (GtkTextBuffer *buffer,
                    const gchar   *needle,
                    SearchOptions  options,
                    const gchar   *replacement)
{
  GtkTextIter from, match_start, match_end;
  GtkTextMark *mark;
  guint        count = 0;

  if (needle == NULL || *needle == '\0')
    return 0;

  gtk_text_buffer_get_start_iter (buffer, &from);
  mark = gtk_text_buffer_create_mark (buffer, NULL, &from, FALSE);

  gtk_text_buffer_begin_user_action (buffer);
  while (next_match (&from, needle, options, TRUE, &match_start, &match_end,
                     NULL))
    {
      gtk_text_buffer_delete (buffer, &match_start, &match_end);
      gtk_text_buffer_insert (buffer, &match_start, replacement, -1);
      /* Go on after what was just put in, never inside it. */
      gtk_text_buffer_move_mark (buffer, mark, &match_start);
      gtk_text_buffer_get_iter_at_mark (buffer, &from, mark);
      count++;
    }
  gtk_text_buffer_end_user_action (buffer);

  gtk_text_buffer_delete_mark (buffer, mark);
  return count;
}

/* What the two buttons of the bar say. */
static SearchOptions
bar_options (SearchBar *sb)
{
  SearchOptions options = 0;

  if (gtk_toggle_button_get_active (GTK_TOGGLE_BUTTON (sb->match_case)))
    options |= SEARCH_CASE;
  if (gtk_toggle_button_get_active (GTK_TOGGLE_BUTTON (sb->whole_word)))
    options |= SEARCH_WORD;
  return options;
}

/* "3 of 17", and where it went on from; to be freed. */
static gchar *
count_message (SearchBar *sb, const gchar *needle, gboolean wrapped,
               gboolean forward)
{
  gboolean     more;
  guint        current;
  guint        count = search_count (editor_get_buffer (sb->editor), needle,
                                     bar_options (sb), &current, &more);
  const gchar *around = !wrapped ? ""
                        : forward ? "  ·  from the top"
                                  : "  ·  from the end";

  if (current == 0)     /* beyond what was counted */
    return g_strdup_printf ("More than %u%s", count, around);
  return g_strdup_printf ("%u of %u%s%s", current, count, more ? "+" : "",
                          around);
}

static void
run_search (SearchBar *sb, gboolean forward, gboolean from_selection_start)
{
  gchar           *needle = box_text (sb, sb->entry);
  GtkStyleContext *context = gtk_widget_get_style_context (sb->entry);
  gboolean         wrapped = FALSE;
  gchar           *message = NULL;

  gtk_style_context_remove_class (context, GTK_STYLE_CLASS_ERROR);

  if (*needle != '\0' && sb->editor != NULL)
    {
      if (search_find (editor_get_buffer (sb->editor), needle,
                       bar_options (sb), forward, from_selection_start,
                       &wrapped))
        {
          editor_scroll_to_cursor (sb->editor);
          message = count_message (sb, needle, wrapped, forward);
        }
      else
        {
          gtk_style_context_add_class (context, GTK_STYLE_CLASS_ERROR);
          message = g_strdup ("Not found");
        }
    }
  g_free (needle);
  show_status (sb, message != NULL ? message : "");
  g_free (message);
}

static void
on_search_changed (GtkSearchEntry *entry, gpointer user_data)
{
  run_search (user_data, TRUE, TRUE);
}

/* The match in front may not be one any more, or be one again. */
static void
on_option_toggled (GtkToggleButton *button, gpointer user_data)
{
  run_search (user_data, TRUE, TRUE);
}

static void
on_next (GtkWidget *widget, gpointer user_data)
{
  SearchBar *sb = user_data;

  remember_box (sb->entry, find_history);
  run_search (sb, TRUE, FALSE);
}

static void
on_previous (GtkWidget *widget, gpointer user_data)
{
  SearchBar *sb = user_data;

  remember_box (sb->entry, find_history);
  run_search (sb, FALSE, FALSE);
}

/* The bar was closed (Esc, or its close button): back to the text. */
static void
on_search_mode_changed (GObject *object, GParamSpec *pspec, gpointer user_data)
{
  SearchBar *sb = user_data;

  if (gtk_search_bar_get_search_mode (GTK_SEARCH_BAR (sb->bar)))
    return;
  /* What was being looked for, even if only typed, is kept. */
  if (sb->last_sought != NULL)
    {
      history_add (find_history, sb->last_sought, HISTORY_MAX);
      history_changed ();
      g_clear_pointer (&sb->last_sought, g_free);
    }
  if (sb->editor != NULL)
    editor_grab_focus (sb->editor);
}

static GtkWidget *
icon_button (const gchar *icon, const gchar *tooltip)
{
  GtkWidget *button = gtk_button_new_from_icon_name (icon, GTK_ICON_SIZE_MENU);

  gtk_widget_set_tooltip_text (button, tooltip);
  gtk_widget_set_focus_on_click (button, FALSE);
  return button;
}

static void
set_status (SearchBar *sb, const gchar *message, gboolean error)
{
  GtkStyleContext *context = gtk_widget_get_style_context (sb->entry);

  if (error)
    gtk_style_context_add_class (context, GTK_STYLE_CLASS_ERROR);
  else
    gtk_style_context_remove_class (context, GTK_STYLE_CLASS_ERROR);
  show_status (sb, message);
}

static void
on_replace (GtkWidget *widget, gpointer user_data)
{
  SearchBar     *sb = user_data;
  GtkTextBuffer *buffer;
  gchar         *needle, *replacement;
  gboolean       wrapped = FALSE;

  if (!can_replace (sb))
    {
      set_status (sb, "The text cannot be changed here", TRUE);
      return;
    }
  if (*gtk_entry_get_text (GTK_ENTRY (sb->entry)) == '\0')
    return;
  buffer = editor_get_buffer (sb->editor);
  remember_box (sb->entry, find_history);
  remember_box (sb->replace_entry, replace_history);
  needle = box_text (sb, sb->entry);
  replacement = box_text (sb, sb->replace_entry);
  search_replace (buffer, needle, bar_options (sb), replacement, &wrapped);
  if (!gtk_text_buffer_get_has_selection (buffer))
    set_status (sb, "No more matches", FALSE);
  else
    {
      gchar *message = count_message (sb, needle, wrapped, TRUE);

      set_status (sb, message, FALSE);
      g_free (message);
      editor_scroll_to_cursor (sb->editor);
    }
  g_free (needle);
  g_free (replacement);
}

static void
on_replace_all (GtkWidget *widget, gpointer user_data)
{
  SearchBar   *sb = user_data;
  gchar       *needle, *replacement;
  guint        count;
  gchar       *message;

  if (!can_replace (sb))
    {
      set_status (sb, "The text cannot be changed here", TRUE);
      return;
    }
  if (*gtk_entry_get_text (GTK_ENTRY (sb->entry)) == '\0')
    return;
  remember_box (sb->entry, find_history);
  remember_box (sb->replace_entry, replace_history);
  needle = box_text (sb, sb->entry);
  replacement = box_text (sb, sb->replace_entry);
  count = search_replace_all (editor_get_buffer (sb->editor), needle,
                              bar_options (sb), replacement);
  g_free (needle);
  g_free (replacement);
  message = count == 0 ? g_strdup ("Not found")
          : count == 1 ? g_strdup ("Replaced 1 match")
                       : g_strdup_printf ("Replaced %u matches", count);
  set_status (sb, message, count == 0);
  g_free (message);
}

static GtkWidget *
option_button (SearchBar *sb, const gchar *label, const gchar *name,
               const gchar *tooltip)
{
  GtkWidget *button = gtk_toggle_button_new_with_label (label);

  gtk_widget_set_name (button, name);
  gtk_widget_set_tooltip_text (button, tooltip);
  gtk_widget_set_focus_on_click (button, FALSE);
  g_signal_connect (button, "toggled", G_CALLBACK (on_option_toggled), sb);
  return button;
}

SearchBar *
search_bar_new (Editor *editor)
{
  SearchBar *sb = g_new0 (SearchBar, 1);
  GtkWidget *rows, *options, *arrows, *previous, *next, *replace, *replace_all;
  gint       i;

  ensure_history ();
  sb->editor = editor;
  sb->can_change = TRUE;
  sb->find_step = sb->replace_step = -1;
  sb->bar = gtk_search_bar_new ();
  sb->entry = gtk_search_entry_new ();
  sb->status = gtk_label_new ("");
  previous = icon_button ("go-up-symbolic", "Find previous (Shift+Enter)");
  next = icon_button ("go-down-symbolic", "Find next (Enter)");

  gtk_entry_set_width_chars (GTK_ENTRY (sb->entry), 30);
  gtk_entry_set_max_width_chars (GTK_ENTRY (sb->entry), 60);
  gtk_entry_set_placeholder_text (GTK_ENTRY (sb->entry), "Find");
  gtk_label_set_width_chars (GTK_LABEL (sb->status), 24);
  /* A long message is cut, whole in its tooltip: the bar keeps its size. */
  gtk_label_set_ellipsize (GTK_LABEL (sb->status), PANGO_ELLIPSIZE_END);
  gtk_label_set_xalign (GTK_LABEL (sb->status), 0.0);

  sb->match_case = option_button (sb, "Aa", "match-case",
                                  "Match case: Rome is not rome");
  sb->whole_word = option_button (sb, "“ab”", "whole-word",
                                  "Whole words only: art is not in part");
  options = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_box_set_homogeneous (GTK_BOX (options), TRUE);
  gtk_style_context_add_class (gtk_widget_get_style_context (options),
                               GTK_STYLE_CLASS_LINKED);
  gtk_box_pack_start (GTK_BOX (options), sb->match_case, TRUE, TRUE, 0);
  gtk_box_pack_start (GTK_BOX (options), sb->whole_word, TRUE, TRUE, 0);
  /* Previous and next, joined in one control. */
  arrows = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_box_set_homogeneous (GTK_BOX (arrows), TRUE);
  gtk_style_context_add_class (gtk_widget_get_style_context (arrows),
                               GTK_STYLE_CLASS_LINKED);
  gtk_box_pack_start (GTK_BOX (arrows), previous, TRUE, TRUE, 0);
  gtk_box_pack_start (GTK_BOX (arrows), next, TRUE, TRUE, 0);

  /* The row to replace, under the one to find: shown by Ctrl+H only. */
  sb->replace_entry = gtk_entry_new ();
  gtk_entry_set_width_chars (GTK_ENTRY (sb->replace_entry), 30);
  gtk_entry_set_max_width_chars (GTK_ENTRY (sb->replace_entry), 60);
  gtk_entry_set_placeholder_text (GTK_ENTRY (sb->replace_entry),
                                  "Replace with");
  replace = gtk_button_new_with_mnemonic ("_Replace");
  replace_all = gtk_button_new_with_mnemonic ("Replace _All");
  sb->replace_button = replace;
  sb->replace_all_button = replace_all;
  gtk_widget_set_tooltip_text (replace,
                               "Replace this match and find the next (Enter)");
  sb->replace_parts[0] = sb->replace_entry;
  sb->replace_parts[1] = replace;
  sb->replace_parts[2] = replace_all;

  /* A grid: the two boxes one above the other and as wide as each other,
   * and what is beside them in the same two columns, edge to edge. */
  rows = gtk_grid_new ();
  gtk_grid_set_row_spacing (GTK_GRID (rows), 6);
  gtk_grid_set_column_spacing (GTK_GRID (rows), 8);
  gtk_widget_set_hexpand (rows, TRUE);
  gtk_widget_set_hexpand (sb->entry, TRUE);
  gtk_widget_set_hexpand (sb->replace_entry, TRUE);
  gtk_grid_attach (GTK_GRID (rows), sb->entry, 0, 0, 1, 1);
  gtk_grid_attach (GTK_GRID (rows), options, 1, 0, 1, 1);
  gtk_grid_attach (GTK_GRID (rows), arrows, 2, 0, 1, 1);
  gtk_grid_attach (GTK_GRID (rows), sb->status, 3, 0, 1, 1);
  gtk_grid_attach (GTK_GRID (rows), sb->replace_entry, 0, 1, 1, 1);
  gtk_grid_attach (GTK_GRID (rows), replace, 1, 1, 1, 1);
  gtk_grid_attach (GTK_GRID (rows), replace_all, 2, 1, 1, 1);
  gtk_container_add (GTK_CONTAINER (sb->bar), rows);

  gtk_search_bar_connect_entry (GTK_SEARCH_BAR (sb->bar),
                                GTK_ENTRY (sb->entry));
  gtk_search_bar_set_show_close_button (GTK_SEARCH_BAR (sb->bar), TRUE);

  g_signal_connect (sb->entry, "search-changed",
                    G_CALLBACK (on_search_changed), sb);
  g_signal_connect (sb->entry, "activate", G_CALLBACK (on_next), sb);
  g_signal_connect (sb->entry, "next-match", G_CALLBACK (on_next), sb);
  g_signal_connect (sb->entry, "previous-match", G_CALLBACK (on_previous), sb);
  g_signal_connect (next, "clicked", G_CALLBACK (on_next), sb);
  g_signal_connect (previous, "clicked", G_CALLBACK (on_previous), sb);
  g_signal_connect (sb->bar, "notify::search-mode-enabled",
                    G_CALLBACK (on_search_mode_changed), sb);
  g_signal_connect (sb->replace_entry, "activate", G_CALLBACK (on_replace),
                    sb);
  g_signal_connect (sb->entry, "key-press-event",
                    G_CALLBACK (on_box_key_press), sb);
  g_signal_connect (sb->replace_entry, "key-press-event",
                    G_CALLBACK (on_box_key_press), sb);
  g_signal_connect (sb->entry, "populate-popup", G_CALLBACK (on_box_popup),
                    sb);
  g_signal_connect (sb->replace_entry, "populate-popup",
                    G_CALLBACK (on_box_popup), sb);
  gtk_widget_set_tooltip_text (
      sb->entry, "↵ is a line break (Ctrl+Enter), ⇥ a tab (Ctrl+Shift+Enter)");
  gtk_widget_set_tooltip_text (
      sb->replace_entry,
      "↵ is a line break (Ctrl+Enter), ⇥ a tab (Ctrl+Shift+Enter)");
  add_completion (sb->entry, find_model);
  add_completion (sb->replace_entry, replace_model);
  g_signal_connect (sb->entry, "changed", G_CALLBACK (on_box_changed), sb);
  g_signal_connect (sb->replace_entry, "changed",
                    G_CALLBACK (on_box_changed), sb);
  g_signal_connect (replace, "clicked", G_CALLBACK (on_replace), sb);
  g_signal_connect (replace_all, "clicked", G_CALLBACK (on_replace_all), sb);

  gtk_widget_show_all (rows);
  for (i = 0; i < 3; i++)
    {
      gtk_widget_set_no_show_all (sb->replace_parts[i], TRUE);
      gtk_widget_hide (sb->replace_parts[i]);
    }
  return sb;
}

void
search_bar_free (SearchBar *sb)
{
  g_free (sb->last_sought);
  g_free (sb->find_typed);
  g_free (sb->replace_typed);
  g_free (sb);
}

GtkWidget *
search_bar_get_widget (SearchBar *sb)
{
  return sb->bar;
}

void
search_bar_set_editor (SearchBar *sb, Editor *editor)
{
  sb->editor = editor;
  search_bar_update (sb, sb->can_change);
}

void
search_bar_update (SearchBar *sb, gboolean can_change)
{
  gboolean allowed;

  if (sb == NULL)
    return;
  sb->can_change = can_change;
  allowed = can_replace (sb);
  gtk_widget_set_sensitive (sb->replace_button, allowed);
  gtk_widget_set_sensitive (sb->replace_all_button, allowed);
}

void
search_bar_open (SearchBar *sb, gboolean replace)
{
  GtkTextBuffer *buffer;
  GtkTextIter    start, end;

  if (sb->editor == NULL)
    return;
  buffer = editor_get_buffer (sb->editor);

  /* What is selected in the text is what one most likely wants to find;
   * its line breaks and tabs go in the box as signs. */
  if (gtk_text_buffer_get_selection_bounds (buffer, &start, &end) &&
      gtk_text_iter_get_offset (&end) - gtk_text_iter_get_offset (&start) <=
          SEARCH_SELECTION_MAX)
    {
      gchar *selected = gtk_text_buffer_get_text (buffer, &start, &end, TRUE);
      gchar *signed_text = search_escape (selected);

      gtk_entry_set_text (GTK_ENTRY (sb->entry), signed_text);
      g_free (signed_text);
      g_free (selected);
    }

  {
    gint i;

    for (i = 0; i < 3; i++)
      gtk_widget_set_visible (sb->replace_parts[i], replace);
  }
  gtk_search_bar_set_search_mode (GTK_SEARCH_BAR (sb->bar), TRUE);
  /* With something to find already, replacing starts from its own box. */
  if (replace && *gtk_entry_get_text (GTK_ENTRY (sb->entry)) != '\0')
    {
      gtk_widget_grab_focus (sb->replace_entry);
      gtk_editable_select_region (GTK_EDITABLE (sb->replace_entry), 0, -1);
    }
  else
    {
      gtk_widget_grab_focus (sb->entry);
      gtk_editable_select_region (GTK_EDITABLE (sb->entry), 0, -1);
    }
}

void
search_bar_find (SearchBar *sb, gboolean forward)
{
  if (*gtk_entry_get_text (GTK_ENTRY (sb->entry)) == '\0')
    {
      search_bar_open (sb, FALSE);
      return;
    }
  run_search (sb, forward, FALSE);
}

gboolean
search_bar_is_open (SearchBar *sb)
{
  return gtk_search_bar_get_search_mode (GTK_SEARCH_BAR (sb->bar));
}

void
search_bar_close (SearchBar *sb)
{
  gtk_search_bar_set_search_mode (GTK_SEARCH_BAR (sb->bar), FALSE);
}
