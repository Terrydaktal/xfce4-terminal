/* Attachment routing through a private tmux client or a simulated VM viewer. */
#define _GNU_SOURCE
#include <signal.h>
#include <stdio.h>
#include <sys/ioctl.h>
#include <sys/wait.h>

#include "terminal-test-utils.h"

static gchar *self;

static GtkWidget *
menu_requested (GtkWidget *widget G_GNUC_UNUSED,
                guint *count)
{
  (*count)++;
  return NULL;
}

static void
committed (VteTerminal *terminal G_GNUC_UNUSED,
           const gchar *text,
           guint size,
           GString *bytes)
{
  g_string_append_len (bytes, text, size);
}

static gchar *
tmux_command (const gchar *socket,
              const gchar *command,
              const gchar *argument)
{
  const gchar *argv[] = { g_getenv ("TEST_TMUX"), "-N", "-S", socket, command, argument, NULL, NULL };
  gchar *output = NULL;
  gint status;
  GError *error = NULL;
  if (strcmp (command, "display-message") == 0)
    {
      argv[5] = "-p";
      argv[6] = argument;
    }
  g_assert_true (g_spawn_sync (NULL, (gchar **) argv, NULL, 0, NULL, NULL, &output, NULL, &status, &error));
  g_assert_no_error (error);
  g_assert_true (g_spawn_check_wait_status (status, &error));
  g_assert_no_error (error);
  return output;
}

static gboolean
ready (Fixture *fixture)
{
  gint64 deadline = g_get_monotonic_time () + 5 * G_USEC_PER_SEC;
  do
    {
      gchar *text;
      gboolean found;
      settle ();
#if VTE_CHECK_VERSION(0, 80, 0)
      text = vte_terminal_get_text_format (fixture->terminal, VTE_FORMAT_TEXT);
#else
      text = vte_terminal_get_text (fixture->terminal, NULL, NULL, NULL);
#endif
      found = text != NULL && strstr (text, "CONTEXT-READY") != NULL;
      g_free (text);
      if (found)
        return TRUE;
    }
  while (g_get_monotonic_time () < deadline);
  return FALSE;
}

static void
right_click (Fixture *fixture,
             guint modifiers)
{
  GdkWindow *window = gtk_widget_get_window (fixture->widget);
  GdkDevice *pointer = gdk_seat_get_pointer (gdk_display_get_default_seat (gdk_window_get_display (window)));
  for (guint release = 0; release < 2; release++)
    {
      GdkEvent *event = gdk_event_new (release ? GDK_BUTTON_RELEASE : GDK_BUTTON_PRESS);
      event->button.window = g_object_ref (window);
      event->button.button = 3;
      event->button.x = 10;
      event->button.y = 10;
      event->button.state = modifiers | (release ? GDK_BUTTON3_MASK : 0);
      gdk_event_set_device (event, pointer);
      gtk_widget_event (fixture->widget, event);
      gdk_event_free (event);
      if (!release)
        {
          GdkEvent *motion = gdk_event_new (GDK_MOTION_NOTIFY);
          motion->motion.window = g_object_ref (window);
          motion->motion.x = 20;
          motion->motion.y = 10;
          motion->motion.state = modifiers | GDK_BUTTON3_MASK;
          gdk_event_set_device (motion, pointer);
          gtk_widget_event (fixture->widget, motion);
          gdk_event_free (motion);
        }
    }
  settle ();
}

static void
context_through_tmux (Fixture *fixture,
                      gconstpointer data)
{
  const gchar *kind = data;
  gboolean mouse = g_strcmp0 (kind, "shell") != 0;
  gboolean history = g_strcmp0 (kind, "history") == 0;
  gboolean shifted = g_strcmp0 (kind, "shift") == 0;
  gboolean native = !mouse || history || shifted;
  gchar *root = g_dir_make_tmp ("xfce-context-menu-XXXXXX", NULL);
  gchar *socket = g_build_filename (root, "server.sock", NULL);
  gchar *config = g_build_filename (root, "tmux.conf", NULL);
  gchar *log = g_build_filename (root, "input", NULL);
  gchar *before = NULL, *after = NULL, *input = NULL;
  GString *bytes = g_string_new (NULL);
  guint menus = 0;
  pid_t child;

  g_assert_nonnull (g_getenv ("TEST_TMUX"));
  g_assert_true (g_file_set_contents (config, "set -g mouse on\nset -g status off\nset -g destroy-unattached on\n", -1, NULL));
  g_assert_true (g_file_set_contents (log, "", 0, NULL));
  g_object_set (fixture->preferences,
                "misc-hyperlink-open-button", 1u,
                "misc-right-click-action", TERMINAL_RIGHT_CLICK_ACTION_CONTEXT_MENU,
                NULL);
  child = fork ();
  g_assert_cmpint (child, >=, 0);
  if (child == 0)
    {
      if (setsid () < 0 || ioctl (fixture->slave, TIOCSCTTY, 0) < 0)
        _exit (126);
      for (int fd = 0; fd <= 2; fd++)
        if (dup2 (fixture->slave, fd) < 0)
          _exit (126);
      execl (g_getenv ("TEST_TMUX"), "tmux", "-S", socket, "-f", config,
             "new-session", "-s", "context", "--", self, "--child",
             mouse ? "mouse" : "shell", log, NULL);
      _exit (127);
    }
  g_assert_true (ready (fixture));
  if (history)
    {
      g_free (tmux_command (socket, "copy-mode", NULL));
      const gchar *argv[] = { g_getenv ("TEST_TMUX"), "-N", "-S", socket,
                              "send-keys", "-X", "-N", "5", "scroll-up", ";",
                              "send-keys", "-X", "begin-selection", ";",
                              "send-keys", "-X", "cursor-right", NULL };
      gint status;
      g_assert_true (g_spawn_sync (NULL, (gchar **) argv, NULL, 0, NULL, NULL, NULL, NULL, &status, NULL));
      g_assert_true (g_spawn_check_wait_status (status, NULL));
      settle ();
    }
  before = tmux_command (socket, "display-message", "#{pane_in_mode}:#{selection_present}:#{scroll_position}");
  g_signal_connect (fixture->widget, "context-menu", G_CALLBACK (menu_requested), &menus);
  g_signal_connect (fixture->widget, "commit", G_CALLBACK (committed), bytes);
  right_click (fixture, shifted ? GDK_SHIFT_MASK : 0);
  after = tmux_command (socket, "display-message", "#{pane_in_mode}:#{selection_present}:#{scroll_position}");
  g_test_message ("Pane state before: %s; after: %s", g_strstrip (before), g_strstrip (after));
  g_assert_true (g_file_get_contents (log, &input, NULL, NULL));
  g_signal_handlers_disconnect_by_data (fixture->widget, &menus);
  g_signal_handlers_disconnect_by_data (fixture->widget, bytes);
  g_free (tmux_command (socket, "kill-server", NULL));
  waitpid (child, NULL, 0);
  remove_test_directory (root);

  /* Assert after cleanup so a failing routing check cannot leave a test server. */
  g_assert_cmpuint (menus, ==, native ? 1 : 0);
  if (history)
    g_assert_true (g_str_has_prefix (before, "1:1:"));
  if (native)
    {
      g_assert_cmpuint (bytes->len, ==, 0);
      g_assert_cmpstr (input, ==, "");
    }
  else
    {
      g_assert_nonnull (strstr (bytes->str, "\033[<2;"));
      g_assert_nonnull (strstr (input, "\033[<2;"));
    }
  g_assert_cmpstr (before, ==, after);
  g_free (input);
  g_free (before);
  g_free (after);
  g_string_free (bytes, TRUE);
  g_free (log);
  g_free (config);
  g_free (socket);
  g_free (root);
}

static void
context_through_opsec_viewer (Fixture *fixture,
                              gconstpointer data)
{
#ifdef __linux__
  gboolean wrapped = g_str_has_prefix (data, "wrapped:");
  const gchar *operation = wrapped ? (const gchar *) data + strlen ("wrapped:") : data;
  gboolean native = strcmp (operation, "pi-viewer-identity") != 0;
  g_autofree gchar *bin = g_build_filename (g_get_home_dir (), ".local", "bin", NULL);
  g_autofree gchar *entry = g_build_filename (bin, "opsec-vm", NULL);
  g_autofree gchar *root = g_dir_make_tmp ("xfce-opsec-context-menu-XXXXXX", NULL);
  g_autofree gchar *launcher_bin = g_build_filename (root, "bin", NULL);
  g_autofree gchar *launcher = g_build_filename (launcher_bin, "opsec-vm", NULL);
  g_autofree gchar *vm = g_build_filename (root, "vm", NULL);
  g_autofree gchar *script = g_build_filename (vm, "client.py", NULL);
  g_autoptr (GString) bytes = g_string_new (NULL);
  guint menus = 0;
  pid_t child;

  if (!g_file_test ("/usr/bin/python3", G_FILE_TEST_IS_EXECUTABLE))
    {
      g_test_skip ("Opsec viewer fixture requires /usr/bin/python3");
      return;
    }
  g_assert_cmpint (g_mkdir_with_parents (bin, 0700), ==, 0);
  g_assert_cmpint (g_mkdir (launcher_bin, 0700), ==, 0);
  g_assert_cmpint (g_mkdir (vm, 0700), ==, 0);
  g_assert_true (g_file_set_contents (launcher, "", 0, NULL));
  g_assert_cmpint (symlink (launcher, entry), ==, 0);
  /* Stand in for the guest's tmux mouse reports without contacting a VM. */
  g_assert_true (g_file_set_contents (script,
                                     "import os, tty\n"
                                     "os.set_blocking(0, True)\n"
                                     "tty.setraw(0)\n"
                                     "os.write(1, b'\\x1b[?1002h\\x1b[?1006hCONTEXT-READY\\r\\n')\n"
                                     "while os.read(0, 1024): pass\n", -1, NULL));
  g_object_set (fixture->preferences,
                "misc-prefer-mouse-selection", FALSE,
                "misc-hyperlink-open-button", 1u,
                "misc-right-click-action", TERMINAL_RIGHT_CLICK_ACTION_CONTEXT_MENU,
                NULL);
  child = fork ();
  g_assert_cmpint (child, >=, 0);
  if (child == 0)
    {
      if (setsid () < 0 || ioctl (fixture->slave, TIOCSCTTY, 0) < 0)
        _exit (126);
      for (int fd = 0; fd <= 2; fd++)
        if (dup2 (fixture->slave, fd) < 0)
          _exit (126);
      if (wrapped)
        execl ("/bin/sh", "sh", "-c", "\"$@\"; exit $?", "sh",
               "/usr/bin/python3", "-I", script, operation, "/workspace", NULL);
      else
        execl ("/usr/bin/python3", "/usr/bin/python3", "-I", script, operation, "/workspace", NULL);
      _exit (127);
    }
  gboolean viewer_ready = ready (fixture);
  g_autoptr (GtkAccelGroup) group = gtk_accel_group_new ();
  gtk_window_add_accel_group (GTK_WINDOW (fixture->window), group);
  g_object_set (fixture->widget, "accel-group", group, NULL);
  g_signal_connect (fixture->widget, "context-menu", G_CALLBACK (menu_requested), &menus);
  g_signal_connect (fixture->widget, "commit", G_CALLBACK (committed), bytes);
  gboolean pages_routed = FALSE;
  g_autofree gchar *shortcuts = NULL;
  g_autofree gchar *selection = NULL;
  if (viewer_ready)
    {
      g_assert_true (gtk_accel_groups_activate (G_OBJECT (fixture->window), GDK_KEY_Page_Up, GDK_SHIFT_MASK));
      g_assert_true (gtk_accel_groups_activate (G_OBJECT (fixture->window), GDK_KEY_Page_Down, GDK_SHIFT_MASK));
      pages_routed = g_str_equal (bytes->str, native ? "\033[5;2~\033[6;2~" : "");
      g_string_truncate (bytes, 0);
      key_event (fixture, GDK_KEY_c, GDK_CONTROL_MASK);
      key_event (fixture, GDK_KEY_C, GDK_CONTROL_MASK | GDK_SHIFT_MASK);
      key_event (fixture, GDK_KEY_Return, 0);
      key_event (fixture, GDK_KEY_Return, GDK_SHIFT_MASK);
      key_event (fixture, GDK_KEY_Return, GDK_CONTROL_MASK);
      key_event (fixture, GDK_KEY_Return, GDK_MOD1_MASK);
      key_event (fixture, GDK_KEY_KP_Enter, GDK_SHIFT_MASK);
      shortcuts = g_strdup (bytes->str);
      g_string_truncate (bytes, 0);
      drag (fixture, 0, 0.1, 5.1);
      right_click (fixture, 0);
      selection = vte_terminal_get_text_selected (fixture->terminal, VTE_FORMAT_TEXT);
    }
  g_signal_handlers_disconnect_by_data (fixture->widget, &menus);
  g_signal_handlers_disconnect_by_data (fixture->widget, bytes);
  kill (-child, SIGTERM);
  waitpid (child, NULL, 0);
  g_assert_cmpint (g_unlink (entry), ==, 0);
  remove_test_directory (root);

  g_assert_true (viewer_ready);
  g_assert_cmpuint (menus, ==, native ? 1 : 0);
  g_assert_true (pages_routed);
  g_assert_cmpstr (shortcuts, ==, native ? "\003\033[99;6u\r\033[13;2u\033[13;5u\033[13;3u\033[13;2u"
                                         : "\003\003\r\r\r\033\r\r");
  if (native)
    {
      g_assert_cmpstr (selection, ==, "alpha");
      g_assert_cmpuint (bytes->len, ==, 0);
    }
  else
    {
      g_assert_true (selection == NULL || *selection == '\0');
      g_assert_nonnull (strstr (bytes->str, "\033[<0;"));
      g_assert_nonnull (strstr (bytes->str, "\033[<2;"));
    }
#else
  (void) fixture;
  (void) data;
  g_test_skip ("Opsec viewer detection requires Linux procfs");
#endif
}

int
main (int argc,
      char **argv)
{
  if (argc == 4 && strcmp (argv[1], "--child") == 0)
    {
      struct termios attrs;
      char buffer[1024];
      ssize_t count;
      int log = open (argv[3], O_WRONLY | O_APPEND);
      if (log < 0 || tcgetattr (0, &attrs) < 0)
        return 1;
      cfmakeraw (&attrs);
      if (tcsetattr (0, TCSANOW, &attrs) < 0)
        return 1;
      if (strcmp (argv[2], "mouse") == 0)
        write (1, "\033[?1002h\033[?1006h", 16);
      for (guint i = 0; i < 60; i++)
        write (1, "history line\r\n", 14);
      write (1, "CONTEXT-READY\r\n", 15);
      while ((count = read (0, buffer, sizeof buffer)) > 0)
        if (write (log, buffer, count) != count)
          return 1;
      close (log);
      return 0;
    }
  if (g_getenv ("TEST_TMUX") == NULL)
    {
      gchar *tmux = g_find_program_in_path ("tmux");
      if (tmux == NULL)
        {
          g_print ("Context-menu integration tests require tmux.\n");
          return 77;
        }
      g_setenv ("TEST_TMUX", tmux, TRUE);
      g_free (tmux);
    }
  if (g_getenv ("TERMINAL_MOUSE_TEST_SESSION") == NULL)
    return run_isolated (argc, argv);
  self = g_canonicalize_filename (argv[0], NULL);
  g_test_init (&argc, &argv, NULL);
  gtk_init (&argc, &argv);
  g_test_add ("/context/tmux/shell", Fixture, "shell", setup, context_through_tmux, teardown);
  g_test_add ("/context/tmux/application", Fixture, "application", setup, context_through_tmux, teardown);
  g_test_add ("/context/tmux/shift", Fixture, "shift", setup, context_through_tmux, teardown);
  g_test_add ("/context/tmux/history", Fixture, "history", setup, context_through_tmux, teardown);
  g_test_add ("/context/opsec/launch", Fixture, "pi", setup, context_through_opsec_viewer, teardown);
  g_test_add ("/context/opsec/reattach", Fixture, "pi-viewer-attach", setup, context_through_opsec_viewer, teardown);
  g_test_add ("/context/opsec/wrapped-launch", Fixture, "wrapped:pi", setup, context_through_opsec_viewer, teardown);
  g_test_add ("/context/opsec/wrapped-reattach", Fixture, "wrapped:pi-viewer-attach", setup, context_through_opsec_viewer, teardown);
  g_test_add ("/context/opsec/wrapped-other", Fixture, "wrapped:pi-viewer-identity", setup, context_through_opsec_viewer, teardown);
  g_test_add ("/context/opsec/other-operation", Fixture, "pi-viewer-identity", setup, context_through_opsec_viewer, teardown);
  int result = g_test_run ();
  g_free (self);
  return result;
}
