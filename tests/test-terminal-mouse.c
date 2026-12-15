/* Exercise actual VTE selection and PTY mouse reports. */
#include "terminal-test-utils.h"

#include <sys/ioctl.h>
#include <sys/wait.h>

#define PCRE2_CODE_UNIT_WIDTH 8
#include <pcre2.h>

#ifdef HAVE_PRIVATE_VTE_SMOOTH_SCROLLING
extern void vte_terminal_set_xfce_smooth_scroll_wheel (VteTerminal *, gboolean, double, guint, guint);
extern void vte_terminal_set_xfce_smooth_scroll_output (VteTerminal *, gboolean, guint, guint, guint);
#endif

static gchar *self;

static gchar *
read_input (Fixture *fixture)
{
  GString *input = g_string_new (NULL);
  gchar buffer[1024];
  ssize_t size;

  settle ();
  while ((size = read (fixture->slave, buffer, sizeof buffer)) > 0)
    g_string_append_len (input, buffer, size);
  g_assert_true (size == -1 && (errno == EAGAIN || errno == EWOULDBLOCK));
  return g_string_free (input, FALSE);
}

static void
mouse_event_at (Fixture *fixture, GdkEventType type, guint button, guint state, double column, double row)
{
  GdkEvent *event = gdk_event_new (type);
  GdkWindow *window = gtk_widget_get_window (fixture->widget);
  GList *children = gdk_window_get_children (window);
  GdkDevice *pointer = gdk_seat_get_pointer (gdk_display_get_default_seat (gdk_window_get_display (window)));
  GtkBorder padding;
  double x, y;

  /* VTE rejects pointer coordinates unless they belong to its input window. */
  for (GList *child = children; child != NULL; child = child->next)
    {
      gpointer owner;
      gdk_window_get_user_data (child->data, &owner);
      if (owner == fixture->widget && gdk_window_is_input_only (child->data))
        {
          window = child->data;
          break;
        }
    }
  g_list_free (children);

  gtk_style_context_get_padding (gtk_widget_get_style_context (fixture->widget), GTK_STATE_FLAG_NORMAL, &padding);
  x = padding.left + column * vte_terminal_get_char_width (fixture->terminal);
  y = padding.top + row * vte_terminal_get_char_height (fixture->terminal);
  event->any.window = g_object_ref (window);
  if (type == GDK_MOTION_NOTIFY)
    {
      event->motion.x = x;
      event->motion.y = y;
      event->motion.state = state;
    }
  else if (type == GDK_SCROLL)
    {
      event->scroll.x = x;
      event->scroll.y = y;
      event->scroll.state = state;
      event->scroll.direction = button;
    }
  else
    {
      event->button.x = x;
      event->button.y = y;
      event->button.button = button;
      event->button.state = state;
    }
  gdk_event_set_device (event, pointer);
  gtk_widget_event (fixture->widget, event);
  gdk_event_free (event);
}

static void
mouse_event (Fixture *fixture, GdkEventType type, guint button, guint state, double column)
{
  mouse_event_at (fixture, type, button, state, column, 0.5);
}

static void
double_click_position (Fixture *fixture, double column, double row)
{
  mouse_event_at (fixture, GDK_BUTTON_PRESS, 1, 0, column, row);
  mouse_event_at (fixture, GDK_BUTTON_RELEASE, 1, GDK_BUTTON1_MASK, column, row);
  mouse_event_at (fixture, GDK_BUTTON_PRESS, 1, 0, column, row);
  mouse_event_at (fixture, GDK_2BUTTON_PRESS, 1, GDK_BUTTON1_MASK, column, row);
  mouse_event_at (fixture, GDK_BUTTON_RELEASE, 1, GDK_BUTTON1_MASK, column, row);
}

static void
double_click_at (Fixture *fixture, gsize offset)
{
  glong columns = vte_terminal_get_column_count (fixture->terminal);
  double_click_position (fixture, offset % columns + 0.1, offset / columns + 0.5);
}

static void
drag (Fixture *fixture, guint modifiers, double start, double end)
{
  mouse_event (fixture, GDK_BUTTON_PRESS, 1, modifiers, start);
  mouse_event (fixture, GDK_MOTION_NOTIFY, 1, modifiers | GDK_BUTTON1_MASK, end);
  mouse_event (fixture, GDK_BUTTON_RELEASE, 1, modifiers | GDK_BUTTON1_MASK, end);
}

static void
assert_selection (Fixture *fixture, const gchar *expected)
{
  gchar *selected = vte_terminal_get_text_selected (fixture->terminal, VTE_FORMAT_TEXT);
  g_assert_cmpstr (selected, ==, expected);
  g_free (selected);
}

static void
local_selection (Fixture *fixture, gconstpointer data G_GNUC_UNUSED)
{
  gchar *input;
  gchar *clipboard;

  drag (fixture, 0, 0.1, 5.1);
  assert_selection (fixture, "alpha");
  input = read_input (fixture);
  g_assert_cmpstr (input, ==, "");
  g_free (input);
  vte_terminal_copy_clipboard_format (fixture->terminal, VTE_FORMAT_TEXT);
  clipboard = gtk_clipboard_wait_for_text (gtk_clipboard_get (GDK_SELECTION_CLIPBOARD));
  g_assert_cmpstr (clipboard, ==, "alpha");
  g_free (clipboard);

  drag (fixture, 0, 11.1, 16.1);
  assert_selection (fixture, "gamma");
}

static void
application_selection (Fixture *fixture, gconstpointer data)
{
  gchar *input;
  guint modifiers = GPOINTER_TO_UINT (data);

  drag (fixture, modifiers, 0.1, 5.1);
  g_assert_false (vte_terminal_get_has_selection (fixture->terminal));
  input = read_input (fixture);
  g_assert_nonnull (strstr (input, "\033[<0;"));
  g_assert_nonnull (strstr (input, "\033[<32;"));
  g_assert_null (strstr (input, "\033[<4;"));
  g_free (input);
}

static void
disabled_preference (Fixture *fixture, gconstpointer data G_GNUC_UNUSED)
{
  g_object_set (fixture->preferences, "misc-prefer-mouse-selection", FALSE, NULL);
  application_selection (fixture, NULL);
}

static void
gesture_lifetime (Fixture *fixture, gconstpointer data G_GNUC_UNUSED)
{
  mouse_event (fixture, GDK_BUTTON_PRESS, 1, 0, 0.1);
  g_object_set (fixture->preferences, "misc-prefer-mouse-selection", FALSE, NULL);
  mouse_event (fixture, GDK_MOTION_NOTIFY, 1, GDK_BUTTON1_MASK | GDK_SHIFT_MASK, 5.1);
  mouse_event (fixture, GDK_BUTTON_RELEASE, 1, GDK_BUTTON1_MASK, 5.1);
  assert_selection (fixture, "alpha");
}

static void
wheel_forwarding (Fixture *fixture, gconstpointer data G_GNUC_UNUSED)
{
  gchar *input;

  drag (fixture, 0, 0.1, 5.1);
  mouse_event (fixture, GDK_SCROLL, 0, 0, 2.1);
  input = read_input (fixture);
  g_assert_nonnull (strstr (input, "\033[<64;"));
  g_assert_null (strstr (input, "\033[<68;"));
  g_free (input);
}

static void
multiple_clicks (Fixture *fixture, gconstpointer data G_GNUC_UNUSED)
{
  mouse_event (fixture, GDK_BUTTON_PRESS, 1, 0, 1.1);
  mouse_event (fixture, GDK_BUTTON_RELEASE, 1, GDK_BUTTON1_MASK, 1.1);
  mouse_event (fixture, GDK_BUTTON_PRESS, 1, 0, 1.1);
  mouse_event (fixture, GDK_2BUTTON_PRESS, 1, GDK_BUTTON1_MASK, 1.1);
  mouse_event (fixture, GDK_BUTTON_RELEASE, 1, GDK_BUTTON1_MASK, 1.1);
  assert_selection (fixture, "alpha");
  mouse_event (fixture, GDK_BUTTON_PRESS, 1, 0, 1.1);
  mouse_event (fixture, GDK_3BUTTON_PRESS, 1, GDK_BUTTON1_MASK, 1.1);
  mouse_event (fixture, GDK_BUTTON_RELEASE, 1, GDK_BUTTON1_MASK, 1.1);
  g_assert_true (vte_terminal_get_has_selection (fixture->terminal));
  gchar *selected = vte_terminal_get_text_selected (fixture->terminal, VTE_FORMAT_TEXT);
  g_assert_true (g_str_has_prefix (selected, "alpha beta gamma delta"));
  g_free (selected);
}

static void
encoded_path_double_click (Fixture *fixture, gconstpointer data G_GNUC_UNUSED)
{
  const gchar *path = "/trash/(agy)qwen-daocloud-dflash2+qwen-r9700-archive-2026-09-14_01-43-17-pid-3543756.4KDLrfow";
  gchar *escaped = g_uri_escape_string (path, "/", FALSE);
  gchar *output = g_strdup_printf ("\033[H\033[2JWARNING: type '\033]8;;file://%s\033\\%s\033]8;;\033\\' to permanently delete it: ", escaped, path);
  const gchar *word_exceptions[] = { NULL, "-./?%&#:_~=@" };
  const gsize offsets[] = { 0, 7, 10, 15, strchr (path, '+') - path, strlen (path) - 1 };
  gchar *input;

  vte_terminal_feed (fixture->terminal, output, -1);
  settle ();
  for (guint i = 0; i < G_N_ELEMENTS (word_exceptions); i++)
    {
      vte_terminal_set_word_char_exceptions (fixture->terminal, word_exceptions[i]);
      for (guint j = 0; j < G_N_ELEMENTS (offsets); j++)
        {
          double_click_at (fixture, strlen ("WARNING: type '") + offsets[j]);
          assert_selection (fixture, path);
          g_assert_cmpstr (vte_terminal_get_word_char_exceptions (fixture->terminal), ==, word_exceptions[i]);
        }
    }
  input = read_input (fixture);
  g_assert_cmpstr (input, ==, "");

  g_free (input);
  g_free (output);
  g_free (escaped);
}

static void
encoded_path_with_regex (Fixture *fixture, gconstpointer data)
{
  GError *error = NULL;
  VteRegex *regex = vte_regex_new_for_match ("qwen[-a-z0-9]+", -1, PCRE2_MULTILINE, &error);

  g_assert_no_error (error);
  g_assert_nonnull (regex);
  g_assert_cmpint (vte_terminal_match_add_regex (fixture->terminal, regex, 0), >=, 0);
  vte_regex_unref (regex);
  encoded_path_double_click (fixture, data);
}

static void
file_link_punctuation (Fixture *fixture, gconstpointer data G_GNUC_UNUSED)
{
  const struct
  {
    const gchar *uri;
    const gchar *label;
  } cases[] = {
    { "file:///tmp/%28agy%29file+name.txt", "/tmp/(agy)file+name.txt" },
    { "file:///tmp/%5Bagy%5Dfile%2Bname.txt", "/tmp/[agy]file+name.txt" },
    { "file:///tmp/(agy)file+name.txt", "/tmp/(agy)file+name.txt" },
    { "file:///tmp/%28agy%29file%2Bname.txt", "file:///tmp/%28agy%29file%2Bname.txt" },
  };

  for (guint i = 0; i < G_N_ELEMENTS (cases); i++)
    {
      gchar *output = g_strdup_printf ("\033[H\033[2J'\033]8;;%s\033\\%s\033]8;;\033\\'", cases[i].uri, cases[i].label);

      vte_terminal_feed (fixture->terminal, output, -1);
      settle ();
      for (gsize j = 0; j < strlen (cases[i].label); j++)
        {
          double_click_at (fixture, j + 1);
          assert_selection (fixture, cases[i].label);
        }
      g_free (output);
    }
}

static void
single_click (Fixture *fixture, gconstpointer data G_GNUC_UNUSED)
{
  gchar *input;

  mouse_event (fixture, GDK_BUTTON_PRESS, 1, 0, 1.1);
  mouse_event (fixture, GDK_BUTTON_RELEASE, 1, GDK_BUTTON1_MASK, 1.1);
  g_assert_false (vte_terminal_get_has_selection (fixture->terminal));
  input = read_input (fixture);
  g_assert_cmpstr (input, ==, "");
  g_free (input);
}

static void
selection_tmux_command (const gchar *binary, const gchar *socket, const gchar *command)
{
  GSubprocess *process = g_subprocess_new (G_SUBPROCESS_FLAGS_NONE, NULL,
                                          binary, "-N", "-S", socket, command, NULL);
  g_assert_nonnull (process);
  g_assert_true (g_subprocess_wait_check (process, NULL, NULL));
  g_object_unref (process);
}

#ifdef HAVE_PRIVATE_VTE_SELECTION_FIX
static void
native_edge_selection_without_history (Fixture *fixture, gconstpointer data)
{
  gboolean down = GPOINTER_TO_UINT (data) != 0;
  glong rows = vte_terminal_get_row_count (fixture->terminal);
  g_autoptr (GString) output = g_string_new ("\033[?1000l\033[?1002l\033[H\033[2J\033[3J");
  for (glong row = 0; row < rows; row++)
    g_string_append (output, row + 1 < rows ? "0123456789 abcdef\r\n" : "0123456789 abcdef");
  vte_terminal_feed (fixture->terminal, output->str, output->len);
  settle ();
  GtkAdjustment *adjustment = gtk_scrollable_get_vadjustment (GTK_SCROLLABLE (fixture->widget));
  gdouble initial = gtk_adjustment_get_value (adjustment);
  GtkClipboard *clipboard = gtk_clipboard_get (GDK_SELECTION_CLIPBOARD);
  gtk_clipboard_set_text (clipboard, "unchanged clipboard", -1);
  gdouble edge = down ? rows - 0.5 : 0.5;
  mouse_event_at (fixture, GDK_BUTTON_PRESS, 1, 0, 8.1, down ? rows - 1.5 : 1.5);
  for (guint i = 0; i < 6; i++)
    {
      glong column = 4 + i % 2;
      g_autofree gchar *expected = down
        ? g_strdup_printf ("89 abcdef\n%.*s", (gint) column, "0123456789 abcdef")
        : g_strdup_printf ("%s\n01234567", "0123456789 abcdef" + column);
      mouse_event_at (fixture, GDK_MOTION_NOTIFY, 1, GDK_BUTTON1_MASK, column + 0.1, edge);
      assert_selection (fixture, expected);
      settle ();
      assert_selection (fixture, expected);
    }
  for (guint i = 0; i < 4; i++)
    settle ();
  assert_selection (fixture, down ? "89 abcdef\n01234" : "56789 abcdef\n01234567");
  mouse_event_at (fixture, GDK_BUTTON_RELEASE, 1, GDK_BUTTON1_MASK, 5.1, edge);
  g_assert_cmpfloat (gtk_adjustment_get_value (adjustment), ==, initial);
  g_autofree gchar *text = gtk_clipboard_wait_for_text (clipboard);
  g_assert_cmpstr (text, ==, "unchanged clipboard");
}

static void
native_edge_selection_at_history_limit (Fixture *fixture, gconstpointer data)
{
  gboolean down = GPOINTER_TO_UINT (data) != 0;
  g_autoptr (GString) output = g_string_new ("\033[?1000l\033[?1002l\033[H\033[2J\033[3J");
  for (guint row = 0; row < 20; row++)
    g_string_append_printf (output, "row-%03u alpha beta gamma%s", row, row < 19 ? "\r\n" : "");
  vte_terminal_feed (fixture->terminal, output->str, output->len);
  settle ();
  GtkAdjustment *adjustment = gtk_scrollable_get_vadjustment (GTK_SCROLLABLE (fixture->widget));
  gdouble lower = gtk_adjustment_get_lower (adjustment);
  gdouble upper = gtk_adjustment_get_upper (adjustment) - gtk_adjustment_get_page_size (adjustment);
  g_assert_cmpfloat (upper, >, lower);
  gtk_adjustment_set_value (adjustment, down ? lower : upper);
  settle ();
  GtkClipboard *clipboard = gtk_clipboard_get (GDK_SELECTION_CLIPBOARD);
  gtk_clipboard_set_text (clipboard, "unchanged clipboard", -1);
  glong rows = vte_terminal_get_row_count (fixture->terminal);
  gdouble edge = down ? rows - 0.5 : 0.5;
  mouse_event_at (fixture, GDK_BUTTON_PRESS, 1, 0, 8.1, down ? rows - 2.5 : 2.5);
  mouse_event_at (fixture, GDK_MOTION_NOTIFY, 1, GDK_BUTTON1_MASK, 4.1, edge);
  gint64 deadline = g_get_monotonic_time () + 3 * G_USEC_PER_SEC;
  gdouble limit = down ? upper : lower;
  while (gtk_adjustment_get_value (adjustment) != limit && g_get_monotonic_time () < deadline)
    settle ();
  g_assert_cmpfloat (gtk_adjustment_get_value (adjustment), ==, limit);
  g_autofree gchar *selected = vte_terminal_get_text_selected (fixture->terminal, VTE_FORMAT_TEXT);
  g_assert_true (down ? g_str_has_suffix (selected, "\nrow-") : g_str_has_prefix (selected, "000 alpha beta gamma\n"));
  for (guint i = 0; i < 4; i++)
    {
      settle ();
      assert_selection (fixture, selected);
    }
  mouse_event_at (fixture, GDK_MOTION_NOTIFY, 1, GDK_BUTTON1_MASK, 5.1, edge);
  g_clear_pointer (&selected, g_free);
  selected = vte_terminal_get_text_selected (fixture->terminal, VTE_FORMAT_TEXT);
  g_assert_true (down ? g_str_has_suffix (selected, "\nrow-0") : g_str_has_prefix (selected, "00 alpha beta gamma\n"));
  mouse_event_at (fixture, GDK_BUTTON_RELEASE, 1, GDK_BUTTON1_MASK, 5.1, edge);
  settle ();
  assert_selection (fixture, selected);
  g_autofree gchar *text = gtk_clipboard_wait_for_text (clipboard);
  g_assert_cmpstr (text, ==, "unchanged clipboard");
}

static void
native_edge_autoscroll (Fixture *fixture, gconstpointer data)
{
  gboolean down = GPOINTER_TO_UINT (data) != 0;
  g_autoptr (GString) history = g_string_new ("\033[H\033[2J");
  for (guint i = 0; i < 120; i++)
    g_string_append_printf (history, "row-%03u alpha beta gamma\r\n", i);
  vte_terminal_feed (fixture->terminal, history->str, history->len);
  settle ();
  GtkAdjustment *adjustment = gtk_scrollable_get_vadjustment (GTK_SCROLLABLE (fixture->widget));
  gtk_adjustment_set_value (adjustment, gtk_adjustment_get_upper (adjustment));
  settle ();
  if (down)
    {
      gtk_adjustment_set_value (adjustment, gtk_adjustment_get_value (adjustment) - 20);
      settle ();
    }
  gdouble start = gtk_adjustment_get_value (adjustment);
  gint direction = down ? 1 : -1;
  gdouble edge_row = down ? vte_terminal_get_row_count (fixture->terminal) - 0.5 : 0.5;
  GtkClipboard *clipboard = gtk_clipboard_get (GDK_SELECTION_CLIPBOARD);
  gtk_clipboard_set_text (clipboard, "unchanged clipboard", -1);
  mouse_event_at (fixture, GDK_BUTTON_PRESS, 1, 0, 4.1, down ? 2.5 : 5.5);
  mouse_event_at (fixture, GDK_MOTION_NOTIFY, 1, GDK_BUTTON1_MASK, 3.1, edge_row);
  gint64 deadline = g_get_monotonic_time () + 2 * G_USEC_PER_SEC;
  while ((gtk_adjustment_get_value (adjustment) - start) * direction <= 0 && g_get_monotonic_time () < deadline)
    settle ();
  g_assert_cmpfloat ((gtk_adjustment_get_value (adjustment) - start) * direction, >, 0);
  gdouble first = gtk_adjustment_get_value (adjustment);
  while ((gtk_adjustment_get_value (adjustment) - first) * direction <= 0 && g_get_monotonic_time () < deadline)
    settle ();
  g_assert_cmpfloat ((gtk_adjustment_get_value (adjustment) - first) * direction, >, 0);
  g_assert_true (vte_terminal_get_has_selection (fixture->terminal));
  /* Cross into the adjacent row. The outer half keeps panning, the
   * inner half stops it, including when the column stays the same. */
  gdouble near = edge_row - direction * 0.7;
  gdouble retreat = edge_row - direction * 1.3;
  mouse_event_at (fixture, GDK_MOTION_NOTIFY, 1, GDK_BUTTON1_MASK, 5.1, near);
  gdouble held = gtk_adjustment_get_value (adjustment);
  for (guint i = 0; i < 3; i++)
    settle ();
  g_assert_cmpfloat ((gtk_adjustment_get_value (adjustment) - held) * direction, >, 0);
  mouse_event_at (fixture, GDK_MOTION_NOTIFY, 1, GDK_BUTTON1_MASK, 5.1, retreat);
  settle ();
  gdouble inside = gtk_adjustment_get_value (adjustment);
  for (guint i = 0; i < 3; i++)
    settle ();
  g_assert_cmpfloat (gtk_adjustment_get_value (adjustment), ==, inside);
  mouse_event_at (fixture, GDK_BUTTON_RELEASE, 1, GDK_BUTTON1_MASK, 5.1, retreat);
  settle ();
  gdouble released = gtk_adjustment_get_value (adjustment);
  for (guint i = 0; i < 3; i++)
    settle ();
  g_assert_cmpfloat (gtk_adjustment_get_value (adjustment), ==, released);
  g_autofree gchar *text = gtk_clipboard_wait_for_text (clipboard);
  g_assert_cmpstr (text, ==, "unchanged clipboard");
}
#endif

static gchar *
selection_tmux_run (const gchar *binary, const gchar *socket, const gchar *const *arguments)
{
  g_autoptr (GPtrArray) argv = g_ptr_array_new ();
  g_ptr_array_add (argv, (gpointer) binary);
  g_ptr_array_add (argv, "-N");
  g_ptr_array_add (argv, "-S");
  g_ptr_array_add (argv, (gpointer) socket);
  for (guint i = 0; arguments[i] != NULL; i++)
    g_ptr_array_add (argv, (gpointer) arguments[i]);
  g_ptr_array_add (argv, NULL);
  g_autoptr (GSubprocess) process = g_subprocess_newv ((const gchar *const *) argv->pdata,
                                                    G_SUBPROCESS_FLAGS_STDOUT_PIPE, NULL);
  gchar *output = NULL;
  g_assert_nonnull (process);
  g_assert_true (g_subprocess_communicate_utf8 (process, NULL, NULL, &output, NULL, NULL));
  g_assert_true (g_subprocess_get_successful (process));
  return output;
}

static void
selection_through_tmux (Fixture *fixture, gconstpointer data)
{
  guint mode = GPOINTER_TO_UINT (data);
  gboolean shared_group = mode == 18 || mode == 19;
  if (shared_group)
    mode = mode == 18 ? 4 : 13;
  gboolean legacy = mode >= 13;
  const gchar *test_binary = g_getenv (legacy ? "TEST_TMUX_LEGACY" : "TEST_TMUX");
  g_autofree gchar *binary = test_binary != NULL ? g_strdup (test_binary)
                            : legacy ? NULL : g_find_program_in_path ("tmux");
  g_autofree gchar *directory = g_dir_make_tmp ("xfce-tmux-selection-XXXXXX", NULL);
  g_autofree gchar *socket = g_build_filename (directory, "server.sock", NULL);
  g_autofree gchar *config = g_build_filename (directory, "tmux.conf", NULL);
  g_autofree gchar *output_file = g_build_filename (directory, "output", NULL);
  g_autofree gchar *input_file = g_build_filename (directory, "input", NULL);
  g_autofree gchar *wrapped = g_strnfill (vte_terminal_get_column_count (fixture->terminal) + 20, 'w');
  g_autofree gchar *payload = g_strdup_printf (
    "\033[H\033[2J'\033]8;;https://example.org/target\033\\Open (archive) + notes\033]8;;\033\\'\r\n"
    "Read 'https://example.org/(archive)/file?q=a+b#anchor'\r\n"
    "words alpha_beta-name.test end\r\n"
    "(\033]8;;https://example.org/unicode\033\\\xe4\xb8\xad" "e\xcc\x81 label\033]8;;\033\\)\r\n"
    "'\033]8;;https://example.org/wrapped\033\\%s\033]8;;\033\\'\r\nSELECTION-READY", wrapped);
  const struct { gdouble column; gdouble row; } clicks[] = {
    { 3.1, 0.5 }, { 12.1, 0.5 }, { 19.1, 1.5 }, { 13.1, 2.5 },
    { 2.1, 3.5 }, { 8.1, 4.5 }, { 3.1, 5.5 },
  };
  g_auto (GStrv) expected = g_new0 (gchar *, G_N_ELEMENTS (clicks) + 1);
  pid_t client;
  gint status;
  gboolean ready = FALSE;

  if (binary == NULL)
    {
      g_test_skip (legacy ? "TEST_TMUX_LEGACY is not set" : "tmux is unavailable");
      remove_test_directory (directory);
      return;
    }
  g_object_set (fixture->preferences, "misc-prefer-mouse-selection", FALSE,
                "misc-highlight-urls", TRUE, NULL);
  vte_terminal_set_word_char_exceptions (fixture->terminal, "-A-Za-z0-9_./?%&#+_~");
  /* Fixture data also enables mouse tracking; the reference is a plain shell. */
  vte_terminal_feed (fixture->terminal, "\033[?1000l\033[?1002l\033[?1003l\033[?1006l", -1);
  vte_terminal_feed (fixture->terminal, payload, -1);
  settle ();
  /* The un-multiplexed widget is the independent oracle for every boundary. */
  for (guint i = 0; i < G_N_ELEMENTS (clicks); i++)
    {
      double_click_position (fixture, clicks[i].column, clicks[i].row);
      expected[i] = vte_terminal_get_text_selected (fixture->terminal, VTE_FORMAT_TEXT);
      g_assert_nonnull (expected[i]);
      g_assert_cmpstr (expected[i], !=, "");
    }
  g_assert_cmpstr (expected[0], ==, "Open (archive) + notes");
  g_assert_cmpstr (expected[2], ==, "https://example.org/(archive)/file?q=a+b#anchor");
  mouse_event_at (fixture, GDK_BUTTON_PRESS, 1, 0, 3.1, 2.5);
  mouse_event_at (fixture, GDK_3BUTTON_PRESS, 1, GDK_BUTTON1_MASK, 3.1, 2.5);
  mouse_event_at (fixture, GDK_BUTTON_RELEASE, 1, GDK_BUTTON1_MASK, 3.1, 2.5);
  g_autofree gchar *expected_line = vte_terminal_get_text_selected (fixture->terminal, VTE_FORMAT_TEXT);
  mouse_event_at (fixture, GDK_BUTTON_PRESS, 1, GDK_CONTROL_MASK, 6.1, 2.5);
  mouse_event_at (fixture, GDK_MOTION_NOTIFY, 1, GDK_CONTROL_MASK | GDK_BUTTON1_MASK, 14.1, 3.5);
  mouse_event_at (fixture, GDK_BUTTON_RELEASE, 1, GDK_CONTROL_MASK | GDK_BUTTON1_MASK, 14.1, 3.5);
  g_autofree gchar *expected_box = vte_terminal_get_text_selected (fixture->terminal, VTE_FORMAT_TEXT);
  vte_terminal_unselect_all (fixture->terminal);
  vte_terminal_feed (fixture->terminal, "\033[H\033[2J", -1);
  settle ();
  g_assert_true (g_file_set_contents (output_file, payload, -1, NULL));
  if (mode >= 4)
    {
      g_autoptr (GString) history = g_string_new (NULL);
      for (guint i = 0; i < 80; i++)
        g_string_append_printf (history, "older row %u\r\n", i);
      g_string_append (history, payload);
      g_assert_true (g_file_set_contents (output_file, history->str, history->len, NULL));
    }
  const gchar *base_config =
    "set -g status off\nset -g mouse on\nset -s set-clipboard off\n"
    "set -as terminal-features ',xterm*:hyperlinks'\n"
    "set -s exit-unattached on\nset -g destroy-unattached on\n";
  g_autofree gchar *settings = g_strconcat (base_config, legacy && mode != 17
    ? "bind -T copy-mode MouseDown1Pane { send -X rectangle-off; send -X clear-selection }\n"
      "bind -T copy-mode MouseDrag1Pane { send -X rectangle-off; send -X begin-selection }\n"
      "bind -T copy-mode C-MouseDown1Pane { send -X clear-selection }\n"
      "bind -T copy-mode C-MouseDrag1Pane { send -X rectangle-on; send -X begin-selection }\n"
      "bind -T copy-mode MouseDragEnd1Pane { send -X stop-selection }\n"
      "bind -T copy-mode C-MouseDragEnd1Pane { send -X stop-selection }\n"
    : "", NULL);
  g_assert_true (g_file_set_contents (config, settings, -1, NULL));
  client = fork ();
  g_assert_cmpint (client, >=, 0);
  if (client == 0)
    {
      if (setsid () < 0 || ioctl (fixture->slave, TIOCSCTTY, 0) < 0)
        _exit (126);
      for (gint fd = 0; fd <= 2; fd++)
        if (dup2 (fixture->slave, fd) < 0)
          _exit (126);
      g_unsetenv ("TMUX");
      g_unsetenv ("TMUX_PANE");
      g_setenv ("TERM", "xterm-256color", TRUE);
      const gchar *pane_mode = mode == 2 || mode == 3 ? "mouse" : "plain";
      if (shared_group)
        execl ("/bin/sh", "sh", "-c", "\"$@\"; exit $?", "tmux-wrapper",
               binary, "-S", socket, "-f", config, "new-session", "-s", "selection-test",
               "--", self, "--selection-pane", output_file, input_file, pane_mode, NULL);
      else
        execl (binary, "tmux", "-S", socket, "-f", config, "new-session", "-s", "selection-test",
               "--", self, "--selection-pane", output_file, input_file, pane_mode, NULL);
      _exit (127);
    }
  gint64 deadline = g_get_monotonic_time () + 5 * G_USEC_PER_SEC;
  do
    {
      g_autofree gchar *text = NULL;
      settle ();
#if VTE_CHECK_VERSION(0, 80, 0)
      text = vte_terminal_get_text_format (fixture->terminal, VTE_FORMAT_TEXT);
#else
      text = vte_terminal_get_text (fixture->terminal, NULL, NULL, NULL);
#endif
      ready = text != NULL && strstr (text, "SELECTION-READY") != NULL
              && g_file_test (input_file, G_FILE_TEST_EXISTS);
    }
  while (!ready && g_get_monotonic_time () < deadline);
  g_assert_true (ready);
  if (shared_group)
    {
      const gchar *clients[] = { "list-clients", "-F", "#{client_pid}", NULL };
      g_autofree gchar *output = selection_tmux_run (binary, socket, clients);
      pid_t attached = g_ascii_strtoll (output, NULL, 10);
      g_assert_cmpint (attached, >, 0);
      g_assert_cmpint (attached, !=, client);
      g_assert_cmpint (getpgid (attached), ==, client);
      g_assert_cmpint (tcgetpgrp (vte_pty_get_fd (vte_terminal_get_pty (fixture->terminal))), ==, client);
    }
  if (mode == 1 || mode == 3)
    {
      selection_tmux_command (binary, socket, "copy-mode");
      settle ();
    }
  GtkClipboard *clipboard = gtk_clipboard_get (GDK_SELECTION_CLIPBOARD);
  gtk_clipboard_set_text (clipboard, "unchanged clipboard", -1);
  for (guint i = 0; i < (mode == 2 ? 1 : G_N_ELEMENTS (clicks)); i++)
    {
      gint64 started = g_get_monotonic_time ();
      g_test_message ("Selection case %u", i);
      double_click_position (fixture, clicks[i].column, clicks[i].row);
      if (mode == 2)
        g_assert_false (vte_terminal_get_has_selection (fixture->terminal));
      else
        {
          /* Check synchronously, before tmux's 300ms click timer can fire. */
          assert_selection (fixture, expected[i]);
          g_assert_cmpint (g_get_monotonic_time () - started, <, 200000);
        }
      g_autofree gchar *text = gtk_clipboard_wait_for_text (clipboard);
      g_assert_cmpstr (text, ==, "unchanged clipboard");
    }
  settle ();
  g_autofree gchar *input = NULL;
  g_assert_true (g_file_get_contents (input_file, &input, NULL, NULL));
  if (mode == 2)
    g_assert_nonnull (strstr (input, "\033[<0;"));
  else
    g_assert_cmpstr (input, ==, "");
  if (mode >= 5 && mode <= 8)
    {
      gboolean down = mode == 6 || mode == 8;
      guint modifiers = mode >= 7 ? GDK_CONTROL_MASK : 0;
      const gchar *offset[] = { "display-message", "-p", "#{scroll_position}", NULL };
      const gchar *active[] = { "display-message", "-p", "#{selection_native}:#{selection_active}", NULL };
      const gchar *buffer[] = { "set-buffer", "unchanged buffer", NULL };
      g_free (selection_tmux_run (binary, socket, buffer));
      if (down)
        {
          const gchar *up[] = { "copy-mode", ";", "send-keys", "-X", "-N", "20", "scroll-up", NULL };
          g_free (selection_tmux_run (binary, socket, up));
          settle ();
        }
      g_autofree gchar *initial = selection_tmux_run (binary, socket, offset);
      glong initial_offset = g_ascii_strtoll (initial, NULL, 10);
      gdouble edge_row = down ? vte_terminal_get_row_count (fixture->terminal) - 0.5 : 0.5;
#ifdef HAVE_PRIVATE_VTE_SMOOTH_SCROLLING
      vte_terminal_set_xfce_smooth_scroll_wheel (fixture->terminal, TRUE, 9.0, 155, 80);
      vte_terminal_set_xfce_smooth_scroll_output (fixture->terminal, TRUE, 70, 70, 20);
#endif
      /* Start over the empty space after the short first line. */
      mouse_event_at (fixture, GDK_BUTTON_PRESS, 1, modifiers, 6.1, 2.5);
      mouse_event_at (fixture, GDK_MOTION_NOTIFY, 1, modifiers | GDK_BUTTON1_MASK,
                      mode == 5 ? 42.1 : 3.1, edge_row);
      deadline = g_get_monotonic_time () + 3 * G_USEC_PER_SEC;
      glong first = 0;
      do
        {
          settle ();
          g_autofree gchar *where = selection_tmux_run (binary, socket, offset);
          first = (g_ascii_strtoll (where, NULL, 10) - initial_offset) * (down ? -1 : 1);
        }
      while (first < 3 && g_get_monotonic_time () < deadline);
      g_assert_cmpint (first, >=, 3);
      g_autofree gchar *state = selection_tmux_run (binary, socket, active);
      g_assert_cmpstr (g_strstrip (state), ==, "1:1");
      const gchar *anchor[] = { "display-message", "-p", down
        ? "#{selection_start_x}:#{selection_start_y}" : "#{selection_end_x}:#{selection_end_y}", NULL };
      g_autofree gchar *fixed = selection_tmux_run (binary, socket, anchor);
      gdouble retreat = 4.5;
#ifdef HAVE_PRIVATE_VTE_SMOOTH_SCROLLING
      /* Sideways motion used to cancel tmux's repeat timer. Also test
       * an inward wobble followed by retreat within the same cell. */
      for (guint i = 0; i < 2; i++)
        {
          gdouble y = edge_row + (down ? -0.7 : 0.7) * i;
          mouse_event_at (fixture, GDK_MOTION_NOTIFY, 1, modifiers | GDK_BUTTON1_MASK, 8.1, y);
          g_autofree gchar *before = selection_tmux_run (binary, socket, offset);
          for (guint j = 0; j < 3; j++)
            settle ();
          g_autofree gchar *after = selection_tmux_run (binary, socket, offset);
          glong delta = g_ascii_strtoll (after, NULL, 10) - g_ascii_strtoll (before, NULL, 10);
          g_assert_cmpint (down ? -delta : delta, >=, 2);
        }
      retreat = edge_row + (down ? -1.3 : 1.3);
#endif
      mouse_event_at (fixture, GDK_MOTION_NOTIFY, 1, modifiers | GDK_BUTTON1_MASK, 8.1, retreat);
      settle ();
      g_autofree gchar *inside = selection_tmux_run (binary, socket, offset);
      for (guint i = 0; i < 3; i++)
        settle ();
      g_autofree gchar *stopped = selection_tmux_run (binary, socket, offset);
      g_assert_cmpstr (inside, ==, stopped);
      mouse_event_at (fixture, GDK_BUTTON_RELEASE, 1, modifiers | GDK_BUTTON1_MASK, 8.1, retreat);
      settle ();
      g_free (state);
      state = selection_tmux_run (binary, socket, active);
      g_assert_cmpstr (g_strstrip (state), ==, "1:0");
      g_autofree gchar *retained_anchor = selection_tmux_run (binary, socket, anchor);
      g_assert_cmpstr (retained_anchor, ==, fixed);
      const gchar *show[] = { "show-buffer", NULL };
      g_autofree gchar *uncopied = selection_tmux_run (binary, socket, show);
      g_assert_cmpstr (uncopied, ==, "unchanged buffer");
      g_autofree gchar *text = gtk_clipboard_wait_for_text (clipboard);
      g_assert_cmpstr (text, ==, "unchanged clipboard");
    }
  if (mode >= 9)
    {
      gboolean down = mode == 10 || mode == 12 || mode == 14 || mode == 16;
      gboolean rectangle = mode == 11 || mode == 12 || mode == 15 || mode == 16;
      guint modifiers = rectangle ? GDK_CONTROL_MASK : 0;
      guint held = modifiers | GDK_BUTTON1_MASK;
      guint direction = down ? GDK_SCROLL_DOWN : GDK_SCROLL_UP;
      const gchar *offset[] = { "display-message", "-p", "#{scroll_position}", NULL };
      const gchar *active[] = { "display-message", "-p",
        "#{selection_native}:#{selection_active}:#{selection_present}", NULL };
      const gchar *anchor[] = { "display-message", "-p", rectangle && !legacy
        ? "#{selection_end_x}:#{selection_end_y}" : "#{selection_start_x}:#{selection_start_y}", NULL };
      const gchar *buffer[] = { "set-buffer", "unchanged buffer", NULL };
      g_free (selection_tmux_run (binary, socket, buffer));
      if (down)
        {
          const gchar *up[] = { "copy-mode", ";", "send-keys", "-X", "-N", "20", "scroll-up", NULL };
          g_free (selection_tmux_run (binary, socket, up));
          settle ();
        }

      gdouble from_x = rectangle ? 14.1 : 6.1, from_y = rectangle ? 3.5 : 2.5;
      gdouble to_x = rectangle ? 6.1 : 14.1, to_y = rectangle ? 2.5 : 3.5;
      mouse_event_at (fixture, GDK_BUTTON_PRESS, 1, modifiers, from_x, from_y);
      mouse_event_at (fixture, GDK_MOTION_NOTIFY, 1, held, to_x, to_y);
      g_autofree gchar *selected = vte_terminal_get_text_selected (fixture->terminal, VTE_FORMAT_TEXT);
      g_assert_nonnull (selected);
      g_assert_cmpstr (selected, !=, "");

      g_autofree gchar *before = selection_tmux_run (binary, socket, offset);
      g_autofree gchar *fixed = NULL;
#ifdef HAVE_PRIVATE_VTE_SMOOTH_SCROLLING
      if (mode == 9)
        {
          const gchar *enable[] = { "set-option", "-g", "@xfce-wheel-integration", "1", NULL };
          g_free (selection_tmux_run (binary, socket, enable));
        }
#endif
      for (guint i = 0; i < 2; i++)
        {
#ifdef HAVE_PRIVATE_VTE_SMOOTH_SCROLLING
          if (mode == 9)
            g_object_set (fixture->preferences, "smooth-scroll-wheel", TRUE,
                          "smooth-scroll-wheel-lines", i == 0 ? 6.0 : 2.5, NULL);
#endif
          /* Scroll events need not carry the pointer button mask. The widget
           * already received the press and has not received its release. */
          mouse_event_at (fixture, GDK_SCROLL, direction, i == 0 ? modifiers : held, to_x, to_y);
          settle ();
#ifdef HAVE_PRIVATE_VTE_SMOOTH_SCROLLING
          if (mode == 9)
            {
              /* The same attached client must see the new step immediately. */
              const gchar *rate[] = { "list-clients", "-F",
                "#{E:##{TMUX_WHEEL_RATE_#{b:client_name}#}}", NULL };
              g_autofree gchar *step = selection_tmux_run (binary, socket, rate);
              g_assert_cmpstr (g_strstrip (step), ==, i == 0 ? "60" : "25");
            }
#endif
          g_autofree gchar *where = selection_tmux_run (binary, socket, offset);
          if (mode == 17)
            {
              g_assert_cmpstr (where, ==, before);
              assert_selection (fixture, selected);
              continue;
            }
          glong delta = g_ascii_strtoll (where, NULL, 10) - g_ascii_strtoll (before, NULL, 10);
          g_assert_cmpint (down ? -delta : delta, >, 0);
          g_free (before);
          before = g_steal_pointer (&where);
          g_autofree gchar *state = selection_tmux_run (binary, socket, active);
          g_assert_cmpstr (g_strstrip (state), ==, legacy ? "0:1:1" : "1:1:1");
          if (fixed == NULL)
            fixed = selection_tmux_run (binary, socket, anchor);
        }

      const gchar *ends[] = { "display-message", "-p",
        "#{selection_start_y}:#{selection_end_y}", NULL };
      mouse_event_at (fixture, GDK_MOTION_NOTIFY, 1, held, to_x + 1, to_y);
      settle ();
      g_autofree gchar *before_motion = selection_tmux_run (binary, socket, ends);
      mouse_event_at (fixture, GDK_MOTION_NOTIFY, 1, held, to_x + 2, to_y + 1);
      settle ();
      if (mode != 17)
        {
          g_autofree gchar *after_motion = selection_tmux_run (binary, socket, ends);
          g_assert_cmpstr (after_motion, !=, before_motion);
        }
      mouse_event_at (fixture, GDK_BUTTON_RELEASE, 1, held, to_x + 2, to_y + 1);
      settle ();
      if (mode == 17)
        g_assert_true (vte_terminal_get_has_selection (fixture->terminal));
      else
        {
          g_autofree gchar *state = selection_tmux_run (binary, socket, active);
          g_assert_cmpstr (g_strstrip (state), ==, legacy ? "0:0:1" : "1:0:1");
          g_autofree gchar *retained = selection_tmux_run (binary, socket, anchor);
          g_assert_cmpstr (retained, ==, fixed);
          mouse_event_at (fixture, GDK_BUTTON_PRESS, 1, 0, 3.1, 2.5);
          mouse_event_at (fixture, GDK_BUTTON_RELEASE, 1, GDK_BUTTON1_MASK, 3.1, 2.5);
          g_autofree gchar *cleared = selection_tmux_run (binary, socket, active);
          g_assert_cmpstr (g_strstrip (cleared), ==, "0:0:0");
        }
      const gchar *show[] = { "show-buffer", NULL };
      g_autofree gchar *uncopied = selection_tmux_run (binary, socket, show);
      g_assert_cmpstr (uncopied, ==, "unchanged buffer");
      g_autofree gchar *text = gtk_clipboard_wait_for_text (clipboard);
      g_assert_cmpstr (text, ==, "unchanged clipboard");
      g_autofree gchar *pane_input = NULL;
      g_assert_true (g_file_get_contents (input_file, &pane_input, NULL, NULL));
      g_assert_cmpstr (pane_input, ==, "");
    }
  for (guint selection = 0; mode == 4 && selection < G_N_ELEMENTS (clicks) + 2; selection++)
    {
      g_test_message ("Retaining selection %u", selection);
      /* A completed native selection must become a history selection before
       * the wheel redraws cells. It must not copy merely because it finished. */
      const gchar *selected;
      if (selection < G_N_ELEMENTS (clicks))
        {
          double_click_position (fixture, clicks[selection].column, clicks[selection].row);
          selected = expected[selection];
        }
      else if (selection == G_N_ELEMENTS (clicks))
        {
          mouse_event_at (fixture, GDK_BUTTON_PRESS, 1, 0, 3.1, 2.5);
          mouse_event_at (fixture, GDK_3BUTTON_PRESS, 1, GDK_BUTTON1_MASK, 3.1, 2.5);
          mouse_event_at (fixture, GDK_BUTTON_RELEASE, 1, GDK_BUTTON1_MASK, 3.1, 2.5);
          selected = expected_line;
        }
      else
        {
          mouse_event_at (fixture, GDK_BUTTON_PRESS, 1, GDK_CONTROL_MASK, 6.1, 2.5);
          mouse_event_at (fixture, GDK_MOTION_NOTIFY, 1, GDK_CONTROL_MASK | GDK_BUTTON1_MASK, 14.1, 3.5);
          mouse_event_at (fixture, GDK_BUTTON_RELEASE, 1, GDK_CONTROL_MASK | GDK_BUTTON1_MASK, 14.1, 3.5);
          selected = expected_box;
        }
      assert_selection (fixture, selected);
      mouse_event (fixture, GDK_SCROLL, 0, 0, 3.1);
      settle ();
      const gchar *state[] = { "display-message", "-p", "#{selection_native}:#{selection_active}", NULL };
      g_autofree gchar *retained = selection_tmux_run (binary, socket, state);
      g_assert_cmpstr (g_strstrip (retained), ==, "1:0");
      const gchar *up[] = { "send-keys", "-X", "-N", "200", "scroll-up", NULL };
      const gchar *down[] = { "send-keys", "-X", "-N", "200", "scroll-down", NULL };
      const gchar *copy[] = { "send-keys", "-X", "copy-selection-no-clear", ";", "show-buffer", NULL };
      for (guint i = 0; i < 2; i++)
        {
          g_free (selection_tmux_run (binary, socket, i == 0 ? up : down));
          /* Match the user's wheel bindings, which request a full repaint. */
          selection_tmux_command (binary, socket, "refresh-client");
          g_autofree gchar *text = gtk_clipboard_wait_for_text (clipboard);
          g_assert_cmpstr (text, ==, "unchanged clipboard");
          g_autofree gchar *copied = selection_tmux_run (binary, socket, copy);
          g_assert_cmpstr (copied, ==, selected);
        }
      deadline = g_get_monotonic_time () + 5 * G_USEC_PER_SEC;
      do
        {
          settle ();
#if VTE_CHECK_VERSION(0, 80, 0)
          g_autofree gchar *screen = vte_terminal_get_text_format (fixture->terminal, VTE_FORMAT_TEXT);
#else
          g_autofree gchar *screen = vte_terminal_get_text (fixture->terminal, NULL, NULL, NULL);
#endif
          ready = g_str_has_prefix (screen, "'Open (archive) + notes'");
        }
      while (!ready && g_get_monotonic_time () < deadline);
      g_assert_true (ready);
      double_click_position (fixture, clicks[0].column, clicks[0].row);
      assert_selection (fixture, expected[0]);
      g_free (retained);
      retained = selection_tmux_run (binary, socket, state);
      g_assert_cmpstr (g_strstrip (retained), ==, "0:0");
    }
  selection_tmux_command (binary, socket, "kill-server");
  g_assert_cmpint (waitpid (client, &status, 0), ==, client);
  remove_test_directory (directory);
}

static void
link_labels_double_click (Fixture *fixture, gconstpointer data G_GNUC_UNUSED)
{
  const gchar *labels[] = {
    "Open (archive) + notes",
    "/tmp/Telegram Backup/(agy)file+name.txt",
    "'quoted label'",
    "x",
  };

  for (guint i = 0; i < G_N_ELEMENTS (labels); i++)
    {
      gchar *output = g_strdup_printf ("\033[H\033[2J'\033]8;;https://example.org/target\033\\%s\033]8;;\033\\'", labels[i]);

      vte_terminal_feed (fixture->terminal, output, -1);
      settle ();
      for (gsize j = 0; j < strlen (labels[i]); j++)
        {
          double_click_at (fixture, j + 1);
          assert_selection (fixture, labels[i]);
        }
      g_free (output);
    }

  gchar *input = read_input (fixture);
  g_assert_cmpstr (input, ==, "");
  g_free (input);
  vte_terminal_copy_clipboard_format (fixture->terminal, VTE_FORMAT_TEXT);
  gchar *clipboard = gtk_clipboard_wait_for_text (gtk_clipboard_get (GDK_SELECTION_CLIPBOARD));
  g_assert_cmpstr (clipboard, ==, "x");
  g_free (clipboard);
}

static void
detected_links_double_click (Fixture *fixture, gconstpointer data G_GNUC_UNUSED)
{
  const struct { const gchar *prefix; const gchar *link; const gchar *suffix; } cases[] = {
    { "Read(", "~/Dev/fsx/README.md", ")" },
    { "WARNING: type ", "'/trash/(agy)qwen-dflash+archive'", " to permanently delete it:" },
    { "WARNING: ", "/trash/(agy)qwen-dflash+archive", " text" },
    { "type ", "'/tmp/Telegram Backup/(agy)file+name.txt'", " now" },
    { "'", "https://example.org/(archive)/file?q=a+b#anchor", "'" },
    { "'", "file:///tmp/path%20with%20spaces/(archive)", "'" },
  };

  g_object_set (fixture->preferences, "misc-highlight-urls", TRUE,
                "misc-auto-detect-file-paths", TRUE, NULL);
  for (guint i = 0; i < G_N_ELEMENTS (cases); i++)
    {
      gchar *output = g_strdup_printf ("\033[H\033[2J%s%s%s", cases[i].prefix, cases[i].link, cases[i].suffix);

      vte_terminal_feed (fixture->terminal, output, -1);
      settle ();
      for (gsize j = 0; j < strlen (cases[i].link); j++)
        {
          double_click_at (fixture, strlen (cases[i].prefix) + j);
          assert_selection (fixture, cases[i].link);
        }
      g_free (output);
    }
}

static void
wrapped_links_double_click (Fixture *fixture, gconstpointer data G_GNUC_UNUSED)
{
  const gchar *label = "/tmp/Telegram Backup/(agy)file+name.txt";
  const gchar *url = "https://example.org/(archive)/file?q=a+b#anchor";
  glong columns = vte_terminal_get_column_count (fixture->terminal);
  gchar *prefix = g_strnfill (columns - 4, ' ');
  gchar *output = g_strdup_printf ("\033[H\033[2J%s\033]8;;file:///tmp/other\033\\%s\033]8;;\033\\ trailing", prefix, label);

  vte_terminal_feed (fixture->terminal, output, -1);
  settle ();
  for (gsize i = 0; i < strlen (label); i++)
    {
      double_click_at (fixture, strlen (prefix) + i);
      assert_selection (fixture, label);
    }
  g_free (output);

  g_object_set (fixture->preferences, "misc-highlight-urls", TRUE, NULL);
  output = g_strdup_printf ("\033[H\033[2J%s%s trailing", prefix, url);
  vte_terminal_feed (fixture->terminal, output, -1);
  settle ();
  for (gsize i = 0; i < strlen (url); i++)
    {
      double_click_at (fixture, strlen (prefix) + i);
      assert_selection (fixture, url);
    }
  g_free (output);
  g_free (prefix);
}

static void
unicode_link_double_click (Fixture *fixture, gconstpointer data G_GNUC_UNUSED)
{
  const gchar *label = "/tmp/caf\303\251-\347\225\214-e\314\201 (notes).txt";
  gchar *output = g_strdup_printf ("\033[H\033[2J'\033]8;;file:///tmp/other\033\\%s\033]8;;\033\\'", label);

  vte_terminal_feed (fixture->terminal, output, -1);
  settle ();
  /* The CJK character occupies two cells; the combining accent occupies none. */
  for (gsize i = 0; i < 26; i++)
    {
      double_click_at (fixture, i + 1);
      assert_selection (fixture, label);
    }
  g_free (output);
}

static void
link_selection_gesture (Fixture *fixture, gconstpointer data G_GNUC_UNUSED)
{
  const gchar *label = "label (with spaces)";
  gchar *output = g_strdup_printf ("\033[H\033[2J\033]8;;https://example.org\033\\%s\033]8;;\033\\ trailing", label);
  gchar *input, *primary;
  glong column, row, initial_row;

  vte_terminal_feed (fixture->terminal, output, -1);
  settle ();
  mouse_event (fixture, GDK_BUTTON_PRESS, 1, 0, 7.1);
  mouse_event (fixture, GDK_BUTTON_RELEASE, 1, GDK_BUTTON1_MASK, 7.1);
  mouse_event (fixture, GDK_BUTTON_PRESS, 1, 0, 7.1);
  mouse_event (fixture, GDK_2BUTTON_PRESS, 1, GDK_BUTTON1_MASK, 7.1);
  mouse_event (fixture, GDK_MOTION_NOTIFY, 1, GDK_BUTTON1_MASK, 7.2);
  assert_selection (fixture, label);
  mouse_event (fixture, GDK_BUTTON_RELEASE, 1, GDK_BUTTON1_MASK, 7.2);
  assert_selection (fixture, label);
  primary = gtk_clipboard_wait_for_text (gtk_clipboard_get (GDK_SELECTION_PRIMARY));
  g_assert_cmpstr (primary, ==, label);
  g_free (primary);

  /* Completing the synthetic selection must not leave PTY reads suspended. */
  vte_terminal_get_cursor_position (fixture->terminal, &column, &initial_row);
  const gchar *cursor_move = "\033[3;4H";
  g_assert_cmpint (write (fixture->slave, cursor_move, strlen (cursor_move)), ==, strlen (cursor_move));
  settle ();
  vte_terminal_get_cursor_position (fixture->terminal, &column, &row);
  g_assert_cmpint (column, ==, 3);
  g_assert_cmpint (row, ==, initial_row + 2);

  mouse_event (fixture, GDK_BUTTON_PRESS, 1, 0, 7.1);
  mouse_event (fixture, GDK_3BUTTON_PRESS, 1, GDK_BUTTON1_MASK, 7.1);
  mouse_event (fixture, GDK_BUTTON_RELEASE, 1, GDK_BUTTON1_MASK, 7.1);
  gchar *selected = vte_terminal_get_text_selected (fixture->terminal, VTE_FORMAT_TEXT);
  g_assert_true (g_str_has_prefix (selected, "label (with spaces) trailing"));
  g_free (selected);
  drag (fixture, 0, 0.1, 5.1);
  assert_selection (fixture, "label");
  input = read_input (fixture);
  g_assert_cmpstr (input, ==, "");
  g_free (input);
  g_free (output);
}

static void
scrolled_link_double_click (Fixture *fixture, gconstpointer data)
{
  const gchar *label = "/tmp/with spaces/(agy)file.txt";
  const gchar *filler = "filler\r\n";
  glong column, link_row;
  GtkAdjustment *adjustment = gtk_scrollable_get_vadjustment (GTK_SCROLLABLE (fixture->widget));
  gdouble unit = 1;

#if VTE_CHECK_VERSION(0, 66, 0)
  vte_terminal_set_scroll_unit_is_pixels (fixture->terminal, data != NULL);
  if (data != NULL)
    unit = vte_terminal_get_char_height (fixture->terminal);
#else
  (void) data;
#endif
  for (guint i = 0; i < 40; i++)
    vte_terminal_feed (fixture->terminal, filler, -1);
  gchar *output = g_strdup_printf ("\033]8;;file:///tmp/other\033\\%s\033]8;;\033\\", label);
  vte_terminal_feed (fixture->terminal, output, -1);
  settle ();
  vte_terminal_get_cursor_position (fixture->terminal, &column, &link_row);
  for (guint i = 0; i < 40; i++)
    vte_terminal_feed (fixture->terminal, "\r\nfiller", -1);
  settle ();
  gtk_adjustment_set_value (adjustment, (link_row - 1.25) * unit);
  settle ();
  double_click_position (fixture, 8.1, 1.75);
  assert_selection (fixture, label);
  double_click_position (fixture, 17.1, 1.75);
  assert_selection (fixture, label);
  g_free (output);
}

static void
default_selection_link (Fixture *fixture, gconstpointer data)
{
  g_object_set (fixture->preferences, "misc-prefer-mouse-selection", FALSE, NULL);
  link_labels_double_click (fixture, data);
}

static void
hyperlink_shortcuts (Fixture *fixture, gconstpointer data G_GNUC_UNUSED)
{
  const guint buttons[] = { 1, 2, 1 };
  const guint modifiers[] = { GDK_CONTROL_MASK, 0, 0 };

  vte_terminal_feed (fixture->terminal,
                     "\033[H\033[2K\033]8;;file:///tmp/xfce-mouse-test.txt\033\\path/to/file\033]8;;\033\\", -1);
  settle ();
  for (guint i = 0; i < G_N_ELEMENTS (buttons); i++)
    {
      gchar *input;

      g_object_set (fixture->preferences,
                    "misc-hyperlink-insert-button", 1u,
                    "misc-hyperlink-insert-modifier", modifiers[i],
                    "misc-hyperlink-insert-middle-click", TRUE,
                    NULL);
      mouse_event (fixture, GDK_BUTTON_PRESS, buttons[i], modifiers[i], 1.1);
      input = read_input (fixture);
      g_assert_cmpstr (input, ==, "/tmp/xfce-mouse-test.txt");
      g_free (input);
      mouse_event (fixture, GDK_BUTTON_RELEASE, buttons[i], modifiers[i], 1.1);
      input = read_input (fixture);
      g_free (input);
    }
}

int
main (int argc, char **argv)
{
  if (argc == 5 && g_strcmp0 (argv[1], "--selection-pane") == 0)
    {
      struct termios attrs;
      g_autofree gchar *output = NULL;
      gchar buffer[1024];
      ssize_t length;
      gint input = open (argv[3], O_WRONLY | O_CREAT | O_APPEND, 0600);
      g_assert_cmpint (input, >=, 0);
      g_assert_cmpint (tcgetattr (STDIN_FILENO, &attrs), ==, 0);
      cfmakeraw (&attrs);
      g_assert_cmpint (tcsetattr (STDIN_FILENO, TCSANOW, &attrs), ==, 0);
      g_assert_true (g_file_get_contents (argv[2], &output, NULL, NULL));
      g_assert_cmpint (write (STDOUT_FILENO, output, strlen (output)), ==, strlen (output));
      if (g_strcmp0 (argv[4], "mouse") == 0)
        g_assert_cmpint (write (STDOUT_FILENO, "\033[?1002h\033[?1006h", 16), ==, 16);
      while ((length = read (STDIN_FILENO, buffer, sizeof buffer)) > 0)
        g_assert_cmpint (write (input, buffer, length), ==, length);
      close (input);
      return 0;
    }
  self = g_file_read_link ("/proc/self/exe", NULL);
  if (g_getenv ("TERMINAL_MOUSE_TEST_SESSION") == NULL)
    return run_isolated (argc, argv);

  g_test_init (&argc, &argv, NULL);
  gtk_init (&argc, &argv);

  g_test_add ("/mouse/selection-and-copy", Fixture, GINT_TO_POINTER (1), setup, local_selection, teardown);
  g_test_add ("/mouse/repeated-selection-without-tracking", Fixture, NULL, setup, local_selection, teardown);
  g_test_add ("/mouse/shift-bypass", Fixture, GUINT_TO_POINTER (GDK_SHIFT_MASK), setup, application_selection, teardown);
  g_test_add ("/mouse/disabled-preference", Fixture, GINT_TO_POINTER (1), setup, disabled_preference, teardown);
  g_test_add ("/mouse/gesture-lifetime", Fixture, GINT_TO_POINTER (1), setup, gesture_lifetime, teardown);
  g_test_add ("/mouse/wheel-forwarding", Fixture, GINT_TO_POINTER (1), setup, wheel_forwarding, teardown);
  g_test_add ("/mouse/multiple-clicks", Fixture, GINT_TO_POINTER (1), setup, multiple_clicks, teardown);
  g_test_add ("/mouse/encoded-path-double-click", Fixture, NULL, setup, encoded_path_double_click, teardown);
  g_test_add ("/mouse/encoded-path-double-click-with-tracking", Fixture, GINT_TO_POINTER (1), setup, encoded_path_double_click, teardown);
  g_test_add ("/mouse/encoded-path-double-click-with-regex", Fixture, NULL, setup, encoded_path_with_regex, teardown);
  g_test_add ("/mouse/file-link-punctuation", Fixture, NULL, setup, file_link_punctuation, teardown);
  g_test_add ("/mouse/link-labels-double-click", Fixture, NULL, setup, link_labels_double_click, teardown);
  g_test_add ("/mouse/link-labels-double-click-with-tracking", Fixture, GINT_TO_POINTER (1), setup, link_labels_double_click, teardown);
  g_test_add ("/mouse/detected-links-double-click", Fixture, NULL, setup, detected_links_double_click, teardown);
  g_test_add ("/mouse/wrapped-links-double-click", Fixture, NULL, setup, wrapped_links_double_click, teardown);
  g_test_add ("/mouse/unicode-link-double-click", Fixture, NULL, setup, unicode_link_double_click, teardown);
  g_test_add ("/mouse/link-selection-gesture", Fixture, GINT_TO_POINTER (1), setup, link_selection_gesture, teardown);
  g_test_add ("/mouse/scrolled-link-double-click", Fixture, NULL, setup, scrolled_link_double_click, teardown);
#if VTE_CHECK_VERSION(0, 66, 0)
  g_test_add ("/mouse/pixel-scrolled-link-double-click", Fixture, GINT_TO_POINTER (1), setup, scrolled_link_double_click, teardown);
#endif
  g_test_add ("/mouse/default-selection-link", Fixture, NULL, setup, default_selection_link, teardown);
  g_test_add ("/mouse/single-click", Fixture, GINT_TO_POINTER (1), setup, single_click, teardown);
  g_test_add ("/mouse/tmux-native-selection", Fixture, NULL, setup, selection_through_tmux, teardown);
  g_test_add ("/mouse/tmux-native-selection-in-copy-mode", Fixture, GUINT_TO_POINTER (1), setup, selection_through_tmux, teardown);
  g_test_add ("/mouse/tmux-native-selection-in-mouse-app-copy-mode", Fixture, GUINT_TO_POINTER (3), setup, selection_through_tmux, teardown);
  g_test_add ("/mouse/tmux-mouse-app-keeps-clicks", Fixture, GUINT_TO_POINTER (2), setup, selection_through_tmux, teardown);
#ifdef HAVE_PRIVATE_VTE_SELECTION_FIX
  g_test_add ("/mouse/tmux-selection-survives-scrolling", Fixture, GUINT_TO_POINTER (4), setup, selection_through_tmux, teardown);
  g_test_add ("/mouse/tmux-edge-drag-autoscroll", Fixture, GUINT_TO_POINTER (5), setup, selection_through_tmux, teardown);
  g_test_add ("/mouse/tmux-bottom-edge-drag-autoscroll", Fixture, GUINT_TO_POINTER (6), setup, selection_through_tmux, teardown);
  g_test_add ("/mouse/tmux-box-edge-drag-autoscroll", Fixture, GUINT_TO_POINTER (7), setup, selection_through_tmux, teardown);
  g_test_add ("/mouse/tmux-box-bottom-edge-drag-autoscroll", Fixture, GUINT_TO_POINTER (8), setup, selection_through_tmux, teardown);
  g_test_add ("/mouse/tmux-drag-scroll-up", Fixture, GUINT_TO_POINTER (9), setup, selection_through_tmux, teardown);
  g_test_add ("/mouse/tmux-drag-scroll-down", Fixture, GUINT_TO_POINTER (10), setup, selection_through_tmux, teardown);
  g_test_add ("/mouse/tmux-box-drag-scroll-up", Fixture, GUINT_TO_POINTER (11), setup, selection_through_tmux, teardown);
  g_test_add ("/mouse/tmux-box-drag-scroll-down", Fixture, GUINT_TO_POINTER (12), setup, selection_through_tmux, teardown);
  g_test_add ("/mouse/tmux-drag-scroll-legacy-server", Fixture, GUINT_TO_POINTER (13), setup, selection_through_tmux, teardown);
  g_test_add ("/mouse/tmux-drag-scroll-down-legacy", Fixture, GUINT_TO_POINTER (14), setup, selection_through_tmux, teardown);
  g_test_add ("/mouse/tmux-box-drag-scroll-up-legacy", Fixture, GUINT_TO_POINTER (15), setup, selection_through_tmux, teardown);
  g_test_add ("/mouse/tmux-box-drag-scroll-down-legacy", Fixture, GUINT_TO_POINTER (16), setup, selection_through_tmux, teardown);
  g_test_add ("/mouse/tmux-drag-no-replay-with-copy-binding", Fixture, GUINT_TO_POINTER (17), setup, selection_through_tmux, teardown);
  g_test_add ("/mouse/tmux-shared-group-selection", Fixture, GUINT_TO_POINTER (18), setup, selection_through_tmux, teardown);
  g_test_add ("/mouse/tmux-shared-group-legacy-drag", Fixture, GUINT_TO_POINTER (19), setup, selection_through_tmux, teardown);
  g_test_add ("/mouse/native-edge-drag-autoscroll", Fixture, NULL, setup, native_edge_autoscroll, teardown);
  g_test_add ("/mouse/native-bottom-edge-drag-autoscroll", Fixture, GUINT_TO_POINTER (1), setup, native_edge_autoscroll, teardown);
  g_test_add ("/mouse/native-top-edge-without-history", Fixture, NULL, setup, native_edge_selection_without_history, teardown);
  g_test_add ("/mouse/native-bottom-edge-without-history", Fixture, GUINT_TO_POINTER (1), setup, native_edge_selection_without_history, teardown);
  g_test_add ("/mouse/native-top-edge-history-limit", Fixture, NULL, setup, native_edge_selection_at_history_limit, teardown);
  g_test_add ("/mouse/native-bottom-edge-history-limit", Fixture, GUINT_TO_POINTER (1), setup, native_edge_selection_at_history_limit, teardown);
#endif
  g_test_add ("/mouse/hyperlink-shortcuts", Fixture, GINT_TO_POINTER (1), setup, hyperlink_shortcuts, teardown);
  return g_test_run ();
}
