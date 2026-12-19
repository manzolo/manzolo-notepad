/* search.c - "find text". See search.h. */
#include "search.h"

struct _SearchBar {
  Editor    *editor;
  GtkWidget *bar;       /* GtkSearchBar */
  GtkWidget *entry;
  GtkWidget *status;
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
            message = forward ? "Ricominciato dall'inizio"
                              : "Ricominciato dalla fine";
        }
      else
        {
          gtk_style_context_add_class (context, GTK_STYLE_CLASS_ERROR);
          message = "Non trovato";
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

SearchBar *
search_bar_new (Editor *editor)
{
  SearchBar *sb = g_new0 (SearchBar, 1);
  GtkWidget *box, *previous, *next;

  sb->editor = editor;
  sb->bar = gtk_search_bar_new ();
  sb->entry = gtk_search_entry_new ();
  sb->status = gtk_label_new ("");
  previous = icon_button ("go-up-symbolic", "Trova precedente (Maiusc+Invio)");
  next = icon_button ("go-down-symbolic", "Trova successivo (Invio)");

  gtk_entry_set_width_chars (GTK_ENTRY (sb->entry), 30);

  box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 6);
  gtk_box_pack_start (GTK_BOX (box), sb->entry, FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (box), previous, FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (box), next, FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (box), sb->status, FALSE, FALSE, 6);
  gtk_container_add (GTK_CONTAINER (sb->bar), box);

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

  gtk_widget_show_all (box);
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
search_bar_open (SearchBar *sb)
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

  gtk_search_bar_set_search_mode (GTK_SEARCH_BAR (sb->bar), TRUE);
  gtk_widget_grab_focus (sb->entry);
  gtk_editable_select_region (GTK_EDITABLE (sb->entry), 0, -1);
}

void
search_bar_find (SearchBar *sb, gboolean forward)
{
  if (*gtk_entry_get_text (GTK_ENTRY (sb->entry)) == '\0')
    {
      search_bar_open (sb);
      return;
    }
  run_search (sb, forward, FALSE);
}
