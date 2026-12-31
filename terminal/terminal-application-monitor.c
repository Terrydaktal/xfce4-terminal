#include <errno.h>
#include <fcntl.h>
#include <glib/gstdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <termios.h>
#include <unistd.h>

#include "terminal-application-monitor.h"
#include "terminal-build-id.h"
#include "terminal-freshness-client.h"
#include "terminal-tmux.h"

typedef struct
{
  GPid pid;
  gint group;
  guint64 start;
  gchar *executable;
  gchar *label;
  gchar *launch_path;
  struct stat image;
} Application;

typedef struct
{
  gint fd;
  guint generation;
  Application *previous;
  Application *client;
  Application *server;
  gboolean config_changed;
} ApplicationCheck;

struct _TerminalApplicationMonitor
{
  GObject parent_instance;
  gint original_fd;
  gint fd;
  GPid child_pid;
  guint generation;
  gboolean checking;
  gboolean check_again;
  Application *application;
  TerminalFreshnessClient *freshness;
  TerminalFreshnessClient *client_freshness;
  TerminalFreshnessClient *server_freshness;
  gboolean config_changed;
};

G_DEFINE_TYPE (TerminalApplicationMonitor, terminal_application_monitor, G_TYPE_OBJECT)

static void
application_free (gpointer data)
{
  Application *application = data;
  if (application == NULL)
    return;
  g_free (application->executable);
  g_free (application->label);
  g_free (application->launch_path);
  g_free (application);
}

static void
clear_attachment (ApplicationCheck *check)
{
  g_clear_pointer (&check->client, application_free);
  g_clear_pointer (&check->server, application_free);
  check->config_changed = FALSE;
}

static void
check_free (gpointer data)
{
  ApplicationCheck *check = data;
  close (check->fd);
  application_free (check->previous);
  clear_attachment (check);
  g_free (check);
}

/* Proc files can be large or disappear midway through a read. Never use an
 * unbounded read, and never inspect another user's command/environment data. */
static gchar *
read_proc (GPid pid,
           const gchar *entry,
           gsize limit,
           gsize *length)
{
  gchar *path = g_strdup_printf ("/proc/%d/%s", (gint) pid, entry);
  gchar *bytes = NULL;
  struct stat info;
  gint fd = g_open (path, O_RDONLY | O_CLOEXEC | O_NONBLOCK, 0);
  gsize used = 0;

  g_free (path);
  if (fd < 0)
    return NULL;
  if (fstat (fd, &info) != 0 || info.st_uid != getuid () || !S_ISREG (info.st_mode))
    goto out;
  bytes = g_malloc (limit + 1);
  while (used < limit)
    {
      ssize_t count = read (fd, bytes + used, limit - used);
      if (count < 0 && errno == EINTR)
        continue;
      if (count < 0)
        goto invalid;
      if (count == 0)
        {
          bytes[used] = '\0';
          if (length != NULL)
            *length = used;
          goto out;
        }
      used += count;
    }
invalid:
  g_clear_pointer (&bytes, g_free);
out:
  close (fd);
  return bytes;
}

static Application *
read_application (GPid pid)
{
  gchar *contents = read_proc (pid, "stat", 4096, NULL);
  gchar *end = contents != NULL ? strrchr (contents, ')') : NULL;
  gchar **fields = NULL;
  gchar *path = NULL;
  Application *application = NULL;

  if (end == NULL || end[1] != ' ')
    goto out;
  fields = g_strsplit (end + 2, " ", 0);
  if (g_strv_length (fields) < 20 || fields[0][0] == 'Z' || fields[0][0] == 'X')
    goto out;
  application = g_new0 (Application, 1);
  application->pid = pid;
  application->group = (gint) g_ascii_strtoll (fields[2], NULL, 10);
  application->start = g_ascii_strtoull (fields[19], NULL, 10);
  path = g_strdup_printf ("/proc/%d/exe", (gint) pid);
  application->executable = g_file_read_link (path, NULL);
  if (application->executable == NULL || application->start == 0
      || g_stat (path, &application->image) != 0)
    goto invalid;
  if (g_str_has_suffix (application->executable, " (deleted)"))
    application->executable[strlen (application->executable) - strlen (" (deleted)")] = '\0';
  application->label = g_path_get_basename (application->executable);
  if (!g_path_is_absolute (application->executable) || !g_utf8_validate (application->label, -1, NULL))
    goto invalid;
  for (const gchar *p = application->label; *p != '\0'; p = g_utf8_next_char (p))
    if (g_unichar_iscntrl (g_utf8_get_char (p)))
      goto invalid;
  if (g_str_has_prefix (application->label, "python3") && application->group == pid)
    {
      application->launch_path = terminal_tmux_opsec_viewer_path (pid);
      if (application->launch_path != NULL)
        {
          g_free (application->label);
          application->label = g_strdup ("opsec-pi");
        }
    }
  else if (g_str_equal (application->label, "node") || g_str_equal (application->label, "nodejs"))
    {
      gsize size = 0;
      gchar *arguments = read_proc (pid, "cmdline", 65536, &size);
      /* Node's process title can leave the rest of its original argv zero-filled.
       * Match the daemon's single nonempty "pi" argument, not its padded size. */
      gsize offset = sizeof ("pi");
      if (size >= offset && memcmp (arguments, "pi", offset) == 0)
        {
          while (offset < size && arguments[offset] == '\0')
            offset++;
          if (offset == size)
            {
              g_free (application->label);
              application->label = g_strdup ("pi");
            }
        }
      g_free (arguments);
    }
  goto out;
invalid:
  g_clear_pointer (&application, application_free);
out:
  g_strfreev (fields);
  g_free (contents);
  g_free (path);
  return application;
}

static gboolean
same_application (const Application *a,
                  const Application *b)
{
  if (a == NULL || b == NULL)
    return a == b;
  return a->pid == b->pid && a->start == b->start
         && a->image.st_dev == b->image.st_dev && a->image.st_ino == b->image.st_ino
         && g_str_equal (a->executable, b->executable)
         && g_str_equal (a->label, b->label);
}

static gboolean
is_shell (const gchar *name)
{
  const gchar *shells[] = { "fish", "bash", "zsh", "sh", "dash", "ksh", NULL };
  return g_strv_contains (shells, name);
}

static gboolean
is_runtime (const gchar *name)
{
  const gchar *runtimes[] = { "node", "nodejs", "deno", "bun", "python", "python3", "ruby",
                              "perl", "php", "java", "dotnet", "lua", "env", NULL };
  return g_strv_contains (runtimes, name) || g_str_has_prefix (name, "python3.");
}

static gboolean
is_remote (const gchar *name)
{
  const gchar *names[] = { "ssh", "mosh", "mosh-client", "rlogin", "telnet", "sudo", "su", NULL };
  return g_strv_contains (names, name);
}

static gboolean
interactive_shell (Application *application)
{
  gsize size = 0;
  gchar *arguments = read_proc (application->pid, "cmdline", 65536, &size);
  gboolean interactive = arguments != NULL;

  for (gsize offset = arguments != NULL ? strlen (arguments) + 1 : 0; offset < size && interactive;)
    {
      const gchar *argument = arguments + offset;
      /* Only a known interactive/login invocation is a shell, not a script. */
      interactive = g_str_equal (argument, "-l") || g_str_equal (argument, "--login")
                    || g_str_equal (argument, "-i") || g_str_equal (argument, "--interactive");
      offset += strlen (argument) + 1;
    }
  g_free (arguments);
  return interactive;
}

static GArray *
process_children (GPid pid)
{
  gchar *path = g_strdup_printf ("/proc/%d/task", (gint) pid);
  GDir *tasks = g_dir_open (path, 0, NULL);
  GArray *children = g_array_new (FALSE, FALSE, sizeof (GPid));
  const gchar *task;
  guint count = 0;
  gboolean valid = tasks != NULL;

  g_free (path);
  while (valid && (task = g_dir_read_name (tasks)) != NULL)
    {
      gchar *entry = g_strdup_printf ("task/%s/children", task);
      gchar *contents = read_proc (pid, entry, 16384, NULL);
      gchar *position = contents;
      g_free (entry);
      if (++count > 256 || contents == NULL)
        valid = FALSE;
      while (valid && *position != '\0')
        {
          gchar *end;
          gint64 value = g_ascii_strtoll (position, &end, 10);
          if (value <= 1 || value > G_MAXINT || end == position || children->len >= 128)
            {
              valid = FALSE;
              break;
            }
          GPid child = (GPid) value;
          g_array_append_val (children, child);
          position = end;
          while (g_ascii_isspace (*position))
            position++;
        }
      g_free (contents);
    }
  if (tasks != NULL)
    g_dir_close (tasks);
  if (!valid)
    g_clear_pointer (&children, g_array_unref);
  return children;
}

static Application *
resolve_application (GPid pid,
                     gint group,
                     guint depth,
                     guint *remaining,
                     ApplicationCheck *attachment)
{
  Application *application, *selected = NULL;
  GArray *children;
  gboolean has_children;

  if (pid <= 1 || depth > 8 || *remaining == 0)
    return NULL;
  (*remaining)--;
  application = read_application (pid);
  if (application == NULL)
    return NULL;
  if (application->group != group || is_remote (application->label))
    goto out;
  if (g_str_equal (application->label, "tmux"))
    {
      GPid server_pid;
      gboolean changed;
      gint foreground = terminal_tmux_pane_and_server (pid, &server_pid, &changed);
      if (attachment != NULL && server_pid > 1)
        {
          attachment->client = g_steal_pointer (&application);
          attachment->server = read_application (server_pid);
          if (attachment->server != NULL && !g_str_equal (attachment->server->label, "tmux"))
            g_clear_pointer (&attachment->server, application_free);
          attachment->config_changed = changed;
        }
      /* Nested programs must not replace the outer terminal's attachment. */
      selected = resolve_application (foreground, foreground, depth + 1, remaining, NULL);
      goto out;
    }
  if (!is_shell (application->label) && !is_runtime (application->label))
    return application;

  children = process_children (pid);
  if (children == NULL)
    goto out;
  has_children = FALSE;
  for (guint i = 0; i < children->len; i++)
    {
      GPid child = g_array_index (children, GPid, i);
      Application *peer = read_application (child);
      if (peer != NULL && peer->group != group)
        {
          application_free (peer);
          continue;
        }
      /* After Update Terminal, Fish leads the foreground group and waits
       * for its tmux child. Only follow a unique same-group child. */
      if (has_children || peer == NULL)
        {
          application_free (peer);
          if (attachment != NULL)
            clear_attachment (attachment);
          g_clear_pointer (&selected, application_free);
          g_array_unref (children);
          goto out; /* A pipeline or unresolved peer is not one known application. */
        }
      has_children = TRUE;
      application_free (peer);
      selected = resolve_application (child, group, depth + 1, remaining, attachment);
    }
  g_array_unref (children);
  if (selected == NULL && !has_children && is_shell (application->label) && interactive_shell (application))
    {
      selected = application;
      application = NULL;
    }
out:
  application_free (application);
  return selected;
}

static gboolean
matches_executable (const gchar *candidate,
                    Application *application)
{
  struct stat info;
  gchar *resolved = realpath (candidate, NULL);
  gboolean matches = g_strcmp0 (resolved, application->executable) == 0
                     || (g_stat (candidate, &info) == 0
                         && info.st_dev == application->image.st_dev && info.st_ino == application->image.st_ino);
  g_free (resolved);
  return matches;
}

static gchar *
launch_path (Application *application)
{
  gchar *arguments = read_proc (application->pid, "cmdline", 65536, NULL);
  gchar *result = g_strdup (application->executable);

  if (arguments != NULL && arguments[0] != '\0')
    {
      gchar *candidate = NULL;
      if (g_path_is_absolute (arguments))
        {
          gchar *name = g_path_get_basename (arguments);
          /* An absolute native argv[0] retains a launch symlink across rebuilds.
           * An arbitrary exec -a alias must not redirect the version check. */
          if (matches_executable (arguments, application) || g_str_equal (name, application->label))
            candidate = g_strdup (arguments);
          g_free (name);
        }
      else
        {
          gchar *cwd_path = g_strdup_printf ("/proc/%d/cwd", (gint) application->pid);
          gchar *cwd = g_file_read_link (cwd_path, NULL);
          if (cwd != NULL && strchr (arguments, '/') != NULL)
            {
              gchar *relative = g_canonicalize_filename (arguments, cwd);
              if (matches_executable (relative, application))
                candidate = g_strdup (relative);
              g_free (relative);
            }
          else if (cwd != NULL)
            {
              gsize size;
              gchar *environment = read_proc (application->pid, "environ", 131072, &size);
              for (gsize offset = 0; environment != NULL && offset < size;)
                {
                  const gchar *entry = environment + offset;
                  if (g_str_has_prefix (entry, "PATH="))
                    {
                      gchar **paths = g_strsplit (entry + 5, ":", 129);
                      for (guint i = 0; paths[i] != NULL && i < 128; i++)
                        {
                          gchar *directory = g_canonicalize_filename (paths[i], cwd);
                          gchar *path = g_build_filename (directory, arguments, NULL);
                          g_free (directory);
                          if (matches_executable (path, application))
                            candidate = g_strdup (path);
                          g_free (path);
                          if (candidate != NULL)
                            break;
                        }
                      g_strfreev (paths);
                      break;
                    }
                  offset += strlen (entry) + 1;
                }
              g_free (environment);
            }
          g_free (cwd);
          g_free (cwd_path);
        }
      if (candidate != NULL)
        {
          g_free (result);
          result = candidate;
        }
    }
  g_free (arguments);
  return result;
}

static void
check_worker (GTask *task,
              gpointer source_object,
              gpointer task_data,
              GCancellable *cancellable)
{
  ApplicationCheck *check = task_data;
  Application *application = NULL;
#ifdef __linux__
  gint group = tcgetpgrp (check->fd);
  guint remaining = 128;

  application = resolve_application (group, group, 0, &remaining, check);
  if (application != NULL)
    {
      Application *after;
      if (application->launch_path == NULL)
        application->launch_path = same_application (application, check->previous)
          ? g_strdup (check->previous->launch_path) : launch_path (application);
      after = read_application (application->pid);
      if (!same_application (application, after))
        g_clear_pointer (&application, application_free);
      application_free (after);
    }
  if (tcgetpgrp (check->fd) != group)
    {
      g_clear_pointer (&application, application_free);
      clear_attachment (check);
    }
#endif
  g_task_return_pointer (task, application, application_free);
}

static void
build_checked (TerminalFreshnessClient *client,
               TerminalApplicationMonitor *monitor)
{
  g_signal_emit_by_name (monitor, "changed");
}

static void
clear_application (TerminalApplicationMonitor *monitor)
{
  terminal_freshness_client_set_target (monitor->freshness, 0, 0, 0, 0, NULL);
  g_clear_pointer (&monitor->application, application_free);
}

static void
track_image (TerminalFreshnessClient *freshness, Application *image)
{
  /* Ask the service to resolve each process's own published installation. */
  if (image != NULL)
    terminal_freshness_client_set_target (freshness, image->pid, image->start,
                                          image->image.st_dev, image->image.st_ino, NULL);
  else
    terminal_freshness_client_set_target (freshness, 0, 0, 0, 0, NULL);
}

static void
check_finished (GObject *object,
                GAsyncResult *result,
                gpointer data)
{
  TerminalApplicationMonitor *monitor = TERMINAL_APPLICATION_MONITOR (object);
  ApplicationCheck *check = g_task_get_task_data (G_TASK (result));
  Application *application = g_task_propagate_pointer (G_TASK (result), NULL);

  monitor->checking = FALSE;
  if (check->generation == monitor->generation)
    {
      track_image (monitor->client_freshness, check->client);
      track_image (monitor->server_freshness, check->server);
      if (monitor->config_changed != check->config_changed)
        {
          monitor->config_changed = check->config_changed;
          g_signal_emit_by_name (monitor, "changed");
        }
      if (!same_application (application, monitor->application))
        {
          clear_application (monitor);
          monitor->application = application;
          application = NULL;
          if (monitor->application != NULL)
            {
              terminal_freshness_client_set_target (monitor->freshness, monitor->application->pid,
                monitor->application->start, monitor->application->image.st_dev,
                monitor->application->image.st_ino, monitor->application->launch_path);
            }
          g_signal_emit_by_name (monitor, "changed");
        }
    }
  application_free (application);
  if (monitor->check_again)
    {
      monitor->check_again = FALSE;
      terminal_application_monitor_refresh (monitor);
    }
}

void
terminal_application_monitor_refresh (TerminalApplicationMonitor *monitor)
{
  ApplicationCheck *check;
  GTask *task;
  if (monitor->fd < 0 || monitor->child_pid <= 1)
    return;
  if (monitor->checking)
    {
      monitor->check_again = TRUE;
      return;
    }
  check = g_new0 (ApplicationCheck, 1);
  check->fd = fcntl (monitor->fd, F_DUPFD_CLOEXEC, 3);
  if (check->fd < 0)
    {
      g_free (check);
      return;
    }
  check->generation = monitor->generation;
  if (monitor->application != NULL)
    {
      check->previous = g_new (Application, 1);
      *check->previous = *monitor->application;
      check->previous->executable = g_strdup (monitor->application->executable);
      check->previous->label = g_strdup (monitor->application->label);
      check->previous->launch_path = g_strdup (monitor->application->launch_path);
    }
  monitor->checking = TRUE;
  task = g_task_new (monitor, NULL, check_finished, NULL);
  g_task_set_task_data (task, check, check_free);
  g_task_run_in_thread (task, check_worker);
  g_object_unref (task);
}

void
terminal_application_monitor_set_target (TerminalApplicationMonitor *monitor,
                                         gint pty_fd,
                                         GPid child_pid)
{
  if (monitor->original_fd == pty_fd && monitor->child_pid == child_pid)
    return;
  monitor->generation++;
  if (monitor->fd >= 0)
    close (monitor->fd);
  monitor->original_fd = pty_fd;
  monitor->fd = pty_fd >= 0 ? fcntl (pty_fd, F_DUPFD_CLOEXEC, 3) : -1;
  monitor->child_pid = child_pid;
  monitor->config_changed = FALSE;
  track_image (monitor->client_freshness, NULL);
  track_image (monitor->server_freshness, NULL);
  clear_application (monitor);
  g_signal_emit_by_name (monitor, "changed");
  terminal_application_monitor_refresh (monitor);
}

const gchar *
terminal_application_monitor_get_label (TerminalApplicationMonitor *monitor)
{
  return monitor->application != NULL ? monitor->application->label : NULL;
}

const gchar *
terminal_application_monitor_get_update_target (TerminalApplicationMonitor *monitor,
                                                GPid *pid,
                                                guint64 *start_ticks)
{
  const Application *application = monitor->application;
  if (application == NULL)
    return NULL;
  const gchar *label = application->label;
  if (g_str_has_prefix (label, "agy."))
    {
      const gchar *timestamp = label + strlen ("agy.");
      gsize digits = strspn (timestamp, "0123456789");
      if (digits > 0 && g_str_equal (timestamp + digits, ".old"))
        label = "agy";
    }
  /* These are the backend's single-program recipes, not a detection allowlist.
   * In particular, tmux is a container for its active pane, not a menu target. */
  const gchar *supported[] = { "codex", "fish", "pi", "agy", "opsec-pi", NULL };
  if (!g_strv_contains (supported, label))
    return NULL;
  if (pid != NULL)
    *pid = application->pid;
  if (start_ticks != NULL)
    *start_ticks = application->start;
  return label;
}

gboolean
terminal_application_monitor_is_stale (TerminalApplicationMonitor *monitor)
{
  return terminal_freshness_client_is_stale (monitor->freshness);
}

gboolean
terminal_application_monitor_reload_required (TerminalApplicationMonitor *monitor)
{
  const gchar *label = terminal_application_monitor_get_label (monitor);
  if (g_strcmp0 (label, "pi") == 0)
    return terminal_freshness_client_pi_reload_required (monitor->freshness);
  return g_strcmp0 (label, "fish") == 0
         && !terminal_application_monitor_is_stale (monitor)
         && terminal_freshness_client_fish_config_changed (monitor->freshness);
}

/* Match labels only at the beginning or as an explicit " - label" component,
 * including command-and-directory titles, never incidental words inside prose.
 * Accept a legacy application-owned strike without adding a second combining
 * character. */
gchar *
terminal_application_title_format (const gchar *title,
                                   const gchar *label,
                                   gboolean stale,
                                   gboolean reload_required)
{
  /* Breeze and Application Launcher render the plain-text low line in yellow.
   * A replaced executable still takes precedence over a newer config. */
  const gboolean can_reload = g_strcmp0 (label, "fish") == 0 || g_strcmp0 (label, "pi") == 0;
  const gunichar mark = stale ? 0x336 : (can_reload && reload_required ? 0x332 : 0);
  GString *result = g_string_new (NULL);
  gboolean found = FALSE;
  gboolean is_agy, is_pi, is_codex;
  if (label == NULL || label[0] == '\0' || !g_utf8_validate (label, -1, NULL)
      || !g_utf8_validate (title, -1, NULL))
    {
      g_string_free (result, TRUE);
      return g_strdup (title);
    }

  /* agy's updater renames the running image to agy.<timestamp>.old.
   * Keep that filename for process identification and use agy in the title. */
  if (g_str_has_prefix (label, "agy."))
    {
      const gchar *timestamp = label + strlen ("agy.");
      gsize digits = strspn (timestamp, "0123456789");
      if (digits > 0 && g_str_equal (timestamp + digits, ".old"))
        label = "agy";
    }
  is_agy = g_str_equal (label, "agy");
  is_pi = g_str_equal (label, "pi");
  is_codex = g_str_equal (label, "codex");

  for (const gchar *position = title; *position != '\0';)
    {
      const gchar *cursor = position;
      const gchar *letter = label;
      const gchar *suffix;
      gboolean boundary = position == title || (position - title >= 3 && strncmp (position - 3, " - ", 3) == 0);
      /* Pi uses the Greek letter pi as the application component of its title. */
      if (is_pi && boundary && g_unichar_tolower (g_utf8_get_char (cursor)) == 0x03c0)
        letter = "\317\200";
      while (boundary && *letter != '\0' && *cursor != '\0'
             && g_unichar_tolower (g_utf8_get_char (letter)) == g_unichar_tolower (g_utf8_get_char (cursor)))
        {
          letter = g_utf8_next_char (letter);
          cursor = g_utf8_next_char (cursor);
          if (g_str_has_prefix (cursor, "\314\266") || (can_reload && g_str_has_prefix (cursor, "\314\262")))
            cursor += 2;
        }
      suffix = cursor;
      /* Skip the activity frame only for the boundary check, not for output. */
      if (boundary && *letter == '\0' && is_codex && *suffix == ' ' && suffix[1] != '\0'
          && g_utf8_strchr ("\u280b\u2819\u2839\u2838\u283c\u2834\u2826\u2827\u2807\u280f",
                            -1, g_utf8_get_char (suffix + 1)) != NULL)
        suffix = g_utf8_next_char (suffix + 1);
      if (boundary && *letter == '\0' && is_agy
          && (g_str_has_prefix (suffix, " -c ") || g_str_equal (suffix, " -c")))
        suffix += strlen (" -c");
      if (boundary && *letter == '\0'
          && (*suffix == '\0' || g_str_has_prefix (suffix, " - ") || g_str_has_prefix (suffix, ": ")
              || g_str_has_prefix (suffix, " /") || g_str_has_prefix (suffix, " ~/")
              || g_str_equal (suffix, " ~") || g_str_has_prefix (suffix, " ~ - ")))
        {
          while (position < cursor)
            {
              gunichar character = g_utf8_get_char (position);
              if (character != 0x336 && !(can_reload && character == 0x332))
                {
                  g_string_append_unichar (result, character);
                  if (mark != 0)
                    g_string_append_unichar (result, mark);
                }
              position = g_utf8_next_char (position);
            }
          found = TRUE;
        }
      else
        {
          g_string_append_len (result, position, g_utf8_next_char (position) - position);
          position = g_utf8_next_char (position);
        }
    }
  if (mark != 0 && !found)
    {
      GString *prefix = g_string_new (NULL);
      for (const gchar *p = label; *p != '\0'; p = g_utf8_next_char (p))
        {
          g_string_append_unichar (prefix, g_utf8_get_char (p));
          g_string_append_unichar (prefix, mark);
        }
      g_string_prepend (result, " - ");
      g_string_prepend (result, prefix->str);
      g_string_free (prefix, TRUE);
    }
  return g_string_free (result, FALSE);
}

gchar *
terminal_application_monitor_format_title (TerminalApplicationMonitor *monitor,
                                           const gchar *title)
{
  /* Only the leading tmux component belongs to the server. A session,
   * directory or task later in the caption can also be named "tmux". */
  static const gchar *const prefixes[] = { "tmux", "t\u0332m\u0332u\u0332x\u0332", "t\u0336m\u0336u\u0336x\u0336" };
  g_autofree gchar *server_title = NULL;
  gboolean red = terminal_freshness_client_is_stale (monitor->server_freshness);
  gboolean yellow = monitor->config_changed || terminal_freshness_client_is_stale (monitor->client_freshness);
  if (red || yellow || terminal_freshness_client_is_known (monitor->server_freshness)
      || terminal_freshness_client_is_known (monitor->client_freshness))
    {
      const gchar *prefix = prefixes[red ? 2 : yellow ? 1 : 0];
      for (guint i = 0; i < G_N_ELEMENTS (prefixes); i++)
        {
          if (!g_str_has_prefix (title, prefixes[i]))
            continue;
          const gchar *suffix = title + strlen (prefixes[i]);
          if (g_str_has_prefix (suffix, " - ") || g_str_has_prefix (suffix, ": "))
            {
              if (prefix != prefixes[i])
                title = server_title = g_strconcat (prefix, suffix, NULL);
              break;
            }
        }
    }
  if (monitor->application == NULL || g_str_equal (monitor->application->label, "opsec-pi")
      || !terminal_freshness_client_is_known (monitor->freshness))
    return server_title != NULL ? g_steal_pointer (&server_title) : g_strdup (title);
  gboolean reload = terminal_application_monitor_reload_required (monitor);
  return terminal_application_title_format (title, terminal_application_monitor_get_label (monitor),
                                            terminal_application_monitor_is_stale (monitor) && !reload, reload);
}

static void
terminal_application_monitor_finalize (GObject *object)
{
  TerminalApplicationMonitor *monitor = TERMINAL_APPLICATION_MONITOR (object);
  if (monitor->fd >= 0)
    close (monitor->fd);
  g_signal_handlers_disconnect_by_data (monitor->freshness, monitor);
  g_signal_handlers_disconnect_by_data (monitor->server_freshness, monitor);
  g_signal_handlers_disconnect_by_data (monitor->client_freshness, monitor);
  g_clear_object (&monitor->client_freshness);
  g_clear_object (&monitor->server_freshness);
  clear_application (monitor);
  g_clear_object (&monitor->freshness);
  G_OBJECT_CLASS (terminal_application_monitor_parent_class)->finalize (object);
}

static void
terminal_application_monitor_class_init (TerminalApplicationMonitorClass *klass)
{
  G_OBJECT_CLASS (klass)->finalize = terminal_application_monitor_finalize;
  g_signal_new ("changed", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST,
                0, NULL, NULL, NULL, G_TYPE_NONE, 0);
}

static void
terminal_application_monitor_init (TerminalApplicationMonitor *monitor)
{
  monitor->fd = -1;
  monitor->original_fd = -1;
  monitor->freshness = terminal_freshness_client_new ();
  monitor->server_freshness = terminal_freshness_client_new ();
  monitor->client_freshness = terminal_freshness_client_new ();
  g_signal_connect_object (monitor->client_freshness, "changed", G_CALLBACK (build_checked), monitor, 0);
  g_signal_connect_object (monitor->server_freshness, "changed", G_CALLBACK (build_checked), monitor, 0);
  g_signal_connect_object (monitor->freshness, "changed", G_CALLBACK (build_checked), monitor, 0);
}

TerminalApplicationMonitor *
terminal_application_monitor_new (void)
{
  return g_object_new (TERMINAL_TYPE_APPLICATION_MONITOR, NULL);
}
