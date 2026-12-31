/* Real widget + isolated tmux, with harmless desktop/file-manager recorders. */
#define _GNU_SOURCE
#include <signal.h>
#include <sys/ioctl.h>
#include <sys/wait.h>

#include "terminal/terminal-tmux.h"

#include "terminal-test-utils.h"

static gchar *self;

static const gchar *
listing_prefix (const gchar *kind)
{
  if (strstr (kind, "tree") != NULL)
    return " 338.7M \u2502   \u251c\u2500\u2500 ";
  if (strstr (kind, "twig") != NULL)
    return " 4.0K ";
  return "drwxr-xr-x 6.1G lewis 8 Sep 01:27 ";
}

static gboolean
wait_for_text (VteTerminal *terminal, const gchar *expected)
{
  gint64 deadline = g_get_monotonic_time () + 5 * G_USEC_PER_SEC;
  do
    {
      gchar *text;
      gboolean found;
      settle ();
#if VTE_CHECK_VERSION(0, 80, 0)
      text = vte_terminal_get_text_format (terminal, VTE_FORMAT_TEXT);
#else
      text = vte_terminal_get_text (terminal, NULL, NULL, NULL);
#endif
      found = text != NULL && strstr (text, expected) != NULL;
      g_free (text);
      if (found)
        return TRUE;
    }
  while (g_get_monotonic_time () < deadline);
  return FALSE;
}

static GdkEvent *
pointer_event_at (Fixture *fixture, GdkEventType type, guint modifiers, gdouble column, gdouble row)
{
  GdkEvent *event = gdk_event_new (type);
  GdkWindow *window = gtk_widget_get_window (fixture->widget);
  GList *children = gdk_window_get_children (window);
  GtkBorder padding;
  GdkDevice *pointer = gdk_seat_get_pointer (gdk_display_get_default_seat (gdk_window_get_display (window)));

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
  event->any.window = g_object_ref (window);
  if (type == GDK_ENTER_NOTIFY)
    {
      event->crossing.x = padding.left + column * vte_terminal_get_char_width (fixture->terminal);
      event->crossing.y = padding.top + row * vte_terminal_get_char_height (fixture->terminal);
      event->crossing.state = modifiers;
      event->crossing.mode = GDK_CROSSING_NORMAL;
      event->crossing.detail = GDK_NOTIFY_NONLINEAR;
    }
  else if (type == GDK_MOTION_NOTIFY)
    {
      event->motion.x = padding.left + column * vte_terminal_get_char_width (fixture->terminal);
      event->motion.y = padding.top + row * vte_terminal_get_char_height (fixture->terminal);
      event->motion.state = modifiers;
    }
  else
    {
      event->button.button = 1;
      event->button.state = modifiers;
      event->button.x = padding.left + column * vte_terminal_get_char_width (fixture->terminal);
      event->button.y = padding.top + row * vte_terminal_get_char_height (fixture->terminal);
    }
  gdk_event_set_device (event, pointer);
  return event;
}

static void
click_position (Fixture *fixture, guint modifiers, gdouble column, gdouble row, GdkEventType press)
{
  for (guint release = 0; release < 2; release++)
    {
      GdkEvent *event = pointer_event_at (fixture, release ? GDK_BUTTON_RELEASE : GDK_BUTTON_PRESS,
                                         modifiers | (release ? GDK_BUTTON1_MASK : 0), column, row);
      if (!release && press != GDK_BUTTON_PRESS)
        {
          gtk_widget_event (fixture->widget, event);
          event->type = press;
          event->button.state |= GDK_BUTTON1_MASK;
        }
      gtk_widget_event (fixture->widget, event);
      gdk_event_free (event);
    }
}

static void
click_at (Fixture *fixture, guint modifiers, gdouble column, GdkEventType press)
{
  click_position (fixture, modifiers, column, 0.5, press);
}

static void
expect_open (const gchar *log, const gchar *expected)
{
  gchar *actual = NULL;
  gint64 deadline = g_get_monotonic_time () + 3 * G_USEC_PER_SEC;
  do
    {
      g_clear_pointer (&actual, g_free);
      g_file_get_contents (log, &actual, NULL, NULL);
      if (g_strcmp0 (actual, expected) == 0)
        break;
      settle ();
    }
  while (g_get_monotonic_time () < deadline);
  g_assert_cmpstr (actual, ==, expected);
  g_free (actual);
}

static void
check_listing_boundaries (Fixture *fixture, const gchar *kind, const gchar *pane)
{
  gboolean osc8 = strstr (kind, "osc8") != NULL;
  gboolean uri_label = strstr (kind, "uri") != NULL;
  gdouble link_column = g_utf8_strlen (listing_prefix (kind), -1) + 3.5;
  gchar *directory = g_build_filename (pane, ".debug", NULL);
  gchar *uri = g_filename_to_uri (directory, NULL, NULL);
  gchar *display = uri_label ? g_strconcat (uri, "/", NULL) : g_strdup (".debug/");

  for (guint step = 0; step < 3; step++)
    {
      /* Check metadata both before and after hovering the preceding link. */
      gboolean on_link = step == 1;
      GdkEvent *event = pointer_event_at (fixture, GDK_ENTER_NOTIFY, 0,
                                         on_link ? link_column : 3.5,
                                         on_link ? 0.5 : 1.5);
      gint tag;
      gchar *match;

      gtk_widget_event (fixture->widget, event);
      gdk_event_free (event);
      event = pointer_event_at (fixture, GDK_BUTTON_PRESS, 0,
                                 on_link ? link_column : 3.5,
                                 on_link ? 0.5 : 1.5);
      match = on_link && osc8 ? vte_terminal_hyperlink_check_event (fixture->terminal, event)
                             : vte_terminal_match_check_event (fixture->terminal, event, &tag);
      g_assert_cmpstr (match, ==, on_link ? (osc8 ? uri : display) : NULL);
      g_free (match);
      if (!on_link)
        {
          match = vte_terminal_hyperlink_check_event (fixture->terminal, event);
          g_assert_null (match);
        }
      gdk_event_free (event);
    }

  click_position (fixture, 0, link_column, 0.5, GDK_2BUTTON_PRESS);
  gchar *selection = vte_terminal_get_text_selected (fixture->terminal, VTE_FORMAT_TEXT);
  g_assert_cmpstr (selection, ==, display);
  vte_terminal_unselect_all (fixture->terminal);
  g_free (selection);
  g_free (display);
  g_free (uri);
  g_free (directory);
}

static const gchar *
wrapped_spaced_path (const gchar *kind)
{
  if (g_strcmp0 (kind, "wrapped-spaced-directory") == 0)
    return "Music/Album Covers";
  if (g_strcmp0 (kind, "wrapped-spaced-file") == 0)
    return "Music/Album Covers/Cover sources.tsv";
  return NULL;
}

static gchar *
hover_match (Fixture *fixture, gdouble column, gdouble row)
{
  GdkEvent *event = pointer_event_at (fixture, GDK_ENTER_NOTIFY, 0, column, row);
  gtk_widget_event (fixture->widget, event);
  gdk_event_free (event);
  event = pointer_event_at (fixture, GDK_BUTTON_PRESS, 0, column, row);
  gchar *match = vte_terminal_match_check_event (fixture->terminal, event, NULL);
  gdk_event_free (event);
  return match;
}

static gchar *
tmux_edge_head (gint columns)
{
  return g_strdup_printf ("releases/%0*d", columns - (int) strlen ("releases/"), 1);
}

static gchar *
check_edge_path (Fixture *fixture, gdouble column, gdouble row)
{
  g_autofree gchar *left = g_strdup_printf ("~/releases-%u/f54d945a888a9f5098c6", g_random_int ());
  const gchar *right = "d27162918b9350c3bc6fe28f184c5a9c6e530ea8b635/prompts/context.txt";
  g_autofree gchar *relative = g_strconcat (left + 2, right, NULL);
  gchar *target = g_build_filename (g_get_home_dir (), relative, NULL);
  g_autofree gchar *directory = g_path_get_dirname (target);
  g_autofree gchar *expected = g_strconcat (left, "\n", right, NULL);
  g_autofree gchar *continuous = g_strconcat (left, right, NULL);
  gint padding = vte_terminal_get_column_count (fixture->terminal) - strlen (left);
  g_assert_cmpint (padding, >, 1);
  g_assert_cmpint (g_mkdir_with_parents (directory, 0700), ==, 0);
  enum { MISSING, SHORT, SOFT, SPLIT, SHORT_AGAIN, SPLIT_AGAIN };
  for (gint trial = MISSING; trial <= SPLIT_AGAIN; trial++)
    {
      /* Neither a nonexistent target nor a short first row is a continuation. */
      gboolean short_row = trial == SHORT || trial == SHORT_AGAIN;
      if (trial == SHORT)
        g_assert_true (g_file_set_contents (target, "context\n", -1, NULL));
      g_autofree gchar *output = g_strdup_printf ("\033[H\033[2J%*s%s%s%s,\r\n~/other.txt",
                                                 padding - short_row, "", left, trial == SOFT ? "" : "\r\n", right);
      vte_terminal_feed (fixture->terminal, output, -1);
      settle ();
      g_autofree gchar *match = hover_match (fixture, column, row);
      if (trial == SOFT)
        g_assert_cmpstr (match, ==, continuous);
      else if (trial == MISSING || short_row)
        g_assert_cmpstr (match, !=, expected);
      else
        {
          g_assert_cmpstr (match, ==, expected);
          g_free (hover_match (fixture, 3.5, 2.5));
          g_autofree gchar *again = hover_match (fixture, column, row);
          g_assert_cmpstr (again, ==, expected);
        }
    }
  return target;
}

static void
links_through_tmux (Fixture *fixture, gconstpointer data)
{
  const gchar *kind = data;
  gchar *root = g_dir_make_tmp ("xfce-tmux-links-XXXXXX", NULL);
  gchar *socket = g_build_filename (root, "server.sock", NULL);
  gchar *pane = g_build_filename (root, "pane", NULL);
  gchar *exports = g_build_filename (pane, "exports", NULL);
  gchar *parenthesized = g_build_filename (exports, "EXACT_ITEM_COUNT.html", NULL);
  gchar *html = g_build_filename (exports, "VOLUME.html", NULL);
  gchar *hash_filename = g_build_filename (exports, "VOLUME.html#combination_922", NULL);
  gchar *target = g_build_filename (pane, "link file.txt", NULL);
  gboolean literal_line_reference = g_strcmp0 (kind, "literal-line-reference-native") == 0;
  gchar *plain = g_build_filename (pane, literal_line_reference ? "source.txt:46:2" : "source.txt", NULL);
  gboolean pi = g_str_has_prefix (kind, "pi-");
  gboolean editor = g_str_has_prefix (kind, "editor-");
  gboolean wrapper = g_str_has_prefix (kind, "pi-wrapper") || g_str_has_prefix (kind, "editor-wrapper");
  gboolean background = g_strcmp0 (kind, "pi-background-denied") == 0
                        || g_strcmp0 (kind, "editor-background") == 0;
  gboolean argument = g_strcmp0 (kind, "pi-argument-denied") == 0;
  gboolean other_pane = g_strcmp0 (kind, "pi-other-pane-denied") == 0;
  gboolean inactive_editor = g_strcmp0 (kind, "editor-other-pane") == 0;
  gboolean osc8 = g_strcmp0 (kind, "osc8") == 0 || g_strcmp0 (kind, "editor-osc8") == 0;
  gboolean denied = g_strcmp0 (kind, "denied") == 0 || g_str_has_suffix (kind, "-denied")
                    || (editor && !background && !inactive_editor && !osc8
                        && g_strcmp0 (kind, "editor-disabled") != 0);
  const gchar *name = pi ? "pi" : "codex";
  if (editor && !background && !inactive_editor)
    name = g_strcmp0 (kind, "editor-vim") == 0 ? "vim"
           : g_strcmp0 (kind, "editor-nvim") == 0 ? "nvim"
           : g_strcmp0 (kind, "editor-emacs") == 0 ? "emacs" : "nano";
  gchar *program = g_build_filename (root, name, NULL);
  gchar *other = g_build_filename (root, "nano", NULL);
  gchar *background_ready = g_build_filename (root, "background-ready", NULL);
  gchar *manager = g_build_filename (root, "link-manager", NULL);
  gchar *log = g_build_filename (root, "opened", NULL);
  gchar *quoted_self = g_shell_quote (self);
  gchar *command = g_strconcat (quoted_self, " --record-open", NULL);
  gchar *uri, *expected, *parent_uri, *escaped;
  const gchar *selected_path;
  gboolean has_fragment = strstr (kind, "fragment") != NULL;
  gboolean literal_hash = strstr (kind, "hash-filename") != NULL;
  gboolean selected = g_strcmp0 (kind, "selected-fragment") == 0;
  gboolean wrapped = g_str_has_prefix (kind, "wrapped-");
  gboolean edge = g_str_has_prefix (kind, "edge-");
  gboolean padded = g_strcmp0 (kind, "wrapped-padded-native") == 0;
  gboolean line_reference = g_str_has_suffix (kind, "line-reference-native");
  const gchar *spaced_path = wrapped_spaced_path (kind);
  gboolean hyphen = g_str_has_prefix (kind, "wrapped-hyphen-");
  gboolean hyphen_top = g_strcmp0 (kind, "wrapped-hyphen-top") == 0;
  gboolean native = g_strcmp0 (kind, "wrapped-native") == 0
                    || padded || line_reference
                    || spaced_path != NULL || g_strcmp0 (kind, "missing-spaced-denied") == 0
                    || g_strcmp0 (kind, "wrapped-hyphen-native") == 0
                    || g_strcmp0 (kind, "pi-wrapper-native") == 0
                    || g_strcmp0 (kind, "editor-wrapper-native") == 0;
  gboolean separate = g_strcmp0 (kind, "wrapped-separate") == 0;
  gboolean wrapped_osc8 = g_strcmp0 (kind, "wrapped-osc8") == 0;
  gboolean listing = g_str_has_prefix (kind, "listing-");
  if ((listing || edge) && g_str_has_suffix (kind, "-native"))
    native = TRUE;
  gdouble click_column = pi ? 10.5 : hyphen_top ? 113.5 : wrapped ? separate ? 58.5 : 8.5 : selected ? 55.5 : 3.5;
  gdouble click_row = wrapped && !hyphen_top ? 1.5 : 0.5;
  if (spaced_path != NULL)
    click_column = 13.5;
  if (line_reference)
    click_column = strlen ("(./source.txt:46:") + 0.5;
  if (listing)
    {
      click_column = g_utf8_strlen (listing_prefix (kind), -1) + 3.5;
      click_row = 1.5;
    }
  GAppInfo *handler;
  GError *error = NULL;
  pid_t child;
  pid_t background_child = 0;
  const gchar *allowlist = pi ? "pi" : "codex";
  const gchar *excluded_apps = g_value_get_string (g_param_spec_get_default_value (
    g_object_class_find_property (G_OBJECT_GET_CLASS (fixture->preferences), "misc-auto-detect-file-path-excluded-apps")));

  if (g_strcmp0 (kind, "pi-default") == 0 || editor)
    allowlist = g_value_get_string (g_param_spec_get_default_value (
      g_object_class_find_property (G_OBJECT_GET_CLASS (fixture->preferences), "misc-auto-detect-file-path-apps")));
  else if (g_strcmp0 (kind, "denied") == 0 || g_strcmp0 (kind, "pi-wrapper-denied") == 0)
    allowlist = "not-allowed";
  if (g_strcmp0 (kind, "pi-background-denied") == 0 || argument || other_pane
      || g_strcmp0 (kind, "editor-disabled") == 0)
    excluded_apps = "";

  g_assert_nonnull (g_getenv ("TEST_TMUX"));
  g_assert_cmpint (g_mkdir (pane, 0700), ==, 0);
  g_assert_cmpint (g_mkdir (exports, 0700), ==, 0);
  g_assert_true (g_file_set_contents (parenthesized, "<!doctype html>\n", -1, NULL));
  g_assert_true (g_file_set_contents (html, "<!doctype html><div id='combination_922'>test</div>\n", -1, NULL));
  if (literal_hash)
    g_assert_true (g_file_set_contents (hash_filename, "<!doctype html>literal hash filename\n", -1, NULL));
  g_assert_true (g_file_set_contents (target, "file for hyperlink test\n", -1, NULL));
  g_assert_true (g_file_set_contents (plain, "file for plain path test\n", -1, NULL));
  if (literal_line_reference)
    {
      gchar *base_path = g_build_filename (pane, "source.txt", NULL);
      g_assert_true (g_file_set_contents (base_path, "a different file\n", -1, NULL));
      g_free (base_path);
    }
  g_assert_cmpint (symlink (self, program), ==, 0);
  if (g_strcmp0 (program, other) != 0)
    g_assert_cmpint (symlink (self, other), ==, 0);
  g_assert_cmpint (symlink (self, manager), ==, 0);
  g_setenv ("LINK_OPEN_LOG", log, TRUE);
  g_setenv ("LINK_OTHER_PANE_READY", background_ready, TRUE);
  handler = g_app_info_create_from_commandline (command, "Hyperlink test recorder",
                                                G_APP_INFO_CREATE_SUPPORTS_URIS, &error);
  g_assert_no_error (error);
  g_assert_true (g_app_info_set_as_default_for_type (handler, "text/plain", &error));
  g_assert_no_error (error);
  g_assert_true (g_app_info_set_as_default_for_type (handler, "text/html", &error));
  g_assert_no_error (error);
  g_assert_true (g_app_info_set_as_default_for_type (handler, "application/json", &error));
  g_assert_no_error (error);
  g_assert_true (g_app_info_set_as_default_for_type (handler, "application/vnd.sqlite3", &error));
  g_assert_no_error (error);
  if (spaced_path != NULL)
    {
      g_assert_true (g_app_info_set_as_default_for_type (handler, "inode/directory", &error));
      g_assert_no_error (error);
      g_assert_true (g_app_info_set_as_default_for_type (handler, "text/tab-separated-values", &error));
      g_assert_no_error (error);
    }
  g_object_set (fixture->preferences,
                "misc-prefer-mouse-selection", listing,
                "misc-highlight-urls", TRUE,
                "misc-auto-detect-file-paths", TRUE,
                "misc-auto-detect-file-path-apps", allowlist,
                "misc-auto-detect-file-path-excluded-apps", excluded_apps,
                "misc-hyperlink-open-button", 1u,
                "misc-hyperlink-open-modifier", (guint) GDK_CONTROL_MASK,
                "misc-hyperlink-file-manager", manager,
                NULL);

  if (wrapped || listing || edge)
    {
      gtk_window_resize (GTK_WINDOW (fixture->window), 1600, 240);
      settle ();
    }

  if (background)
    {
      background_child = fork ();
      g_assert_cmpint (background_child, >=, 0);
      if (background_child == 0)
        {
          if (setsid () < 0)
            _exit (126);
          execl (editor ? other : program, editor ? "nano" : "pi", "--wait", background_ready, NULL);
          _exit (127);
        }
      gint64 deadline = g_get_monotonic_time () + 3 * G_USEC_PER_SEC;
      while (!g_file_test (background_ready, G_FILE_TEST_EXISTS)
             && g_get_monotonic_time () < deadline)
        settle ();
      g_assert_true (g_file_test (background_ready, G_FILE_TEST_EXISTS));
    }

  child = fork ();
  g_assert_cmpint (child, >=, 0);
  if (child == 0)
    {
      if (setsid () < 0 || ioctl (fixture->slave, TIOCSCTTY, 0) < 0 || chdir (root) < 0)
        _exit (126);
      for (int fd = 0; fd <= 2; fd++)
        if (dup2 (fixture->slave, fd) < 0)
          _exit (126);
      if (native)
        {
          /* Unlike tmux, the raw emitter does not reset inherited PTY flags. */
          if (fcntl (0, F_SETFL, fcntl (0, F_GETFL) & ~O_NONBLOCK) < 0)
            _exit (126);
          if (wrapper)
            {
              if (chdir (pane) < 0)
                _exit (126);
              execl ("/bin/bash", "bash", "--noprofile", "--norc", "-c", "exec 3<&0; \"$@\" <&3 & wait",
                     "bash", program, "--emit-links", pane, kind, NULL);
              _exit (127);
            }
          execl (program, "codex", "--emit-links", pane, kind, NULL);
          _exit (127);
        }
      if (wrapper)
        {
          execl (g_getenv ("TEST_TMUX"), "tmux", "-S", socket,
                 "new-session", "-A", "-s", "links", "--",
                 "/bin/bash", "--noprofile", "--norc", "-c", "cd -- \"$1\" || exit; shift; exec 3<&0; \"$@\" <&3 & wait",
                 "bash", pane, program, "--emit-links", pane, kind, NULL);
          _exit (127);
        }
      execl (g_getenv ("TEST_TMUX"), "tmux", "-S", socket,
             "new-session", "-A", "-s", "links", "--",
             (background && pi) || argument ? other : program, "--emit-links", pane, kind,
             argument ? "pi" : NULL, NULL);
      _exit (127);
    }
  g_assert_true (wait_for_text (fixture->terminal, "LINK-READY"));
  if (listing)
    check_listing_boundaries (fixture, kind, pane);
  if (wrapper)
    {
      pid_t group = native ? tcgetpgrp (vte_pty_get_fd (vte_terminal_get_pty (fixture->terminal)))
                           : terminal_tmux_pane_foreground_pid (child);
      gchar *path = g_strdup_printf ("/proc/%d/comm", (gint) group);
      gchar *comm = NULL;
      g_assert_true (g_file_get_contents (path, &comm, NULL, NULL));
      g_assert_cmpstr (g_strchomp (comm), ==, "bash");
      g_free (comm);
      g_free (path);
    }
  if (other_pane)
    {
      gchar *args[] = { (gchar *) g_getenv ("TEST_TMUX"), "-N", "-S", socket, "new-window", "-t", "links",
                        other, "--emit-links", pane, "pi-inactive", NULL };
      gint status;
      g_assert_true (g_spawn_sync (NULL, args, NULL, 0, NULL, NULL, NULL, NULL, &status, NULL));
      g_assert_true (WIFEXITED (status));
      g_assert_cmpint (WEXITSTATUS (status), ==, 0);
      g_assert_true (wait_for_text (fixture->terminal, "OTHER-PANE-READY"));
    }
  if (inactive_editor)
    {
      gchar *args[] = { (gchar *) g_getenv ("TEST_TMUX"), "-N", "-S", socket, "new-window", "-d", "-t", "links",
                        other, "--emit-links", pane, "editor-inactive", NULL };
      gint status;
      g_assert_true (g_spawn_sync (NULL, args, NULL, 0, NULL, NULL, NULL, NULL, &status, NULL));
      g_assert_true (WIFEXITED (status));
      g_assert_cmpint (WEXITSTATUS (status), ==, 0);
      gint64 deadline = g_get_monotonic_time () + 3 * G_USEC_PER_SEC;
      while (!g_file_test (background_ready, G_FILE_TEST_EXISTS)
             && g_get_monotonic_time () < deadline)
        settle ();
      g_assert_true (g_file_test (background_ready, G_FILE_TEST_EXISTS));
    }
  if (pi)
    {
      GdkEvent *event = pointer_event_at (fixture, GDK_BUTTON_PRESS, 0, click_column, click_row);
      gint tag;
      gchar *match = vte_terminal_match_check_event (fixture->terminal, event, &tag);
      g_assert_nonnull (match);
      g_assert_nonnull (strstr (match, "beauty_terms.db"));
      g_free (match);
      gdk_event_free (event);
      if (background)
        g_assert_cmpint (getpgid (background_child), !=, terminal_tmux_pane_foreground_pid (child));
    }
  if ((wrapped && !g_str_has_suffix (kind, "-click")) || line_reference)
    {
      gboolean motion = g_strcmp0 (kind, "wrapped-motion") == 0;
      GdkEvent *event = pointer_event_at (fixture, GDK_ENTER_NOTIFY, 0,
                                         motion ? 150.5 : click_column, motion ? 3.5 : click_row);
      gchar *match;
      gchar *full_path = hyphen ? g_strdup ("artifacts/anatomy-\n  tree-toggle-audit/verification-summary.json")
                               : line_reference ? g_strdup ("./source.txt:46:2")
                               : spaced_path != NULL ? g_strdup_printf ("%s/\n%s", pane, spaced_path)
                               : g_strdup_printf ("%s/%s\n    database/telegram_backup.fragments-v7.txt", pane, padded ? " " : "");
      gint tag;

      /* No preceding query or hover over row zero may prime VTE's match cache. */
      gtk_widget_event (fixture->widget, event);
      gdk_event_free (event);
      if (motion)
        {
          event = pointer_event_at (fixture, GDK_MOTION_NOTIFY, 0, click_column, click_row);
          gtk_widget_event (fixture->widget, event);
          gdk_event_free (event);
        }
      event = pointer_event_at (fixture, GDK_BUTTON_PRESS, 0, click_column, click_row);
      match = wrapped_osc8 ? vte_terminal_hyperlink_check_event (fixture->terminal, event)
                          : vte_terminal_match_check_event (fixture->terminal, event, &tag);
      g_test_message ("bottom-first match: %s", match != NULL ? match : "(none)");
      if (separate || wrapped_osc8)
        {
          g_free (full_path);
          full_path = wrapped_osc8 ? g_filename_to_uri (plain, NULL, NULL) : g_strdup ("./source.txt");
        }
      g_assert_cmpstr (match, ==, full_path);
      g_free (full_path);
      g_free (match);
      gdk_event_free (event);
    }
  if (selected)
    {
      g_object_set (fixture->preferences, "misc-highlight-urls", FALSE,
                    "misc-prefer-mouse-selection", TRUE, NULL);
      vte_terminal_set_word_char_exceptions (fixture->terminal, "-./#_");
      click_at (fixture, 0, 3.5, GDK_BUTTON_PRESS);
      click_at (fixture, 0, 3.5, GDK_2BUTTON_PRESS);
      gchar *text = vte_terminal_get_text_selected (fixture->terminal, VTE_FORMAT_TEXT);
      g_assert_cmpstr (text, ==, "exports/VOLUME.html#combination_922");
      g_free (text);
    }
  if (g_strcmp0 (kind, "timeout") == 0)
    {
      gchar *args[] = { (gchar *) g_getenv ("TEST_TMUX"), "-N", "-S", socket,
                        "display-message", "-p", "#{pid}", NULL };
      gchar *output = NULL;
      pid_t server, foreground;
      gint64 started, elapsed;
      g_assert_true (g_spawn_sync (NULL, args, NULL, 0, NULL, NULL, &output, NULL, NULL, NULL));
      server = (pid_t) g_ascii_strtoll (output, NULL, 10);
      g_free (output);
      g_assert_cmpint (server, >, 0);
      g_assert_cmpint (terminal_tmux_pane_foreground_pid (child), >, 0);
      g_assert_cmpint (kill (server, SIGSTOP), ==, 0);
      started = g_get_monotonic_time ();
      foreground = terminal_tmux_pane_foreground_pid (child);
      elapsed = g_get_monotonic_time () - started;
      /* Resume the test-owned server even if an assertion below fails. */
      kill (server, SIGCONT);
      g_assert_cmpint (foreground, ==, 0);
      g_assert_cmpint (elapsed, <, G_USEC_PER_SEC);
    }
  selected_path = has_fragment ? html : literal_hash ? hash_filename
                  : osc8 ? target
                  : g_strcmp0 (kind, "parenthesized") == 0 ? parenthesized : plain;
  gchar *database = pi ? g_build_filename (pane, "beauty_terms.db", NULL) : NULL;
  if (pi)
    selected_path = database;
  gchar *wrapped_target = wrapped ? g_build_filename (pane, "database", "telegram_backup.fragments-v7.txt", NULL) : NULL;
  if (hyphen || spaced_path != NULL)
    {
      g_free (wrapped_target);
      wrapped_target = hyphen ? g_build_filename (pane, "artifacts", "anatomy-tree-toggle-audit", "verification-summary.json", NULL)
                              : g_build_filename (pane, spaced_path, NULL);
    }
  if (wrapped && !separate && !wrapped_osc8)
    selected_path = wrapped_target;
  if (edge)
    {
      gboolean top = g_str_has_prefix (kind, "edge-top");
      click_column = top ? vte_terminal_get_column_count (fixture->terminal) - 4.5 : 8.5;
      click_row = top ? 0.5 : 1.5;
      if (native)
        wrapped_target = check_edge_path (fixture, click_column, click_row);
      else
        {
          g_autofree gchar *head = tmux_edge_head (vte_terminal_get_column_count (fixture->terminal));
          g_autofree gchar *display = g_strconcat (head, "\ndirectory/context.txt", NULL);
          g_autofree gchar *relative = g_strconcat (head, "directory/context.txt", NULL);
          g_autofree gchar *match = hover_match (fixture, click_column, click_row);
          g_assert_cmpstr (match, ==, display);
          wrapped_target = g_build_filename (pane, relative, NULL);
        }
      selected_path = wrapped_target;
    }
  uri = g_filename_to_uri (selected_path, NULL, NULL);
  if (has_fragment)
    {
      gchar *anchored_uri = g_strconcat (uri, "#combination_922", NULL);
      g_free (uri);
      uri = anchored_uri;
    }
  expected = g_strconcat ("open ", uri, NULL);
  click_position (fixture, GDK_CONTROL_MASK, click_column, click_row, GDK_BUTTON_PRESS);
  if (denied)
    {
      for (guint i = 0; i < 5; i++)
        settle ();
      g_assert_false (g_file_test (log, G_FILE_TEST_EXISTS));
      click_position (fixture, GDK_CONTROL_MASK | GDK_SHIFT_MASK, click_column, click_row, GDK_BUTTON_PRESS);
      for (guint i = 0; i < 5; i++)
        settle ();
      g_assert_false (g_file_test (log, G_FILE_TEST_EXISTS));
      goto cleanup;
    }
  expect_open (log, expected);
  g_free (expected);
  g_unlink (log);

  gchar *selected_parent = g_path_get_dirname (selected_path);
  parent_uri = g_filename_to_uri (selected_parent, NULL, NULL);
  g_free (selected_parent);
  escaped = g_uri_escape_string (selected_path, "/", FALSE);
  expected = g_strdup_printf ("parent %s/?select=%s", parent_uri, escaped);
  click_position (fixture, GDK_CONTROL_MASK | GDK_SHIFT_MASK, click_column, click_row, GDK_BUTTON_PRESS);
  expect_open (log, expected);
  g_free (escaped);
  g_free (parent_uri);

cleanup:
  {
    gchar *args[] = { (gchar *) g_getenv ("TEST_TMUX"), "-N", "-S", socket, "kill-server", NULL };
    gint status;
    if (native)
      g_assert_cmpint (kill (child, SIGTERM), ==, 0);
    else
      {
        g_assert_true (g_spawn_sync (NULL, args, NULL, 0, NULL, NULL, NULL, NULL, &status, NULL));
        g_assert_true (WIFEXITED (status));
        g_assert_cmpint (WEXITSTATUS (status), ==, 0);
      }
    g_assert_cmpint (waitpid (child, &status, 0), ==, child);
    if (background_child > 0)
      {
        g_assert_cmpint (kill (background_child, SIGTERM), ==, 0);
        g_assert_cmpint (waitpid (background_child, &status, 0), ==, background_child);
      }
  }
  g_app_info_delete (handler);
  g_object_unref (handler);
  g_free (expected);
  g_free (uri);
  g_free (wrapped_target);
  g_free (database);
  g_free (command);
  g_free (quoted_self);
  g_free (log);
  g_free (manager);
  g_free (program);
  g_free (other);
  g_free (background_ready);
  g_free (plain);
  g_free (target);
  g_free (parenthesized);
  g_free (hash_filename);
  g_free (html);
  g_free (exports);
  g_free (pane);
  g_free (socket);
  remove_test_directory (root);
  g_free (root);
}

int
main (int argc, char **argv)
{
  if (argc == 3 && g_strcmp0 (argv[1], "--wait") == 0)
    {
      if (!g_file_set_contents (argv[2], "ready", -1, NULL))
        return 1;
      while (TRUE)
        pause ();
    }
  if (argc == 3 && g_strcmp0 (argv[1], "--record-open") == 0)
    {
      gchar *uri = g_path_is_absolute (argv[2]) ? g_filename_to_uri (argv[2], NULL, NULL) : g_strdup (argv[2]);
      gchar *text = g_strconcat ("open ", uri, NULL);
      return g_file_set_contents (g_getenv ("LINK_OPEN_LOG"), text, -1, NULL) ? 0 : 1;
    }
  if (argc == 2 && g_str_has_suffix (argv[0], "/link-manager"))
    {
      gchar *text = g_strconcat ("parent ", argv[1], NULL);
      return g_file_set_contents (g_getenv ("LINK_OPEN_LOG"), text, -1, NULL) ? 0 : 1;
    }
  if (argc >= 4 && g_strcmp0 (argv[1], "--emit-links") == 0)
    {
      struct termios attrs;
      gchar *path, *uri, *output;
      char buffer[64];
      if (chdir (argv[2]) != 0 || tcgetattr (0, &attrs) != 0)
        return 1;
      cfmakeraw (&attrs);
      tcsetattr (0, TCSANOW, &attrs);
      path = g_build_filename (argv[2], "link file.txt", NULL);
      uri = g_filename_to_uri (path, NULL, NULL);
      if (g_strcmp0 (argv[3], "edge-bottom-tmux") == 0)
        {
          struct winsize size;
          if (ioctl (0, TIOCGWINSZ, &size) < 0)
            return 1;
          g_autofree gchar *head = tmux_edge_head (size.ws_col);
          g_autofree gchar *directory = g_strconcat (head, "directory", NULL);
          g_autofree gchar *file = g_build_filename (directory, "context.txt", NULL);
          if (g_mkdir_with_parents (directory, 0700) != 0
              || !g_file_set_contents (file, "context\n", -1, NULL))
            return 1;
          output = g_strdup_printf ("\033[H\033[2J%s\r\ndirectory/context.txt,\r\nLINK-READY", head);
        }
      else if (g_str_has_prefix (argv[3], "listing-"))
        {
          const gchar *prefix = listing_prefix (argv[3]);
          gchar *directory = g_build_filename (argv[2], ".debug", NULL);
          gchar *directory_uri = g_filename_to_uri (directory, NULL, NULL);
          if (g_mkdir (directory, 0700) != 0)
            return 1;
          if (strstr (argv[3], "osc8") != NULL)
            output = g_strdup_printf ("\033[H\033[2J%s\033[34m\033]8;;%s\033\\.debug/\033]8;;\033\\\033[0m\r\n%s./source.txt\r\nLINK-READY",
                                      prefix, directory_uri, prefix);
          else
            output = g_strdup_printf ("\033[H\033[2J%s\033[34m%s/\033[0m\r\n%s./source.txt\r\nLINK-READY",
                                      prefix, strstr (argv[3], "uri") != NULL ? directory_uri : ".debug", prefix);
          g_free (directory_uri);
          g_free (directory);
        }
      else if (g_strcmp0 (argv[3], "osc8") == 0 || g_strcmp0 (argv[3], "editor-osc8") == 0)
        output = g_strdup_printf ("\033[H\033[2J\033]8;;%s\033\\FILE-LINK\033]8;;\033\\\r\nLINK-READY", uri);
      else if (g_str_has_prefix (argv[3], "pi-"))
        {
          gchar *database = g_build_filename (argv[2], "beauty_terms.db", NULL);
          if (!g_file_set_contents (database, "SQLite format 3\0", 16, NULL))
            return 1;
          output = g_strdup_printf ("\033[H\033[2JSource: %s. Want a full per-term count list?\r\n%s",
                                    database, g_strcmp0 (argv[3], "pi-inactive") == 0 ? "OTHER-PANE-READY" : "LINK-READY");
          g_free (database);
        }
      else if (g_strcmp0 (argv[3], "absolute") == 0)
        output = g_strdup_printf ("\033[H\033[2J%s/source.txt\r\nLINK-READY", argv[2]);
      else if (g_strcmp0 (argv[3], "missing-spaced-denied") == 0)
        output = g_strdup_printf ("\033[H\033[2J(%s/source.txt --flag)\r\nLINK-READY", argv[2]);
      else if (wrapped_spaced_path (argv[3]) != NULL)
        {
          const gchar *tail = wrapped_spaced_path (argv[3]);
          gchar *directory = g_build_filename (argv[2], "Music", "Album Covers", NULL);
          if (g_mkdir_with_parents (directory, 0700) != 0)
            return 1;
          if (g_str_has_suffix (tail, ".tsv"))
            {
              gchar *file = g_build_filename (argv[2], tail, NULL);
              if (!g_file_set_contents (file, "cover\tsource\n", -1, NULL))
                return 1;
              g_free (file);
            }
          output = g_strdup_printf ("\033[H\033[2JSaved (%s/\r\n%s), then stopped.\r\nLINK-READY", argv[2], tail);
          g_free (directory);
        }
      else if (g_str_has_prefix (argv[3], "wrapped-hyphen-"))
        {
          gchar *directory = g_build_filename (argv[2], "artifacts", "anatomy-tree-toggle-audit", NULL);
          gchar *file = g_build_filename (directory, "verification-summary.json", NULL);
          if (g_mkdir_with_parents (directory, 0700) != 0 || !g_file_set_contents (file, "{}\n", -1, NULL))
            return 1;
          output = g_strdup ("\033[H\033[2JAudited 242 tree rows across all three atlases. All 277 tests and the production build pass. Audit results (artifacts/anatomy-\r\n  tree-toggle-audit/verification-summary.json).\r\nLINK-READY");
          g_free (file);
          g_free (directory);
        }
      else if (g_str_has_prefix (argv[3], "wrapped-"))
        {
          gchar *directory = g_build_filename (argv[2], "database", NULL);
          gchar *file = g_build_filename (directory, "telegram_backup.fragments-v7.txt", NULL);
          if (g_mkdir (directory, 0700) != 0 || !g_file_set_contents (file, "test\n", -1, NULL))
            return 1;
          if (g_strcmp0 (argv[3], "wrapped-osc8") == 0)
            {
              gchar *plain_path = g_build_filename (argv[2], "source.txt", NULL);
              gchar *tail_uri = g_filename_to_uri (plain_path, NULL, NULL);
              g_free (plain_path);
              output = g_strdup_printf ("\033[H\033[2JRepaired database (%s/\r\n    \033]8;;%s\033\\database/telegram_backup.fragments-v7.txt\033]8;;\033\\): enter this path in\r\nLINK-READY", argv[2], tail_uri);
              g_free (tail_uri);
            }
          else
            output = g_strdup_printf ("\033[H\033[2J%sRepaired database (%s/%s\r\n    database/telegram_backup.fragments-v7.txt): %s\r\nLINK-READY",
                                      g_strcmp0 (argv[3], "wrapped-wide") == 0 ? "\xe7\x95\x8c" "e\xcc\x81 " : "",
                                      argv[2], g_strcmp0 (argv[3], "wrapped-padded-native") == 0 ? " " : "",
                                      g_strcmp0 (argv[3], "wrapped-separate") == 0 ? "then ./source.txt" : "enter this path in");
          g_free (file);
          g_free (directory);
        }
      else if (g_strcmp0 (argv[3], "parenthesized") == 0)
        output = g_strdup ("\033[H\033[2J(exports/EXACT_ITEM_COUNT.html)\r\nLINK-READY");
      else if (g_str_has_suffix (argv[3], "line-reference-native"))
        output = g_strdup ("\033[H\033[2J(./source.txt:46:2)\r\nLINK-READY");
      else if (g_strcmp0 (argv[3], "osc8-fragment") == 0
               || g_strcmp0 (argv[3], "osc8-hash-filename") == 0)
        {
          gchar *html_path = g_build_filename (argv[2], "exports",
                                               g_strcmp0 (argv[3], "osc8-fragment") == 0
                                                 ? "VOLUME.html" : "VOLUME.html#combination_922", NULL);
          gchar *html_uri = g_filename_to_uri (html_path, NULL, NULL);
          output = g_strdup_printf ("\033[H\033[2J\033]8;;%s%s\033\\HTML-LINK\033]8;;\033\\\r\nLINK-READY",
                                    html_uri, g_strcmp0 (argv[3], "osc8-fragment") == 0 ? "#combination_922" : "");
          g_free (html_uri);
          g_free (html_path);
        }
      else if (g_strcmp0 (argv[3], "parenthesized-fragment") == 0
               || g_strcmp0 (argv[3], "parenthesized-hash-filename") == 0)
        output = g_strdup ("\033[H\033[2J(exports/VOLUME.html#combination_922)\r\nLINK-READY");
      else if (g_strcmp0 (argv[3], "relative-fragment") == 0
               || g_strcmp0 (argv[3], "selected-fragment") == 0
               || g_strcmp0 (argv[3], "hash-filename") == 0)
        output = g_strdup ("\033[H\033[2Jexports/VOLUME.html#combination_922\r\nLINK-READY");
      else
        output = g_strdup ("\033[H\033[2J./source.txt\r\nLINK-READY");
      write (1, output, strlen (output));
      if (g_strcmp0 (argv[3], "editor-inactive") == 0
          && !g_file_set_contents (g_getenv ("LINK_OTHER_PANE_READY"), "ready", -1, NULL))
        return 1;
      while (read (0, buffer, sizeof buffer) > 0)
        ;
      return 0;
    }

  /* Caller supplies a private HOME/XDG tree, bus and Xvfb display. */
  (void) run_isolated;
  g_assert_cmpstr (g_getenv ("TERMINAL_LINK_TEST_ISOLATED"), ==, "1");
  self = g_canonicalize_filename (argv[0], NULL);
  g_test_init (&argc, &argv, NULL);
  gtk_init (&argc, &argv);
  g_test_add ("/links/tmux/osc8", Fixture, "osc8", setup, links_through_tmux, teardown);
  g_test_add ("/links/tmux/absolute", Fixture, "absolute", setup, links_through_tmux, teardown);
  g_test_add ("/links/tmux/relative", Fixture, "relative", setup, links_through_tmux, teardown);
  g_test_add ("/links/tmux/parenthesized", Fixture, "parenthesized", setup, links_through_tmux, teardown);
  g_test_add ("/links/tmux/wrapped-hover", Fixture, "wrapped-hover", setup, links_through_tmux, teardown);
  g_test_add ("/links/tmux/wrapped-click", Fixture, "wrapped-click", setup, links_through_tmux, teardown);
  g_test_add ("/links/tmux/wrapped-motion", Fixture, "wrapped-motion", setup, links_through_tmux, teardown);
  g_test_add ("/links/native/wrapped-hover", Fixture, "wrapped-native", setup, links_through_tmux, teardown);
  g_test_add ("/links/native/edge-top", Fixture, "edge-top-native", setup, links_through_tmux, teardown);
  g_test_add ("/links/native/edge-bottom", Fixture, "edge-bottom-native", setup, links_through_tmux, teardown);
  g_test_add ("/links/tmux/edge-bottom", Fixture, "edge-bottom-tmux", setup, links_through_tmux, teardown);
  g_test_add ("/links/native/wrapped-padded", Fixture, "wrapped-padded-native", setup, links_through_tmux, teardown);
  g_test_add ("/links/native/line-reference", Fixture, "line-reference-native", setup, links_through_tmux, teardown);
  g_test_add ("/links/native/literal-line-reference", Fixture, "literal-line-reference-native", setup, links_through_tmux, teardown);
  g_test_add ("/links/native/wrapped-spaced-directory", Fixture, "wrapped-spaced-directory", setup, links_through_tmux, teardown);
  g_test_add ("/links/native/wrapped-spaced-file", Fixture, "wrapped-spaced-file", setup, links_through_tmux, teardown);
  g_test_add ("/links/native/missing-spaced-path", Fixture, "missing-spaced-denied", setup, links_through_tmux, teardown);
  g_test_add ("/links/tmux/wrapped-wide", Fixture, "wrapped-wide", setup, links_through_tmux, teardown);
  g_test_add ("/links/tmux/wrapped-osc8", Fixture, "wrapped-osc8", setup, links_through_tmux, teardown);
  g_test_add ("/links/tmux/wrapped-separate", Fixture, "wrapped-separate", setup, links_through_tmux, teardown);
  g_test_add ("/links/tmux/wrapped-hyphen-bottom", Fixture, "wrapped-hyphen-bottom", setup, links_through_tmux, teardown);
  g_test_add ("/links/tmux/wrapped-hyphen-top", Fixture, "wrapped-hyphen-top", setup, links_through_tmux, teardown);
  g_test_add ("/links/tmux/wrapped-hyphen-click", Fixture, "wrapped-hyphen-click", setup, links_through_tmux, teardown);
  g_test_add ("/links/native/wrapped-hyphen-hover", Fixture, "wrapped-hyphen-native", setup, links_through_tmux, teardown);
  g_test_add ("/links/native/listing", Fixture, "listing-native", setup, links_through_tmux, teardown);
  g_test_add ("/links/tmux/listing", Fixture, "listing-tmux", setup, links_through_tmux, teardown);
  g_test_add ("/links/native/listing-tree", Fixture, "listing-tree-native", setup, links_through_tmux, teardown);
  g_test_add ("/links/tmux/listing-tree-osc8", Fixture, "listing-tree-osc8-tmux", setup, links_through_tmux, teardown);
  g_test_add ("/links/native/listing-twig-osc8", Fixture, "listing-twig-osc8-native", setup, links_through_tmux, teardown);
  g_test_add ("/links/tmux/listing-twig", Fixture, "listing-twig-tmux", setup, links_through_tmux, teardown);
  g_test_add ("/links/native/listing-osc8", Fixture, "listing-osc8-native", setup, links_through_tmux, teardown);
  g_test_add ("/links/tmux/listing-osc8", Fixture, "listing-osc8-tmux", setup, links_through_tmux, teardown);
  g_test_add ("/links/native/listing-uri", Fixture, "listing-uri-native", setup, links_through_tmux, teardown);
  g_test_add ("/links/tmux/listing-uri", Fixture, "listing-uri-tmux", setup, links_through_tmux, teardown);
  g_test_add ("/links/tmux/relative-fragment", Fixture, "relative-fragment", setup, links_through_tmux, teardown);
  g_test_add ("/links/tmux/parenthesized-fragment", Fixture, "parenthesized-fragment", setup, links_through_tmux, teardown);
  g_test_add ("/links/tmux/selected-fragment", Fixture, "selected-fragment", setup, links_through_tmux, teardown);
  g_test_add ("/links/tmux/osc8-fragment", Fixture, "osc8-fragment", setup, links_through_tmux, teardown);
  g_test_add ("/links/tmux/hash-filename", Fixture, "hash-filename", setup, links_through_tmux, teardown);
  g_test_add ("/links/tmux/parenthesized-hash-filename", Fixture, "parenthesized-hash-filename", setup, links_through_tmux, teardown);
  g_test_add ("/links/tmux/osc8-hash-filename", Fixture, "osc8-hash-filename", setup, links_through_tmux, teardown);
  g_test_add ("/links/tmux/denied", Fixture, "denied", setup, links_through_tmux, teardown);
  g_test_add ("/links/tmux/timeout", Fixture, "timeout", setup, links_through_tmux, teardown);
  g_test_add ("/links/tmux/pi-default", Fixture, "pi-default", setup, links_through_tmux, teardown);
  g_test_add ("/links/tmux/pi-wrapper", Fixture, "pi-wrapper", setup, links_through_tmux, teardown);
  g_test_add ("/links/native/pi-wrapper", Fixture, "pi-wrapper-native", setup, links_through_tmux, teardown);
  g_test_add ("/links/tmux/pi-wrapper-denied", Fixture, "pi-wrapper-denied", setup, links_through_tmux, teardown);
  g_test_add ("/links/tmux/pi-background-denied", Fixture, "pi-background-denied", setup, links_through_tmux, teardown);
  g_test_add ("/links/tmux/pi-argument-denied", Fixture, "pi-argument-denied", setup, links_through_tmux, teardown);
  g_test_add ("/links/tmux/pi-other-pane-denied", Fixture, "pi-other-pane-denied", setup, links_through_tmux, teardown);
  g_test_add ("/links/tmux/editor-nano", Fixture, "editor-nano", setup, links_through_tmux, teardown);
  g_test_add ("/links/tmux/editor-vim", Fixture, "editor-vim", setup, links_through_tmux, teardown);
  g_test_add ("/links/tmux/editor-nvim", Fixture, "editor-nvim", setup, links_through_tmux, teardown);
  g_test_add ("/links/tmux/editor-emacs", Fixture, "editor-emacs", setup, links_through_tmux, teardown);
  g_test_add ("/links/tmux/editor-wrapper", Fixture, "editor-wrapper", setup, links_through_tmux, teardown);
  g_test_add ("/links/native/editor-wrapper", Fixture, "editor-wrapper-native", setup, links_through_tmux, teardown);
  g_test_add ("/links/tmux/editor-disabled", Fixture, "editor-disabled", setup, links_through_tmux, teardown);
  g_test_add ("/links/tmux/editor-osc8", Fixture, "editor-osc8", setup, links_through_tmux, teardown);
  g_test_add ("/links/tmux/editor-background", Fixture, "editor-background", setup, links_through_tmux, teardown);
  g_test_add ("/links/tmux/editor-other-pane", Fixture, "editor-other-pane", setup, links_through_tmux, teardown);
  return g_test_run ();
}
