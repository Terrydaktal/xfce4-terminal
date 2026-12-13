/* Exercise the private VTE renderer with mouse reports and tmux-style repaints. */
#include <gtk/gtk.h>
#include <vte/vte.h>

extern void
vte_terminal_set_xfce_smooth_scroll_output (VteTerminal *, gboolean, guint, guint, guint);
extern void
vte_terminal_set_xfce_smooth_scroll_wheel (VteTerminal *, gboolean, double, guint, guint);

enum
{
  WHEEL = 1,
  OUTPUT = 2,
  INSET = 4,
  ROWS = 22,
  EDITED_FOOTER = 49,
  STEP = 5,
  RED_LINE = 17,
  BLUE_LINE = 30
};

/* Repaint individual lines instead of using a terminal scroll command. Keep
 * the status line fixed. A blue marker enters on the last row of history. */
static void
repaint (VteTerminal *terminal, int first)
{
  g_autoptr (GString) frame = g_string_new (NULL);

  for (int row = 1; row < ROWS; row++)
    {
      int line = first + row - 1;
      g_string_append_printf (frame, "\033[%d;1H\033[2K", row);
      /* The app paints the selection background on the history text
       * immediately above the red marker. */
      if (line == RED_LINE - 1)
        g_string_append (frame, "\033[48;2;0;255;0m    ");
      if (line == RED_LINE)
        g_string_append (frame, "\033[48;2;255;0;0m    \033[0m");
      if (line == BLUE_LINE)
        g_string_append (frame, "\033[48;2;0;0;255m    \033[0m");
      if (line % 3 != 0 || line == BLUE_LINE)
        g_string_append_printf (frame, "history %d", line);
      if (line == RED_LINE - 1)
        g_string_append (frame, "\033[0m");
      /* A wrapped line may change as it crosses the edge of the pane. */
      if (line == 25 && row == ROWS - 1)
        g_string_append (frame, " (wrapped)");
    }
  g_string_append_printf (frame, "\033[%d;1Htmux status", ROWS);
  vte_terminal_feed (terminal, frame->str, frame->len);
}

static void
record_report (VteTerminal *terminal G_GNUC_UNUSED, const gchar *text, guint length, GString *report)
{
  g_string_append_len (report, text, length);
}

/* GTK3 has no public setter for this flag. Mark just the artificial
 * toplevel event in this test executable, without using private GDK data. */
static GdkEvent *emulated_notch;

gboolean
gdk_event_get_pointer_emulated (GdkEvent *event)
{
  return event == emulated_notch;
}

static void
paired_wheel (GtkWidget *widget, GdkScrollDirection direction)
{
  GtkWidget *window = gtk_widget_get_toplevel (widget);
  GdkDevice *pointer = gdk_seat_get_pointer (gdk_display_get_default_seat (gtk_widget_get_display (widget)));
  g_autoptr (GString) report = g_string_new (NULL);
  gulong handler = g_signal_connect (widget, "commit", G_CALLBACK (record_report), report);

  /* On Wayland the emulated notch reaches the window, then the 15-degree
   * smooth event reaches the terminal. Two successive clicks expose an
   * incorrectly accumulated half step on the second click. */
  const gchar *expected = direction == GDK_SCROLL_UP ? "\033[<64;1;1M" : "\033[<65;1;1M";
  g_autofree gchar *batch = g_strconcat (expected, expected, NULL);
  for (guint i = 0; i < 5; i++)
    {
      GdkEvent *scroll = gdk_event_new (GDK_SCROLL);
      scroll->scroll.window = g_object_ref (gtk_widget_get_window (window));
      scroll->scroll.direction = direction;
      scroll->scroll.time = 1000 + i * 100;
      gdk_event_set_device (scroll, pointer);
      gdk_event_set_source_device (scroll, pointer);
      emulated_notch = scroll;
      gtk_widget_event (window, scroll);
      emulated_notch = NULL;
      g_assert_cmpuint (report->len, ==, 0);
      g_set_object (&scroll->scroll.window, gtk_widget_get_window (widget));
      scroll->scroll.direction = GDK_SCROLL_SMOOTH;
      /* The last frame carries two notches in one axis update. */
      scroll->scroll.delta_y = (direction == GDK_SCROLL_UP ? -1.5 : 1.5) * (i == 4 ? 2 : 1);
      g_assert_true (gtk_widget_event (widget, scroll));
      g_assert_cmpstr (report->str, ==, i == 4 ? batch : expected);
      g_string_truncate (report, 0);
      gdk_event_free (scroll);
    }
  g_signal_handler_disconnect (widget, handler);
}

static void
mouse_report (GtkWidget *widget, GdkEventType type, int row, GdkModifierType state,
              GdkScrollDirection direction, const gchar *expected)
{
  GdkSeat *seat = gdk_display_get_default_seat (gtk_widget_get_display (widget));
  GdkDevice *pointer = gdk_seat_get_pointer (seat);
  g_autoptr (GString) report = g_string_new (NULL);
  gulong handler = g_signal_connect (widget, "commit", G_CALLBACK (record_report), report);
  GdkEvent *event = gdk_event_new (type);
  int y = 2 + (row - 1) * vte_terminal_get_char_height (VTE_TERMINAL (widget));

  /* VTE only accepts pointer coordinates on its input window. */
  g_autoptr (GList) children = gdk_window_get_children (gtk_widget_get_window (widget));
  for (GList *child = children; child != NULL; child = child->next)
    {
      gpointer owner;
      gdk_window_get_user_data (child->data, &owner);
      if (owner == widget && gdk_window_is_input_only (child->data))
        {
          event->any.window = g_object_ref (child->data);
          break;
        }
    }
  g_assert_nonnull (event->any.window);
  if (type == GDK_SCROLL)
    {
      event->scroll.x = 2;
      event->scroll.y = y;
      event->scroll.state = state;
      event->scroll.direction = direction;
    }
  else if (type == GDK_MOTION_NOTIFY)
    {
      event->motion.x = 2;
      event->motion.y = y;
      event->motion.state = state;
    }
  else
    {
      event->button.x = 2;
      event->button.y = y;
      event->button.state = state;
      event->button.button = 1;
    }
  gdk_event_set_device (event, pointer);
  gboolean handled = gtk_widget_event (widget, event);
  if (type == GDK_SCROLL)
    g_assert_true (handled);
  gdk_event_free (event);
  g_signal_handler_disconnect (widget, handler);
  g_assert_cmpstr (report->str, ==, expected);
}

static void
wheel (GtkWidget *widget, GdkScrollDirection direction)
{
  mouse_report (widget, GDK_SCROLL, 1, 0, direction,
                direction == GDK_SCROLL_UP ? "\033[<64;1;1M" : "\033[<65;1;1M");
}

/* The scrollbar never moves on the alternate screen. Sample the actual
 * rendered pixels so an immediate jump to the correct text fails the test. */
static GdkPixbuf *
pixel_strip (GtkWidget *window, int x)
{
  cairo_surface_t *surface = gtk_offscreen_window_get_surface (GTK_OFFSCREEN_WINDOW (window));
  return gdk_pixbuf_get_from_surface (surface, x, 0, 1, gtk_widget_get_allocated_height (window));
}

static int
marker_y (GtkWidget *window, int x, int cell_height)
{
  g_autoptr (GdkPixbuf) strip = pixel_strip (window, x);
  const guchar *pixels = gdk_pixbuf_read_pixels (strip);
  int red = -1, green = -1;

  for (int y = 0; y < gdk_pixbuf_get_height (strip); y++)
    {
      const guchar *pixel = pixels + y * gdk_pixbuf_get_rowstride (strip);
      if (green < 0 && pixel[1] > 200 && pixel[0] < 50 && pixel[2] < 50)
        green = y;
      if (red < 0 && pixel[0] > 200 && pixel[1] < 50 && pixel[2] < 50)
        {
          red = y;
          g_assert_cmpint (green, ==, red - cell_height);
        }
      if (pixel[2] > 200 && pixel[0] < 50 && pixel[1] < 50)
        {
          /* The last row must travel with the text, never appear early. */
          g_assert_cmpint (red, >=, 0);
          g_assert_cmpint (y - red, ==, (BLUE_LINE - RED_LINE) * cell_height);
          break;
        }
    }
  return red;
}

static int
wait_for_marker (GtkWidget *window, int start, int rows, gboolean smooth)
{
  VteTerminal *terminal = VTE_TERMINAL (gtk_bin_get_child (GTK_BIN (window)));
  int x = 2 * vte_terminal_get_char_width (terminal);
  int cell_height = vte_terminal_get_char_height (terminal);
  int target = start + rows * cell_height;
  gint64 deadline = g_get_monotonic_time () + 3 * G_USEC_PER_SEC;
  gboolean first_half = FALSE, second_half = FALSE;
  int y = -1;

  do
    {
      if (!g_main_context_iteration (NULL, FALSE))
        {
          g_usleep (1000);
          continue;
        }
      y = marker_y (window, x, cell_height);
      if (start < 0)
        {
          if (y >= 0)
            return y;
          continue;
        }
      g_assert_cmpint (y, >=, MIN (start, target));
      g_assert_cmpint (y, <=, MAX (start, target));
      if (y == target)
        break;
      if (y != start)
        {
          g_assert_true (smooth);
          if ((y - start) % cell_height != 0)
            {
              first_half |= ABS (y - start) < ABS (target - y);
              second_half |= ABS (y - start) > ABS (target - y);
            }
        }
    }
  while (g_get_monotonic_time () < deadline);

  g_assert_cmpint (y, >=, 0);
  g_assert_cmpint (y, ==, target);
  g_assert_cmpint (first_half, ==, smooth);
  g_assert_cmpint (second_half, ==, smooth);
  return y;
}

static GtkWidget *
tmux_window (guint flags, guint duration, int rows)
{
  GtkWidget *window = gtk_offscreen_window_new ();
  GtkWidget *widget = vte_terminal_new ();
  VteTerminal *terminal = VTE_TERMINAL (widget);

  vte_terminal_set_xfce_smooth_scroll_output (terminal, (flags & OUTPUT) != 0, 70, 70, 8);
  vte_terminal_set_xfce_smooth_scroll_wheel (terminal, (flags & WHEEL) != 0, 2.1, duration, 80);
  vte_terminal_set_size (terminal, 32, rows);
  /* Like a real tab bar, put the terminal below the window origin.
   * Redrawing at y=0 leaves a stale strip just above a fixed footer. */
  if (flags & INSET)
    gtk_widget_set_margin_top (widget, 35);
  gtk_container_add (GTK_CONTAINER (window), widget);
  GtkRequisition natural;
  gtk_widget_show (widget);
  gtk_widget_get_preferred_size (widget, NULL, &natural);
  gtk_widget_set_size_request (widget, natural.width, natural.height);
  gtk_widget_show_all (window);
  vte_terminal_feed (terminal, "\033[?1049h\033[?25l\033[?1002h\033[?1006h", -1);
  return window;
}

static void
tmux_scroll (gconstpointer data)
{
  guint flags = GPOINTER_TO_UINT (data);
  gboolean smooth_wheel = (flags & WHEEL) != 0;
  gboolean smooth_output = (flags & OUTPUT) != 0;
  GtkWidget *window = tmux_window (flags, 280, ROWS);
  GtkWidget *widget = gtk_bin_get_child (GTK_BIN (window));
  VteTerminal *terminal = VTE_TERMINAL (widget);

  repaint (terminal, 10);
  int y = wait_for_marker (window, -1, 0, FALSE);

  wheel (widget, GDK_SCROLL_UP);
  repaint (terminal, 10 - STEP);
  y = wait_for_marker (window, y, STEP, smooth_wheel);

  wheel (widget, GDK_SCROLL_DOWN);
  repaint (terminal, 10);
  y = wait_for_marker (window, y, -STEP, smooth_wheel);

  /* Output arriving without a wheel report follows the other preference. */
  repaint (terminal, 10 + STEP);
  wait_for_marker (window, y, -STEP, smooth_output);
  paired_wheel (widget, GDK_SCROLL_UP);
  paired_wheel (widget, GDK_SCROLL_DOWN);
  gtk_widget_destroy (window);
}

/* tmux owns this drag. Keep button 1 pressed across both wheel reports and
 * require the same fractional movement as the wheel-only case. */
static void
tmux_wheel_drag (void)
{
  GtkWidget *window = tmux_window (WHEEL, 280, ROWS);
  GtkWidget *widget = gtk_bin_get_child (GTK_BIN (window));
  VteTerminal *terminal = VTE_TERMINAL (widget);

  repaint (terminal, 10);
  int y = wait_for_marker (window, -1, 0, FALSE);
  mouse_report (widget, GDK_BUTTON_PRESS, 7, 0, 0, "\033[<0;1;7M");
  mouse_report (widget, GDK_MOTION_NOTIFY, 5, GDK_BUTTON1_MASK, 0, "\033[<32;1;5M");
  mouse_report (widget, GDK_SCROLL, 5, GDK_BUTTON1_MASK, GDK_SCROLL_UP, "\033[<64;1;5M");
  repaint (terminal, 10 - STEP);
  y = wait_for_marker (window, y, STEP, TRUE);

  mouse_report (widget, GDK_SCROLL, 5, GDK_BUTTON1_MASK, GDK_SCROLL_DOWN, "\033[<65;1;5M");
  repaint (terminal, 10);
  wait_for_marker (window, y, -STEP, TRUE);
  mouse_report (widget, GDK_BUTTON_RELEASE, 5, GDK_BUTTON1_MASK, 0, "\033[<0;1;5m");
  gtk_widget_destroy (window);
}

/* Encode the line number in the green channel so we can track motion after
 * all the original lines have left the pane. Tint the fixed status line with
 * the requested position to tell when VTE has painted each reply. */
static void
burst_rows (VteTerminal *terminal, int first, int top, int bottom)
{
  g_autoptr (GString) frame = g_string_new (NULL);
  int rows = vte_terminal_get_row_count (terminal);
  for (int row = top; row <= bottom && row < rows; row++)
    {
      int line = first + row - 1;
      g_string_append_printf (frame, "\033[%d;1H\033[48;2;255;%d;0m    \033[0mhistory %d", row, line, line);
    }
  if (bottom == rows)
    g_string_append_printf (frame, "\033[%d;1H\033[48;2;0;%d;255m    \033[0mtmux status", rows, first);
  vte_terminal_feed (terminal, frame->str, frame->len);
}

static void
burst_repaint (VteTerminal *terminal, int first)
{
  burst_rows (terminal, first, 1, vte_terminal_get_row_count (terminal));
}

static int
burst_position (GdkPixbuf *strip, int height, int footer, int *reply)
{
  const guchar *pixels = gdk_pixbuf_read_pixels (strip);
  int top = -1, line = -1, position = -1;

  for (int y = 0; y < gdk_pixbuf_get_height (strip); y++)
    {
      const guchar *pixel = pixels + y * gdk_pixbuf_get_rowstride (strip);
      if (pixel[0] == 0 && pixel[2] == 255)
        {
          g_assert_cmpint (y - top, ==, (footer - 1) * height);
          *reply = pixel[1];
          return position;
        }
      if (pixel[0] != 255 || pixel[2] != 0)
        continue;
      if (top < 0)
        top = y;
      else if (pixel[1] != line)
        {
          /* Every row boundary must give the same position, including
           * the seam between the outgoing strip and the new frame. */
          g_assert_cmpint (pixel[1], ==, line + 1);
          int offset = pixel[1] * height - (y - top);
          if (position < 0)
            position = offset;
          g_assert_cmpint (position, ==, offset);
        }
      line = pixel[1];
    }
  return -1;
}

/* A tmux redraw can cross a paint boundary in the middle of the transcript.
 * The second half must move with the first, even when the application keeps
 * its cursor hidden during output. A missing second read must not freeze it. */
static void
tmux_split (gconstpointer data)
{
  guint mode = GPOINTER_TO_UINT (data);
  GtkWidget *window = tmux_window (WHEEL | OUTPUT, 280, ROWS);
  GtkWidget *widget = gtk_bin_get_child (GTK_BIN (window));
  VteTerminal *terminal = VTE_TERMINAL (widget);
  int x = 2 * vte_terminal_get_char_width (terminal);
  int height = vte_terminal_get_char_height (terminal);
  int first = 50, target = mode == WHEEL ? first - STEP : first + 1;
  gint64 deadline = g_get_monotonic_time () + 3 * G_USEC_PER_SEC;
  gint64 resume = 0;
  gboolean moving = FALSE;
  int position = -1, reply = -1;
  glong footer_row = -1;

  burst_repaint (terminal, first);
  if (mode == WHEEL)
    vte_terminal_feed (terminal, "\033[?25h", -1);
  while (g_get_monotonic_time () < deadline)
    {
      if (!g_main_context_iteration (NULL, FALSE))
        g_usleep (1000);
      g_autoptr (GdkPixbuf) strip = pixel_strip (window, x);
      if (resume && !mode)
        {
          /* Only the top half was sent, so the two halves will disagree. */
          const guchar *pixels = gdk_pixbuf_read_pixels (strip);
          reply = pixels[height / 2 * gdk_pixbuf_get_rowstride (strip) + 1];
          if (reply == target)
            break;
          continue;
        }
      position = burst_position (strip, height, ROWS, &reply);
      if (!resume)
        {
          if (position != first * height)
            continue;
          vte_terminal_get_cursor_position (terminal, NULL, &footer_row);
          if (mode == WHEEL)
            wheel (widget, GDK_SCROLL_UP);
          vte_terminal_feed (terminal, "\033[?25l", -1);
          burst_rows (terminal, target, 1, ROWS / 2);
          resume = g_get_monotonic_time () + 24 * G_TIME_SPAN_MILLISECOND;
          if (!mode)
            deadline = g_get_monotonic_time () + 350 * G_TIME_SPAN_MILLISECOND;
        }
      else if (resume > 0)
        {
          g_assert_cmpint (position, ==, first * height);
          /* Require a separate parser pass even on a slow test display. */
          glong row;
          vte_terminal_get_cursor_position (terminal, NULL, &row);
          if (row == footer_row || g_get_monotonic_time () < resume)
            continue;
          burst_rows (terminal, target, ROWS / 2 + 1, ROWS);
          if (mode == WHEEL)
            vte_terminal_feed (terminal, "\033[?25h", -1);
          resume = -1;
        }
      else
        {
          g_assert_cmpint (position, >=, MIN (first, target) * height);
          g_assert_cmpint (position, <=, MAX (first, target) * height);
          moving |= position % height != 0;
          if (position == target * height)
            break;
        }
    }
  g_assert_cmpint (reply, ==, target);
  if (mode)
    {
      g_assert_true (moving);
      g_assert_cmpint (position, ==, target * height);
    }
  gtk_widget_destroy (window);
}

static void
tmux_burst (gconstpointer data)
{
  int reports = GPOINTER_TO_INT (data);
  GdkScrollDirection direction = reports < 0 ? GDK_SCROLL_UP : GDK_SCROLL_DOWN;
  GtkWidget *window = tmux_window (WHEEL, 600, ROWS);
  GtkWidget *widget = gtk_bin_get_child (GTK_BIN (window));
  VteTerminal *terminal = VTE_TERMINAL (widget);
  int x = 2 * vte_terminal_get_char_width (terminal);
  int height = vte_terminal_get_char_height (terminal);
  int sign = direction == GDK_SCROLL_UP ? -1 : 1;
  int first = 50, previous = first * height;
  int target = first + sign * 6 * STEP;
  gint64 deadline = g_get_monotonic_time () + 3 * G_USEC_PER_SEC;
  gboolean settling = FALSE, reversed = FALSE;

  burst_repaint (terminal, first);
  do
    {
      if (!g_main_context_iteration (NULL, FALSE))
        {
          g_usleep (1000);
          continue;
        }
      g_autoptr (GdkPixbuf) strip = pixel_strip (window, x);
      int reply = -1;
      int position = burst_position (strip, height, ROWS, &reply);
      if (position < 0)
        continue;

      /* Six five-row reports exceed the 21-row viewport. Two repaints
       * of three reports each also exercise the strip's hard limit. */
      int travel = (position - previous) * sign;
      g_assert_cmpint (travel, >=, 0);
      g_assert_cmpint (travel, <, MAX (2, ABS (reports)) * STEP * height);
      g_assert_cmpint ((reply * height - position) * sign, >=, 0);
      previous = position;
      if (reply == target)
        {
          if (position == target * height)
            break;
          /* Opposite reports can cancel within a single tmux repaint.
           * The earlier burst must still finish animating. */
          if (ABS (reports) == 1 && !reversed)
            {
              reversed = TRUE;
              wheel (widget, GDK_SCROLL_UP);
              wheel (widget, GDK_SCROLL_DOWN);
              vte_terminal_feed (terminal, "\033[H\033[5L\033[5M", -1);
              burst_repaint (terminal, first);
            }
          settling |= position % height != 0;
        }
      else if (reply == first)
        {
          for (int i = 0; i < ABS (reports); i++)
            wheel (widget, direction);
          first += reports * STEP;
          burst_repaint (terminal, first);
        }
    }
  while (g_get_monotonic_time () < deadline);

  g_assert_cmpint (previous, ==, target * height);
  g_assert_true (settling);
  gtk_widget_destroy (window);
}

/* Reverse a notch in flight, then scroll a full pane in the new direction.
 * Trigger reports from visible travel so they overlap even at high refresh. */
static void
tmux_manual_wheel (gconstpointer data)
{
  enum { VIEW_ROWS = 33, NOTCH = 9, DURATION = 155, ORIGIN = 100 };
  const int steps[] = { 0, 1, 0, -1, -2, -3, -4, -5 };
  int step = GPOINTER_TO_INT (data) * NOTCH;
  GtkWidget *window = tmux_window (WHEEL, DURATION, VIEW_ROWS);
  GtkWidget *widget = gtk_bin_get_child (GTK_BIN (window));
  VteTerminal *terminal = VTE_TERMINAL (widget);
  GdkFrameClock *clock = gtk_widget_get_frame_clock (widget);
  int x = 2 * vte_terminal_get_char_width (terminal);
  int height = vte_terminal_get_char_height (terminal);
  int painted = ORIGIN, previous = painted * height;
  gint64 previous_time = 0;
  gint64 deadline = g_get_monotonic_time () + 3 * G_USEC_PER_SEC;

  for (guint i = 0; i < G_N_ELEMENTS (steps); i++)
    {
      int target = ORIGIN + steps[i] * step;
      int start = previous;
      gboolean settle = target == ORIGIN || i + 1 == G_N_ELEMENTS (steps);
      gint64 turn = 0;
      gboolean fractional = FALSE, ready = FALSE;

      if (i)
        wheel (widget, target < painted ? GDK_SCROLL_UP : GDK_SCROLL_DOWN);
      burst_repaint (terminal, target);
      while (!ready && g_get_monotonic_time () < deadline)
        {
          if (!g_main_context_iteration (NULL, FALSE))
            {
              g_usleep (1000);
              continue;
            }
          g_autoptr (GdkPixbuf) strip = pixel_strip (window, x);
          int reply = -1;
          int position = burst_position (strip, height, VIEW_ROWS, &reply);
          if (position < 0 && !i)
            continue;

          /* A new reply starts from the old animation's current position.
           * Allow a larger advance when the display skipped a frame. */
          gint64 now = gdk_frame_timings_get_frame_time (gdk_frame_clock_get_current_timings (clock));
          g_assert_cmpint (position, >=, MIN (previous, painted * height));
          g_assert_cmpint (position, <=, MAX (previous, painted * height));
          if (now - previous_time <= 25 * G_TIME_SPAN_MILLISECOND)
            g_assert_cmpint (ABS (position - previous), <, NOTCH * height);
          previous = position;
          previous_time = now;
          if (reply != painted)
            {
              g_assert_cmpint (reply, ==, target);
              if (target == ORIGIN)
                {
                  g_assert_cmpint (position, !=, painted * height);
                  turn = now;
                }
              painted = reply;
              start = position;
              g_assert_cmpint (start, !=, target * height);
            }
          if (painted != target)
            continue;

          /* A short return shouldn't restart a full 155 ms notch. By
           * halfway through that interval most of it should be done. */
          int distance = ABS (start - target * height);
          if (turn && distance <= 4 * height && now - turn >= DURATION * G_TIME_SPAN_MILLISECOND / 2)
            g_assert_cmpint (3 * ABS (position - target * height), <=, distance);

          fractional |= position != start && position % height != 0;
          ready = settle ? position == target * height : ABS (position - start) >= height;
        }
      g_assert_true (ready);
      if (i && settle)
        g_assert_true (fractional);
    }
  gtk_widget_destroy (window);
}

/* Send two quick pairs, leaving most of a notch between them. Each pair
 * should still be moving late in the gap, even after a fast second reply. */
static void
tmux_wheel_pairs (void)
{
  enum { VIEW_ROWS = 33, NOTCH = 9, ORIGIN = 50 };
  GtkWidget *window = tmux_window (WHEEL, 155, VIEW_ROWS);
  GtkWidget *widget = gtk_bin_get_child (GTK_BIN (window));
  VteTerminal *terminal = VTE_TERMINAL (widget);
  GdkFrameClock *clock = gtk_widget_get_frame_clock (widget);
  int x = 2 * vte_terminal_get_char_width (terminal);
  int height = vte_terminal_get_char_height (terminal);
  int first = ORIGIN, previous = first * height;
  int target = ORIGIN + 4 * NOTCH;
  gint64 started = 0;
  gint64 deadline = g_get_monotonic_time () + 3 * G_USEC_PER_SEC;

  burst_repaint (terminal, first);
  while (previous != target * height && g_get_monotonic_time () < deadline)
    {
      if (!g_main_context_iteration (NULL, FALSE))
        {
          g_usleep (1000);
          continue;
        }
      g_autoptr (GdkPixbuf) strip = pixel_strip (window, x);
      int reply = -1;
      int position = burst_position (strip, height, VIEW_ROWS, &reply);
      if (position < 0 && first == ORIGIN)
        continue;
      g_assert_cmpint (position, >=, previous);
      g_assert_cmpint (position - previous, <, NOTCH * height);
      g_assert_cmpint (position, <=, reply * height);
      previous = position;
      if (reply != first)
        continue;

      if (first == ORIGIN + 2 * NOTCH || first == target)
        {
          gint64 now = gdk_frame_timings_get_frame_time (gdk_frame_clock_get_current_timings (clock));
          if (!started)
            started = now;
          if (now - started < 120 * G_TIME_SPAN_MILLISECOND)
            {
              g_assert_cmpint (first * height - position, >=, height / 2);
              continue;
            }
          if (first == target)
            continue;
        }
      wheel (widget, GDK_SCROLL_DOWN);
      first += NOTCH;
      burst_repaint (terminal, first);
      started = 0;
    }
  g_assert_cmpint (previous, ==, target * height);
  gtk_widget_destroy (window);
}

/* A reverse index in the composer conflicts with the upward repaint of
 * the transcript. The fixed prompt and shortcut must stay in place. */
static void
codex_frame (VteTerminal *terminal, int first, gboolean report)
{
  g_autoptr (GString) frame = g_string_new (first > 1 ? "\033[17;22r\033[17;1H\033M\033[r" : "");
  for (int row = 1; row < 17; row++)
    {
      int line = first + row - 1;
      g_string_append_printf (frame, "\033[%d;1H\033[2K\033[48;2;255;%d;0m    \033[0m", row, line);
      if (report && row == 1)
        g_string_append (frame, "------------");
      else if (report || line % 3 != 0)
        g_string_append_printf (frame, "paragraph %d", line);
    }
  g_string_append_printf (frame, "\033[17;1H\033[J\033[48;2;0;%d;255m    \033[0m> prompt"
                          "\033[22;1HCtrl+C to interrupt", first);
  vte_terminal_feed (terminal, frame->str, frame->len);
}

static void
codex_repaint (VteTerminal *terminal, int first)
{
  codex_frame (terminal, first, FALSE);
}

/* The separator looks unchanged at the top, but differs from the old
 * line nine rows below. Its color must move with the transcript. */
static void
report_repaint (VteTerminal *terminal, int first)
{
  /* Keep even a nine-row shift below one row per sampled frame. */
  if (first == 1)
    vte_terminal_set_xfce_smooth_scroll_output (terminal, TRUE, 140, 140, 20);
  codex_frame (terminal, first, TRUE);
}

/* The prompt and status text keep the same fingerprints. Change only the
 * prompt background to identify which redraw actually reached the screen. */
static void
prompt_repaint (VteTerminal *terminal, int row, int frame)
{
  g_autofree gchar *text =
    g_strdup_printf ("\033[?25h\033[%d;1H\033[J\033[%d;1H\033[48;2;0;%d;255m    \033[0m> prompt"
                     "\033[%d;1HCtrl+C to interrupt\033[%d;1Hmodel usage\033[%d;7H",
                     row - 2, row, frame, row + 2, row + 3, row);
  vte_terminal_feed (terminal, text, -1);
}

/* Removing a streaming preview briefly lifts the prompt and status rows.
 * Keep the old prompt visible until the commit restores it, but release
 * the new position if the application never finishes that redraw. */
static void
codex_prompt (gconstpointer data)
{
  gboolean restore = GPOINTER_TO_INT (data);
  GtkWidget *window = tmux_window (OUTPUT | INSET, 280, ROWS);
  VteTerminal *terminal = VTE_TERMINAL (gtk_bin_get_child (GTK_BIN (window)));
  int prompt = vte_terminal_get_row_count (terminal) - 3;
  int x = 2 * vte_terminal_get_char_width (terminal);
  int start = -1, reply = -1;
  glong cursor = -1;
  gint64 resume = 0;
  gint64 deadline = g_get_monotonic_time () + 3 * G_USEC_PER_SEC;

  prompt_repaint (terminal, prompt, 1);
  while (g_get_monotonic_time () < deadline)
    {
      if (!g_main_context_iteration (NULL, FALSE))
        g_usleep (1000);
      g_autoptr (GdkPixbuf) strip = pixel_strip (window, x);
      const guchar *pixels = gdk_pixbuf_read_pixels (strip);
      int y = -1;
      for (int i = 0; i < gdk_pixbuf_get_height (strip); i++)
        {
          const guchar *pixel = pixels + i * gdk_pixbuf_get_rowstride (strip);
          if (pixel[0] == 0 && pixel[2] == 255)
            {
              reply = pixel[1];
              y = i;
              break;
            }
        }
      if (start < 0)
        {
          if (reply != 1)
            continue;
          start = y;
          vte_terminal_get_cursor_position (terminal, NULL, &cursor);
          prompt_repaint (terminal, prompt - 2, 2);
          resume = g_get_monotonic_time () + 24 * G_TIME_SPAN_MILLISECOND;
          deadline = g_get_monotonic_time () + 350 * G_TIME_SPAN_MILLISECOND;
          continue;
        }
      if (!restore && reply == 2)
        {
          g_assert_cmpint (g_get_monotonic_time (), >=, resume);
          g_assert_cmpint (y, ==, start - 2 * vte_terminal_get_char_height (terminal));
          break;
        }
      g_assert_cmpint (y, ==, start);
      if (reply == 3)
        break;
      if (restore && resume > 0 && g_get_monotonic_time () >= resume)
        {
          glong row;
          vte_terminal_get_cursor_position (terminal, NULL, &row);
          if (row != cursor - 2)
            continue;
          prompt_repaint (terminal, prompt, 3);
          resume = -1;
        }
    }
  g_assert_cmpint (reply, ==, restore ? 3 : 2);
  gtk_widget_destroy (window);
}

/* One blank line belongs to the transcript. Only the pair after the
 * edited fragment separates it from the spinner and fixed footer. */
static void
partial_frame (VteTerminal *terminal, int first, gboolean finishing)
{
  g_autoptr (GString) frame = g_string_new (NULL);
  for (int row = 1; row <= 15; row++)
    {
      int line = first + row - 1;
      g_string_append_printf (frame, "\033[%d;1H\033[2K\033[48;2;255;%d;0m    \033[0m", row, line);
      if (row < 14)
        g_string_append_printf (frame, "paragraph %d", line);
      else if (row == 15)
        g_string_append_printf (frame, "partial %d", line);
    }
  g_string_append (frame, "\033[16;1H\033[J");
  if (finishing)
    {
      /* The shortcut disappears and the prompt moves down a row. */
      g_string_append_printf (frame, "\033[%d;5H> prompt\033[20;1Husage %d"
                              "\033[18;1H\033[48;2;0;%d;255m    \033[0m", first == 1 ? 17 : 18, first, first);
      if (first == 1)
        g_string_append (frame, "\033[22;1HCtrl+C to interrupt");
    }
  else
    g_string_append_printf (frame, "\033[18;1H\033[48;2;0;%d;255m    \033[0mworking %d"
                            "\033[19;1H----------------\033[20;1H> prompt\033[22;1HCtrl+C to interrupt",
                            first, first);
  vte_terminal_feed (terminal, frame->str, frame->len);
}

static void
partial_repaint (VteTerminal *terminal, int first)
{
  partial_frame (terminal, first, FALSE);
}

static void
finish_repaint (VteTerminal *terminal, int first)
{
  partial_frame (terminal, first, TRUE);
}

/* Pi completes the partial reasoning line and starts a new one. Rewriting
 * the footer with CR/LF scrolls the screen by one row. Both edited lines
 * must move with the history above the two blank rows and changing spinner. */
static void
pi_repaint (VteTerminal *terminal, int first)
{
  g_autoptr (GString) frame = g_string_new ("\033[?2026h");
  if (first == 1)
    {
      for (int line = 1; line < 15; line++)
        g_string_append_printf (frame, "\033[48;2;255;%d;0m    \033[0mreasoning %d\r\n", line, line);
    }
  else
    g_string_append_printf (frame, "\033[15;1H\033[2K\033[48;2;255;%d;0m    \033[0mreasoning %d complete\r\n",
                            first + 13, first + 13);
  g_string_append_printf (frame, "\033[2K\033[48;2;255;%d;0m    \033[0mreasoning %d\r\n"
                          "\033[2K\033[48;2;32;32;32m    \033[0m\r\n\033[2K\r\n"
                          "\033[2K\033[48;2;0;%d;255m    \033[0mworking %d\r\n"
                          "\033[2K----------------\r\n\033[2K\r\n\033[2K----------------\r\n",
                          first + 14, first + 14, first, first);
  /* GTK can allocate an extra row beyond the requested terminal size. */
  for (int row = ROWS; row < vte_terminal_get_row_count (terminal); row++)
    g_string_append (frame, "\033[2K\r\n");
  g_string_append_printf (frame, "\033[2Kmodel usage %d\033[?2026l", first);
  vte_terminal_feed (terminal, frame->str, frame->len);
}

/* Revising a line twenty rows above the footer must not let the rest of
 * the transcript jump ahead. Keep the pixel markers even on blank rows. */
static void
edited_repaint (VteTerminal *terminal, int first)
{
  g_autoptr (GString) frame = g_string_new (NULL);
  for (int row = 1; row < EDITED_FOOTER; row++)
    {
      int line = first + row - 1;
      g_string_append_printf (frame, "\033[%d;1H\033[2K\033[48;2;255;%d;0m    \033[0m", row, line);
      if (line == 29)
        g_string_append_printf (frame, "progress %d", first);
      else if (line % 9 == 1)
        g_string_append (frame, "------------");
      else if (line % 9 != 0)
        g_string_append_printf (frame, "history %d", line);
    }
  g_string_append_printf (frame, "\033[%d;1H\033[J\033[48;2;0;%d;255m    \033[0m> prompt\r\n"
                          "Ctrl+C to interrupt", EDITED_FOOTER, first);
  vte_terminal_feed (terminal, frame->str, frame->len);
}

static void
edited_line_feed (VteTerminal *terminal, int first)
{
  /* A line feed at the bottom queues a whole-screen scroll before the
   * application restores its fixed footer. */
  if (first > 1)
    vte_terminal_feed (terminal, "\033[999;1H\r\n", -1);
  edited_repaint (terminal, first);
}

static void
check_output_window (GtkWidget *window, void (*paint) (VteTerminal *, int), int footer,
                     const int *starts, guint count)
{
  VteTerminal *terminal = VTE_TERMINAL (gtk_bin_get_child (GTK_BIN (window)));
  int x = 2 * vte_terminal_get_char_width (terminal);
  int height = vte_terminal_get_char_height (terminal);
  int previous = starts[0] * height;
  int target = starts[count - 1] * height;
  guint index = 0;
  gint64 deadline = g_get_monotonic_time () + 3 * G_USEC_PER_SEC;

  paint (terminal, starts[index]);
  while (previous != target && g_get_monotonic_time () < deadline)
    {
      if (!g_main_context_iteration (NULL, FALSE))
        {
          g_usleep (1000);
          continue;
        }
      g_autoptr (GdkPixbuf) strip = pixel_strip (window, x);
      int reply = -1;
      int position = burst_position (strip, height, footer, &reply);
      if (position < 0 && index == 0)
        continue;
      g_assert_cmpint (position, >=, previous);
      g_assert_cmpint (position - previous, <, height);
      g_assert_cmpint (position, <=, reply * height);
      previous = position;
      /* Keep the stream moving without building a large backlog. */
      if (reply == starts[index] && reply * height - position < height
          && index + 1 < count)
        paint (terminal, starts[++index]);
    }
  g_assert_cmpint (previous, ==, target);
  gtk_widget_destroy (window);
}

static void
check_output (void (*paint) (VteTerminal *, int), int footer, const int *starts, guint count)
{
  GtkWidget *window = tmux_window (OUTPUT | INSET, 280, MAX (ROWS, footer + 1));
  check_output_window (window, paint, footer, starts, count);
}

static void
codex_output (void)
{
  const int starts[] = { 1, 2, 3, 5, 6 };
  check_output (codex_repaint, 17, starts, G_N_ELEMENTS (starts));
}

/* The four-row preview becomes a completed command. A single update can
 * also append three result rows or commit a second command. The replacement
 * preview repeats text in place, so give each logical line its own marker
 * for burst_position to track all the way down to the gap above the spinner. */
static void
command_repaint (VteTerminal *terminal, int first)
{
  g_autoptr (GString) frame = g_string_new (NULL);
  for (int row = 0; row < 33; row++)
    {
      int line = first + row;
      int heading = 29;
      if (row >= 29)
        heading += first;
      else if (first == 10 && line >= 34)
        heading += 5;

      g_string_append_printf (frame, "\033[%d;1H\033[2K\033[48;2;255;%d;0m    \033[0m", row + 1, line);
      if (line < 28)
        g_string_append_printf (frame, "paragraph %d", line);
      else if (line == heading)
        g_string_append (frame, row == 29 ? "Running" : "Started");
      else if (line == heading + 1)
        g_string_append_printf (frame, "  command %d", line);
      else if (line == heading + 2)
        g_string_append (frame, "  --verbose");
      else if (line == heading + 3)
        g_string_append (frame, "  --output result");
      else if (first == 8 && line >= 33 && line <= 35)
        g_string_append_printf (frame, "  result %d", line - 32);
    }
  /* The blue spinner marker pins the first nonblank row of the fixed footer. */
  g_string_append_printf (frame, "\033[34;1H\033[J\033[35;1H\033[48;2;0;%d;255m    \033[0mworking %d"
                          "\033[38;1H> prompt\033[40;1Hmodel usage", first, first);
  vte_terminal_feed (terminal, frame->str, frame->len);
}

static void
command_scroll (VteTerminal *terminal, int first)
{
  /* A partial scroll command can move just the paragraphs before the
   * application repaints all command blocks in the same update. */
  if (first)
    {
      g_autofree gchar *scroll = g_strdup_printf ("\033[1;28r\033[%dS\033[r", first);
      vte_terminal_feed (terminal, scroll, -1);
    }
  command_repaint (terminal, first);
}

static void
command_output (gconstpointer data)
{
  /* Negative test parameters request an explicit history scroll. */
  int rows = GPOINTER_TO_INT (data);
  const int starts[] = { 0, ABS (rows) };
  GtkWidget *window = tmux_window (OUTPUT, 280, 40);
  check_output_window (window, rows < 0 ? command_scroll : command_repaint,
                       35, starts, G_N_ELEMENTS (starts));
}

/* A different command finishes while a preview stays on screen. The new
 * result and the preview share only their list markers and indentation.
 * A fixed panel of the same size must stay put. */
static void
background_frame (VteTerminal *terminal, int first, gboolean panel)
{
  const char *result[] = { "• Ran first", "  │ finished", "  │ option a", "  … +16 lines",
                           "  └ one", "    two", "    three", "    four" };
  const char *running[] = { "• Running second", "  │ active", "  │ option b", "  … +6 lines" };
  const char *fixed[] = { "Session", "  │ active", "  │ option b", "  … +6 lines" };
  g_autoptr (GString) frame = g_string_new (NULL);

  for (int row = 0; row < 33; row++)
    {
      int line = first + row;
      g_string_append_printf (frame, "\033[%d;1H\033[2K", row + 1);
      if (panel && row >= 28)
        g_string_append_printf (frame, "\033[48;2;0;%d;255m    \033[0m", first);
      else
        g_string_append_printf (frame, "\033[48;2;255;%d;0m    \033[0m", line);
      if (row >= 29)
        g_string_append (frame, panel ? fixed[row - 29] : running[row - 29]);
      else if (line < 28)
        g_string_append_printf (frame, "paragraph %d", line);
      else if (line >= 29 && line < 37)
        g_string_append (frame, result[line - 29]);
    }
  g_string_append_printf (frame, "\033[34;1H\033[J\033[35;1H\033[48;2;0;%d;255m    \033[0mworking"
                          "\033[38;1H> prompt\033[40;1Hmodel usage", first);
  vte_terminal_feed (terminal, frame->str, frame->len);
}

static void
background_command (VteTerminal *terminal, int first)
{
  background_frame (terminal, first, FALSE);
}

static void
fixed_panel (VteTerminal *terminal, int first)
{
  background_frame (terminal, first, TRUE);
}

static void
background_output (gconstpointer data)
{
  const int starts[] = { 0, 9 };
  GtkWidget *window = tmux_window (OUTPUT, 280, 40);
  check_output_window (window, data ? fixed_panel : background_command, data ? 29 : 35,
                       starts, G_N_ELEMENTS (starts));
}

static void
report_output (void)
{
  const int starts[] = { 1, 10 };
  check_output (report_repaint, 17, starts, G_N_ELEMENTS (starts));
}

static void
partial_output (void)
{
  const int starts[] = { 1, 2, 3 };
  check_output (partial_repaint, 18, starts, G_N_ELEMENTS (starts));
}

static void
finish_output (void)
{
  const int starts[] = { 1, 2 };
  check_output (finish_repaint, 18, starts, G_N_ELEMENTS (starts));
}

static void
pi_output (void)
{
  const int starts[] = { 1, 2, 3, 4 };
  check_output (pi_repaint, 18, starts, G_N_ELEMENTS (starts));
}

static void
edited_output (gconstpointer data)
{
  const int starts[] = { 1, 2, 3 };
  check_output (GPOINTER_TO_INT (data) ? edited_line_feed : edited_repaint,
                EDITED_FOOTER, starts, G_N_ELEMENTS (starts));
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  if (!gtk_init_check (&argc, &argv))
    return 77;

  g_test_add_data_func ("/smooth-scroll/tmux/disabled", NULL, tmux_scroll);
  g_test_add_data_func ("/smooth-scroll/tmux/output", GUINT_TO_POINTER (OUTPUT), tmux_scroll);
  g_test_add_data_func ("/smooth-scroll/tmux/wheel", GUINT_TO_POINTER (WHEEL), tmux_scroll);
  g_test_add_func ("/smooth-scroll/tmux/wheel-drag", tmux_wheel_drag);
  g_test_add_data_func ("/smooth-scroll/tmux/wheel-and-output", GUINT_TO_POINTER (WHEEL | OUTPUT), tmux_scroll);
  g_test_add_data_func ("/smooth-scroll/tmux/burst-up", GINT_TO_POINTER (-1), tmux_burst);
  g_test_add_data_func ("/smooth-scroll/tmux/burst-down", GINT_TO_POINTER (1), tmux_burst);
  g_test_add_data_func ("/smooth-scroll/tmux/batched-up", GINT_TO_POINTER (-3), tmux_burst);
  g_test_add_data_func ("/smooth-scroll/tmux/batched-down", GINT_TO_POINTER (3), tmux_burst);
  g_test_add_data_func ("/smooth-scroll/tmux/manual-up", GINT_TO_POINTER (-1), tmux_manual_wheel);
  g_test_add_data_func ("/smooth-scroll/tmux/manual-down", GINT_TO_POINTER (1), tmux_manual_wheel);
  g_test_add_func ("/smooth-scroll/tmux/wheel-pairs", tmux_wheel_pairs);
  g_test_add_data_func ("/smooth-scroll/tmux/split-wheel", GUINT_TO_POINTER (WHEEL), tmux_split);
  g_test_add_data_func ("/smooth-scroll/tmux/split-output", GUINT_TO_POINTER (OUTPUT), tmux_split);
  g_test_add_data_func ("/smooth-scroll/tmux/split-timeout", NULL, tmux_split);
  g_test_add_func ("/smooth-scroll/codex/output", codex_output);
  g_test_add_data_func ("/smooth-scroll/codex/commands", GINT_TO_POINTER (5), command_output);
  g_test_add_data_func ("/smooth-scroll/codex/commands-scroll", GINT_TO_POINTER (-5), command_output);
  g_test_add_data_func ("/smooth-scroll/codex/command-results", GINT_TO_POINTER (8), command_output);
  g_test_add_data_func ("/smooth-scroll/codex/command-results-scroll", GINT_TO_POINTER (-8), command_output);
  g_test_add_data_func ("/smooth-scroll/codex/command-batch", GINT_TO_POINTER (10), command_output);
  g_test_add_data_func ("/smooth-scroll/codex/command-batch-scroll", GINT_TO_POINTER (-10), command_output);
  g_test_add_data_func ("/smooth-scroll/codex/background-result", NULL, background_output);
  g_test_add_data_func ("/smooth-scroll/codex/fixed-panel", GINT_TO_POINTER (TRUE), background_output);
  g_test_add_func ("/smooth-scroll/codex/report", report_output);
  g_test_add_func ("/smooth-scroll/codex/finish", finish_output);
  g_test_add_data_func ("/smooth-scroll/codex/prompt", GINT_TO_POINTER (TRUE), codex_prompt);
  g_test_add_data_func ("/smooth-scroll/codex/prompt-timeout", NULL, codex_prompt);
  g_test_add_func ("/smooth-scroll/edited/partial", partial_output);
  g_test_add_func ("/smooth-scroll/pi/output", pi_output);
  g_test_add_data_func ("/smooth-scroll/edited/repaint", NULL, edited_output);
  g_test_add_data_func ("/smooth-scroll/edited/line-feed", GINT_TO_POINTER (TRUE), edited_output);
  return g_test_run ();
}
