/* shortcuts.c - the keys of the commands. See shortcuts.h. */
#include "shortcuts.h"

#include <string.h>

#define GROUP "shortcuts"

typedef struct {
  gchar  *action;
  gchar  *label;        /* as in the menu, without its underscore */
  gchar  *section;      /* the menu it is in */
  gchar **defaults;
  gchar **accels;       /* what it answers to now */
} Shortcut;

static const struct {
  const gchar *action;
  const gchar *accels[4];
} default_keys[] = {
  { "win.new", { "<Primary>n" } },
  { "app.new-window", { "<Primary><Shift>n" } },
  { "win.open", { "<Primary>o" } },
  { "win.save", { "<Primary>s" } },
  { "win.save-as", { "<Primary><Shift>s" } },
  { "win.save-all", { "<Primary><Alt>s" } },
  { "win.reload", { "F5" } },
  { "win.close-tab", { "<Primary>w", "<Primary>F4" } },
  { "win.close", { "<Primary><Shift>w" } },
  { "win.hex-view", { "<Primary><Shift>h" } },
  { "win.fullscreen", { "F11" } },
  { "win.show-changes", { "<Primary><Shift>d" } },
  { "win.format", { "<Primary><Shift>l" } },
  { "win.compact", { "<Primary><Shift><Alt>l" } },
  { "win.open-selection", { "<Primary><Shift>o" } },
  { "win.run-selection", { "<Primary><Shift>r" } },
  { "win.terminal", { "F4" } },
  { "win.reopen-closed", { "<Primary><Shift>t" } },
  { "win.next-tab", { "<Primary>Page_Down", "<Primary>Tab" } },
  { "win.previous-tab", { "<Primary>Page_Up", "<Primary><Shift>Tab",
                          "<Primary>ISO_Left_Tab" } },
  { "app.quit", { "<Primary>q" } },
  { "win.undo", { "<Primary>z" } },
  { "win.redo", { "<Primary>y", "<Primary><Shift>z" } },
  { "win.cut", { "<Primary>x" } },
  { "win.copy", { "<Primary>c" } },
  { "win.paste", { "<Primary>v" } },
  { "win.select-all", { "<Primary>a" } },
  { "win.find", { "<Primary>f" } },
  { "win.replace", { "<Primary>h" } },
  { "win.find-next", { "<Primary>g", "F3" } },
  { "win.find-previous", { "<Primary><Shift>g", "<Shift>F3" } },
  { "win.go-to-line", { "<Primary>i" } },
  { "app.zoom-in", { "<Primary>plus", "<Primary>equal", "<Primary>KP_Add" } },
  { "app.zoom-out", { "<Primary>minus", "<Primary>KP_Subtract" } },
  { "app.zoom-reset", { "<Primary>0" } },
  { "app.shortcuts", { "<Primary>question", "F1" } },
};

/* What is not a command: shown, not changed. "+" joins what is pressed
 * together, "|" one way and another. */
static const struct {
  const gchar *keys;
  const gchar *what;
} fixed_keys[] = {
  { "Alt+drag|Alt+Shift+arrows", "Select a column" },
  { "Esc", "End a column selection, close the search bar" },
  { "Ctrl+mouse wheel", "Zoom the text in and out" },
  { "Ctrl+Enter", "A line break (↵) in a search box" },
  { "Ctrl+Shift+Enter", "A tab (⇥) in a search box" },
  { "Right click", "On a tab: copy its path, close the others…" },
  { "Right click", "On an address or a file name: open it" },
};

static GtkApplication *the_app;
static gchar          *the_path;
static GPtrArray      *the_shortcuts;   /* in the order of the menus */

/* ---- the commands and their keys ---------------------------------------- */

static void
shortcut_free (gpointer data)
{
  Shortcut *s = data;

  g_free (s->action);
  g_free (s->label);
  g_free (s->section);
  g_strfreev (s->defaults);
  g_strfreev (s->accels);
  g_free (s);
}

/* "Save _As…" → "Save As" */
static gchar *
plain_label (const gchar *label)
{
  GString *out = g_string_new (NULL);

  for (; *label != '\0'; label++)
    if (*label != '_')
      g_string_append_c (out, *label);
  if (g_str_has_suffix (out->str, "…"))
    g_string_truncate (out, out->len - strlen ("…"));
  return g_string_free (out, FALSE);
}

static Shortcut *
find_shortcut (const gchar *action)
{
  guint i;

  for (i = 0; the_shortcuts != NULL && i < the_shortcuts->len; i++)
    {
      Shortcut *s = g_ptr_array_index (the_shortcuts, i);

      if (g_str_equal (s->action, action))
        return s;
    }
  return NULL;
}

static Shortcut *
shortcut_new (const gchar *action, const gchar *label, const gchar *section)
{
  static const gchar *const none[] = { NULL };
  const gchar *const       *keys = none;
  Shortcut                 *s = g_new0 (Shortcut, 1);
  gsize                     i;

  for (i = 0; i < G_N_ELEMENTS (default_keys); i++)
    if (g_str_equal (default_keys[i].action, action))
      keys = default_keys[i].accels;
  s->action = g_strdup (action);
  s->label = plain_label (label);
  s->section = g_strdup (section);
  s->defaults = g_strdupv ((gchar **) keys);
  s->accels = g_strdupv ((gchar **) keys);
  return s;
}

/* Every entry of the menus, so that the window never says something the
 * program does not do. Not the recent files: they are not commands. */
static void
collect (GMenuModel *menu, const gchar *section)
{
  gint i;

  for (i = 0; i < g_menu_model_get_n_items (menu); i++)
    {
      GMenuModel *link;
      gchar      *label = NULL, *action = NULL;
      GVariant   *target;

      g_menu_model_get_item_attribute (menu, i, G_MENU_ATTRIBUTE_LABEL, "s",
                                       &label);
      g_menu_model_get_item_attribute (menu, i, G_MENU_ATTRIBUTE_ACTION, "s",
                                       &action);
      target = g_menu_model_get_item_attribute_value (
          menu, i, G_MENU_ATTRIBUTE_TARGET, NULL);
      if ((link = g_menu_model_get_item_link (menu, i, G_MENU_LINK_SECTION)) ||
          (link = g_menu_model_get_item_link (menu, i, G_MENU_LINK_SUBMENU)))
        {
          gchar *name = section == NULL && label != NULL ? plain_label (label)
                                                         : g_strdup (section);

          collect (link, name);
          g_free (name);
          g_object_unref (link);
        }
      else if (label != NULL && action != NULL && target == NULL &&
               !g_str_equal (action, "app.clear-recent") &&
               !g_str_equal (action, "app.no-recent-files") &&
               find_shortcut (action) == NULL)
        {
          g_ptr_array_add (the_shortcuts, shortcut_new (action, label, section));
          /* It is in no menu, and belongs next to this one. */
          if (g_str_equal (action, "win.close-tab"))
            g_ptr_array_add (the_shortcuts,
                             shortcut_new ("win.reopen-closed",
                                           "Reopen the Closed Tab", section));
        }
      if (target != NULL)
        g_variant_unref (target);
      g_free (label);
      g_free (action);
    }
}

static void
apply (Shortcut *s)
{
  gtk_application_set_accels_for_action (the_app, s->action,
                                         (const gchar *const *) s->accels);
}

static gboolean
is_changed (const Shortcut *s)
{
  return !g_strv_equal ((const gchar *const *) s->accels,
                        (const gchar *const *) s->defaults);
}

static gboolean
same_key (const gchar *accel, guint key, GdkModifierType mods)
{
  guint           other;
  GdkModifierType other_mods;

  gtk_accelerator_parse (accel, &other, &other_mods);
  return other != 0 && gdk_keyval_to_lower (other) == gdk_keyval_to_lower (key) &&
         other_mods == mods;
}

static Shortcut *
owner_of (guint key, GdkModifierType mods)
{
  guint i, j;

  for (i = 0; the_shortcuts != NULL && i < the_shortcuts->len; i++)
    {
      Shortcut *s = g_ptr_array_index (the_shortcuts, i);

      for (j = 0; s->accels[j] != NULL; j++)
        if (same_key (s->accels[j], key, mods))
          return s;
    }
  return NULL;
}

/* The command goes without this key, if it had it. */
static void
give_up (Shortcut *s, const gchar *accel)
{
  guint           key;
  GdkModifierType mods;
  GPtrArray      *left = g_ptr_array_new ();
  gchar         **a;

  gtk_accelerator_parse (accel, &key, &mods);
  for (a = s->accels; *a != NULL; a++)
    if (same_key (*a, key, mods))
      g_free (*a);
    else
      g_ptr_array_add (left, *a);
  g_ptr_array_add (left, NULL);
  g_free (s->accels);
  s->accels = (gchar **) g_ptr_array_free (left, FALSE);
}

/* A key belongs to one command: whoever has one of these gives it up. */
static void
take_from_others (Shortcut *mine)
{
  guint i, j;

  for (j = 0; mine->accels[j] != NULL; j++)
    for (i = 0; i < the_shortcuts->len; i++)
      {
        Shortcut *s = g_ptr_array_index (the_shortcuts, i);

        if (s == mine)
          continue;
        give_up (s, mine->accels[j]);
        apply (s);
      }
}

static void
save (void)
{
  GKeyFile *kf = g_key_file_new ();
  gchar    *dir;
  guint     i;

  if (the_path == NULL)
    {
      g_key_file_free (kf);
      return;
    }
  for (i = 0; i < the_shortcuts->len; i++)
    {
      Shortcut *s = g_ptr_array_index (the_shortcuts, i);

      if (is_changed (s))
        g_key_file_set_string_list (kf, GROUP, s->action,
                                    (const gchar *const *) s->accels,
                                    g_strv_length (s->accels));
    }
  dir = g_path_get_dirname (the_path);
  g_mkdir_with_parents (dir, 0700);
  g_key_file_save_to_file (kf, the_path, NULL);
  g_free (dir);
  g_key_file_free (kf);
}

static void
load (void)
{
  GKeyFile  *kf = g_key_file_new ();
  GPtrArray *chosen = g_ptr_array_new ();       /* the ones in the file */
  guint      i, j, k;

  if (the_path != NULL &&
      g_key_file_load_from_file (kf, the_path, G_KEY_FILE_NONE, NULL))
    for (i = 0; i < the_shortcuts->len; i++)
      {
        Shortcut  *s = g_ptr_array_index (the_shortcuts, i);
        gchar    **kept = g_key_file_get_string_list (kf, GROUP, s->action,
                                                      NULL, NULL);
        GPtrArray *good;

        if (kept == NULL)
          continue;
        /* What cannot be a key (a damaged file) is left out. */
        good = g_ptr_array_new ();
        for (j = 0; kept[j] != NULL; j++)
          {
            guint           key;
            GdkModifierType mods;

            gtk_accelerator_parse (kept[j], &key, &mods);
            if (key != 0 && gtk_accelerator_valid (key, mods))
              g_ptr_array_add (good, g_strdup (kept[j]));
          }
        /* Nothing good in a line that had something: as if not there. */
        if (good->len > 0 || kept[0] == NULL)
          {
            g_ptr_array_add (good, NULL);
            g_strfreev (s->accels);
            s->accels = (gchar **) g_ptr_array_free (good, FALSE);
            g_ptr_array_add (chosen, s);
          }
        else
          g_ptr_array_free (good, TRUE);
        g_strfreev (kept);
      }
  /* A key chosen by hand stays with its command: a command that has it
   * only because it was born with it (in a later version, say) gives it
   * up, or the key would have two. */
  for (i = 0; i < chosen->len; i++)
    {
      Shortcut *mine = g_ptr_array_index (chosen, i);

      for (j = 0; mine->accels[j] != NULL; j++)
        for (k = 0; k < the_shortcuts->len; k++)
          {
            Shortcut *s = g_ptr_array_index (the_shortcuts, k);

            if (!g_ptr_array_find (chosen, s, NULL))
              give_up (s, mine->accels[j]);
          }
    }
  g_ptr_array_free (chosen, TRUE);
  g_key_file_free (kf);
}

void
shortcuts_init (GtkApplication *app, const gchar *path)
{
  guint i;

  the_app = app;
  g_free (the_path);
  the_path = g_strdup (path);
  if (the_shortcuts != NULL)
    g_ptr_array_unref (the_shortcuts);
  the_shortcuts = g_ptr_array_new_with_free_func (shortcut_free);
  collect (gtk_application_get_menubar (app), NULL);
  load ();
  for (i = 0; i < the_shortcuts->len; i++)
    apply (g_ptr_array_index (the_shortcuts, i));
}

void
shortcuts_set (const gchar *action, const gchar *accel)
{
  Shortcut    *s = find_shortcut (action);
  const gchar *keys[] = { accel, NULL };

  if (s == NULL)
    return;
  g_strfreev (s->accels);
  s->accels = g_strdupv ((gchar **) keys);
  take_from_others (s);
  apply (s);
  save ();
}

void
shortcuts_reset (const gchar *action)
{
  Shortcut *s = find_shortcut (action);

  if (s == NULL)
    return;
  g_strfreev (s->accels);
  s->accels = g_strdupv (s->defaults);
  take_from_others (s);
  apply (s);
  save ();
}

void
shortcuts_reset_all (void)
{
  guint i;

  for (i = 0; i < the_shortcuts->len; i++)
    {
      Shortcut *s = g_ptr_array_index (the_shortcuts, i);

      g_strfreev (s->accels);
      s->accels = g_strdupv (s->defaults);
      apply (s);
    }
  save ();
}

const gchar *
shortcuts_refusal (guint key, GdkModifierType mods)
{
  if (!gtk_accelerator_valid (key, mods))
    return "This key cannot be used on its own.";
  if (key >= GDK_KEY_F1 && key <= GDK_KEY_F35)
    return NULL;
  switch (key)
    {
    case GDK_KEY_Left: case GDK_KEY_Right: case GDK_KEY_Up: case GDK_KEY_Down:
    case GDK_KEY_KP_Left: case GDK_KEY_KP_Right:
    case GDK_KEY_KP_Up: case GDK_KEY_KP_Down:
    case GDK_KEY_Home: case GDK_KEY_End:
    case GDK_KEY_KP_Home: case GDK_KEY_KP_End:
    case GDK_KEY_BackSpace: case GDK_KEY_Delete: case GDK_KEY_KP_Delete:
    case GDK_KEY_Insert: case GDK_KEY_KP_Insert:
    case GDK_KEY_Return: case GDK_KEY_KP_Enter: case GDK_KEY_Escape:
      return "This key moves in the text, or edits it.";
    default:
      break;
    }
  if ((mods & (GDK_CONTROL_MASK | GDK_MOD1_MASK | GDK_SUPER_MASK)) == 0)
    return "This types text: add Ctrl or Alt, or use a function key.";
  return NULL;
}

const gchar *
shortcuts_owner (guint key, GdkModifierType mods)
{
  Shortcut *s = owner_of (key, mods);

  return s != NULL ? s->label : NULL;
}

gchar *
shortcuts_describe (const gchar *label, const gchar *action)
{
  Shortcut       *s = find_shortcut (action);
  guint           key;
  GdkModifierType mods;
  gchar          *keys, *text;

  if (s == NULL || s->accels[0] == NULL)
    return g_strdup (label);
  gtk_accelerator_parse (s->accels[0], &key, &mods);
  keys = gtk_accelerator_get_label (key, mods);
  text = g_strdup_printf ("%s (%s)", label, keys);
  g_free (keys);
  return text;
}

/* ---- keys drawn as keys ------------------------------------------------- */

static void
add_cap (GtkWidget *box, const gchar *text)
{
  GtkWidget *cap = gtk_label_new (text);

  gtk_style_context_add_class (gtk_widget_get_style_context (cap),
                               "notepad-key");
  gtk_widget_set_valign (cap, GTK_ALIGN_CENTER);
  gtk_box_pack_start (GTK_BOX (box), cap, FALSE, FALSE, 0);
}

static void
add_or (GtkWidget *box)
{
  GtkWidget *word = gtk_label_new ("or");

  gtk_style_context_add_class (gtk_widget_get_style_context (word),
                               "dim-label");
  g_object_set (word, "margin-start", 4, "margin-end", 4, NULL);
  gtk_box_pack_start (GTK_BOX (box), word, FALSE, FALSE, 0);
}

static void
add_caps (GtkWidget *box, guint key, GdkModifierType mods)
{
  gchar *name = gtk_accelerator_get_label (key, 0);

  if (mods & GDK_CONTROL_MASK)
    add_cap (box, "Ctrl");
  if (mods & GDK_SUPER_MASK)
    add_cap (box, "Super");
  if (mods & GDK_MOD1_MASK)
    add_cap (box, "Alt");
  if (mods & GDK_SHIFT_MASK)
    add_cap (box, "Shift");
  add_cap (box, name);
  g_free (name);
}

/* The same key under another name (the one of the number pad, the Tab that
 * comes with Shift): it works, and need not be read. */
static gboolean
is_twin (guint key)
{
  return key == GDK_KEY_ISO_Left_Tab ||
         (key >= GDK_KEY_KP_Space && key <= GDK_KEY_KP_9);
}

static GtkWidget *
caps_of (const Shortcut *s)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 3);
  gboolean   some = FALSE;
  gchar    **a;

  for (a = s->accels; *a != NULL; a++)
    {
      guint           key;
      GdkModifierType mods;

      gtk_accelerator_parse (*a, &key, &mods);
      if (some && is_twin (key))
        continue;
      if (some)
        add_or (box);
      add_caps (box, key, mods);
      some = TRUE;
    }
  return box;
}

/* ---- asking for new keys ------------------------------------------------ */

typedef struct {
  Shortcut  *shortcut;
  GtkWidget *dialog;
  GtkWidget *caps;
  GtkWidget *message;
  gchar     *accel;     /* pressed and good, or NULL */
} Question;

static void
empty_box (GtkWidget *box)
{
  GList *children = gtk_container_get_children (GTK_CONTAINER (box)), *l;

  for (l = children; l != NULL; l = l->next)
    gtk_widget_destroy (l->data);
  g_list_free (children);
}

/* The key and the modifiers of an event as an accelerator has them: Shift
 * said once, not in the letter too, and only if it did not make the key
 * ("?" is Shift+' on an Italian keyboard). */
static void
accel_of_event (GdkEventKey *event, guint *key, GdkModifierType *mods)
{
  GdkModifierType consumed = 0;

  gdk_keymap_translate_keyboard_state (
      gdk_keymap_get_for_display (gdk_window_get_display (event->window)),
      event->hardware_keycode, event->state, event->group, NULL, NULL, NULL,
      &consumed);
  *key = gdk_keyval_to_lower (event->keyval);
  *mods = event->state & gtk_accelerator_get_default_mod_mask () & ~consumed;
  if (*key != event->keyval)
    *mods |= GDK_SHIFT_MASK;
  if (*key == GDK_KEY_ISO_Left_Tab)
    {
      *key = GDK_KEY_Tab;
      *mods |= GDK_SHIFT_MASK;
    }
}

static gboolean
on_question_key (GtkWidget *dialog, GdkEventKey *event, gpointer user_data)
{
  Question       *q = user_data;
  guint           key;
  GdkModifierType mods;
  const gchar    *no, *owner;
  gchar          *text;

  if (event->is_modifier)
    return TRUE;
  accel_of_event (event, &key, &mods);
  if (mods == 0 && key == GDK_KEY_Escape)
    {
      gtk_dialog_response (GTK_DIALOG (dialog), GTK_RESPONSE_CANCEL);
      return TRUE;
    }
  /* Enter, Tab and the space bar alone are for the buttons. */
  if ((mods & ~GDK_SHIFT_MASK) == 0 &&
      (key == GDK_KEY_Return || key == GDK_KEY_KP_Enter ||
       key == GDK_KEY_Tab || key == GDK_KEY_space))
    return FALSE;

  empty_box (q->caps);
  add_caps (q->caps, key, mods);
  gtk_widget_show_all (q->caps);
  g_clear_pointer (&q->accel, g_free);
  no = shortcuts_refusal (key, mods);
  owner = no == NULL ? shortcuts_owner (key, mods) : NULL;
  if (no != NULL)
    text = g_strdup (no);
  else if (owner != NULL && owner != q->shortcut->label)
    text = g_strdup_printf ("Now it is “%s”, which will be left without it.",
                            owner);
  else
    text = g_strdup ("Free: nothing else uses it.");
  gtk_label_set_text (GTK_LABEL (q->message), text);
  g_free (text);
  if (no == NULL)
    q->accel = gtk_accelerator_name (key, mods);
  gtk_dialog_set_response_sensitive (GTK_DIALOG (dialog), GTK_RESPONSE_OK,
                                     no == NULL);
  if (no == NULL)
    gtk_widget_grab_focus (gtk_dialog_get_widget_for_response (
        GTK_DIALOG (dialog), GTK_RESPONSE_OK));
  return TRUE;
}

/* TRUE if the keys of `s` changed. */
static gboolean
ask_keys (Shortcut *s, GtkWindow *parent)
{
  Question   q = { s, NULL, NULL, NULL, NULL };
  GtkWidget *box, *title;
  gchar     *markup;
  gint       answer;

  q.dialog = gtk_dialog_new_with_buttons (
      "Change Shortcut", parent,
      GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT, "_Cancel",
      GTK_RESPONSE_CANCEL, "_No Shortcut", GTK_RESPONSE_REJECT, "_Set",
      GTK_RESPONSE_OK, NULL);
  gtk_dialog_set_response_sensitive (GTK_DIALOG (q.dialog), GTK_RESPONSE_OK,
                                     FALSE);
  gtk_dialog_set_default_response (GTK_DIALOG (q.dialog), GTK_RESPONSE_OK);
  gtk_window_set_resizable (GTK_WINDOW (q.dialog), FALSE);

  box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 12);
  g_object_set (box, "margin", 18, NULL);
  title = gtk_label_new (NULL);
  markup = g_markup_printf_escaped ("Press the new keys for <b>%s</b>",
                                    s->label);
  gtk_label_set_markup (GTK_LABEL (title), markup);
  g_free (markup);
  q.caps = caps_of (s);
  gtk_widget_set_halign (q.caps, GTK_ALIGN_CENTER);
  gtk_widget_set_size_request (q.caps, -1, 34);
  gtk_style_context_add_class (gtk_widget_get_style_context (q.caps),
                               "notepad-keys-large");
  q.message = gtk_label_new ("With Ctrl or Alt, or a function key. Esc: leave "
                             "it as it is.");
  gtk_style_context_add_class (gtk_widget_get_style_context (q.message),
                               "dim-label");
  gtk_label_set_line_wrap (GTK_LABEL (q.message), TRUE);
  gtk_label_set_width_chars (GTK_LABEL (q.message), 46);
  gtk_label_set_max_width_chars (GTK_LABEL (q.message), 46);
  gtk_box_pack_start (GTK_BOX (box), title, FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (box), q.caps, FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (box), q.message, FALSE, FALSE, 0);
  gtk_container_add (
      GTK_CONTAINER (gtk_dialog_get_content_area (GTK_DIALOG (q.dialog))),
      box);
  g_signal_connect (q.dialog, "key-press-event", G_CALLBACK (on_question_key),
                    &q);
  gtk_widget_show_all (q.dialog);

  answer = gtk_dialog_run (GTK_DIALOG (q.dialog));
  gtk_widget_destroy (q.dialog);
  if (answer == GTK_RESPONSE_REJECT)
    shortcuts_set (s->action, NULL);
  else if (answer == GTK_RESPONSE_OK && q.accel != NULL)
    shortcuts_set (s->action, q.accel);
  else
    answer = GTK_RESPONSE_CANCEL;
  g_free (q.accel);
  return answer != GTK_RESPONSE_CANCEL;
}

/* ---- the window --------------------------------------------------------- */

#define RESPONSE_DEFAULTS 1

typedef struct {
  GtkWidget *dialog;
  GtkWidget *list;
  GtkWidget *search;
} Page;

static void fill_page (Page *page);

static void
on_row_reset (GtkButton *button, gpointer user_data)
{
  Shortcut *s = g_object_get_data (G_OBJECT (button), "shortcut");

  shortcuts_reset (s->action);
  fill_page (user_data);
}

static void
add_row (Page *page, const gchar *section, const gchar *what, GtkWidget *caps,
         Shortcut *s)
{
  GtkWidget *row = gtk_list_box_row_new ();
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  GtkWidget *label = gtk_label_new (what);
  GString   *words = g_string_new (what);
  GList     *children = gtk_container_get_children (GTK_CONTAINER (caps)), *l;
  gchar     *folded;

  /* Searched by what it does and by its keys: "ctrl+s" finds Save. */
  g_string_append_c (words, '\n');
  for (l = children; l != NULL; l = l->next)
    {
      const gchar *cap = gtk_label_get_text (l->data);

      if (g_str_equal (cap, "or"))
        g_string_append_c (words, '\n');
      else
        {
          if (words->str[words->len - 1] != '\n')
            g_string_append_c (words, '+');
          g_string_append (words, cap);
        }
    }
  g_list_free (children);
  folded = g_utf8_casefold (words->str, -1);
  g_string_free (words, TRUE);
  g_object_set_data_full (G_OBJECT (row), "words", folded, g_free);
  g_object_set_data_full (G_OBJECT (row), "section", g_strdup (section),
                          g_free);
  g_object_set_data (G_OBJECT (row), "shortcut", s);

  gtk_label_set_xalign (GTK_LABEL (label), 0.0);
  gtk_label_set_ellipsize (GTK_LABEL (label), PANGO_ELLIPSIZE_END);
  g_object_set (box, "margin-start", 12, "margin-end", 8, "margin-top", 5,
                "margin-bottom", 5, NULL);
  gtk_box_pack_start (GTK_BOX (box), label, TRUE, TRUE, 0);
  gtk_box_pack_start (GTK_BOX (box), caps, FALSE, FALSE, 0);
  if (s != NULL && is_changed (s))
    {
      GtkWidget *back = gtk_button_new_from_icon_name ("edit-undo-symbolic",
                                                       GTK_ICON_SIZE_MENU);

      gtk_button_set_relief (GTK_BUTTON (back), GTK_RELIEF_NONE);
      gtk_widget_set_valign (back, GTK_ALIGN_CENTER);
      gtk_widget_set_name (back, "shortcut-reset");
      gtk_widget_set_tooltip_text (back, "Back to the keys it came with");
      g_object_set_data (G_OBJECT (back), "shortcut", s);
      g_signal_connect (back, "clicked", G_CALLBACK (on_row_reset), page);
      gtk_box_pack_start (GTK_BOX (box), back, FALSE, FALSE, 0);
      gtk_style_context_add_class (gtk_widget_get_style_context (label),
                                   "notepad-changed");
    }
  if (s != NULL)
    gtk_widget_set_tooltip_text (row, "Click to change its keys");
  else
    {
      gtk_list_box_row_set_activatable (GTK_LIST_BOX_ROW (row), FALSE);
      gtk_list_box_row_set_selectable (GTK_LIST_BOX_ROW (row), FALSE);
    }
  gtk_container_add (GTK_CONTAINER (row), box);
  gtk_container_add (GTK_CONTAINER (page->list), row);
}

static GtkWidget *
fixed_caps (const gchar *keys)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 3);
  gchar    **ways = g_strsplit (keys, "|", -1);
  guint      i, j;

  for (i = 0; ways[i] != NULL; i++)
    {
      gchar **caps = g_strsplit (ways[i], "+", -1);

      if (i > 0)
        add_or (box);
      for (j = 0; caps[j] != NULL; j++)
        add_cap (box, caps[j]);
      g_strfreev (caps);
    }
  g_strfreev (ways);
  return box;
}

static void
fill_page (Page *page)
{
  gboolean changed = FALSE;
  guint    i;

  empty_box (page->list);
  for (i = 0; i < the_shortcuts->len; i++)
    {
      Shortcut *s = g_ptr_array_index (the_shortcuts, i);

      add_row (page, s->section, s->label, caps_of (s), s);
      changed |= is_changed (s);
    }
  for (i = 0; i < G_N_ELEMENTS (fixed_keys); i++)
    add_row (page, "Mouse and other keys (always these)", fixed_keys[i].what,
             fixed_caps (fixed_keys[i].keys), NULL);
  gtk_widget_show_all (page->list);
  gtk_dialog_set_response_sensitive (GTK_DIALOG (page->dialog),
                                     RESPONSE_DEFAULTS, changed);
}

static void
row_header (GtkListBoxRow *row, GtkListBoxRow *before, gpointer user_data)
{
  const gchar *section = g_object_get_data (G_OBJECT (row), "section");
  GtkWidget   *label;

  if (before != NULL &&
      g_strcmp0 (section, g_object_get_data (G_OBJECT (before), "section")) == 0)
    {
      gtk_list_box_row_set_header (row, NULL);
      return;
    }
  label = gtk_label_new (section);
  gtk_label_set_xalign (GTK_LABEL (label), 0.0);
  gtk_style_context_add_class (gtk_widget_get_style_context (label),
                               "notepad-keys-section");
  gtk_widget_show (label);
  gtk_list_box_row_set_header (row, label);
}

static gboolean
row_wanted (GtkListBoxRow *row, gpointer user_data)
{
  Page     *page = user_data;
  gchar    *typed = g_utf8_casefold (
      gtk_entry_get_text (GTK_ENTRY (page->search)), -1);
  gboolean  wanted = strstr (g_object_get_data (G_OBJECT (row), "words"),
                             g_strstrip (typed)) != NULL;

  g_free (typed);
  return wanted;
}

static void
on_search_changed (GtkSearchEntry *entry, gpointer user_data)
{
  Page *page = user_data;

  gtk_list_box_invalidate_filter (GTK_LIST_BOX (page->list));
}

static void
on_row_activated (GtkListBox *list, GtkListBoxRow *row, gpointer user_data)
{
  Page     *page = user_data;
  Shortcut *s = g_object_get_data (G_OBJECT (row), "shortcut");
  gint      index = gtk_list_box_row_get_index (row);

  if (s == NULL || !ask_keys (s, GTK_WINDOW (page->dialog)))
    return;
  fill_page (page);
  row = gtk_list_box_get_row_at_index (list, index);
  gtk_list_box_select_row (list, row);
  gtk_widget_grab_focus (GTK_WIDGET (row));
}

static void
on_page_response (GtkDialog *dialog, gint response, gpointer user_data)
{
  if (response == RESPONSE_DEFAULTS)
    {
      shortcuts_reset_all ();
      fill_page (user_data);
      return;
    }
  gtk_widget_destroy (GTK_WIDGET (dialog));
}

void
shortcuts_show (GtkApplication *app, GtkWindow *parent)
{
  Page      *page = g_new0 (Page, 1);
  GtkWidget *scroller = gtk_scrolled_window_new (NULL, NULL);
  GtkWidget *empty = gtk_label_new ("No command like this");
  GtkWidget *area;

  page->dialog = gtk_dialog_new_with_buttons (
      "Keyboard Shortcuts", parent, GTK_DIALOG_DESTROY_WITH_PARENT,
      "_Restore Defaults", RESPONSE_DEFAULTS, "_Close", GTK_RESPONSE_CLOSE,
      NULL);
  g_object_set_data_full (G_OBJECT (page->dialog), "page", page, g_free);
  page->search = gtk_search_entry_new ();
  gtk_entry_set_placeholder_text (GTK_ENTRY (page->search),
                                  "Search a command or its keys");
  g_object_set (page->search, "margin", 10, NULL);
  page->list = gtk_list_box_new ();
  gtk_list_box_set_header_func (GTK_LIST_BOX (page->list), row_header, NULL,
                                NULL);
  gtk_list_box_set_filter_func (GTK_LIST_BOX (page->list), row_wanted, page,
                                NULL);
  gtk_style_context_add_class (gtk_widget_get_style_context (empty),
                               "dim-label");
  g_object_set (empty, "margin", 24, NULL);
  gtk_widget_show (empty);
  gtk_list_box_set_placeholder (GTK_LIST_BOX (page->list), empty);
  gtk_scrolled_window_set_policy (GTK_SCROLLED_WINDOW (scroller),
                                  GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_container_add (GTK_CONTAINER (scroller), page->list);
  gtk_window_set_default_size (GTK_WINDOW (page->dialog), 560, 560);

  area = gtk_dialog_get_content_area (GTK_DIALOG (page->dialog));
  gtk_box_pack_start (GTK_BOX (area), page->search, FALSE, FALSE, 0);
  gtk_box_pack_start (GTK_BOX (area), scroller, TRUE, TRUE, 0);
  fill_page (page);
  g_signal_connect (page->search, "search-changed",
                    G_CALLBACK (on_search_changed), page);
  g_signal_connect (page->list, "row-activated", G_CALLBACK (on_row_activated),
                    page);
  g_signal_connect (page->dialog, "response", G_CALLBACK (on_page_response),
                    page);
  gtk_widget_show_all (page->dialog);
}
