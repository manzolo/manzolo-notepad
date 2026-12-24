/* compare.c - see compare.h. */
#include "compare.h"

struct _Compare {
  Document        *side[2];
  GtkWidget       *name[2];
  GtkWidget       *box;         /* the bar above, the two sides below */
  GtkWidget       *paned;
  GtkWidget       *anchor;      /* GtkCheckButton */
  gint             active;      /* 0 or 1 */
  gboolean         syncing;     /* moving the other side: not to answer */
  gulong           focus[2];
  gulong           inside[2];
  gulong           moved[2][2]; /* [side][vertical, sideways] */
  guint            first_sync;  /* idle: once both are laid out */
  CompareCallbacks callbacks;
};

static GtkTextView *
view_of (Document *d)
{
  return editor_get_view (document_get_editor (d));
}

static GtkAdjustment *
adjustment_of (Document *d, gboolean vertical)
{
  GtkScrollable *view = GTK_SCROLLABLE (view_of (d));

  return vertical ? gtk_scrollable_get_vadjustment (view)
                  : gtk_scrollable_get_hadjustment (view);
}

gint
compare_top_line (Document *d)
{
  GtkTextIter top;
  gint        line_top;

  gtk_text_view_get_line_at_y (
      view_of (d), &top,
      (gint) gtk_adjustment_get_value (adjustment_of (d, TRUE)), &line_top);
  return gtk_text_iter_get_line (&top) + 1;
}

/* The other side to the line at the top of this one, as far into it; and
 * sideways as far. */
static void
follow (Compare *c, gint from)
{
  gint           to = 1 - from;
  GtkTextView   *view = view_of (c->side[from]);
  GtkTextView   *other = view_of (c->side[to]);
  GtkAdjustment *adjustment = adjustment_of (c->side[from], TRUE);
  GtkTextIter    top, there;
  gint           line_top, into, y, height;

  if (c->syncing)
    return;
  c->syncing = TRUE;
  gtk_text_view_get_line_at_y (view, &top,
                               (gint) gtk_adjustment_get_value (adjustment),
                               &line_top);
  into = (gint) gtk_adjustment_get_value (adjustment) - line_top;
  gtk_text_buffer_get_iter_at_line (gtk_text_view_get_buffer (other), &there,
                                    gtk_text_iter_get_line (&top));
  gtk_text_view_get_line_yrange (other, &there, &y, &height);
  gtk_adjustment_set_value (adjustment_of (c->side[to], TRUE),
                            y + CLAMP (into, 0, MAX (height - 1, 0)));
  gtk_adjustment_set_value (
      adjustment_of (c->side[to], FALSE),
      gtk_adjustment_get_value (adjustment_of (c->side[from], FALSE)));
  c->syncing = FALSE;
}

static void
on_scrolled (GtkAdjustment *adjustment, gpointer user_data)
{
  Compare *c = user_data;
  gint     from = adjustment == adjustment_of (c->side[0], TRUE) ||
                          adjustment == adjustment_of (c->side[0], FALSE)
                      ? 0
                      : 1;

  if (gtk_toggle_button_get_active (GTK_TOGGLE_BUTTON (c->anchor)))
    follow (c, from);
}

/* Once the text is laid out: the right side starts where the left is. */
static gboolean
sync_first (gpointer user_data)
{
  Compare *c = user_data;

  c->first_sync = 0;
  if (gtk_toggle_button_get_active (GTK_TOGGLE_BUTTON (c->anchor)))
    follow (c, 0);
  return G_SOURCE_REMOVE;
}

static void
on_anchor_toggled (GtkToggleButton *button, gpointer user_data)
{
  Compare *c = user_data;

  if (gtk_toggle_button_get_active (button))
    follow (c, c->active);
}

static void
show_active (Compare *c)
{
  gint i;

  for (i = 0; i < 2; i++)
    {
      GtkStyleContext *style = gtk_widget_get_style_context (c->name[i]);

      if (i == c->active)
        gtk_style_context_remove_class (style, "dim-label");
      else
        gtk_style_context_add_class (style, "dim-label");
    }
}

static void
make_active (Compare *c, gint side)
{
  if (side != c->active)
    {
      c->active = side;
      show_active (c);
      if (c->callbacks.active_changed != NULL)
        c->callbacks.active_changed (c, c->callbacks.user_data);
    }
}

static gboolean
on_focus_in (GtkWidget *view, GdkEvent *event, gpointer user_data)
{
  Compare *c = user_data;

  make_active (c, view == GTK_WIDGET (view_of (c->side[0])) ? 0 : 1);
  return FALSE;
}

/* The keyboard goes anywhere in a side: its hexadecimal view and the
 * buttons of its bars too. */
static void
on_focus_child (GtkContainer *side, GtkWidget *child, gpointer user_data)
{
  Compare *c = user_data;

  if (child != NULL)
    make_active (c, GTK_WIDGET (side) == document_get_widget (c->side[0]) ? 0
                                                                          : 1);
}

static void
on_stop (GtkButton *button, gpointer user_data)
{
  Compare *c = user_data;

  if (c->callbacks.stop_requested != NULL)
    c->callbacks.stop_requested (c, c->callbacks.user_data);
}

void
compare_update_names (Compare *c)
{
  gint i;

  for (i = 0; i < 2; i++)
    {
      gchar *name = document_get_name (c->side[i]);
      gchar *path = document_get_path (c->side[i]);
      gchar *text = g_strdup_printf ("%s%s",
                                     document_is_modified (c->side[i]) ? "*"
                                                                      : "",
                                     name);

      gtk_label_set_text (GTK_LABEL (c->name[i]), text);
      gtk_widget_set_tooltip_text (c->name[i], path);
      g_free (text);
      g_free (path);
      g_free (name);
    }
}

Compare *
compare_new (Document *left, Document *right,
             const CompareCallbacks *callbacks)
{
  Compare   *c = g_new0 (Compare, 1);
  GtkWidget *bar, *stop;
  gint       i;

  c->side[0] = left;
  c->side[1] = right;
  if (callbacks != NULL)
    c->callbacks = *callbacks;

  /* The bar: the anchor, and the way back to two tabs. */
  bar = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  g_object_set (bar, "margin-start", 10, "margin-end", 10, "margin-top", 4,
                "margin-bottom", 4, NULL);
  c->anchor = gtk_check_button_new_with_mnemonic ("_Scroll together");
  gtk_widget_set_tooltip_text (
      c->anchor, "Scrolling one side scrolls the other to the same line");
  gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (c->anchor), TRUE);
  gtk_widget_set_focus_on_click (c->anchor, FALSE);
  stop = gtk_button_new_with_mnemonic ("S_top Comparing");
  gtk_widget_set_tooltip_text (stop, "Back to two tabs, one for each file");
  gtk_widget_set_focus_on_click (stop, FALSE);
  gtk_box_pack_start (GTK_BOX (bar), c->anchor, FALSE, FALSE, 0);
  gtk_box_pack_end (GTK_BOX (bar), stop, FALSE, FALSE, 0);

  c->paned = gtk_paned_new (GTK_ORIENTATION_HORIZONTAL);
  gtk_paned_set_wide_handle (GTK_PANED (c->paned), TRUE);
  for (i = 0; i < 2; i++)
    {
      GtkWidget *side = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);

      c->name[i] = gtk_label_new (NULL);
      gtk_label_set_ellipsize (GTK_LABEL (c->name[i]), PANGO_ELLIPSIZE_MIDDLE);
      gtk_label_set_xalign (GTK_LABEL (c->name[i]), 0.0);
      g_object_set (c->name[i], "margin-start", 10, "margin-end", 10,
                    "margin-top", 2, "margin-bottom", 4, NULL);
      gtk_style_context_add_class (gtk_widget_get_style_context (c->name[i]),
                                   "notepad-compare-name");
      gtk_box_pack_start (GTK_BOX (side), c->name[i], FALSE, FALSE, 0);
      gtk_box_pack_start (GTK_BOX (side), document_get_widget (c->side[i]),
                          TRUE, TRUE, 0);
      if (i == 0)
        gtk_paned_pack1 (GTK_PANED (c->paned), side, TRUE, FALSE);
      else
        gtk_paned_pack2 (GTK_PANED (c->paned), side, TRUE, FALSE);

      c->focus[i] = g_signal_connect (view_of (c->side[i]), "focus-in-event",
                                      G_CALLBACK (on_focus_in), c);
      c->inside[i] = g_signal_connect (document_get_widget (c->side[i]),
                                       "set-focus-child",
                                       G_CALLBACK (on_focus_child), c);
      c->moved[i][0] = g_signal_connect (adjustment_of (c->side[i], TRUE),
                                         "value-changed",
                                         G_CALLBACK (on_scrolled), c);
      c->moved[i][1] = g_signal_connect (adjustment_of (c->side[i], FALSE),
                                         "value-changed",
                                         G_CALLBACK (on_scrolled), c);
    }

  c->box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_box_pack_start (GTK_BOX (c->box), bar, FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (c->box),
                      gtk_separator_new (GTK_ORIENTATION_HORIZONTAL), FALSE,
                      FALSE, 0);
  gtk_box_pack_start (GTK_BOX (c->box), c->paned, TRUE, TRUE, 0);
  g_object_ref_sink (c->box);

  g_signal_connect (c->anchor, "toggled", G_CALLBACK (on_anchor_toggled), c);
  g_signal_connect (stop, "clicked", G_CALLBACK (on_stop), c);
  compare_update_names (c);
  show_active (c);
  gtk_widget_show_all (c->box);
  c->first_sync = g_idle_add (sync_first, c);
  return c;
}

void
compare_free (Compare *c)
{
  gint i;

  if (c == NULL)
    return;
  if (c->first_sync != 0)
    g_source_remove (c->first_sync);
  for (i = 0; i < 2; i++)
    {
      GtkWidget *widget = document_get_widget (c->side[i]);

      g_signal_handler_disconnect (view_of (c->side[i]), c->focus[i]);
      g_signal_handler_disconnect (widget, c->inside[i]);
      g_signal_handler_disconnect (adjustment_of (c->side[i], TRUE),
                                   c->moved[i][0]);
      g_signal_handler_disconnect (adjustment_of (c->side[i], FALSE),
                                   c->moved[i][1]);
      /* The document holds its widget: taken out, it lives on. */
      gtk_container_remove (GTK_CONTAINER (gtk_widget_get_parent (widget)),
                            widget);
    }
  gtk_widget_destroy (c->box);
  g_object_unref (c->box);
  g_free (c);
}

GtkWidget *
compare_get_widget (Compare *c)
{
  return c->box;
}

Document *
compare_get_left (Compare *c)
{
  return c->side[0];
}

Document *
compare_get_right (Compare *c)
{
  return c->side[1];
}

Document *
compare_get_active (Compare *c)
{
  return c->side[c->active];
}

void
compare_set_active (Compare *c, Document *d)
{
  c->active = d == c->side[1] ? 1 : 0;
  show_active (c);
}

Document *
compare_get_other (Compare *c, Document *d)
{
  return d == c->side[0] ? c->side[1] : c->side[0];
}

gboolean
compare_get_anchored (Compare *c)
{
  return gtk_toggle_button_get_active (GTK_TOGGLE_BUTTON (c->anchor));
}

void
compare_set_anchored (Compare *c, gboolean anchored)
{
  gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (c->anchor), anchored);
}
