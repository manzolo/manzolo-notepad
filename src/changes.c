/* changes.c - see changes.h. */
#include "changes.h"

#include "diff.h"

#define CONTEXT 3

static void
add_line (GtkTextBuffer *buffer, const DiffLine *line)
{
  GtkTextIter  end;
  gchar        old_number[16] = "", new_number[16] = "";
  gchar       *numbers;
  const gchar *tag = line->kind == DIFF_REMOVED ? "removed"
                     : line->kind == DIFF_ADDED ? "added"
                                                : NULL;

  /* The line's number in the saved text, then in the text now. */
  if (line->old_line > 0)
    g_snprintf (old_number, sizeof old_number, "%d", line->old_line);
  if (line->new_line > 0)
    g_snprintf (new_number, sizeof new_number, "%d", line->new_line);
  numbers = g_strdup_printf ("%5s %5s ", old_number, new_number);
  gtk_text_buffer_get_end_iter (buffer, &end);
  /* The line's tag from its first character: the background of a line
   * is the one its start has. */
  gtk_text_buffer_insert_with_tags_by_name (buffer, &end, numbers, -1,
                                            tag != NULL ? tag : "plain",
                                            "number", NULL);
  g_free (numbers);
  gtk_text_buffer_get_end_iter (buffer, &end);
  gtk_text_buffer_insert_with_tags_by_name (
      buffer, &end,
      line->kind == DIFF_REMOVED ? "− " : line->kind == DIFF_ADDED ? "+ " : "  ",
      -1, tag != NULL ? tag : "plain", NULL);
  gtk_text_buffer_get_end_iter (buffer, &end);
  gtk_text_buffer_insert_with_tags_by_name (buffer, &end, line->text, -1,
                                            tag != NULL ? tag : "plain", NULL);
  gtk_text_buffer_get_end_iter (buffer, &end);
  gtk_text_buffer_insert_with_tags_by_name (buffer, &end, "\n", -1,
                                            tag != NULL ? tag : "plain", NULL);
}

static void
add_fold (GtkTextBuffer *buffer, guint hidden)
{
  GtkTextIter end;
  gchar      *text = g_strdup_printf (
      "            ⋯ %u unchanged line%s\n", hidden, hidden == 1 ? "" : "s");

  gtk_text_buffer_get_end_iter (buffer, &end);
  gtk_text_buffer_insert_with_tags_by_name (buffer, &end, text, -1, "fold",
                                            NULL);
  g_free (text);
}

/* The lines, each change with three unchanged lines around it. */
static void
fill (GtkTextBuffer *buffer, const GPtrArray *lines)
{
  guint i = 0;

  while (i < lines->len)
    {
      guint run = i, before, after, k;

      if (((DiffLine *) g_ptr_array_index (lines, i))->kind != DIFF_SAME)
        {
          add_line (buffer, g_ptr_array_index (lines, i++));
          continue;
        }
      while (run < lines->len &&
             ((DiffLine *) g_ptr_array_index (lines, run))->kind == DIFF_SAME)
        run++;
      /* Unchanged lines i..run: those near a change stay. */
      after = i > 0 ? CONTEXT : 0;          /* after the change before */
      before = run < lines->len ? CONTEXT : 0; /* before the next one */
      if (run - i <= after + before + 1)
        for (k = i; k < run; k++)
          add_line (buffer, g_ptr_array_index (lines, k));
      else
        {
          for (k = i; k < i + after; k++)
            add_line (buffer, g_ptr_array_index (lines, k));
          add_fold (buffer, run - i - after - before);
          for (k = run - before; k < run; k++)
            add_line (buffer, g_ptr_array_index (lines, k));
        }
      i = run;
    }
}

static gboolean
ends_with_newline (const gchar *text)
{
  return text != NULL && *text != '\0' && (g_str_has_suffix (text, "\n") || g_str_has_suffix (text, "\r"));
}

GtkWidget *
changes_view_new (const gchar *saved, const gchar *now, gchar **summary)
{
  GtkWidget     *scroller = gtk_scrolled_window_new (NULL, NULL);
  GtkWidget     *view = gtk_text_view_new ();
  GtkTextBuffer *buffer = gtk_text_view_get_buffer (GTK_TEXT_VIEW (view));
  GPtrArray     *lines = diff_lines (saved, now, CHANGES_MAX);
  GString       *says = g_string_new (NULL);

  gtk_text_view_set_editable (GTK_TEXT_VIEW (view), FALSE);
  gtk_text_view_set_cursor_visible (GTK_TEXT_VIEW (view), FALSE);
  gtk_text_view_set_monospace (GTK_TEXT_VIEW (view), TRUE);
  gtk_text_view_set_left_margin (GTK_TEXT_VIEW (view), 6);
  gtk_text_view_set_top_margin (GTK_TEXT_VIEW (view), 6);
  /* Light colours, whatever the theme: the notepad's page is light. */
  gtk_text_buffer_create_tag (buffer, "plain", "foreground", "#2e3436",
                              "paragraph-background", "#fcfbf7", NULL);
  gtk_text_buffer_create_tag (buffer, "removed", "foreground", "#8f1d1d",
                              "paragraph-background", "#fbe1df", NULL);
  gtk_text_buffer_create_tag (buffer, "added", "foreground", "#1d5e20",
                              "paragraph-background", "#ddf3dc", NULL);
  gtk_text_buffer_create_tag (buffer, "number", "foreground", "#8a8a8a",
                              NULL);
  gtk_text_buffer_create_tag (buffer, "fold", "foreground", "#7a7a7a",
                              "style", PANGO_STYLE_ITALIC,
                              "paragraph-background", "#f1efe8", NULL);

  if (lines == NULL)
    g_string_append_printf (says, "Too many changes to show line by line "
                                  "(more than %d)", CHANGES_MAX);
  else
    {
      guint removed, added;

      diff_count (lines, &removed, &added);
      if (removed + added == 0)
        g_string_append (says, "No line differs");
      else
        g_string_append_printf (says, "%u line%s removed, %u added", removed,
                                removed == 1 ? "" : "s", added);
      fill (buffer, lines);
      g_ptr_array_unref (lines);
    }
  /* What lines cannot show. */
  if (*saved != '\0' && *now != '\0' &&
      ends_with_newline (saved) != ends_with_newline (now))
    g_string_append (says, ends_with_newline (now)
                               ? "; a line break added at the end"
                               : "; the line break at the end removed");

  {
    /* A light page, as the notepad's, whatever the theme. */
    GtkCssProvider *css = gtk_css_provider_new ();

    gtk_css_provider_load_from_data (
        css, "textview, textview text { background-color: #fcfbf7; "
             "color: #2e3436; }",
        -1, NULL);
    gtk_style_context_add_provider (gtk_widget_get_style_context (view),
                                    GTK_STYLE_PROVIDER (css),
                                    GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref (css);
  }
  gtk_container_add (GTK_CONTAINER (scroller), view);
  if (summary != NULL)
    *summary = g_string_free (says, FALSE);
  else
    g_string_free (says, TRUE);
  return scroller;
}

gchar *
changes_view_get_text (GtkWidget *scroller)
{
  GtkTextBuffer *buffer = gtk_text_view_get_buffer (
      GTK_TEXT_VIEW (gtk_bin_get_child (GTK_BIN (scroller))));
  GtkTextIter    start, end;

  gtk_text_buffer_get_bounds (buffer, &start, &end);
  return gtk_text_buffer_get_text (buffer, &start, &end, FALSE);
}
