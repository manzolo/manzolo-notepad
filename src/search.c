/* search.c - "find text". See search.h. */
#include "search.h"

struct _SearchBar {
  Editor    *editor;
  GtkWidget *bar;       /* GtkSearchBar */
  GtkWidget *entry;
  GtkWidget *status;
  GtkWidget *replace_row;
  GtkWidget *replace_entry;
};

gboolean
search_find (GtkTextBuffer *buffer,
             const gchar   *needle,
             gboolean       forward,
             gboolean       from_selection_start,
             gboolean      *wrapped)
{
  const GtkTextSearchFlags flags = GTK_TEXT_SEARCH_CASE_INSENSITIVE |
                                   GTK_TEXT_SEARCH_TEXT_ONLY;
  GtkTextIter sel_start, sel_end, from, match_start, match_end;
  gboolean    found;

  if (wrapped != NULL)
    *wrapped = FALSE;
  if (needle == NULL || *needle == '\0')
    return FALSE;

  /* Without a selection both ends are the cursor. */
  gtk_text_buffer_get_selection_bounds (buffer, &sel_start, &sel_end);

  if (forward)
    {
      from = from_selection_start ? sel_start : sel_end;
      found = gtk_text_iter_forward_search (&from, needle, flags,
                                            &match_start, &match_end, NULL);
      if (!found)
        {
          gtk_text_buffer_get_start_iter (buffer, &from);
          found = gtk_text_iter_forward_search (&from, needle, flags,
                                                &match_start, &match_end,
                                                NULL);
          if (found && wrapped != NULL)
            *wrapped = TRUE;
        }
    }
  else
    {
      from = sel_start;
      found = gtk_text_iter_backward_search (&from, needle, flags,
                                             &match_start, &match_end, NULL);
      if (!found)
        {
          gtk_text_buffer_get_end_iter (buffer, &from);
          found = gtk_text_iter_backward_search (&from, needle, flags,
                                                 &match_start, &match_end,
                                                 NULL);
          if (found && wrapped != NULL)
            *wrapped = TRUE;
        }
    }

  if (found)
    gtk_text_buffer_select_range (buffer, &match_start, &match_end);
  return found;
}

/* Is [start, end) a match of `needle`, as the search would find it? */
static gboolean
is_match (const GtkTextIter *start, const GtkTextIter *end,
          const gchar *needle)
{
  GtkTextIter match_start, match_end;

  return gtk_text_iter_forward_search (start, needle,
                                       GTK_TEXT_SEARCH_CASE_INSENSITIVE |
                                       GTK_TEXT_SEARCH_TEXT_ONLY,
                                       &match_start, &match_end, end) &&
         gtk_text_iter_equal (&match_start, start) &&
         gtk_text_iter_equal (&match_end, end);
}

gboolean
search_replace (GtkTextBuffer *buffer,
                const gchar   *needle,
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
      is_match (&start, &end, needle))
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

  search_find (buffer, needle, TRUE, FALSE, wrapped);
  return replaced;
}

guint
search_replace_all (GtkTextBuffer *buffer,
                    const gchar   *needle,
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
  while (gtk_text_iter_forward_search (&from, needle,
                                       GTK_TEXT_SEARCH_CASE_INSENSITIVE |
                                       GTK_TEXT_SEARCH_TEXT_ONLY,
                                       &match_start, &match_end, NULL))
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

static void
run_search (SearchBar *sb, gboolean forward, gboolean from_selection_start)
{
  const gchar     *needle = gtk_entry_get_text (GTK_ENTRY (sb->entry));
  GtkStyleContext *context = gtk_widget_get_style_context (sb->entry);
  gboolean         wrapped = FALSE;
  const gchar     *message = "";

  gtk_style_context_remove_class (context, GTK_STYLE_CLASS_ERROR);

  if (*needle != '\0' && sb->editor != NULL)
    {
      if (search_find (editor_get_buffer (sb->editor), needle, forward,
                       from_selection_start, &wrapped))
        {
          editor_scroll_to_cursor (sb->editor);
          if (wrapped)
            message = forward ? "Wrapped around to the top"
                              : "Wrapped around to the bottom";
        }
      else
        {
          gtk_style_context_add_class (context, GTK_STYLE_CLASS_ERROR);
          message = "Not found";
        }
    }
  gtk_label_set_text (GTK_LABEL (sb->status), message);
}

static void
on_search_changed (GtkSearchEntry *entry, gpointer user_data)
{
  run_search (user_data, TRUE, TRUE);
}

static void
on_next (GtkWidget *widget, gpointer user_data)
{
  run_search (user_data, TRUE, FALSE);
}

static void
on_previous (GtkWidget *widget, gpointer user_data)
{
  run_search (user_data, FALSE, FALSE);
}

/* The bar was closed (Esc, or its close button): back to the text. */
static void
on_search_mode_changed (GObject *object, GParamSpec *pspec, gpointer user_data)
{
  SearchBar *sb = user_data;

  if (!gtk_search_bar_get_search_mode (GTK_SEARCH_BAR (sb->bar)) &&
      sb->editor != NULL)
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
  gtk_label_set_text (GTK_LABEL (sb->status), message);
}

static void
on_replace (GtkWidget *widget, gpointer user_data)
{
  SearchBar     *sb = user_data;
  GtkTextBuffer *buffer;
  const gchar   *needle = gtk_entry_get_text (GTK_ENTRY (sb->entry));
  gboolean       wrapped = FALSE;

  if (sb->editor == NULL || *needle == '\0')
    return;
  buffer = editor_get_buffer (sb->editor);
  search_replace (buffer, needle,
                  gtk_entry_get_text (GTK_ENTRY (sb->replace_entry)),
                  &wrapped);
  if (!gtk_text_buffer_get_has_selection (buffer))
    set_status (sb, "No more matches", FALSE);
  else
    {
      set_status (sb, wrapped ? "Wrapped around to the top" : "", FALSE);
      editor_scroll_to_cursor (sb->editor);
    }
}

static void
on_replace_all (GtkWidget *widget, gpointer user_data)
{
  SearchBar   *sb = user_data;
  const gchar *needle = gtk_entry_get_text (GTK_ENTRY (sb->entry));
  guint        count;
  gchar       *message;

  if (sb->editor == NULL || *needle == '\0')
    return;
  count = search_replace_all (
      editor_get_buffer (sb->editor), needle,
      gtk_entry_get_text (GTK_ENTRY (sb->replace_entry)));
  message = count == 0 ? g_strdup ("Not found")
          : count == 1 ? g_strdup ("Replaced 1 match")
                       : g_strdup_printf ("Replaced %u matches", count);
  set_status (sb, message, count == 0);
  g_free (message);
}

SearchBar *
search_bar_new (Editor *editor)
{
  SearchBar *sb = g_new0 (SearchBar, 1);
  GtkWidget *box, *rows, *previous, *next, *replace, *replace_all;

  sb->editor = editor;
  sb->bar = gtk_search_bar_new ();
  sb->entry = gtk_search_entry_new ();
  sb->status = gtk_label_new ("");
  previous = icon_button ("go-up-symbolic", "Find previous (Shift+Enter)");
  next = icon_button ("go-down-symbolic", "Find next (Enter)");

  gtk_entry_set_width_chars (GTK_ENTRY (sb->entry), 30);

  box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 6);
  gtk_box_pack_start (GTK_BOX (box), sb->entry, FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (box), previous, FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (box), next, FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (box), sb->status, FALSE, FALSE, 6);

  /* The row to replace, under the one to find: shown by Ctrl+H only. */
  sb->replace_entry = gtk_entry_new ();
  gtk_entry_set_width_chars (GTK_ENTRY (sb->replace_entry), 30);
  gtk_entry_set_placeholder_text (GTK_ENTRY (sb->replace_entry),
                                  "Replace with");
  replace = gtk_button_new_with_mnemonic ("_Replace");
  replace_all = gtk_button_new_with_mnemonic ("Replace _All");
  gtk_widget_set_tooltip_text (replace,
                               "Replace this match and find the next (Enter)");
  sb->replace_row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 6);
  gtk_box_pack_start (GTK_BOX (sb->replace_row), sb->replace_entry,
                      FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (sb->replace_row), replace, FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (sb->replace_row), replace_all, FALSE, FALSE,
                      0);

  rows = gtk_box_new (GTK_ORIENTATION_VERTICAL, 6);
  gtk_box_pack_start (GTK_BOX (rows), box, FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (rows), sb->replace_row, FALSE, FALSE, 0);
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
  g_signal_connect (replace, "clicked", G_CALLBACK (on_replace), sb);
  g_signal_connect (replace_all, "clicked", G_CALLBACK (on_replace_all), sb);

  gtk_widget_show_all (rows);
  gtk_widget_set_no_show_all (sb->replace_row, TRUE);
  gtk_widget_hide (sb->replace_row);
  return sb;
}

void
search_bar_free (SearchBar *sb)
{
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
}

void
search_bar_open (SearchBar *sb, gboolean replace)
{
  GtkTextBuffer *buffer;
  GtkTextIter    start, end;

  if (sb->editor == NULL)
    return;
  buffer = editor_get_buffer (sb->editor);

  /* A word selected in the text is what one most likely wants to find. */
  if (gtk_text_buffer_get_selection_bounds (buffer, &start, &end) &&
      gtk_text_iter_get_line (&start) == gtk_text_iter_get_line (&end))
    {
      gchar *selected = gtk_text_buffer_get_text (buffer, &start, &end, TRUE);

      gtk_entry_set_text (GTK_ENTRY (sb->entry), selected);
      g_free (selected);
    }

  gtk_widget_set_visible (sb->replace_row, replace);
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
