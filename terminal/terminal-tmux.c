#include <fcntl.h>
#include <gio/gio.h>
#include <glib/gstdio.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "terminal-tmux.h"

#ifdef __linux__
#include <sys/ioctl.h>

typedef struct
{
  GMainLoop *loop;
  GSubprocess *process;
  GCancellable *cancel;
  gchar *output;
  gboolean success;
} TmuxQuery;

static void
query_finished (GObject *source, GAsyncResult *result, gpointer data)
{
  TmuxQuery *query = data;
  query->success = g_subprocess_communicate_utf8_finish (G_SUBPROCESS (source), result,
                                                         &query->output, NULL, NULL);
  g_main_loop_quit (query->loop);
}

static gboolean
query_expired (gpointer data)
{
  TmuxQuery *query = data;
  g_subprocess_force_exit (query->process);
  g_cancellable_cancel (query->cancel);
  return G_SOURCE_REMOVE;
}

static gchar *
query_command (const gchar *const *argv)
{
  GMainContext *context = g_main_context_new ();
  GSource *timeout = g_timeout_source_new (250);
  GSubprocessLauncher *launcher = g_subprocess_launcher_new (G_SUBPROCESS_FLAGS_STDOUT_PIPE
                                                             | G_SUBPROCESS_FLAGS_STDERR_SILENCE);
  TmuxQuery query = { 0 };

  /* No shell, server startup, configuration reload, or default socket lookup. */
  g_subprocess_launcher_unsetenv (launcher, "TMUX");
  g_subprocess_launcher_unsetenv (launcher, "TMUX_PANE");
  query.process = g_subprocess_launcher_spawnv (launcher, argv, NULL);
  if (query.process != NULL)
    {
      query.cancel = g_cancellable_new ();
      query.loop = g_main_loop_new (context, FALSE);
      /* A private context bounds a click without dispatching unrelated UI events. */
      g_main_context_push_thread_default (context);
      g_source_set_callback (timeout, query_expired, &query, NULL);
      g_source_attach (timeout, context);
      g_subprocess_communicate_utf8_async (query.process, NULL, query.cancel, query_finished, &query);
      g_main_loop_run (query.loop);
      g_source_destroy (timeout);
      if (!query.success)
        g_subprocess_force_exit (query.process);
      g_subprocess_wait (query.process, NULL, NULL);
      if (!query.success || !g_subprocess_get_successful (query.process))
        g_clear_pointer (&query.output, g_free);
      g_main_context_pop_thread_default (context);
      g_main_loop_unref (query.loop);
      g_object_unref (query.cancel);
      g_object_unref (query.process);
    }
  g_source_unref (timeout);
  g_main_context_unref (context);
  g_object_unref (launcher);
  return query.output;
}

static gchar *
query_clients (const gchar *executable, const gchar *socket, const gchar *format)
{
  const gchar *argv[] = { executable, "-N", "-S", socket, "list-clients", "-F", format, NULL };
  return query_command (argv);
}

static gchar *
client_socket (pid_t pid)
{
  gchar *path = g_strdup_printf ("/proc/%d/cmdline", (gint) pid);
  gchar *contents = NULL, *socket = NULL;
  gsize length;
  struct stat st;

  if (!g_file_get_contents (path, &contents, &length, NULL)
      || length == 0 || length > 65536)
    goto out;
  for (gsize offset = strnlen (contents, length) + 1; offset < length;)
    {
      const gchar *arg = contents + offset;
      gsize size = strnlen (arg, length - offset);
      offset += size + 1;
      if (arg[0] != '-' || strcmp (arg, "--") == 0)
        break;
      if (strcmp (arg, "-S") == 0 && offset < length)
        {
          g_clear_pointer (&socket, g_free);
          socket = g_strndup (contents + offset, strnlen (contents + offset, length - offset));
          offset += strlen (socket) + 1;
        }
      else if (g_str_has_prefix (arg, "-S") && size > 2)
        {
          g_free (socket);
          socket = g_strdup (arg + 2);
        }
      else if (strcmp (arg, "-f") == 0 || strcmp (arg, "-L") == 0
               || strcmp (arg, "-c") == 0 || strcmp (arg, "-T") == 0)
        {
          if (offset < length)
            offset += strnlen (contents + offset, length - offset) + 1;
        }
    }
  if (socket != NULL
      && (!g_path_is_absolute (socket) || g_stat (socket, &st) != 0
          || !S_ISSOCK (st.st_mode) || st.st_uid != getuid ()))
    g_clear_pointer (&socket, g_free);
out:
  g_free (contents);
  g_free (path);
  return socket;
}
#endif

gchar *
terminal_tmux_opsec_viewer_path (pid_t pid)
{
#ifdef __linux__
  static const gchar prefix[] = "/usr/bin/python3\0-I\0";
  g_autofree gchar *proc = g_strdup_printf ("/proc/%d/cmdline", (gint) pid);
  gchar arguments[8192];
  struct stat st;
  gint fd = g_open (proc, O_RDONLY | O_CLOEXEC | O_NONBLOCK, 0);
  if (fd < 0)
    return NULL;
  gssize size = fstat (fd, &st) == 0 && st.st_uid == getuid () && S_ISREG (st.st_mode)
    ? read (fd, arguments, sizeof (arguments)) : -1;
  close (fd);
  if (size <= (gssize) sizeof (prefix) - 1 || arguments[size - 1] != '\0'
      || memcmp (arguments, prefix, sizeof (prefix) - 1) != 0)
    return NULL;

  const gchar *script = arguments + sizeof (prefix) - 1;
  const gchar *operation = script + strlen (script) + 1;
  if (operation >= arguments + size
      || (strcmp (operation, "pi") != 0 && strcmp (operation, "pi-viewer-attach") != 0))
    return NULL;

  g_autofree gchar *entry = g_build_filename (g_get_home_dir (), ".local", "bin", "opsec-vm", NULL);
  g_autofree gchar *launcher = g_file_test (entry, G_FILE_TEST_IS_SYMLINK) ? realpath (entry, NULL) : NULL;
  if (launcher == NULL || !g_str_has_suffix (launcher, "/bin/opsec-vm"))
    return NULL;
  g_autofree gchar *bin = g_path_get_dirname (launcher);
  g_autofree gchar *root = g_path_get_dirname (bin);
  g_autofree gchar *viewer = g_build_filename (root, "vm", "client.py", NULL);
  return strcmp (script, viewer) == 0 ? g_steal_pointer (&viewer) : NULL;
#else
  (void) pid;
  return NULL;
#endif
}

void
terminal_tmux_set_wheel_step (pid_t client_pid, int pty_fd, guint tenths)
{
#if defined(__linux__) && defined(TIOCGPTN)
  guint number;
  g_autofree gchar *socket = client_socket (client_pid);
  if (socket == NULL || ioctl (pty_fd, TIOCGPTN, &number) < 0)
    return;

  /* Only the opted-in local server can interpret these hidden values.
   * Verify the PID and the slave tty together in the server's queue. */
  g_autofree gchar *executable = g_strdup_printf ("/proc/%d/exe", (gint) client_pid);
  g_autofree gchar *condition = g_strdup_printf (
    "#{&&:#{==:#{@xfce-wheel-integration},1},"
    "#{L:#{?#{&&:#{==:#{client_pid},%d},#{==:#{client_name},/dev/pts/%u}},1,}}}",
    (gint) client_pid, number);
  g_autofree gchar *rate = tenths == 0
    ? g_strdup_printf ("setenv -gu TMUX_WHEEL_RATE_%u", number)
    : g_strdup_printf ("setenv -gh TMUX_WHEEL_RATE_%u %u", number, tenths);
  g_autofree gchar *command = g_strdup_printf (
    "%s; setenv -gu TMUX_WHEEL_UP_%u; setenv -gu TMUX_WHEEL_DOWN_%u", rate, number, number);
  const gchar *argv[] = { executable, "-N", "-S", socket, "if-shell", "-F", condition, command, NULL };
  g_autofree gchar *result = query_command (argv);
#else
  (void) client_pid; (void) pty_fd; (void) tenths;
#endif
}

pid_t
terminal_tmux_pane_foreground_pid (pid_t client_pid)
{
  return terminal_tmux_pane_and_server (client_pid, NULL, NULL);
}

pid_t
terminal_tmux_pane_and_server (pid_t client_pid, pid_t *server_pid, gboolean *config_changed)
{
  if (server_pid != NULL)
    *server_pid = 0;
  if (config_changed != NULL)
    *config_changed = FALSE;
#ifdef __linux__
  gchar *socket = client_socket (client_pid);
  gchar *executable, *output, **lines;
  pid_t result = 0;

  if (socket == NULL)
    return 0;
  /* Use the attached client's binary, not a possibly incompatible PATH tmux. */
  executable = g_strdup_printf ("/proc/%d/exe", (gint) client_pid);
  output = query_clients (executable, socket, config_changed != NULL
                          ? "#{client_pid} #{pane_pid} #{pid} #{?config_changed,1,0}"
                          : "#{client_pid} #{pane_pid} #{pid} 0");
  g_free (executable);
  g_free (socket);
  if (output == NULL)
    return 0;
  lines = g_strsplit (output, "\n", -1);
  for (guint i = 0; lines[i] != NULL; i++)
    {
      long client, pane, server, parent, group, session, tty, foreground;
      char extra, state, changed;
      gchar *path, *stat = NULL, *fields;

      if (sscanf (lines[i], "%ld %ld %ld %c %c", &client, &pane, &server, &changed, &extra) != 4
          || client != client_pid || pane <= 0 || pane > G_MAXINT
          || server <= 1 || server > G_MAXINT)
        continue;
      if (server_pid != NULL)
        *server_pid = (pid_t) server;
      if (config_changed != NULL)
        *config_changed = changed == '1';
      path = g_strdup_printf ("/proc/%ld/stat", pane);
      if (g_file_get_contents (path, &stat, NULL, NULL)
          && (fields = strrchr (stat, ')')) != NULL
          && sscanf (fields + 1, " %c %ld %ld %ld %ld %ld", &state, &parent, &group,
                     &session, &tty, &foreground)
               == 6
          && foreground > 0 && foreground <= G_MAXINT)
        result = (pid_t) foreground;
      g_free (stat);
      g_free (path);
      break;
    }
  g_strfreev (lines);
  g_free (output);
  return result;
#else
  (void) client_pid;
  return 0;
#endif
}

gboolean
terminal_tmux_uses_native_context_menu (pid_t client_pid)
{
#ifdef __linux__
  gchar *socket = client_socket (client_pid);
  gchar *executable, *output, **lines;
  gboolean native = FALSE;

  if (socket == NULL)
    return FALSE;
  executable = g_strdup_printf ("/proc/%d/exe", (gint) client_pid);
  output = query_clients (executable, socket,
                          "#{client_pid} #{pane_in_mode} #{mouse_any_flag}");
  g_free (executable);
  g_free (socket);
  if (output == NULL)
    return FALSE;
  lines = g_strsplit (output, "\n", -1);
  for (guint i = 0; lines[i] != NULL; i++)
    {
      long client;
      guint in_mode, mouse;
      char extra;
      if (sscanf (lines[i], "%ld %u %u %c", &client, &in_mode, &mouse, &extra) == 3
          && client == client_pid && in_mode <= 1 && mouse <= 1)
        {
          native = in_mode != 0 || mouse == 0;
          break;
        }
    }
  g_strfreev (lines);
  g_free (output);
  return native;
#else
  (void) client_pid;
  return FALSE;
#endif
}

gboolean
terminal_tmux_copy_selection (pid_t client_pid)
{
#ifdef __linux__
  gchar *socket = client_socket (client_pid);
  gchar *executable, *output, **lines;
  gboolean handled = FALSE;

  if (socket == NULL)
    return FALSE;
  executable = g_strdup_printf ("/proc/%d/exe", (gint) client_pid);
  output = query_clients (executable, socket,
                          "#{client_pid} #{pane_id} #{client_name} #{pane_mode} #{selection_present} "
                          "#{?#{E:@codex-desktop-copy},1,0}");
  if (output == NULL)
    {
      /* Unknown selection ownership is not permission to interrupt the pane. */
      handled = TRUE;
      g_debug ("Failed to query the attached tmux selection; Copy was not forwarded");
    }
  if (output != NULL)
    {
      lines = g_strsplit (output, "\n", -1);
      for (guint i = 0; lines[i] != NULL; i++)
        {
          long client;
          guint selected, copy_only;
          gchar pane[32], target[4096], mode[32], extra;
          gchar *result;

          if (sscanf (lines[i], "%ld %31s %4095s %31s %u %u %c",
                      &client, pane, target, mode, &selected, &copy_only, &extra) != 6
              || client != client_pid || strcmp (mode, "copy-mode") != 0)
            continue;
          if (selected != 1)
            {
              /* Forwarding even a no-op key can leave history before tmux
               * looks up the copy-mode binding when scroll-on-input is on. */
              handled = copy_only == 1;
              break;
            }
          const gchar *argv[] = { executable, "-N", "-S", socket, "send-keys",
                                  "-c", target, "-t", pane, "-X", "copy-pipe-no-clear", NULL };
          result = query_command (argv);
          /* A failed copy must not become SIGINT in the selected program. */
          handled = TRUE;
          if (result == NULL)
            g_warning ("Failed to copy the attached tmux history selection");
          g_free (result);
          break;
        }
      g_strfreev (lines);
    }
  g_free (output);
  g_free (executable);
  g_free (socket);
  return handled;
#else
  (void) client_pid;
  return FALSE;
#endif
}

#ifdef __linux__
/* Replaying a normal drag is safe only with selection-only bindings. In
 * particular, stock tmux copies and closes copy mode on button release. */
static gboolean
legacy_drag_bindings (const gchar *executable, const gchar *socket, gboolean rectangle,
                      const gchar *table)
{
  const gchar *argv[] = { executable, "-N", "-S", socket, "list-keys", "-T", table,
                          "-F", "#{key_string}:#{key_command}", NULL };
  g_autofree gchar *result = query_command (argv);
  if (result == NULL)
    return FALSE;
  g_auto (GStrv) keys = g_strsplit (result, "\n", -1);
  return g_strv_contains ((const gchar *const *) keys, rectangle
      ? "C-MouseDown1Pane:send-keys -X clear-selection"
      : "MouseDown1Pane:send-keys -X rectangle-off \\; send-keys -X clear-selection")
    && g_strv_contains ((const gchar *const *) keys, rectangle
      ? "C-MouseDrag1Pane:send-keys -X rectangle-on \\; send-keys -X begin-selection"
      : "MouseDrag1Pane:send-keys -X rectangle-off \\; send-keys -X begin-selection")
    && g_strv_contains ((const gchar *const *) keys, "MouseDragEnd1Pane:send-keys -X stop-selection")
    && (!rectangle || g_strv_contains ((const gchar *const *) keys,
                                       "C-MouseDragEnd1Pane:send-keys -X stop-selection"));
}
#endif

static gchar *
terminal_tmux_transfer_selection (pid_t client_pid, glong sx, glong sy,
                                 glong ex, glong ey, gboolean rectangle,
                                 gboolean drag, gboolean beginning, gboolean reverse,
                                 gchar **legacy_mouse)
{
#ifdef __linux__
  g_autofree gchar *socket = client_socket (client_pid);
  g_autofree gchar *executable = g_strdup_printf ("/proc/%d/exe", (gint) client_pid);
  g_autofree gchar *output = NULL;
  g_auto (GStrv) lines = NULL;

  if (socket == NULL)
    return NULL;
  output = query_clients (executable, socket,
    "#{client_pid} #{client_name} #{pane_id} #{mouse_any_flag} "
    "#{pane_in_mode} #{?#{==:#{pane_mode},copy-mode},1,0} "
    "#{pane_left} #{pane_top} #{pane_width} #{pane_height} "
    "#{?window_offset_x,#{window_offset_x},0} #{?window_offset_y,#{window_offset_y},0} "
    "#{?#{==:#{status-position},top},#{status},0} #{mode-keys} "
    "#{?#{&&:#{mouse},#{==:#{client_key_table},root}},1,0}");
  if (output == NULL)
    return NULL;
  lines = g_strsplit (output, "\n", -1);
  for (guint i = 0; lines[i] != NULL; i++)
    {
      long client;
      guint mouse, in_mode, copy, left, top, width, height, ox, oy, status, ordinary_mouse;
      gchar target[4096], pane[32], keys[16], extra;
      if (sscanf (lines[i], "%ld %4095s %31s %u %u %u %u %u %u %u %u %u %u %15s %u %c",
                  &client, target, pane, &mouse, &in_mode, &copy, &left, &top, &width, &height,
                  &ox, &oy, &status, keys, &ordinary_mouse, &extra) != 15 || client != client_pid
          || ((mouse != 0 || in_mode != 0) && copy == 0) || pane[0] != '%')
        continue;
      glong x0 = sx - (glong) left + ox, x1 = ex - (glong) left + ox;
      glong y0 = sy - (glong) top + oy - status, y1 = ey - (glong) top + oy - status;
      if (x0 < 0 || x1 < 0 || x0 > width || x1 > width
          || y0 < 0 || y1 < y0 || y1 > height
          || (y1 == height && (x1 != 0 || rectangle)))
        return NULL;
      g_autofree gchar *start_x = g_strdup_printf ("%ld", x0);
      g_autofree gchar *start_y = g_strdup_printf ("%ld", y0);
      g_autofree gchar *end_x = g_strdup_printf ("%ld", x1);
      g_autofree gchar *end_y = g_strdup_printf ("%ld", y1);
      g_autofree gchar *flags = g_strdup_printf ("-%s%s%s%s",
        rectangle ? "r" : "", drag ? "d" : "", beginning ? "b" : "", reverse ? "R" : "");
      const gchar *argv[] = { executable, "-N", "-S", socket,
        "copy-mode", "-t", pane, ";", "send-keys", "-c", target, "-t", pane, "-X",
        "select-range", rectangle || drag ? flags : "--", start_x, start_y, end_x, end_y,
        ";", "if-shell", "-F", "-t", pane,
        drag ? "#{&&:#{selection_native},#{selection_active}}" : "#{selection_native}",
        drag ? "display-message -p '1:1'" : "display-message -p 1",
        drag && copy == 0 ? "copy-mode -q" : NULL, NULL };
      g_autofree gchar *result = query_command (argv);
      /* An older server silently ignores unknown copy commands. Require an
       * acknowledgement and undo a failed drag's copy-mode entry in the
       * same command queue, before drawing over the native highlight. */
      if (result != NULL && strcmp (g_strstrip (result), drag ? "1:1" : "1") == 0)
        return g_strdup (pane);
      if (legacy_mouse != NULL && result != NULL && *result == '\0' && ordinary_mouse
          && width > 0 && height > 0
          && legacy_drag_bindings (executable, socket, rectangle,
                                   strcmp (keys, "vi") == 0 ? "copy-mode-vi" : "copy-mode"))
        {
          /* Acknowledge the old range command before emitting any ordinary
           * mouse events. Never replay them at a shell or a mouse-aware app. */
          const gchar *prepare[] = { executable, "-N", "-S", socket,
            "copy-mode", "-t", pane, ";", "send-keys", "-c", target, "-t", pane, "-X",
            "select-range", rectangle ? "-r" : "--", start_x, start_y, end_x, end_y,
            ";", "if-shell", "-F", "-t", pane, "#{selection_native}",
            "display-message -p legacy", copy == 0 ? "copy-mode -q" : NULL, NULL };
          g_autofree gchar *ready = query_command (prepare);
          if (ready != NULL && strcmp (g_strstrip (ready), "legacy") == 0)
            {
              /* SGR reports address cells, not half-open range boundaries. */
              glong last_x = y1 == height ? width - 1 : MIN (x1 - rectangle, (glong) width - 1);
              glong first_x = MIN (x0, (glong) width - 1);
              glong start = (reverse ? last_x : first_x) + left - ox + 1;
              glong end = (reverse ? first_x : last_x) + left - ox + 1;
              glong top_row = sy + 1, bottom_row = ey + (y1 != height);
              guint button = rectangle ? 16 : 0;
              *legacy_mouse = g_strdup_printf ("\033[<%u;%ld;%ldM\033[<%u;%ld;%ldM",
                button, beginning ? end : start, beginning ? bottom_row : top_row,
                button + 32, beginning ? start : end, beginning ? top_row : bottom_row);
              return g_strdup (pane);
            }
        }
      return NULL;
    }
#else
  (void) client_pid; (void) sx; (void) sy; (void) ex; (void) ey; (void) rectangle;
  (void) drag; (void) beginning; (void) reverse; (void) legacy_mouse;
#endif
  return NULL;
}

gchar *
terminal_tmux_retain_selection (pid_t client_pid, glong sx, glong sy,
                               glong ex, glong ey, gboolean rectangle)
{
  return terminal_tmux_transfer_selection (client_pid, sx, sy, ex, ey, rectangle, FALSE, FALSE, FALSE, NULL);
}

gchar *
terminal_tmux_begin_selection_drag (pid_t client_pid, glong sx, glong sy,
                                   glong ex, glong ey, gboolean rectangle,
                                   gboolean beginning, gboolean reverse, gchar **legacy_mouse)
{
  *legacy_mouse = NULL;
  return terminal_tmux_transfer_selection (client_pid, sx, sy, ex, ey, rectangle, TRUE, beginning, reverse, legacy_mouse);
}

void
terminal_tmux_clear_native_selection (pid_t client_pid, const gchar *pane, gboolean legacy)
{
#ifdef __linux__
  g_autofree gchar *socket = client_socket (client_pid);
  g_autofree gchar *executable = g_strdup_printf ("/proc/%d/exe", (gint) client_pid);
  g_autofree gchar *condition = g_strdup_printf (
    "#{&&:#{==:#{pane_id},%s},%s}", pane,
    legacy ? "#{&&:#{selection_present},#{==:#{selection_active},0}}" : "#{selection_native}");
  if (socket == NULL)
    return;
  g_autofree gchar *command = g_strdup_printf ("send-keys -t %s -X clear-selection", pane);
  const gchar *argv[] = { executable, "-N", "-S", socket, "if-shell", "-F", "-t", pane,
    condition, command, NULL };
  g_autofree gchar *result = query_command (argv);
#else
  (void) client_pid; (void) pane; (void) legacy;
#endif
}
