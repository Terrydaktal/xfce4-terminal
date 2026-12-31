#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <glib/gstdio.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <unistd.h>

#include "terminal/terminal-application-monitor.h"
#include "terminal/terminal-build-id.h"
#include "freshness-test-service.h"

typedef struct
{
  gchar *directory;
  gchar *program;
  gchar *wrapper;
  gchar *socket;
  GPid child;
  gint master;
  TerminalApplicationMonitor *monitor;
} Fixture;

static const gchar *struck_codex = "c\314\266o\314\266d\314\266e\314\266x\314\266";

static void
iterate (guint milliseconds)
{
  gint64 deadline = g_get_monotonic_time () + milliseconds * 1000;
  do
    {
      while (g_main_context_iteration (NULL, FALSE))
        ;
      g_usleep (1000);
    }
  while (g_get_monotonic_time () < deadline);
}

static void
copy_image (const gchar *source, const gchar *target)
{
  gchar *contents, *temporary = g_strconcat (target, ".new", NULL);
  gsize size;
  g_assert_true (g_file_get_contents (source, &contents, &size, NULL));
  g_assert_true (g_file_set_contents (temporary, contents, size, NULL));
  g_assert_cmpint (g_chmod (temporary, 0700), ==, 0);
  g_assert_cmpint (g_rename (temporary, target), ==, 0);
  g_free (contents);
  g_free (temporary);
}

static void
setup (Fixture *fixture, gconstpointer data)
{
  fixture->master = -1;
  fixture->directory = g_dir_make_tmp ("terminal-application-XXXXXX", NULL);
  g_assert_nonnull (fixture->directory);
  fixture->program = g_build_filename (fixture->directory, "codex", NULL);
  fixture->wrapper = g_build_filename (fixture->directory, "node", NULL);
  fixture->socket = g_build_filename (fixture->directory, "tmux.sock", NULL);
  copy_image (APPLICATION_FIXTURE, fixture->program);
  fixture->monitor = terminal_application_monitor_new ();
}

static void
start_with_executable (Fixture *fixture, const gchar *executable, const gchar *const *arguments)
{
  gint slave;
  fixture->master = posix_openpt (O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
  g_assert_cmpint (fixture->master, >=, 0);
  g_assert_cmpint (grantpt (fixture->master), ==, 0);
  g_assert_cmpint (unlockpt (fixture->master), ==, 0);
  slave = open (ptsname (fixture->master), O_RDWR | O_NOCTTY | O_CLOEXEC);
  g_assert_cmpint (slave, >=, 0);
  fixture->child = fork ();
  g_assert_cmpint (fixture->child, >=, 0);
  if (fixture->child == 0)
    {
      if (setsid () < 0 || ioctl (slave, TIOCSCTTY, 0) < 0)
        _exit (126);
      for (gint fd = 0; fd <= 2; fd++)
        if (dup2 (slave, fd) < 0)
          _exit (126);
      close (slave);
      close (fixture->master);
      execv (executable, (gchar *const *) arguments);
      _exit (127);
    }
  close (slave);
  gint64 deadline = g_get_monotonic_time () + 5 * G_TIME_SPAN_SECOND;
  gchar bytes[1024];
  while (read (fixture->master, bytes, sizeof bytes) <= 0 && g_get_monotonic_time () < deadline)
    iterate (10);
  g_assert_cmpint (tcgetpgrp (fixture->master), >, 1);
  terminal_application_monitor_set_target (fixture->monitor, fixture->master, fixture->child);
}

static void
start (Fixture *fixture, const gchar *const *arguments)
{
  start_with_executable (fixture, arguments[0], arguments);
}

static void
wait_title (Fixture *fixture, const gchar *input, const gchar *expected)
{
  gint64 deadline = g_get_monotonic_time () + 7 * G_TIME_SPAN_SECOND;
  gchar *title;
  do
    {
      terminal_application_monitor_refresh (fixture->monitor);
      iterate (50);
      title = terminal_application_monitor_format_title (fixture->monitor, input);
      if (g_str_equal (title, expected) || g_get_monotonic_time () >= deadline)
        break;
      g_free (title);
    }
  while (TRUE);
  g_assert_cmpstr (title, ==, expected);
  g_free (title);
}

static void
wait_label (Fixture *fixture, const gchar *label)
{
  gint64 deadline = g_get_monotonic_time () + 5 * G_TIME_SPAN_SECOND;
  do
    {
      terminal_application_monitor_refresh (fixture->monitor);
      iterate (50);
    }
  while (g_strcmp0 (terminal_application_monitor_get_label (fixture->monitor), label) != 0
         && g_get_monotonic_time () < deadline);
  g_assert_cmpstr (terminal_application_monitor_get_label (fixture->monitor), ==, label);
}

static void
tmux_command (Fixture *fixture, const gchar *const *command)
{
  GPtrArray *arguments = g_ptr_array_new ();
  gchar *binary = g_find_program_in_path ("tmux");
  gchar *output = NULL, *error_output = NULL;
  gint status;
  g_assert_nonnull (binary);
  g_ptr_array_add (arguments, binary);
  g_ptr_array_add (arguments, "-N");
  g_ptr_array_add (arguments, "-S");
  g_ptr_array_add (arguments, fixture->socket);
  for (guint i = 0; command[i] != NULL; i++)
    g_ptr_array_add (arguments, (gpointer) command[i]);
  g_ptr_array_add (arguments, NULL);
  g_assert_true (g_spawn_sync (NULL, (gchar **) arguments->pdata, NULL, 0, NULL, NULL,
                               &output, &error_output, &status, NULL));
  if (status != 0)
    g_test_message ("tmux: %s", error_output);
  g_assert_cmpint (status, ==, 0);
  g_free (output);
  g_free (error_output);
  g_free (binary);
  g_ptr_array_unref (arguments);
}

static void
teardown (Fixture *fixture, gconstpointer data)
{
  terminal_application_monitor_set_target (fixture->monitor, -1, -1);
  g_object_unref (fixture->monitor);
  if (g_file_test (fixture->socket, G_FILE_TEST_EXISTS))
    {
      const gchar *command[] = { "kill-server", NULL };
      tmux_command (fixture, command);
    }
  if (fixture->child > 1)
    {
      kill (-fixture->child, SIGKILL);
      kill (fixture->child, SIGKILL);
      while (waitpid (fixture->child, NULL, 0) < 0 && errno == EINTR)
        ;
    }
  if (fixture->master >= 0)
    close (fixture->master);
  iterate (50);
  GDir *directory = g_dir_open (fixture->directory, 0, NULL);
  const gchar *name;
  while ((name = g_dir_read_name (directory)) != NULL)
    {
      gchar *path = g_build_filename (fixture->directory, name, NULL);
      g_assert_cmpint (g_unlink (path), ==, 0);
      g_free (path);
    }
  g_dir_close (directory);
  g_assert_cmpint (g_rmdir (fixture->directory), ==, 0);
  g_free (fixture->directory);
  g_free (fixture->program);
  g_free (fixture->wrapper);
  g_free (fixture->socket);
}

static void
replacement (Fixture *fixture, gconstpointer data)
{
  const gchar *arguments[] = { fixture->program, "--hold", NULL };
  gchar *legacy = g_strconcat (struck_codex, " - project - Terminal", NULL);
  const gchar *fresh = "codex - project - Terminal";
  start (fixture, arguments);
  wait_label (fixture, "codex");
  wait_title (fixture, legacy, fresh); /* Initial fresh check also removes a legacy marker. */
  copy_image (APPLICATION_FIXTURE_NEXT, fixture->program);
  wait_title (fixture, fresh, legacy);
  g_assert_true (terminal_application_monitor_is_stale (fixture->monitor));
  if (data == NULL)
    {
      copy_image (APPLICATION_FIXTURE, fixture->program);
      wait_title (fixture, fresh, fresh);
      g_assert_false (terminal_application_monitor_is_stale (fixture->monitor));
    }
  else
    {
      g_assert_cmpint (write (fixture->master, "e", 1), ==, 1);
      wait_title (fixture, legacy, fresh); /* exec keeps PID/start time but changes image inode. */
      g_assert_false (terminal_application_monitor_is_stale (fixture->monitor));
    }
  g_free (legacy);
}

static void
same_build (Fixture *fixture, gconstpointer data)
{
  const gchar *arguments[] = { fixture->program, "--hold", NULL };
  start (fixture, arguments);
  wait_label (fixture, "codex");
  copy_image (APPLICATION_FIXTURE, fixture->program);
  iterate (1400);
  g_assert_false (terminal_application_monitor_is_stale (fixture->monitor));
}

static void
wrapped (Fixture *fixture, gconstpointer data)
{
  const gchar *mode = data == NULL ? "--wrap" : data == GINT_TO_POINTER (2) ? "--mixed"
                                                                            : "--ambiguous";
  const gchar *arguments[] = { fixture->wrapper, mode, fixture->program, fixture->wrapper, NULL };
  copy_image (APPLICATION_FIXTURE, fixture->wrapper);
  start (fixture, arguments);
  if (data != NULL)
    {
      iterate (100);
      wait_label (fixture, NULL);
      g_assert_false (terminal_application_monitor_is_stale (fixture->monitor));
    }
  else
    {
      wait_label (fixture, "codex");
      copy_image (APPLICATION_FIXTURE_NEXT, fixture->program);
      gchar *expected = g_strconcat (struck_codex, " - Terminal", NULL);
      wait_title (fixture, "codex - Terminal", expected);
      g_free (expected);
    }
}

static void
unsupported (Fixture *fixture, gconstpointer data)
{
  const gchar *name = data;
  gchar *path = g_build_filename (fixture->directory, name, NULL);
  const gchar *arguments[] = { path, "--hold", NULL };
  copy_image (APPLICATION_FIXTURE, path);
  start (fixture, arguments);
  iterate (100);
  wait_label (fixture, NULL);
  copy_image (APPLICATION_FIXTURE_NEXT, path);
  iterate (100);
  wait_label (fixture, NULL);
  g_assert_false (terminal_application_monitor_is_stale (fixture->monitor));
  g_free (path);
}

static void
invalid_candidate (Fixture *fixture, gconstpointer data)
{
  const gchar *arguments[] = { fixture->program, "--hold", NULL };
  gchar *legacy = g_strconcat (struck_codex, " - Terminal", NULL);
  gchar *sentinel = g_build_filename (fixture->directory, "must-not-run", NULL);
  gchar *script = g_strdup_printf ("#!/bin/sh\ntouch '%s'\n", sentinel);
  gchar *temporary = g_strconcat (fixture->program, ".new", NULL);
  start (fixture, arguments);
  wait_label (fixture, "codex");
  wait_title (fixture, legacy, "codex - Terminal");
  g_assert_true (g_file_set_contents (temporary, script, -1, NULL));
  g_assert_cmpint (g_chmod (temporary, 0700), ==, 0);
  g_assert_cmpint (g_rename (temporary, fixture->program), ==, 0);
  iterate (1300);
  g_assert_false (g_file_test (sentinel, G_FILE_TEST_EXISTS));
  g_assert_false (terminal_application_monitor_is_stale (fixture->monitor));
  copy_image (APPLICATION_FIXTURE_NEXT, fixture->program);
  wait_title (fixture, "codex - Terminal", legacy);
  g_assert_false (g_file_test (sentinel, G_FILE_TEST_EXISTS));
  g_free (legacy);
  g_free (sentinel);
  g_free (script);
  g_free (temporary);
}

static void
pi_process_title (Fixture *fixture, gconstpointer extra_argument)
{
  const gchar *arguments[] = { "pi", "", "", extra_argument, NULL };
  copy_image (APPLICATION_FIXTURE, fixture->wrapper);
  start_with_executable (fixture, fixture->wrapper, arguments);
  if (extra_argument != NULL)
    iterate (200);
  const gchar *expected = extra_argument == NULL ? "pi" : NULL;
  wait_label (fixture, expected);
  g_assert_cmpstr (terminal_application_monitor_get_update_target (fixture->monitor, NULL, NULL),
                   ==, expected);
}

static void
retarget (Fixture *fixture, gconstpointer data)
{
  gchar *one = g_build_filename (fixture->directory, "one", NULL);
  gchar *two = g_build_filename (fixture->directory, "two", NULL);
  gchar *entry = g_build_filename (fixture->directory, "launch", NULL);
  const gchar *arguments[] = { entry, "--hold", NULL };
  copy_image (APPLICATION_FIXTURE, one);
  copy_image (APPLICATION_FIXTURE_NEXT, two);
  g_assert_cmpint (symlink (one, entry), ==, 0);
  start (fixture, arguments);
  wait_label (fixture, "one");
  g_assert_cmpint (g_unlink (entry), ==, 0);
  g_assert_cmpint (symlink (two, entry), ==, 0);
  wait_title (fixture, "project - Terminal", "o\314\266n\314\266e\314\266 - project - Terminal");
  g_free (one);
  g_free (two);
  g_free (entry);
}

static void
target_changed (Fixture *fixture, gconstpointer data)
{
  const gchar *arguments[] = { fixture->program, "--hold", NULL };
  start (fixture, arguments);
  terminal_application_monitor_set_target (fixture->monitor, -1, -1);
  iterate (100);
  g_assert_null (terminal_application_monitor_get_label (fixture->monitor));
  copy_image (APPLICATION_FIXTURE_NEXT, fixture->program);
  iterate (1200);
  g_assert_false (terminal_application_monitor_is_stale (fixture->monitor));
  terminal_application_monitor_set_target (fixture->monitor, fixture->master, fixture->child);
  wait_label (fixture, "codex");
  gchar *expected = g_strconcat (struck_codex, " - Terminal", NULL);
  wait_title (fixture, "codex - Terminal", expected);
  g_free (expected);
}

static void
tmux_server_title (Fixture *fixture, gconstpointer data)
{
  g_autofree gchar *client = g_find_program_in_path ("tmux");
  g_autofree gchar *server = g_build_filename (fixture->directory, "tmux", NULL);
  g_autofree gchar *bin = g_build_filename (fixture->directory, "bin", NULL);
  g_autofree gchar *viewer = g_build_filename (bin, "tmux", NULL);
  const gchar *marked = "t\314\266m\314\266u\314\266x\314\266";
  const gchar *title = "tmux - codex - ~/repos/tmux - Terminal";
  const gchar *yellow = "t\u0332m\u0332u\u0332x\u0332 - codex - ~/repos/tmux - Terminal";
  g_autofree gchar *old = g_strconcat (marked, " - codex - ~/repos/tmux - Terminal", NULL);
  g_autofree gchar *both = g_strconcat (marked, ": work - ", struck_codex, " - Terminal", NULL);
  gint status;

  /* The client and server must not share a launch path. */
  g_assert_nonnull (client);
  g_assert_cmpint (g_mkdir (bin, 0700), ==, 0);
  copy_image (client, viewer);
  copy_image (client, server);
  const gchar *create[] = { server, "-S", fixture->socket, "-f", "/dev/null", "new-session",
                            "-d", "-s", "test", fixture->program, "--hold", NULL };
  g_assert_true (g_spawn_sync (NULL, (gchar **) create, NULL, 0, NULL, NULL, NULL, NULL, &status, NULL));
  g_assert_cmpint (status, ==, 0);
  const gchar *attach[] = { viewer, "-N", "-S", fixture->socket, "attach", "-t", "test", NULL };
  /* An updated window has a shell waiting for tmux in the same process group. */
  const gchar *wrapped[] = { "/bin/sh", "-c", "\"$@\"; exit $?", "sh", viewer, "-N", "-S",
                             fixture->socket, "attach", "-t", "test", NULL };
  start (fixture, data != NULL ? wrapped : attach);
  wait_label (fixture, "codex");
  copy_image (APPLICATION_FIXTURE_NEXT, viewer);
  wait_title (fixture, title, yellow);
  copy_image (APPLICATION_FIXTURE_NEXT, server);
  wait_title (fixture, yellow, old);
  copy_image (client, viewer);
  wait_title (fixture, title, old);
  wait_title (fixture, old, old);
  wait_title (fixture, "notes - tmux - Terminal", "notes - tmux - Terminal");
  g_assert_false (terminal_application_monitor_is_stale (fixture->monitor));

  copy_image (APPLICATION_FIXTURE_NEXT, fixture->program);
  wait_title (fixture, "tmux: work - codex - Terminal", both);
  copy_image (APPLICATION_FIXTURE, fixture->wrapper);
  const gchar *unknown[] = { "new-window", "-t", "test:", fixture->wrapper, "--hold", NULL };
  tmux_command (fixture, unknown);
  wait_label (fixture, NULL);
  wait_title (fixture, title, old);
  copy_image (client, server);
  wait_title (fixture, old, title);
  g_remove (viewer);
  g_rmdir (bin);
}

static void
through_tmux (Fixture *fixture, gconstpointer data)
{
  gchar *tmux = g_find_program_in_path ("tmux");
  g_assert_nonnull (tmux);
  const gchar *arguments[] = { tmux, "-S", fixture->socket, "-f", "/dev/null",
                               "new-session", "-s", "test", fixture->program, "--hold", NULL };
  start (fixture, arguments);
  wait_label (fixture, "codex");
  GPid program_pid;
  guint64 start_ticks;
  g_assert_cmpstr (terminal_application_monitor_get_update_target (fixture->monitor, &program_pid, &start_ticks),
                   ==, "codex");
  g_assert_cmpint (program_pid, !=, fixture->child);
  g_assert_cmpuint (start_ticks, >, 0);
  copy_image (APPLICATION_FIXTURE_NEXT, fixture->program);
  gchar *expected = g_strconcat (struck_codex, " - Terminal", NULL);
  wait_title (fixture, "codex - Terminal", expected);
  copy_image (APPLICATION_FIXTURE, fixture->wrapper);
  const gchar *new_window[] = { "new-window", "-t", "test:", "-n", "interpreter", fixture->wrapper, "--hold", NULL };
  tmux_command (fixture, new_window);
  wait_label (fixture, NULL);
  g_assert_null (terminal_application_monitor_get_update_target (fixture->monitor, NULL, NULL));
  g_assert_false (terminal_application_monitor_is_stale (fixture->monitor));
  const gchar *select_window[] = { "select-window", "-t", "test:0", NULL };
  tmux_command (fixture, select_window);
  wait_label (fixture, "codex");
  wait_title (fixture, "codex - Terminal", expected);
  g_free (expected);
  g_free (tmux);
}

static void
title_with_codex_spinner (void)
{
  const gchar *prefix = "t\u0336m\u0336u\u0336x\u0336 - ";
  const gchar *frames = "\u280b\u2819\u2839\u2838\u283c\u2834\u2826\u2827\u2807\u280f";

  for (const gchar *frame = frames; *frame != '\0'; frame = g_utf8_next_char (frame))
    {
      g_autofree gchar *spinner = g_utf8_substring (frame, 0, 1);
      g_autofree gchar *suffix = g_strconcat (" ", spinner, " - ~/repos/pi-client - Terminal", NULL);
      g_autofree gchar *title = g_strconcat (prefix, "codex", suffix, NULL);
      g_autofree gchar *expected = g_strconcat (prefix, struck_codex, suffix, NULL);
      g_autofree gchar *stale = terminal_application_title_format (title, "codex", TRUE, FALSE);
      g_autofree gchar *repeat = terminal_application_title_format (stale, "codex", TRUE, FALSE);
      g_autofree gchar *fresh = terminal_application_title_format (stale, "codex", FALSE, FALSE);
      g_assert_cmpstr (stale, ==, expected);
      g_assert_cmpstr (repeat, ==, expected);
      g_assert_cmpstr (fresh, ==, title);
    }
}

static void
title_format (void)
{
  const gchar *input[] = { "codex", "Codex - project - Terminal", "notes - codex - Terminal",
                           "/home/codex - Terminal", "codex.md - Terminal", "Advice about codex - Terminal" };
  for (guint i = 0; i < G_N_ELEMENTS (input); i++)
    {
      gchar *stale = terminal_application_title_format (input[i], "codex", TRUE, FALSE);
      gchar *twice = terminal_application_title_format (stale, "codex", TRUE, FALSE);
      gchar *fresh = terminal_application_title_format (stale, "codex", FALSE, FALSE);
      g_assert_cmpstr (twice, ==, stale);
      g_assert_true (g_utf8_validate (stale, -1, NULL));
      if (i < 3)
        g_assert_cmpstr (fresh, ==, input[i]);
      else
        {
          gchar *expected = g_strconcat (struck_codex, " - ", input[i], NULL);
          g_assert_cmpstr (stale, ==, expected);
          g_free (expected);
        }
      g_free (stale);
      g_free (twice);
      g_free (fresh);
    }
  gchar *both = terminal_application_title_format ("codex - T\314\266e\314\266r\314\266m\314\266i\314\266n\314\266a\314\266l\314\266", "codex", TRUE, FALSE);
  gchar *expected = g_strconcat (struck_codex, " - T\314\266e\314\266r\314\266m\314\266i\314\266n\314\266a\314\266l\314\266", NULL);
  g_assert_cmpstr (both, ==, expected);
  g_free (both);
  g_free (expected);
}

static void
title_with_retired_agy (void)
{
  const gchar *retired = "agy.1795620465912087331.old";
  const gchar *title = "tmux: gboard - agy -c ~/t/gboard - Terminal";
  const gchar *expected = "tmux: gboard - a\314\266g\314\266y\314\266 -c ~/t/gboard - Terminal";
  g_autofree gchar *stale = terminal_application_title_format (title, retired, TRUE, FALSE);
  g_autofree gchar *repeat = terminal_application_title_format (stale, retired, TRUE, FALSE);
  g_autofree gchar *fresh = terminal_application_title_format (stale, "agy", FALSE, FALSE);
  g_autofree gchar *direct = terminal_application_title_format ("agy -c /tmp/project - Terminal", retired, TRUE, FALSE);
  g_autofree gchar *fallback = terminal_application_title_format ("project - Terminal", retired, TRUE, FALSE);
  g_autofree gchar *incidental = terminal_application_title_format ("Notes about agy -c ~/project", retired, TRUE, FALSE);
  g_autofree gchar *long_option = terminal_application_title_format ("agy -config ~/project", retired, TRUE, FALSE);
  g_autofree gchar *unrelated = terminal_application_title_format ("agy.notes.old - Terminal", "agy.notes.old", TRUE, FALSE);

  g_assert_cmpstr (stale, ==, expected);
  g_assert_cmpstr (repeat, ==, expected);
  g_assert_cmpstr (fresh, ==, title);
  g_assert_cmpstr (direct, ==, "a\314\266g\314\266y\314\266 -c /tmp/project - Terminal");
  g_assert_cmpstr (fallback, ==, "a\314\266g\314\266y\314\266 - project - Terminal");
  g_assert_cmpstr (incidental, ==, "a\314\266g\314\266y\314\266 - Notes about agy -c ~/project");
  g_assert_cmpstr (long_option, ==, "a\314\266g\314\266y\314\266 - agy -config ~/project");
  g_assert_cmpstr (unrelated, ==, "a\314\266g\314\266y\314\266.\314\266n\314\266o\314\266t\314\266e\314\266s\314\266"
                                 ".\314\266o\314\266l\314\266d\314\266 - Terminal");
}

static void
title_with_pi_glyph (void)
{
  const gchar *direct = "\317\200 - ~/project";
  const gchar *direct_stale = "\317\200\314\266 - ~/project";
  const gchar *tmux = "tmux - \317\200 - ~/project";
  const gchar *tmux_stale = "tmux - \317\200\314\266 - ~/project";
  const gchar *tmux_reload = "tmux - \317\200\314\262 - ~/project";
  g_autofree gchar *reload = terminal_application_title_format (tmux_stale, "pi", FALSE, TRUE);
  g_autofree gchar *again = terminal_application_title_format (tmux_reload, "pi", FALSE, TRUE);
  g_autofree gchar *update = terminal_application_title_format (tmux_reload, "pi", TRUE, FALSE);
  g_autofree gchar *clear = terminal_application_title_format (tmux_reload, "pi", FALSE, FALSE);
  g_assert_cmpstr (reload, ==, tmux_reload);
  g_assert_cmpstr (again, ==, tmux_reload);
  g_assert_cmpstr (update, ==, tmux_stale);
  g_assert_cmpstr (clear, ==, tmux);
  g_autofree gchar *first = terminal_application_title_format (direct, "pi", TRUE, FALSE);
  g_autofree gchar *second = terminal_application_title_format (tmux, "pi", TRUE, FALSE);
  g_autofree gchar *repeat = terminal_application_title_format (tmux_stale, "pi", TRUE, FALSE);
  g_autofree gchar *fresh = terminal_application_title_format (tmux_stale, "pi", FALSE, FALSE);
  g_autofree gchar *ascii = terminal_application_title_format ("pi - ~/project", "pi", TRUE, FALSE);
  g_autofree gchar *incidental = terminal_application_title_format ("Math: \317\200 notes", "pi", TRUE, FALSE);

  g_assert_cmpstr (first, ==, direct_stale);
  g_assert_cmpstr (second, ==, tmux_stale);
  g_assert_cmpstr (repeat, ==, tmux_stale);
  g_assert_cmpstr (fresh, ==, tmux);
  g_assert_cmpstr (ascii, ==, "p\314\266i\314\266 - ~/project");
  g_assert_cmpstr (incidental, ==, "p\314\266i\314\266 - Math: \317\200 notes");
}

static void
title_with_directory (void)
{
  const gchar *fish = "tmux: work - fish ~/project - Terminal";
  const gchar *yellow = "tmux: work - f\314\262i\314\262s\314\262h\314\262 ~/project - Terminal";
  g_autofree gchar *config = terminal_application_title_format (fish, "fish", FALSE, TRUE);
  g_autofree gchar *repeat = terminal_application_title_format (config, "fish", FALSE, TRUE);
  g_autofree gchar *clean = terminal_application_title_format (config, "fish", FALSE, FALSE);
  g_autofree gchar *both = terminal_application_title_format (config, "fish", TRUE, TRUE);
  g_autofree gchar *other = terminal_application_title_format ("codex ~", "codex", FALSE, TRUE);
  g_assert_cmpstr (config, ==, yellow);
  g_assert_cmpstr (repeat, ==, yellow);
  g_assert_cmpstr (clean, ==, fish);
  g_assert_cmpstr (both, ==, "tmux: work - f\314\266i\314\266s\314\266h\314\266 ~/project - Terminal");
  g_assert_cmpstr (other, ==, "codex ~");

  const gchar *input[] = { "fish ~", "fish ~ - Terminal", "fish ~/repos/project - Terminal",
                           "fish /tmp/project - Terminal", "fish ~/directory with spaces - Terminal",
                           "notes - fish ~/repos/project - Terminal" };
  const gchar *expected[] = { "f\314\266i\314\266s\314\266h\314\266 ~",
                              "f\314\266i\314\266s\314\266h\314\266 ~ - Terminal",
                              "f\314\266i\314\266s\314\266h\314\266 ~/repos/project - Terminal",
                              "f\314\266i\314\266s\314\266h\314\266 /tmp/project - Terminal",
                              "f\314\266i\314\266s\314\266h\314\266 ~/directory with spaces - Terminal",
                              "notes - f\314\266i\314\266s\314\266h\314\266 ~/repos/project - Terminal" };

  for (guint i = 0; i < G_N_ELEMENTS (input); i++)
    {
      gchar *stale = terminal_application_title_format (input[i], "fish", TRUE, FALSE);
      gchar *twice = terminal_application_title_format (stale, "fish", TRUE, FALSE);
      gchar *fresh = terminal_application_title_format (stale, "fish", FALSE, FALSE);
      g_assert_cmpstr (stale, ==, expected[i]);
      g_assert_cmpstr (twice, ==, expected[i]);
      g_assert_cmpstr (fresh, ==, input[i]);
      g_free (stale);
      g_free (twice);
      g_free (fresh);
    }
}

int
main (int argc, char **argv)
{
  if (g_getenv ("TERMINAL_APPLICATION_TEST_BUS") == NULL)
    {
      GPtrArray *command = g_ptr_array_new ();
      g_ptr_array_add (command, "dbus-run-session");
      g_ptr_array_add (command, "--");
      for (gint i = 0; i < argc; i++) g_ptr_array_add (command, argv[i]);
      g_ptr_array_add (command, NULL);
      GSubprocessLauncher *launcher = g_subprocess_launcher_new (G_SUBPROCESS_FLAGS_NONE);
      g_subprocess_launcher_setenv (launcher, "TERMINAL_APPLICATION_TEST_BUS", "1", TRUE);
      GError *error = NULL;
      GSubprocess *test = g_subprocess_launcher_spawnv (launcher, (const gchar * const *) command->pdata, &error);
      g_assert_no_error (error);
      g_assert_true (g_subprocess_wait (test, NULL, &error));
      g_assert_no_error (error);
      gint status = g_subprocess_get_if_exited (test) ? g_subprocess_get_exit_status (test) : 1;
      g_object_unref (test);
      g_object_unref (launcher);
      g_ptr_array_unref (command);
      return status;
    }
  g_test_init (&argc, &argv, NULL);
  g_setenv ("TERM", "xterm-256color", TRUE);
  g_test_add_func ("/application/title-format", title_format);
  g_test_add_func ("/application/title-with-codex-spinner", title_with_codex_spinner);
  g_test_add_func ("/application/title-with-retired-agy", title_with_retired_agy);
  g_test_add_func ("/application/title-with-pi-glyph", title_with_pi_glyph);
  g_test_add_func ("/application/title-with-directory", title_with_directory);
  g_test_add ("/application/replacement-and-rollback", Fixture, NULL, setup, replacement, teardown);
  g_test_add ("/application/exec-in-same-pid", Fixture, GINT_TO_POINTER (1), setup, replacement, teardown);
  g_test_add ("/application/identical-build-new-inode", Fixture, NULL, setup, same_build, teardown);
  g_test_add ("/application/native-child-of-runtime", Fixture, NULL, setup, wrapped, teardown);
  g_test_add ("/application/ambiguous-runtime-children", Fixture, GINT_TO_POINTER (1), setup, wrapped, teardown);
  g_test_add ("/application/native-plus-interpreted-ambiguous", Fixture, GINT_TO_POINTER (2), setup, wrapped, teardown);
  g_test_add ("/application/interpreted-unknown", Fixture, "node", setup, unsupported, teardown);
  g_test_add ("/application/pi-padded-title", Fixture, NULL, setup, pi_process_title, teardown);
  g_test_add ("/application/pi-with-extra-argument", Fixture, "other.js", setup, pi_process_title, teardown);
  g_test_add ("/application/remote-unknown", Fixture, "ssh", setup, unsupported, teardown);
  g_test_add ("/application/invalid-candidate-never-executed", Fixture, NULL, setup, invalid_candidate, teardown);
  g_test_add ("/application/launch-symlink-retarget", Fixture, NULL, setup, retarget, teardown);
  g_test_add ("/application/stale-task-after-tab-switch", Fixture, NULL, setup, target_changed, teardown);
  g_test_add ("/application/tmux-active-pane", Fixture, NULL, setup, through_tmux, teardown);
  g_test_add ("/application/tmux-server-title", Fixture, NULL, setup, tmux_server_title, teardown);
  g_test_add ("/application/tmux-wrapped-title", Fixture, GINT_TO_POINTER (1), setup, tmux_server_title, teardown);
  GSubprocess *service = freshness_test_service_start ();
  gint result = g_test_run ();
  freshness_test_service_stop (service);
  return result;
}
