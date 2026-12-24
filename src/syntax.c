/* syntax.c - GtkSourceView supplies colours; the editor owns everything else. */
#include "syntax.h"

#include "settings.h"

#include <string.h>

typedef struct {
  GtkSourceBuffer *buffer;       /* owned by the caller */
  GtkSourceLanguage *language;   /* owned by the language manager */
  gsize bytes;
  gboolean blocked;
  gboolean enabled;
  gchar *label;
} Syntax;

gboolean
syntax_too_long (const gchar *text, gsize length, guint prefix, guint suffix)
{
  guint column = prefix;
  gsize i;

  if (length > SYNTAX_MAX_BYTES || column > SYNTAX_MAX_LINE)
    return TRUE;
  for (i = 0; i < length; i++)
    {
      if (text[i] == '\r' || text[i] == '\n')
        column = 0;
      else if (((guchar) text[i] & 0xc0) != 0x80 &&
               ++column > SYNTAX_MAX_LINE)
        return TRUE;
    }
  return column + suffix > SYNTAX_MAX_LINE;
}

static void
apply (Syntax *s)
{
  gboolean active = s->enabled && !s->blocked && s->language != NULL;
  const gchar *scheme = settings_get ()->syntax_scheme;
  const gchar *name = s->language != NULL
      ? gtk_source_language_get_name (s->language) : "Plain text";

  /* The scheme of the preferences, read again each time: changing it in
   * Preferences > Appearance reconfigures every document. */
  if (palette_is_dark (settings_page (settings_get ())))
    {
      gsize i;

      for (i = 0; settings_syntax_schemes[i] != NULL; i++)
        if (g_str_equal (scheme, settings_syntax_schemes[i]))
          {
            scheme = settings_dark_syntax_schemes[i];
            break;
          }
    }
  gtk_source_buffer_set_style_scheme (s->buffer,
      gtk_source_style_scheme_manager_get_scheme (
          gtk_source_style_scheme_manager_get_default (), scheme));
  /* In any text, a plain one too; not where the lines are too long. */
  gtk_source_buffer_set_highlight_matching_brackets (s->buffer, !s->blocked);
  /* Disabling colours alone still leaves context parsing enabled. */
  gtk_source_buffer_set_highlight_syntax (s->buffer, active);
  gtk_source_buffer_set_language (s->buffer, active ? s->language : NULL);
  g_free (s->label);
  s->label = g_strconcat (name, s->blocked ? " (no colours: too long)" : "",
                          NULL);
}

static guint
line_suffix (const GtkTextIter *at)
{
  GtkTextIter end = *at;

  if (!gtk_text_iter_ends_line (&end))
    gtk_text_iter_forward_to_line_end (&end);
  return gtk_text_iter_get_offset (&end) - gtk_text_iter_get_offset (at);
}

static void
before_insert (GtkTextBuffer *buffer, GtkTextIter *at, gchar *text, gint len,
               gpointer user_data)
{
  Syntax *s = user_data;

  /* Once blocked, edits cost nothing extra. Reload/save/toggle rechecks
   * the bounded document, so shortening it can enable colours again. */
  if (s->blocked)
    return;
  if (s->bytes + len > SYNTAX_MAX_BYTES ||
      syntax_too_long (text, len, gtk_text_iter_get_line_offset (at),
                       line_suffix (at)))
    {
      s->blocked = TRUE;
      apply (s);
    }
  else
    s->bytes += len;
}

static void
before_delete (GtkTextBuffer *buffer, GtkTextIter *start, GtkTextIter *end,
               gpointer user_data)
{
  Syntax *s = user_data;
  gchar *removed;

  if (s->blocked)
    return;
  if (gtk_text_iter_get_line_offset (start) + line_suffix (end) >
      SYNTAX_MAX_LINE)
    {
      s->blocked = TRUE;
      apply (s);
      return;
    }
  removed = gtk_text_buffer_get_text (buffer, start, end, TRUE);
  s->bytes -= strlen (removed);
  g_free (removed);
}

static void
syntax_free (gpointer data)
{
  Syntax *s = data;

  g_free (s->label);
  g_free (s);
}

GtkTextBuffer *
syntax_buffer_new (void)
{
  Syntax *s = g_new0 (Syntax, 1);

  s->buffer = gtk_source_buffer_new (NULL);
  s->label = g_strdup ("Plain text");
  gtk_source_buffer_set_max_undo_levels (s->buffer, 0);
  gtk_source_buffer_set_highlight_syntax (s->buffer, FALSE);
  gtk_source_buffer_set_implicit_trailing_newline (s->buffer, FALSE);
  g_object_set_data_full (G_OBJECT (s->buffer), "notepad-syntax", s,
                          syntax_free);
  g_signal_connect (s->buffer, "insert-text", G_CALLBACK (before_insert), s);
  g_signal_connect (s->buffer, "delete-range", G_CALLBACK (before_delete), s);
  return GTK_TEXT_BUFFER (s->buffer);
}

GtkSourceLanguage *
syntax_guess_language (const gchar *filename, const gchar *content_type)
{
  GtkSourceLanguageManager *manager = gtk_source_language_manager_get_default ();
  GtkSourceLanguage *language =
      gtk_source_language_manager_guess_language (manager, filename,
                                                  content_type);
  gchar *name;

  if (language != NULL || filename == NULL)
    return language;
  name = g_path_get_basename (filename);
  if (g_ascii_strcasecmp (name, "makefile") == 0 ||
      g_ascii_strcasecmp (name, "gnumakefile") == 0)
    language = gtk_source_language_manager_get_language (manager, "makefile");
  g_free (name);
  return language;
}

void
syntax_configure (GtkTextBuffer *buffer, const gchar *filename,
                  guint64 file_size, gboolean unavailable, gboolean enabled)
{
  Syntax *s = g_object_get_data (G_OBJECT (buffer), "notepad-syntax");
  GtkTextIter start, end;
  gchar *sample, *content_type;

  /* Guess from a bounded prefix even for very large documents. */
  gtk_text_buffer_get_start_iter (buffer, &start);
  gtk_text_buffer_get_iter_at_offset (buffer, &end,
      MIN (4096, gtk_text_buffer_get_char_count (buffer)));
  sample = gtk_text_buffer_get_text (buffer, &start, &end, TRUE);
  content_type = g_content_type_guess (filename, (const guchar *) sample,
                                       strlen (sample), NULL);
  s->language = unavailable ? NULL :
      syntax_guess_language (filename, content_type);
  g_free (content_type);
  g_free (sample);

  s->enabled = enabled && !unavailable;
  s->blocked = file_size > SYNTAX_MAX_BYTES ||
               gtk_text_buffer_get_char_count (buffer) > SYNTAX_MAX_BYTES;
  if (!s->blocked)
    {
      gchar *text;

      gtk_text_buffer_get_end_iter (buffer, &end);
      text = gtk_text_buffer_get_text (buffer, &start, &end, TRUE);
      s->bytes = strlen (text);
      s->blocked = syntax_too_long (text, s->bytes, 0, 0);
      g_free (text);
    }
  apply (s);
}

void
syntax_recheck (GtkTextBuffer *buffer)
{
  Syntax     *s = g_object_get_data (G_OBJECT (buffer), "notepad-syntax");
  GtkTextIter start, end;
  gchar      *text;

  if (s == NULL)
    return;
  gtk_text_buffer_get_bounds (buffer, &start, &end);
  text = gtk_text_buffer_get_text (buffer, &start, &end, TRUE);
  s->bytes = strlen (text);
  s->blocked = s->bytes > SYNTAX_MAX_BYTES ||
               syntax_too_long (text, s->bytes, 0, 0);
  g_free (text);
  apply (s);
}

const gchar *
syntax_label (GtkTextBuffer *buffer)
{
  Syntax *s = g_object_get_data (G_OBJECT (buffer), "notepad-syntax");

  return s->label;
}

const gchar *
syntax_language_id (GtkTextBuffer *buffer)
{
  Syntax *s = g_object_get_data (G_OBJECT (buffer), "notepad-syntax");

  return s != NULL && s->language != NULL
             ? gtk_source_language_get_id (s->language)
             : NULL;
}
